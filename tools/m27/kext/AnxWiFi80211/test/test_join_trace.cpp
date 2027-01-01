/* host test: the lines anx_join_trace.h writes around a join, and that no name or address gets into them. SPDX-License-Identifier: BSD-3-Clause */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "../include/anx_join_trace.h"
using namespace anxwifi;

static int bad;
static void is(const char *got, const char *want)
{
	if (got && want ? strcmp(got, want) : got != want) { printf("join trace: '%s' instead of '%s'\n", got ? got : "-", want ? want : "-"); bad++; }
	if (got && (strstr(got, "PLANTED") || strstr(got, "c0:ff") || strstr(got, "c0ff"))) { printf("join trace: a name or an address: %s\n", got); bad++; }
}
struct Bss { bool valid; WiFiScanResult r; };
static Bss bss[20];
static void ap(int i, const char *name, uint8_t last, uint8_t ch, int8_t rssi)
{
	bss[i] = {}; bss[i].valid = true; bss[i].r.ssidLen = (uint8_t)strlen(name); memcpy(bss[i].r.ssid, name, strlen(name));
	const uint8_t a[6] = { 0xc0, 0xff, 0xee, 0xc0, 0xff, last }; memcpy(bss[i].r.bssid, a, 6); bss[i].r.channel = ch; bss[i].r.rssi = rssi;
}

int main()
{
	AnxJoinTrace t; WiFiJoinParams p = {};
	const uint8_t us[14] = { 2, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 2, 8, 0 }, all[14] = { 255, 255, 255, 255, 255, 255, 2, 0, 0, 0, 0, 2, 8, 6 };
	const uint8_t key[14] = { 2, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 2, 0x88, 0x8e };
	ap(1, "PLANTED-home", 1, 6, -52); ap(3, "PLANTED-home", 2, 36, -71); ap(4, "PLANTED-homf", 3, 1, -40); ap(5, "PLANTED-hom", 4, 1, -40);
	ap(6, "PLANTED-home", 5, 11, -80); bss[6].valid = false;
	memcpy(p.ssid, "PLANTED-home", 12); p.ssidLen = 12; memcpy(p.bssid, bss[1].r.bssid, 6); p.channel = 6;

	is(t.up(true, 5), nullptr);                             /* nothing before the first join */
	is(t.ends("the card", 1, 5), nullptr);
	is(t.begins(bss, 20, p, 2, 1000), "join 1: channel 6, -52 dBm; macOS offers 2 access points, 2 known with this name: channel 6 -52 dBm, channel 36 -71 dBm");
	if (t.isTraffic(us, 14)) { puts("join trace: traffic without a link"); bad++; }
	is(t.up(false, 1412), "join 1: associated after 412 ms");
	is(t.up(false, 1413), nullptr);
	is(t.up(true, 1530), "join 1: link up after 530 ms");
	is(t.up(true, 1531), nullptr);
	if (t.isTraffic(all, 14) || t.isTraffic(key, 14) || t.isTraffic(us, 13) || !t.isTraffic(us, 14)) { puts("join trace: what counts as traffic"); bad++; }
	is(t.firstTraffic(2370), "join 1: first traffic 840 ms after the link came up");
	if (t.isTraffic(us, 14)) { puts("join trace: a second first traffic"); bad++; }
	t.rssi = -60;
	is(t.ends("macOS", 8, 61530), "join 1: ended by macOS, reason 8, 60530 ms after it began: link was up for 60000 ms, with traffic, -60 dBm");
	is(t.ends("the card", 8, 61540), nullptr);              /* the card's answer to that */
	/* left right after "associated", and before; never any traffic */
	t.begins(bss, 20, p, 1, 70000); t.up(false, 70400);
	is(t.ends("macOS", 3, 70401), "join 2: ended by macOS, reason 3, 401 ms after it began: associated, no keys yet");
	t.begins(bss, 20, p, 1, 80000); is(t.ends("the card", 17, 80900), "join 3: ended by the card, reason 17, 900 ms after it began: not associated yet");
	t.begins(bss, 20, p, 1, 90000); is(t.up(true, 90100), "join 4: link up after 100 ms");  /* open */
	is(t.ends("the card", 4, 95100), "join 4: ended by the card, reason 4, 5100 ms after it began: link was up for 5000 ms, no traffic yet, -52 dBm");
	/* more access points than fit: eight are shown, all are counted */
	for (int i = 0; i < 20; i++) ap(i, "PLANTED-home", (uint8_t)i, 165, -100);
	p.channel = 165;
	const char *l = t.begins(bss, 20, p, 4294967295u, 100000);
	if (!strstr(l, "20 known") || strlen(l) < 200 || strlen(l) > 315 || strcmp(l + strlen(l) - 8, "-100 dBm")) { printf("join trace: too long: %s\n", l); bad++; }
	is(t.ends("macOS, which calls the join off", -1, 100007), "join 5: ended by macOS, which calls the join off, reason -1, 7 ms after it began: not associated yet");
	printf("join trace: %s\n", bad ? "FAILED" : "ok");
	return bad != 0;
}
