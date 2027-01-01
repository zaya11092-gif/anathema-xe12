/* host test, built by test_btm.sh: requests to move, good, broken and random. SPDX-License-Identifier: BSD-3-Clause */
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include "anx_btm.h"
#include "btm_cap.h"
using namespace anxwifi;
typedef std::vector<uint8_t> V;
typedef AnxBtm M;
static int bad;
#define CHECK(c) do { if (!(c)) { printf("btm: line %d: %s\n", __LINE__, #c); bad++; } } while (0)
static const uint8_t own[6] = { 2, 1, 1, 1, 1, 1 }, B[6] = { 2, 2, 2, 2, 2, 2 }, C[6] = { 2, 3, 3, 3, 3, 3 }, D[6] = { 2, 4, 4, 4, 4, 4 }, G[6] = { 3, 2, 2, 2, 2, 2 };
static const uint32_t PSK = kWiFiSecWPA2PSK, SAE = kWiFiSecWPA3SAE;

static V operator+(V a, const V &b) { a.insert(a.end(), b.begin(), b.end()); return a; }
static V ap(const uint8_t *b, int channel, int pref, int cls = 81)
{
	V v = { 52, (uint8_t)(pref < 0 ? 13 : 16) };
	v.insert(v.end(), b, b + 6);
	v = v + V{ 0, 0, 0, 0, (uint8_t)cls, (uint8_t)channel, 7 };
	return pref < 0 ? v : v + V{ 3, 1, (uint8_t)pref };
}
static V req(uint8_t token, uint8_t mode, V tail = {}, unsigned beacons = 0) { return V{ 10, 7, token, mode, (uint8_t)beacons, (uint8_t)(beacons >> 8), 255 } + tail; }
/* an RSN element: one pairwise cipher, AKMS key agreements, capabilities */
static V rsn(int caps, int akms = 1)
{
	V v = { 48, 0, 1, 0, 0, 15, 172, 4, 1, 0, 0, 15, 172, 4, (uint8_t)akms, 0 };
	for (int i = 0; i < akms; i++) v = v + V{ 0, 15, 172, 2 };
	if (caps >= 0) v = v + V{ (uint8_t)caps, 0 };
	v[1] = (uint8_t)(v.size() - 2);
	return v;
}
/* copies of exactly this size: one byte too far is seen */
struct Exact { uint8_t *p; size_t n; Exact(const V &v) : p((uint8_t *)malloc(v.size() ? v.size() : 1)), n(v.size()) { if (n) memcpy(p, v.data(), n); } ~Exact() { free(p); } };
static M::Link link(uint32_t sec = kWiFiSecWPA2PSK) { return { own, true, false, sec == SAE, false, sec, -60 }; }
static M::Verdict ask(M &m, const V &v, uint64_t now, M::Link l = link()) { Exact e(v); return m.asked(e.p, e.n, l, now); }
static void hear(M &m, const uint8_t *b, int ch, int rssi, uint32_t sec = kWiFiSecWPA2PSK, V ies = {}, bool shunned = false)
{
	WiFiScanResult r; memset(&r, 0, sizeof r);
	memcpy(r.bssid, b, 6); r.channel = (uint8_t)ch; r.rssi = (int8_t)rssi; r.security = sec;
	Exact e(ies); m.heard(r, e.p, e.n, shunned);
}
static bool said(const M &m, uint8_t token, uint8_t status)
{ return m.replyLen == (status ? 5 : 11) && m.reply[0] == 10 && m.reply[1] == 8 && m.reply[2] == token && m.reply[3] == status && !m.reply[4]; }
static bool went(M &m, const uint8_t *b, int ch) { return m.ended() && said(m, m.token, 0) && !memcmp(m.reply + 5, b, 6) && !memcmp(m.bestBssid, b, 6) && m.bestChannel == ch && !m.waiting; }
static bool stays(M &m) { return !m.ended() && said(m, m.token, 7) && !m.waiting; }
static bool scans(const M &m, std::vector<int> want, uint32_t known = 0)
{
	uint32_t k[8] = { known }; WiFiScanRequest q; m.request(&q, (const uint8_t *)"home", 4, k);
	if (q.ssidLen != 4 || memcmp(q.ssid, "home", 4) || q.nChannels != want.size()) return false;
	for (size_t i = 0; i < want.size(); i++) if (q.channels[i] != want[i]) return false;
	return true;
}

int main()
{
	{       /* a good one: look, go, answer with the target; a second one in between; then a pause */
		M m;
		CHECK(ask(m, req(9, 3, ap(own, 1, 255) + ap(B, 11, 200) + ap(C, 6, 0)), 5) == M::kLook && m.waiting && m.onlyList && !m.imminent);
		CHECK(scans(m, { 11 }, 1 << 3));
		CHECK(ask(m, req(9, 1, ap(C, 6, 1)), 6) == M::kIgnore);
		CHECK(ask(m, req(10, 1, ap(C, 6, 1)), 7) == M::kRefuse && said(m, 10, 1) && m.waiting);
		hear(m, C, 6, -30); hear(m, D, 1, -30); hear(m, B, 11, -65);
		CHECK(went(m, B, 11) && m.token == 9);
		CHECK(ask(m, req(11, 1, ap(B, 11, 1)), 10004) == M::kRefuse && said(m, 11, 1));
		CHECK(ask(m, req(12, 1, ap(B, 11, 1)), 10005) == M::kLook);
		m.gone(); CHECK(!m.waiting);
	}
	{       /* who may not move, and an open network: refused without a look */
		M m; auto l = link(); l.mayMove = false; CHECK(ask(m, req(1, 1, ap(B, 11, 1)), 0, l) == M::kRefuse && said(m, 1, 1) && !m.waiting);
		l = link(0); l.open = true; CHECK(ask(m, req(2, 5, ap(B, 11, 1), 50), 300, l) == M::kRefuse && said(m, 2, 1) && !m.waiting);
		CHECK(ask(m, req(3, 1, ap(B, 11, 1)), 300) == M::kLook);
	}
	{       /* nobody wanted but nobody named; nothing heard */
		M m; CHECK(ask(m, req(1, 3, ap(C, 6, 0)), 0) == M::kRefuse && said(m, 1, 7));
		CHECK(ask(m, req(2, 3), 199) == M::kIgnore); CHECK(ask(m, req(2, 3), 200) == M::kRefuse && said(m, 2, 7));
		CHECK(ask(m, req(3, 1, ap(B, 11, -1)), 201) == M::kLook); CHECK(scans(m, { 3, 11 }, 1 << 3)); CHECK(stays(m));
	}
	{       /* without a list: all channels, a clearly better one; in a hurry those where the name was heard */
		M m; CHECK(ask(m, req(1, 0), 0) == M::kLook && scans(m, {}, 1 << 3)); hear(m, B, 11, -55); CHECK(stays(m));
		M n; ask(n, req(1, 0), 0); hear(n, B, 11, -54); hear(n, C, 6, -50); CHECK(went(n, C, 6));
		const V pmf = rsn(0x80);
		M o; auto safe = link(); safe.sealed = true; CHECK(ask(o, req(1, 4), 0, safe) == M::kLook && scans(o, { 3, 6 }, 1 << 3 | 1 << 6)); hear(o, B, 11, -82, kWiFiSecWPA2PSK, pmf); CHECK(went(o, B, 11));
		M p; ask(p, req(1, 4), 0, safe); hear(p, B, 11, -83, kWiFiSecWPA2PSK, pmf); CHECK(stays(p));
		/* anybody could have sent it: not to one we would try to get away from, unless ours is no better */
		M t; ask(t, req(1, 4), 0); hear(t, B, 11, -76); CHECK(stays(t)); M u; ask(u, req(1, 4), 0); hear(u, B, 11, -75); CHECK(went(u, B, 11));
		M v; auto far = link(); far.rssi = -80; ask(v, req(1, 4), 0, far); hear(v, B, 11, -80); CHECK(went(v, B, 11));
		M s; ask(s, req(1, 4), 0); hear(s, own, 1, -40); CHECK(stays(s));
		M q; ask(q, req(1, 0), 0); hear(q, own, 1, -80); hear(q, B, 11, -74); CHECK(went(q, B, 11));    /* ours as heard now */
	}
	{       /* looks that find nobody get rarer, up to 5 minutes; not for protected requests; anew with a good one or another link */
		M m; uint64_t now = 0; uint8_t tok = 1; auto safe = link(); safe.sealed = true;
		for (uint64_t w : { 20000, 40000, 80000, 160000, 300000, 300000 }) { CHECK(ask(m, req(tok++, 0), now) == M::kLook); CHECK(stays(m)); CHECK(ask(m, req(tok++, 0), now + w - 1) == M::kRefuse); now += w; }
		CHECK(ask(m, req(tok++, 0), now - 290000, safe) == M::kLook); CHECK(stays(m)); now += 10000;
		CHECK(ask(m, req(tok++, 0), now) == M::kLook); hear(m, B, 11, -40); CHECK(went(m, B, 11)); CHECK(ask(m, req(tok++, 0), now + 10000) == M::kLook); CHECK(stays(m));
		m.gone(); CHECK(ask(m, req(tok++, 0), now + 20000) == M::kLook);
	}
	{       /* the list: its word among good ones, not a worse one, the signal among poor ones */
		const V two = ap(B, 11, 200) + ap(C, 6, 100);
		M m; ask(m, req(1, 1, two), 0); hear(m, C, 6, -40); hear(m, B, 11, -70); hear(m, C, 6, -40); CHECK(went(m, B, 11));
		M n; auto l = link(); l.rssi = -75; ask(n, req(1, 1, two), 0, l); hear(n, B, 11, -74); hear(n, C, 6, -72); hear(n, B, 11, -74); CHECK(went(n, C, 6));
		M o; ask(o, req(1, 1, two), 0); hear(o, B, 11, -71); CHECK(stays(o));
		M p; ask(p, req(1, 1, two), 0); hear(p, B, 11, -50, PSK, {}, true); CHECK(stays(p));    /* macOS would not go there */
		M q; ask(q, req(1, 1, two), 0); hear(q, own, 1, -20); hear(q, B, 11, 0); CHECK(stays(q));
		M r; ask(r, req(1, 1, ap(B, 11, 0) + ap(B, 11, 9)), 0); hear(r, B, 11, -40); CHECK(stays(r));   /* unwanted stays unwanted */
	}
	{       /* never weaker */
		auto one = [](M::Link l, uint32_t sec, V ies = {}) { M m; ask(m, req(1, 5, ap(B, 11, 9)), 0, l); hear(m, B, 11, -40, sec, ies); return m.ended(); };
		auto p = link(PSK), s = link(SAE), mixed = link(SAE), old = link(PSK), sealed = link(PSK); mixed.security = SAE | PSK; old.security = PSK | kWiFiSecWPAPSK; sealed.sealed = true;
		CHECK(one(p, PSK) && one(p, PSK | SAE) && !one(p, 0) && !one(p, SAE) && !one(p, kWiFiSecWPAPSK) && !one(p, kWiFiSecWEP) && !one(p, PSK | kWiFiSecWPAPSK) && !one(p, PSK | kWiFiSecWEP));
		CHECK(one(s, SAE) && !one(s, SAE | PSK) && !one(s, PSK) && !one(s, 0)); CHECK(one(mixed, SAE | PSK) && !one(mixed, PSK)); CHECK(one(old, PSK | kWiFiSecWPAPSK));
		CHECK(!one(sealed, PSK) && !one(sealed, PSK, rsn(0)) && one(sealed, PSK, rsn(0x80)) && one(sealed, PSK, V{ 0, 1, 'x' } + rsn(0xc0, 2)));
	}
	{       /* RSN elements cut anywhere */
		for (int a = 0; a < 4; a++) { V r = rsn(0x80, a); for (size_t n = 0; n <= r.size(); n++) for (int fix = 0; fix < 2; fix++) {
			V c(r.begin(), r.begin() + (long)n); if (fix && n > 1) c[1] = (uint8_t)(n - 2); Exact e(c);
			CHECK(M::offersPmf(e.p, e.n) == (n == r.size())); } }
		Exact e(V{ 48, 8, 1, 0, 0, 15, 172, 4, 255, 255 }); CHECK(!M::offersPmf(e.p, e.n));
	}
	{       /* how long we have */
		struct { unsigned beacons; uint8_t mode; uint64_t until; } t[] = { { 0, 5, 8000 }, { 20, 5, 2048 - 400 }, { 20, 1, 8000 }, { 1, 5, 100 }, { 4, 5, 100 }, { 65535, 5, 8000 }, { 82, 5, 8396 - 400 }, { 83, 5, 8000 } };
		for (auto &x : t) { M m; CHECK(ask(m, req(1, x.mode, ap(B, 11, 1), x.beacons), 1000) == M::kLook); if (m.untilMs != 1000 + x.until) { printf("btm: line %d: %u beacons: %llu\n", __LINE__, x.beacons, (unsigned long long)m.untilMs); bad++; } }
	}
	{       /* what stands before the list, and entries that don't count */
		V end(12, 0xee), url = { 3, 'a', 'b', 'c' };
		M a, b, c, d, e; ask(a, req(1, 1 | 8 | 16, end + url + ap(B, 11, 5)), 0); CHECK(scans(a, { 11 }));
		ask(b, req(1, 5, ap(G, 11, 5) + ap(B, 0, 5) + ap(B, 5, 5, 131) + ap(B, 5, 5, 137) + ap(own, 7, 5) + V{ 221, 1, 0 } + ap(C, 6, 5)), 0); CHECK(scans(b, { 6 }) && b.n == 1);
		CHECK(ask(c, req(1, 0, ap(B, 11, 5)), 0) == M::kLook && !c.n);  /* the list bit is not set */
		V many; for (int i = 0; i < 40; i++) { uint8_t x[6] = { 2, 9, 9, 9, 9, (uint8_t)i }; many = many + ap(x, 1 + i, 1); }
		CHECK(ask(d, req(1, 1, many), 0) == M::kLook && d.n == M::kMost && d.onlyList); hear(d, B, 11, -30); CHECK(stays(d));
		CHECK(ask(e, V{ 10, 8, 1, 0, 0, 0, 0 }, 0) == M::kIgnore && ask(e, V{ 4, 7, 1, 0, 0, 0, 0 }, 0) == M::kIgnore && ask(e, V{ 10, 7 }, 0) == M::kIgnore && ask(e, V{}, 0) == M::kIgnore);
	}
	{       /* cut at every byte: refused, but where an element ends; every length changed */
		V end(12, 0xee), url = { 3, 'a', 'b', 'c' }, v = req(1, 1 | 4 | 8 | 16, end + url + ap(B, 11, 5) + ap(C, 6, -1), 20);
		size_t ok[] = { 23, 41, 56 };
		for (size_t n = 3; n <= v.size(); n++) { bool good = false; for (size_t o : ok) good |= n == o; M m; auto r = ask(m, V(v.begin(), v.begin() + (long)n), 0);
			if (good ? r != M::kLook : r != M::kRefuse || !said(m, 1, 1)) { printf("btm: line %d: cut at %zu\n", __LINE__, n); bad++; } }
		CHECK(v.size() == 56);
		for (int l = 0; l < 256; l++) { M m; V w = req(1, 1, ap(B, 11, 5)); w[8] = (uint8_t)l; CHECK((ask(m, w, 0) == M::kLook) == (l == 13 || l == 16)); }   /* 13: the rest is an element of its own */
		for (V sub : { V{ 3, 1 }, V{ 3 }, V{ 221, 5, 0 }, V{ 3, 2, 9, 9 }, V{ 3, 0 } }) { M m; V w = req(1, 1, ap(B, 11, -1) + sub); w[8] = (uint8_t)(13 + sub.size()); CHECK(ask(m, w, 0) == M::kRefuse && said(m, 1, 1)); }
		for (int l = 0; l < 256; l++) { M m; V w = req(1, 1, ap(B, 11, 5)); w[23] = (uint8_t)l; CHECK((ask(m, w, 0) == M::kLook) == (l == 1)); }
	}
	{       /* random ones, half of them nearly right: what comes out always keeps the rules */
		srand(1); unsigned looks = 0, moves = 0;
		for (int i = 0; i < 400000; i++) {
			V v = rand() % 2 ? req((uint8_t)rand(), (uint8_t)rand(), ap(B, 1 + rand() % 200, rand() % 300 - 40 > 255 ? 255 : rand() % 200) + ap(C, 6, rand() % 3), (unsigned)rand() % 200) : V((size_t)(rand() % 60));
			if (v.size() && v[0] != 10) for (auto &x : v) x = (uint8_t)rand();
			if (v.size() > 2 && rand() % 2) { v[0] = 10; v[1] = 7; }
			for (int k = rand() % 3; k && v.size() > 3; k--) v[3 + (size_t)rand() % (v.size() - 3)] = (uint8_t)rand();
			if (rand() % 4 == 0) v.resize((size_t)rand() % (v.size() + 1));
			M m; auto l = link(); l.sealed = rand() % 2; auto r = ask(m, v, 1000, l);
			CHECK((r == M::kLook) == m.waiting); CHECK(m.n >= 0 && m.n <= M::kMost); CHECK(r != M::kRefuse || m.replyLen == 5);
			if (r != M::kLook) continue;
			looks++; CHECK(m.untilMs >= 1100 && m.untilMs <= 9000);
			WiFiScanRequest q; uint32_t k[8]; memset(k, 255, sizeof k); m.request(&q, (const uint8_t *)"home", 4, k); CHECK(q.nChannels <= kWiFiMaxScanChannels);
			V ies = rsn(rand() & 255); for (int j = rand() % 3; j; j--) ies[(size_t)rand() % ies.size()] = (uint8_t)rand();
			static const uint32_t secs[] = { 0, PSK, SAE, PSK | kWiFiSecWPAPSK, kWiFiSecWEP }; uint32_t s = secs[rand() % 5];
			hear(m, B, 11, -rand() % 100, s, ies);
			if (m.ended()) { moves++; CHECK(s == PSK && !memcmp(m.bestBssid, B, 6)); }
		}
		CHECK(looks > 10000 && moves > 1000);
	}
	{       /* the promise in the association request: only where the access point can do it too */
		V can = { 0, 1, 'x', 127, 3, 0, 0, 8 }, cannot = { 127, 3, 0, 0, 0xf7 }, brief = { 127, 2, 0, 8 };
		auto cap = [](const V &ies, bool on, size_t room = 5) { Exact e(ies), o(V(room, 0xaa)); size_t n = (size_t)anx_btm_cap(o.p, room, on, e.p, e.n); return n == 5 && o.p[0] == 127 && o.p[1] == 3 && !o.p[2] && !o.p[3] && o.p[4] == 8 ? 1 : n ? -1 : 0; };
		CHECK(cap(can, true) == 1 && !cap(can, false) && !cap(cannot, true) && !cap(brief, true) && !cap({}, true) && !cap(can, true, 4));
		for (size_t n = 0; n < can.size(); n++) CHECK(!cap(V(can.begin(), can.begin() + (long)n), true));
	}
	if (!bad) printf("btm: requests, answers and limits hold\n");
	return bad != 0;
}
