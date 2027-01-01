/* host test, built by test_crowd.sh. SPDX-License-Identifier: BSD-3-Clause */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <vector>
#include "wifi_backend.h"
#include "apple80211_types.h"
#include "anx_beacon.h"
#include "anx_join_trace.h"
#include "anx_set_aside.h"

static int bad;
#define CHECK(c, ...) do { if (!(c)) { printf("crowd: line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); bad++; } } while (0)
static char said[300];
#define ALOG(...) snprintf(said, sizeof said, __VA_ARGS__)
using namespace anxwifi;
typedef int IOReturn;
enum { kIOReturnSuccess = 0 };
static uint64_t uptimeMs() { return 0; }
static uint64_t clockMs() { return 0; }
struct Backend { void getLinkInfo(WiFiLinkInfo *l) { bzero(l, sizeof *l); } };
struct Interface { int posted = 0, rssi = 0, snr = 0; void post(int, const void *d, size_t) { posted++; rssi = ((const BeaconMetaData *)d)->rssi; snr = ((const BeaconMetaData *)d)->snr; } };
struct Back { void heard(const WiFiScanResult &, uint64_t) {} bool sameName(const WiFiScanResult &) { return false; } bool leftAlone(const uint8_t *, uint64_t) { return false; } int8_t say = 0; int8_t shown(const uint8_t *, int8_t rssi, uint64_t) { return say ? say : rssi; } };
struct Btm { void heard(const WiFiScanResult &, const uint8_t *, size_t, bool) {} };
struct Plan { void result(const uint8_t *, uint8_t) {} };
struct AnxWiFiController {
	enum JoinPhase { kIdle, kJoining, kAssociated, kConnected } phase = kIdle;
	Backend card, *be = &card; Interface *iface = nullptr; Back back; Btm btm; Plan scanPlan; bool scanActive = false, looking = false; AnxBeacon beacon{}; AnxJoinTrace trace; AnxSetAside aside; uint8_t joinBssid[6] = {};
#include "crowd_list.inc"
	std::vector<Bss> places = std::vector<Bss>(kMaxBss); Bss *bss = places.data();
	Bss *findBss(const uint8_t *bssid); Bss *placeForBss(); void keepJoined(const WiFiJoinParams &p, const uint8_t *rsn, size_t rsnLen);
	void onScanResult(const WiFiScanResult &r, const uint8_t *ies, size_t iesLen);
	IOReturn reqBssInfo(uint8_t *d);
	void hear(int n)
	{
		uint8_t ies[40]; memset(ies, n, sizeof ies);
		WiFiScanResult r; bzero(&r, sizeof r); r.bssid[0] = 2; r.bssid[4] = n >> 8; r.bssid[5] = n; r.channel = 11; r.rssi = -50; r.ssidLen = 4; memset(r.ssid, 'a' + n % 26, 4);
		onScanResult(r, ies, sizeof ies);
	}
	void join(int n) { bzero(joinBssid, 6); joinBssid[0] = 2; joinBssid[4] = n >> 8; joinBssid[5] = n; phase = kAssociated; }
	bool answers(int n)
	{
		static uint8_t d[sizeof(BeaconMetaData) + 0x800]; memset(d, 0xee, sizeof d);
		const BeaconMetaData *m = (const BeaconMetaData *)d;
		return !reqBssInfo(d) && !memcmp(m->bssid, joinBssid, 6) && m->ie_len == 40 && d[sizeof *m] == (uint8_t)n && d[sizeof *m + 39] == (uint8_t)n;
	}
};
#include "crowd.inc"

int main()
{
	/* one scan of N networks, then the join of any of them: every one macOS was told of must be there */
	for (int n : { 1, 24, 25, 60, 128 })
		for (int pick = 0; pick < n; pick++) {
			AnxWiFiController c;
			for (int i = 0; i < n; i++) c.hear(i);
			c.join(pick);
			CHECK(c.answers(pick), "%d networks, no answer for number %d", n, pick);
			if (bad) return 1;
		}
	/* one that macOS is to see as a faint one (back.shown): faint in what it is told, in our own list as it was heard */
	{
		AnxWiFiController c; Interface i; c.iface = &i; c.scanActive = true;
		c.hear(1); CHECK(i.posted == 1 && i.rssi == -50 && i.snr == 45, "told %d dBm, snr %d", i.rssi, i.snr);
		c.back.say = -92; c.hear(1); CHECK(i.posted == 2 && i.rssi == -92 && i.snr == 3, "faint: told %d dBm, snr %d", i.rssi, i.snr);
		CHECK(c.bss[0].r.rssi == -50, "faint in our own list too");
	}
	/* joined, then scan after scan with ever new networks, the joined one never heard again */
	for (int pick : { 0, 1, 77, 127 }) {
		AnxWiFiController c;
		for (int i = 0; i < 128; i++) c.hear(i);
		c.join(pick);
		for (int i = 128; i < 1500; i++) { c.hear(i); CHECK(c.answers(pick), "number %d is lost after %d new networks", pick, i - 127); if (bad) return 1; }
	}
	/* not joined yet: what was heard in the latest scan stays, what is long gone goes */
	AnxWiFiController c;
	for (int i = 0; i < 128; i++) c.hear(i);
	for (int i = 0; i < 60; i++) c.hear(i);
	for (int i = 200; i < 260; i++) c.hear(i);
	for (int i = 0; i < 60; i++) { c.join(i); CHECK(c.answers(i), "number %d, heard just now, is lost", i); }
	c.phase = c.kIdle; CHECK(!c.answers(0), "an answer though no network is joined");
#ifdef KEEPS
	/* macOS was told of every one, also of those that no longer have a place here, and may join any of them */
	static const uint8_t rsn[] = { 48, 20, 1, 0, 0, 15, 172, 4, 1, 0, 0, 15, 172, 4, 1, 0, 0, 15, 172, 2, 0, 0 };
	for (int n : { 3, 128, 129, 400 })
		for (int pick : { 0, 1, n - 1 }) {
			AnxWiFiController k; Interface told; k.iface = &told; k.scanActive = true;
			for (int i = 0; i < n; i++) k.hear(i);
			CHECK(told.posted == n, "%d of %d networks told to macOS", told.posted, n);
			const bool out = pick < n - 128;
			WiFiJoinParams p; bzero(&p, sizeof p); p.ssidLen = 4; memset(p.ssid, 'a' + pick % 26, 4); p.channel = 11; p.security = kWiFiSecWPA2PSK; p.bssid[0] = 2; p.bssid[4] = pick >> 8; p.bssid[5] = pick;
			k.trace.begins(k.bss, k.kMaxBss, p, 1, 0); k.keepJoined(p, rsn, sizeof rsn);
			char want[200]; snprintf(want, sizeof want, "join 1: our list holds %d of 128 networks, %d thrown out since the start; this one %s", n < 128 ? n : 128, n < 128 ? 0 : n - 128, out ? "had fallen out of it" : "is in it");
			CHECK(!strcmp(said, want), "said '%s', not '%s'", said, want);
			/* the scan of the card's own inside the join: still there although not yet marked as joined */
			for (int i = 1000; i < 1100; i++) k.hear(i);
			k.join(pick);
			if (!out) { CHECK(k.answers(pick), "%d networks, number %d heard and not there", n, pick); continue; }
			static uint8_t d[sizeof(BeaconMetaData) + 0x800]; const BeaconMetaData *m = (const BeaconMetaData *)d; const uint8_t *e = d + sizeof *m;
			CHECK(!k.reqBssInfo(d) && !memcmp(m->bssid, p.bssid, 6), "%d networks, no answer for number %d, which had fallen out", n, pick);
			CHECK(m->ssid_len == 4 && !memcmp(m->ssid, p.ssid, 4) && e[0] == 0 && e[1] == 4 && !memcmp(e + 2, p.ssid, 4), "the answer lacks the name");
			CHECK(m->ie_len == 6 + sizeof rsn && !memcmp(e + 6, rsn, sizeof rsn), "the answer lacks the protection");
			/* a beacon tells the rest, but not one of another access point */
			uint8_t f[80] = { 0x80 }; f[0x20] = 200; f[0x22] = 0x31; memset(f + 0x24, 0x5a, 44); k.beacon.len = sizeof f; memcpy(k.beacon.frame, f, sizeof f); k.beacon.frame[16] = 9;
			CHECK(!k.reqBssInfo(d) && m->ie_len == 6 + sizeof rsn, "another access point's beacon in the answer");
			memcpy(k.beacon.frame + 16, p.bssid, 6);
			CHECK(!k.reqBssInfo(d) && m->ie_len == 44 && e[0] == 0x5a && e[43] == 0x5a && m->beacon_interval == 200 && m->capability == 0x31, "the beacon's elements are not in the answer");
			if (bad) return 1;
		}
	{	/* the test hook joins without an address: nothing is made up for it */
		AnxWiFiController k; WiFiJoinParams p; bzero(&p, sizeof p); p.ssidLen = 4; k.keepJoined(p, rsn, sizeof rsn); CHECK(!k.places[0].valid, "an entry without an address");
	}
#endif
	printf("crowd: %s\n", bad ? "FAILED" : "ok");
	return bad != 0;
}
