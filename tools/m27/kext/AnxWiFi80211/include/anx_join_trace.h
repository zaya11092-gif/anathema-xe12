/*
 * What a report about lost or refused Wi-Fi needs, in lines of its own around every join: channel and strength, how many access
 * points have the same name, how long each step took, when the first traffic came, who ended it and when. Numbers only: no
 * name and no address may get into a line.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef ANX_JOIN_TRACE_H
#define ANX_JOIN_TRACE_H

#include "wifi_backend.h"

class AnxJoinTrace {
	char t[320];
	unsigned n = 0;
	uint64_t began = 0, linked = 0;
	bool on = false, associated = false, traffic = false;

	static unsigned ms(uint64_t from, uint64_t to) { return to > from ? (unsigned)(to - from) : 0; }
public:
	int rssi = 0;           /* the access point's strength when last asked for */

	unsigned number() const { return n; }   /* of the latest join */

	/* a join begins; BSS: every access point known (valid, r) */
	template <class Bss> const char *begins(const Bss *bss, int nBss, const anxwifi::WiFiJoinParams &p, unsigned offered, uint64_t now)
	{
		int same = 0;
		rssi = 0;
		n++;
		began = now;
		linked = 0;
		on = true;
		associated = traffic = false;
		for (int i = 0; i < nBss; i++) {
			if (!bss[i].valid || bss[i].r.ssidLen != p.ssidLen || memcmp(bss[i].r.ssid, p.ssid, p.ssidLen))
				continue;
			same++;
			if (!memcmp(bss[i].r.bssid, p.bssid, 6))
				rssi = bss[i].r.rssi;
		}
		int l = snprintf(t, sizeof t, "join %u: channel %u, %d dBm; macOS offers %u access points, %d known with this name:", n, p.channel, rssi, offered, same);
		for (int i = 0, k = 0; i < nBss && k < 8; i++) {
			if (!bss[i].valid || bss[i].r.ssidLen != p.ssidLen || memcmp(bss[i].r.ssid, p.ssid, p.ssidLen))
				continue;
			l += snprintf(t + l, sizeof t - l, "%s channel %u %d dBm", k++ ? "," : "", bss[i].r.channel, bss[i].r.rssi);
		}
		return t;
	}

	/* the card's link is up (or only associated: the keys are still to come); null: nothing new */
	const char *up(bool keys, uint64_t now)
	{
		if (!on || linked || (associated && !keys))
			return nullptr;
		associated = true;
		if (keys)
			linked = now ? now : 1;
		snprintf(t, sizeof t, "join %u: %s after %u ms", n, keys ? "link up" : "associated", ms(began, now));
		return t;
	}

	/* a received Ethernet frame: the first one for this computer alone that is not a key message */
	bool isTraffic(const uint8_t *f, size_t len) const
	{
		return on && linked && !traffic && len >= 14 && !(f[0] & 1) && !(f[12] == 0x88 && f[13] == 0x8e);
	}
	const char *firstTraffic(uint64_t now)
	{
		traffic = true;
		snprintf(t, sizeof t, "join %u: first traffic %u ms after the link came up", n, ms(linked, now));
		return t;
	}

	/* it ends: WHO says so, with which REASON (-1: none given); null: that was told already */
	const char *ends(const char *who, int reason, uint64_t now)
	{
		if (!on)
			return nullptr;
		on = false;
		int l = snprintf(t, sizeof t, "join %u: ended by %s, reason %d, %u ms after it began: ", n, who, reason, ms(began, now));
		if (linked)
			snprintf(t + l, sizeof t - l, "link was up for %u ms, %s, %d dBm", ms(linked, now), traffic ? "with traffic" : "no traffic yet", rssi);
		else
			snprintf(t + l, sizeof t - l, "%s", associated ? "associated, no keys yet" : "not associated yet");
		return t;
	}
};

#endif
