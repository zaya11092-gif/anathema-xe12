/*
 * An access point that did not finish the handshake is set aside for a while, so that the next one of the same name gets its turn.
 * macOS 27.3 tries the strongest first and gives one attempt 10 s, with every access point in it. One that lets us associate and
 * then says nothing (another password, a hung one) uses all of that, and the next attempt begins with the same one: the PC stays
 * offline beside a good access point. A shorter limit for the handshake would cut off honest slow ones.
 * So, as wpa_supplicant's list of ignored BSSIDs does it: the limit stays long, and who failed is remembered. When macOS asks
 * for it again it hears "failed" at once and goes on to the next one in the same attempt. This changes only the order:
 *   - it is passed over only while another one of that name was heard lately and is not set aside itself; never the only one;
 *   - are all of them set aside, then all are forgotten and tried again;
 *   - only once, until another one has let us associate: a list that is out of date can't shut anybody out;
 *   - with another password it counts as new. A finished handshake clears it.
 * Plain C++ without the kernel: test/test_set_aside.sh runs it on the host. Work loop only: no lock.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef ANX_SET_ASIDE_H
#define ANX_SET_ASIDE_H
#include <stdint.h>
#include <string.h>
#include "wifi_backend.h"

class AnxSetAside {
public:
	enum : uint32_t {
		kFirstMs = 60000,       /* wpa_supplicant begins with 10 s and picks the next one itself; macOS's rounds take 10 to 20 s */
		kForgetMs = 3600000,    /* this long after the end the count starts anew */
		kHeardMs = 60000,       /* another access point counts if it was heard this lately */
		kFullTryMs = 8000,      /* macOS ended it: only then it had its time, and wasn't the last one of a round */
	};
private:
	enum { kPlaces = 8 };
	struct Entry { uint8_t bssid[6], name[32], nameLen; uint32_t key; uint8_t times; bool passed; uint64_t untilMs; } e[kPlaces] = {};
	Entry now_ = {};                /* the one being joined */
	uint64_t began = 0;
	bool trying = false, associated = false;

	static uint32_t waitMs(uint8_t times) { return times <= 1 ? (uint32_t)kFirstMs : times == 2 ? 120000 : times == 3 ? 600000 : 1800000; }
	static bool sameName(const Entry &a, const Entry &b) { return a.nameLen == b.nameLen && !memcmp(a.name, b.name, a.nameLen); }
	Entry *find(const Entry &w)
	{
		for (auto &x : e)
			if (x.times && !memcmp(x.bssid, w.bssid, 6) && x.key == w.key && sameName(x, w))
				return &x;
		return nullptr;
	}
	/* tells two passwords apart, no more: 32 bits, not to be printed */
	static uint32_t mark(const anxwifi::WiFiJoinParams &p)
	{
		uint32_t h = 2166136261u;
		const uint8_t *k = p.hasPMK ? p.pmk : (const uint8_t *)p.passphrase;
		for (uint32_t i = 0; i < (p.hasPMK ? (uint32_t)sizeof p.pmk : (uint32_t)sizeof p.passphrase) && (p.hasPMK || k[i]); i++)
			h = (h ^ k[i]) * 16777619u;
		return h;
	}
	static Entry entry(const anxwifi::WiFiJoinParams &p)
	{
		Entry w = {};
		memcpy(w.bssid, p.bssid, 6);
		w.nameLen = p.ssidLen > sizeof w.name ? (uint8_t)sizeof w.name : p.ssidLen;
		memcpy(w.name, p.ssid, w.nameLen);
		w.key = mark(p);
		return w;
	}
	void failed(uint64_t now)
	{
		Entry *x = find(now_);
		if (x && now >= x->untilMs + kForgetMs)
			x->times = 0;
		if (!x) {
			x = &e[0];
			for (auto &y : e)       /* a free place, else the one that is over first */
				if (x->times && (!y.times || y.untilMs < x->untilMs))
					x = &y;
			*x = now_;
		}
		if (x->times < 255)
			x->times++;
		x->passed = false;
		x->untilMs = now + waitMs(x->times);
	}
public:
	/* macOS asks for P. True: say "failed" without asking the card. BSS: every access point known (valid, heardMs, r) */
	template <class Bss> bool passOver(const Bss *bss, int nBss, const anxwifi::WiFiJoinParams &p, uint64_t now)
	{
		if (p.security == anxwifi::kWiFiSecOpen)
			return false;
		Entry w = entry(p), *x = find(w);
		if (!x || now >= x->untilMs || x->passed)
			return false;
		for (int i = 0; i < nBss; i++) {
			if (!bss[i].valid || !bss[i].heardMs || now - bss[i].heardMs > kHeardMs || !(bss[i].r.security & p.security))
				continue;
			Entry o = w;
			memcpy(o.bssid, bss[i].r.bssid, 6);
			if (bss[i].r.ssidLen != w.nameLen || memcmp(bss[i].r.ssid, w.name, w.nameLen) || !memcmp(o.bssid, w.bssid, 6))
				continue;
			const Entry *y = find(o);
			if (!y || now >= y->untilMs)
				return x->passed = true;
		}
		for (auto &y : e)       /* none is left: all of them again */
			if (y.times && sameName(y, w) && y.untilMs > now)
				y.untilMs = now;
		return false;
	}
	/* the card has taken the join */
	void begins(const anxwifi::WiFiJoinParams &p, uint64_t now)
	{
		now_ = entry(p);
		began = now;
		trying = p.security != anxwifi::kWiFiSecOpen;
		associated = false;
	}
	/* associated (KEYS: and the handshake is done) */
	void up(bool keys)
	{
		if (!trying)
			return;
		if (!associated)
			for (auto &x : e)
				if (sameName(x, now_) && memcmp(x.bssid, now_.bssid, 6))
					x.passed = false;
		associated = true;
		if (!keys)
			return;
		for (auto &x : e)               /* whatever the password was */
			if (x.times && !memcmp(x.bssid, now_.bssid, 6) && sameName(x, now_))
				x.times = 0;
		trying = false;
	}
	/* The join is over: ended by the card with REASON (as wifiLinkChanged), or by macOS. True: it is set aside now */
	bool ends(bool byCard, int reason, uint64_t now)
	{
		if (!trying)
			return false;
		trying = false;
		if (!associated)
			return false;           /* that took no time, and macOS goes on to the next one by itself */
		if (byCard ? reason <= 0 && reason != anxwifi::kWiFiErrTimeout && reason != anxwifi::kWiFiErrAuth : now - began < kFullTryMs)
			return false;           /* the card's own trouble, sleep, or somebody chose something else */
		failed(now);
		return true;
	}
	/* not a goal for a move to a stronger access point (anx_back_to_strong.h); one that failed with an older password is */
	bool has(const uint8_t *bssid, uint64_t now) const
	{
		for (auto &x : e)
			if (x.times && now < x.untilMs && !memcmp(x.bssid, bssid, 6) && x.key == now_.key && sameName(x, now_))
				return true;
		return false;
	}
	unsigned seconds(const uint8_t *bssid, uint64_t now) const
	{
		for (auto &x : e)
			if (x.times && now < x.untilMs && !memcmp(x.bssid, bssid, 6))
				return (unsigned)((x.untilMs - now) / 1000);
		return 0;
	}
};
#endif
