/*
 * 802.11v BSS transition: the access point asks us to move to another one of its network. Reads the request, says what to
 * listen for, judges what is heard, and makes the answer, which every request to us alone gets.
 *   - Without protected management frames anybody can forge a request. So it never decides more than WHEN we look and which of the good
 *     ones is taken: where to is decided by what we hear, the same name and no weaker protection, and the other one must know the key.
 *   - In an open network nothing proves who the other one is: there every request is refused.
 *   - One look in kLookMs; how often we move is AnxBackToStrong's limit, shared with its own moves.
 * Plain C++ without the kernel: test/test_btm.sh runs it on the host. Work loop only: no lock.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef ANX_BTM_H
#define ANX_BTM_H
#include <stdint.h>
#include <string.h>
#include "wifi_backend.h"

struct AnxBtm {
	enum : uint8_t { kWnm = 10, kRequest = 7, kResponse = 8 };
	enum : uint8_t { kList = 1, kAbridged = 2, kImminent = 4, kTermination = 8, kUrl = 16 };       /* request mode */
	enum : uint8_t { kAccept = 0, kUnspecified = 1, kNoCandidate = 7 };                             /* status */
	enum : uint32_t { kLookMs = 10000, kLookRareMs = 300000,        /* between two looks: twice as long after each that found nobody, unless the request is protected */
		kLookMaxMs = 8000,              /* a look that takes longer is cut short, and what it heard counts */
		kAheadMs = 400,                 /* we are gone this long before it throws us out */
		kShortestMs = 100,
		kRefuseMs = 200 };              /* between two refusals */
	enum : int { kGood = -70, kMore = 6, kFaint = -82, kPoor = -75 };    /* dBm: good wherever we are now; better than ours; not even in need; not on the word of a request that anybody can forge */
	enum { kMost = 16, kAnswerMax = 11 };
	enum Verdict { kIgnore, kRefuse, kLook };       /* kRefuse: send reply now; kLook: scan with request(), then ended() */

	struct Link {
		const uint8_t *own;             /* the access point we are with */
		bool mayMove;                   /* AnxBackToStrong's word */
		bool open, wpa3;
		bool sealed;                    /* the request came protected: this link has protected management frames */
		uint32_t security;              /* what our access point offers (WiFiSecurity bits), 0: not known */
		int rssi;                       /* dBm */
	};
	struct Candidate { uint8_t bssid[6]; uint8_t channel; uint8_t preference; };    /* preference 0: not that one */

	Candidate list[kMost] = {};
	int n = 0;
	bool onlyList = false;          /* whoever is not in the list is not wanted */
	bool imminent = false;          /* it will throw us out */
	bool waiting = false;           /* a look is running */
	uint8_t token = 0;
	uint8_t reply[kAnswerMax] = {};
	int replyLen = 0;
	bool looked = false, refused = false;
	uint64_t refusedMs = 0, lookedMs = 0, untilMs = 0;             /* untilMs: the look must have ended */
	uint32_t lookWait = kLookMs;
	Link link = {};
	uint8_t own[6] = {};
	int best = 0, bestRank = 0;                     /* 0: none */
	uint8_t bestBssid[6] = {}, bestChannel = 0;

	/* BODY: the action frame behind its header, sent to us alone by our access point */
	Verdict asked(const uint8_t *body, size_t len, const Link &l, uint64_t now)
	{
		if (len < 3 || body[0] != kWnm || body[1] != kRequest)
			return kIgnore;
		if (waiting) {          /* the look that runs answers the first one; a repeat of that needs nothing more */
			if (body[2] == token)
				return kIgnore;
			return refuse(body[2], kUnspecified, now);
		}
		token = body[2];
		link = l;
		memcpy(own, l.own, 6);
		link.own = own;
		uint32_t left = 0;
		if (l.open || !read(body + 3, len - 3, &left))
			return refuse(token, kUnspecified, now);
		if (onlyList && !anybody())
			return refuse(token, kNoCandidate, now);
		if (!l.mayMove || (looked && now - lookedMs < (l.sealed ? (uint32_t)kLookMs : lookWait)))
			return refuse(token, kUnspecified, now);
		looked = waiting = true;
		lookedMs = now;
		untilMs = now + kLookMaxMs;
		if (imminent && left && left < kLookMaxMs + kAheadMs)
			untilMs = now + (left > kAheadMs + kShortestMs ? left - kAheadMs : (uint32_t)kShortestMs);
		best = bestRank = 0;
		return kLook;
	}

	/* the scan: our name on the channels of the list, and where KNOWN (one bit each) says that this name was heard; without any: all */
	void request(anxwifi::WiFiScanRequest *q, const uint8_t *name, uint8_t nameLen, const uint32_t known[8]) const
	{
		memset(q, 0, sizeof *q);
		if (nameLen > sizeof q->ssid)
			nameLen = 0;
		memcpy(q->ssid, name, nameLen);
		q->ssidLen = nameLen;
		const bool all = !anybody() && !imminent;       /* no time to lose: where the name was heard before will do */
		for (int c = 1; !all && c < 256; c++) {
			bool on = !onlyList && known[c / 32] >> (c % 32) & 1;
			for (int i = 0; i < n; i++)
				on |= list[i].preference && list[i].channel == c;
			if (on && q->nChannels < anxwifi::kWiFiMaxScanChannels)
				q->channels[q->nChannels++] = (uint8_t)c;
		}
	}

	/* a network of our name was heard in the look. SHUNNED: macOS would not go there, or didn't the last time */
	void heard(const anxwifi::WiFiScanResult &r, const uint8_t *ies, size_t iesLen, bool shunned)
	{
		if (!waiting || r.rssi >= 0)
			return;
		if (!memcmp(r.bssid, own, 6)) {
			link.rssi = r.rssi;
			return;
		}
		if (shunned || !asSafe(r, ies, iesLen))
			return;
		const int w = wanted(r.bssid);
		if (w < 0 || r.rssi < kFaint)
			return;
		/* without protected management frames the request may be anybody's. We would be held there for the minutes between two moves;
		 * a real access point that throws us out leaves the choice to macOS, as ever */
		if (!link.sealed && r.rssi < kPoor && r.rssi < link.rssi)
			return;
		if (!imminent && (w ? r.rssi < kGood && r.rssi < link.rssi : r.rssi < link.rssi + kMore))
			return;
		/* among good ones the access point's word counts, else what we hear */
		const int rank = 1 + (r.rssi >= kGood ? 1000 + w : 0);
		if (rank < bestRank || (rank == bestRank && r.rssi <= best))
			return;
		best = r.rssi;
		bestRank = rank;
		bestChannel = r.channel;
		memcpy(bestBssid, r.bssid, 6);
	}

	/* the look has ended, by itself or cut short. True: send reply, then go to bestBssid; false: send reply */
	bool ended()
	{
		waiting = false;
		answer(token, bestRank ? kAccept : kNoCandidate);
		if (!bestRank) {
			lookWait = 2 * lookWait > kLookRareMs ? (uint32_t)kLookRareMs : 2 * lookWait;
			return false;
		}
		lookWait = kLookMs;
		memcpy(reply + 5, bestBssid, 6);
		replyLen = 11;
		return true;
	}
	/* the link is over: nobody waits for an answer */
	void gone() { waiting = false; n = 0; lookWait = kLookMs; }

	/* does the RSN element among IES offer protected management frames? */
	static bool offersPmf(const uint8_t *p, size_t len)
	{
		for (; len >= 2 && len - 2 >= p[1]; len -= 2 + (size_t)p[1], p += 2 + (size_t)p[1]) {
			if (p[0] != 48)
				continue;
			const uint8_t *e = p + 2;
			size_t l = p[1], o = 6;                 /* version, group cipher */
			for (int i = 0; i < 2; i++) {           /* pairwise ciphers, key agreements */
				if (l < o + 2)
					return false;
				o += 2 + 4 * (size_t)(e[o] | e[o + 1] << 8);
			}
			return l >= o + 2 && (e[o] & 0x80);
		}
		return false;
	}

private:
	/* the protection we have, and none beside it that ours doesn't offer and that is weaker */
	bool asSafe(const anxwifi::WiFiScanResult &r, const uint8_t *ies, size_t iesLen) const
	{
		using namespace anxwifi;
		const uint32_t have = link.wpa3 ? kWiFiSecWPA3SAE : kWiFiSecWPA2PSK;
		const uint32_t weaker = kWiFiSecWEP | kWiFiSecWPAPSK | (link.wpa3 ? kWiFiSecWPA2PSK : 0);
		if (!(r.security & have) || (r.security & weaker & ~link.security))
			return false;
		return !link.sealed || offersPmf(ies, iesLen);
	}
	/* -1: must not be; 0: nothing said about it; else the higher the better liked */
	int wanted(const uint8_t bssid[6]) const
	{
		int w = 0;
		for (int i = 0; i < n; i++)
			if (!memcmp(list[i].bssid, bssid, 6)) {
				if (!list[i].preference)
					return -1;
				w = w ? w : list[i].preference;
			}
		return !w && onlyList ? -1 : w;
	}
	bool anybody() const
	{
		for (int i = 0; i < n; i++)
			if (list[i].preference)
				return true;
		return false;
	}
	void answer(uint8_t to, uint8_t status)
	{
		reply[0] = kWnm;
		reply[1] = kResponse;
		reply[2] = to;
		reply[3] = status;
		reply[4] = 0;           /* minutes until it may throw us out: we don't ask for time */
		replyLen = 5;
	}
	/* a flood of forged requests doesn't get a flood of answers */
	Verdict refuse(uint8_t to, uint8_t status, uint64_t now)
	{
		if (refused && now - refusedMs < kRefuseMs)
			return kIgnore;
		refused = true;
		refusedMs = now;
		answer(to, status);
		return kRefuse;
	}

	/* every length must fit to the last byte; LEFTMS: until it throws us out, 0: not said */
	bool read(const uint8_t *p, size_t len, uint32_t *leftMs)
	{
		n = 0;
		onlyList = imminent = false;
		if (len < 4)
			return false;
		const uint8_t mode = p[0];
		*leftMs = (uint32_t)(p[1] | p[2] << 8) * 1024 / 10;     /* in beacons, which come every 102.4 ms */
		p += 4; len -= 4;       /* p[3], how long the list holds: we look at once */
		onlyList = (mode & kList) && (mode & kAbridged);
		imminent = mode & kImminent;
		if (mode & kTermination) {
			if (len < 12)
				return false;
			p += 12; len -= 12;
		}
		if (mode & kUrl) {
			if (len < 1 || len - 1 < p[0])
				return false;
			const size_t u = 1 + (size_t)p[0];
			p += u; len -= u;
		}
		while (len) {
			if (len < 2 || len - 2 < p[1])
				return false;
			const size_t l = p[1];
			if (p[0] == 52 && (mode & kList) && !add(p + 2, l))
				return false;
			p += 2 + l; len -= 2 + l;
		}
		return true;
	}
	bool add(const uint8_t *e, size_t l)
	{
		if (l < 13)
			return false;
		Candidate c;
		memcpy(c.bssid, e, 6);
		c.channel = e[11];
		c.preference = 1;       /* in the list without a word about it */
		for (size_t o = 13; o < l; o += 2 + (size_t)e[o + 1]) {
			if (l - o < 2 || l - o - 2 < e[o + 1])
				return false;
			if (e[o] == 3) {
				if (e[o + 1] != 1)
					return false;
				c.preference = e[o + 2];
			}
		}
		/* classes 131 to 137 are 6 GHz: the same channel numbers, another band than we look in */
		if ((e[10] >= 131 && e[10] <= 137) || (c.bssid[0] & 1) || !c.channel || !memcmp(c.bssid, own, 6))
			return true;
		if (n < kMost)
			list[n++] = c;
		else
			onlyList = true;        /* no room to remember who else is not wanted */
		return true;
	}
};
#endif
