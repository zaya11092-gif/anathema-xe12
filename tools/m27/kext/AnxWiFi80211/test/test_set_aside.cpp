/* host test, built by test_set_aside.sh: access points that don't finish the handshake, a card, and a macOS that gives each attempt
 * 10.2 s with all its access points, the strongest first (as measured in 27.3). SPDX-License-Identifier: BSD-3-Clause */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "apple80211_types.h"
#include "wifi_backend.h"
#include "join_key.h"
#include "anx_btm.h"
#include "anx_beacon.h"
#include "anx_back_to_strong.h"
#include "anx_join_trace.h"
#include "anx_set_aside.h"
#include "anx_station_mac.h"
using namespace anxwifi;

static int bad;
static const char *scene = "";
#define CHECK(c, ...) do { if (!(c)) { printf("aside: %s: line %d: %s: ", scene, __LINE__, #c); printf(" " __VA_ARGS__); puts(""); bad++; } } while (0)
static uint64_t now;
static std::vector<std::string> said;
#define ALOG(...) do { char l_[400]; snprintf(l_, sizeof l_, __VA_ARGS__); said.push_back(l_); if (getenv("SAY")) printf("%8.3f  %s\n", now / 1000.0, l_); } while (0)
typedef int IOReturn;
enum { kIOReturnSuccess = 0 };
static uint64_t uptimeMs() { return now; }
static uint64_t slept;          /* the one clock stands still in sleep, the other doesn't */
static uint64_t clockMs() { return now + slept; }
static std::multimap<uint64_t, std::function<void()>> todo;
static void after(uint64_t ms, std::function<void()> f) { todo.emplace(now + ms, f); }
static void run(uint64_t ms)
{
	uint64_t end = now + ms;
	while (!todo.empty() && todo.begin()->first <= end) {
		auto f = todo.begin()->second;
		now = std::max(now, todo.begin()->first);
		todo.erase(todo.begin());
		f();
	}
	now = end;
}
static void IOSleep(unsigned ms) { run(ms); }

/* KEY: the password's first byte; SHAKE: how long the handshake takes; MUTE: not a word after the association; THROWS: ends it itself then */
struct Ap { uint8_t id, ch; int rssi; bool on; uint8_t key; uint32_t shake; bool mute; uint32_t throws; };
static std::vector<Ap> air;
struct AnxWiFiController;
static AnxWiFiController *ctl;
struct Card {
	int joins = 0, leaves = 0; unsigned gen = 0; uint32_t state = kLinkDown; std::vector<uint8_t> tried; int fails = kWiFiErrTimeout; bool dies = false;
	int setMacAddress(const uint8_t *) { return 0; }
	void abortScan() {}
	void tell(uint32_t s, int r);
	int join(const WiFiJoinParams &p);
	int disconnect(uint16_t r) { leaves++; unsigned g = ++gen; if (state != kLinkDown) after(5, [this, g, r] { if (g == gen || state != kLinkDown) tell(kLinkDown, r); }); return 0; }
	int getLinkInfo(WiFiLinkInfo *i) { memset(i, 0, sizeof *i); i->channel = 1; return 0; }
};
struct Timer { std::function<void()> f; unsigned gen = 0;
	void setTimeoutMS(unsigned ms) { unsigned g = ++gen; after(ms, [this, g] { if (g == gen) f(); }); }
	void cancelTimeout() { gen++; } };
struct Interface { void post(int ev, void *d, size_t l); };
struct Plan { void result(const uint8_t *, uint8_t) {} };
struct AnxWiFiController {
	WiFiCapabilities caps = [] { WiFiCapabilities c{}; c.securities = ~0u; return c; }();
	Card card, *be = &card; Interface i, *iface = &i; Timer jt, *joinTimer = &jt; Plan scanPlan;
	bool radioOn = true, scanActive = false, looking = false, moving = false, testJoined = false, passing = false;
	bool joinSecured = false, joinSAE = false, sent211 = false, leaving = false, oldLink = false;
	uint32_t backendLink = kLinkDown; void *testCall = nullptr;
	static void testLinkUpCall(void *, void *) {}
	uint8_t joinBssid[6] = {}, joinName[32] = {}, joinNameLen = 0, curChannel = 0, lastChannel = 6;
	enum JoinPhase { kIdle, kJoining, kAssociated, kConnected } phase = kIdle;
	AnxBackToStrong back; AnxJoinTrace trace; AnxSetAside aside; AnxBeacon beacon{}; AnxBtm btm; void moveEnds() {} void say(const char *l) { if (l) ALOG("%s", l); }
#include "aside_list.inc"
	std::vector<Bss> places = std::vector<Bss>(kMaxBss); Bss *bss = places.data();
	Bss *findBss(const uint8_t *); Bss *placeForBss(); void keepJoined(const WiFiJoinParams &, const uint8_t *, size_t);
	void onScanResult(const WiFiScanResult &, const uint8_t *, size_t); void joinBegins(); void setAside(bool, int); void onLink(uint32_t, int);
	void postJoinFailure(uint16_t, int); IOReturn joinTimeoutGated(); IOReturn reqAssociate(const uint8_t *); IOReturn reqLeave(const uint8_t *, bool);
	int giveStationMac() { return 0; } void reqScanAbort() {} void lqmStart() {}
	AnxWiFiController() { ctl = this; jt.f = [this] { joinTimeoutGated(); }; }
};
#define thread_call_allocate(a, b) ((void *)nullptr)
#define thread_call_enter(a) ((void)0)
#define thread_call_t void *
void Card::tell(uint32_t s, int r) { state = s; ctl->onLink(s, r); }
int Card::join(const WiFiJoinParams &p)
{
	joins++; unsigned g = ++gen; Ap a = {}; const uint8_t key = p.pmk[0];
	for (auto &x : air) if (x.id == p.bssid[5] && x.on) a = x;
	tried.push_back(p.bssid[5]);
	if (dies) { after(100, [=, this] { if (g == gen) tell(kLinkKeying, 0); }); after(700, [=, this] { if (g == gen) tell(kLinkDown, kWiFiErrIO); }); return 0; }
	if (!a.id) { after(300, [=, this] { if (g == gen) ctl->onLink(kLinkDown, kWiFiErrNotFound); }); return 0; }
	after(200, [=, this] { if (g == gen) tell(p.security == kWiFiSecOpen ? kLinkUp : kLinkKeying, 0); });
	if (p.security == kWiFiSecOpen) return 0;
	if (a.throws) after(200 + a.throws, [=, this] { if (g == gen) tell(kLinkDown, 15); });
	else if (a.mute || a.key != key || a.shake >= kWiFiHandshakeMs) after(200 + kWiFiHandshakeMs, [=, this] { if (g == gen) tell(kLinkDown, fails); });
	else after(200 + a.shake, [=, this] { if (g == gen) tell(kLinkUp, 0); });
	return 0;
}
static void fillBeaconMeta(BeaconMetaData *, const WiFiScanResult &, size_t) {}

struct Mac {
	uint8_t in = 0, key = 7; bool ask = true, joining = false; uint64_t since = 0, took = 0; int rounds = 0, failed = 0, tooEarly = 0, limit = 10200; unsigned gen = 0;
	uint32_t auth = kAuthUpperWPA2PSK;
	std::vector<uint8_t> list;
	void hear(bool all = true)
	{
		list.clear();
		std::vector<Ap> s = air; std::sort(s.begin(), s.end(), [](const Ap &a, const Ap &b) { return a.rssi > b.rssi; });
		for (auto &a : s) if (a.on) { list.push_back(a.id); WiFiScanResult r; memset(&r, 0, sizeof r); r.bssid[5] = a.id; r.channel = a.ch; r.rssi = (int8_t)a.rssi;
			r.security = auth == kAuthUpperNone ? kWiFiSecOpen : kWiFiSecWPA2PSK; r.ssidLen = 4; memcpy(r.ssid, "home", 4); if (all) ctl->onScanResult(r, (const uint8_t *)"\0\4home", 6); }
	}
	void round()
	{
		if (!ask || in || joining) return;
		if (!since) since = now;
		hear(); rounds++; unsigned g = ++gen;
		after(limit, [this, g] { if (g == gen && joining) { static uint8_t d[64]; memset(d, 0, sizeof d); d[kLN_IEEEReason] = 30; joining = false; ctl->reqLeave(d, false); again(); } });
		next();
	}
	void again() { gen++; joining = false; after(2000, [this] { round(); }); }
	void next() { if (list.empty()) { again(); return; } uint8_t id = list.front(); list.erase(list.begin()); join(id); }
	bool returned = true;
	void join(uint8_t id)
	{
		static uint8_t d[kAC_Size]; memset(d, 0, sizeof d); *(uint32_t *)(d + kAC_AuthUpper) = auth;
		*(uint32_t *)(d + kAC_SSIDLen) = 4; memcpy(d + kAC_SSID, "home", 4); apple80211_key *k = (apple80211_key *)(d + kAC_Key); k->cipher = 6; k->key_len = 32; k->key[0] = key;
		*(uint32_t *)(d + kAC_CandCount) = 1; d[kAC_Cands + 4 + 5] = id; d[kAC_Cands + 0x10] = 1;
		joining = true; returned = false; int r = ctl->reqAssociate(d); returned = true; CHECK(!r, "%d", r);
	}
	void event(int ev, void *d)
	{
		tooEarly += !returned;
		if (ev == kEvConnectComplete && joining) {
			if (((anx_ev_connect_complete *)d)->status) { failed++; after(10, [this, g = gen] { if (g == gen) next(); }); }
			else { in = ctl->joinBssid[5]; joining = false; gen++; took = now - since; since = 0; }
		} else if (ev == kEvLinkStatus && !((anx_ev_link_status *)d)->link_up && in) { in = 0; again(); }
	}
	void leave() { static uint8_t d[64]; memset(d, 0, sizeof d); d[kLN_IEEEReason] = 8; in = 0; joining = false; gen++; ctl->reqLeave(d, false); run(100); }
};
static Mac *mac;
void Interface::post(int ev, void *d, size_t) { mac->event(ev, d); }
#include "aside.inc"

enum { A = 3, B = 4, C = 5, D = 6 };
struct Flat {
	AnxWiFiController c; Mac m;
	Flat(const char *what, std::vector<Ap> a) { scene = what; todo.clear(); said.clear(); now = 1000000; slept = 0; mac = &m; air = a; if (getenv("SAY")) printf("--- %s\n", what); }
	~Flat() { CHECK(!m.tooEarly, "answered before the request had returned"); }
	Ap &ap(uint8_t id) { for (auto &a : air) if (a.id == id) return a; abort(); }
	int told(const char *w) { int n = 0; for (auto &l : said) n += l.find(w) != std::string::npos; return n; }
	bool online(uint64_t ms) { m.round(); for (uint64_t e = now + ms; !m.in && now < e;) run(10); return m.in; }
	bool lose(uint8_t id) { ap(id).on = false; c.card.gen++; c.card.tell(kLinkDown, 4); return true; }
};
static Ap good(uint8_t id, int rssi, uint32_t shake = 60) { return { id, (uint8_t)(id * 2), rssi, true, 7, shake, false, 0 }; }
static Ap wrong(uint8_t id, int rssi) { Ap a = good(id, rssi); a.key = 9; return a; }

int main()
{
	const uint64_t min = 60000;
	{ Flat f("a wrong one and a good one", { wrong(A, -40), good(B, -60) }); CHECK(f.online(5 * min)); CHECK(f.m.in == B); CHECK(f.m.took < 14000, "%llu ms", (unsigned long long)f.m.took);
	  CHECK(f.told("set aside for 60 s") == 1); CHECK(f.told("passed over") == 1); }
	{ Flat f("the card's limit is the first", { wrong(A, -40), good(B, -60) }); f.m.limit = 12000; CHECK(f.online(5 * min)); CHECK(f.m.in == B); CHECK(f.m.rounds == 1); CHECK(f.told("set aside for 60 s") == 1); }
	{ Flat f("it says 15 itself", { good(A, -40), good(B, -60) }); f.ap(A).throws = 4000; CHECK(f.online(5 * min)); CHECK(f.m.rounds == 1); f.m.leave(); CHECK(f.online(min)); CHECK(f.m.took < 400, "%llu", (unsigned long long)f.m.took); }
	{ Flat f("two wrong ones and a good one", { wrong(A, -40), wrong(B, -50), good(C, -60) }); CHECK(f.online(5 * min)); CHECK(f.m.in == C); CHECK(f.m.took < 27000, "%llu ms", (unsigned long long)f.m.took); }
	{ Flat f("three wrong ones and a good one", { wrong(A, -40), wrong(B, -50), wrong(C, -55), good(D, -60) }); CHECK(f.online(5 * min)); CHECK(f.m.in == D); CHECK(f.m.took < 40000, "%llu ms", (unsigned long long)f.m.took); }
	{ Flat f("the only one, slow", { good(A, -40, 6000) }); CHECK(f.online(min)); CHECK(f.m.rounds == 1); }
	{ Flat f("two slow ones", { good(A, -40, 6000), good(B, -60, 6000) }); CHECK(f.online(min)); CHECK(f.m.in == A); CHECK(f.m.rounds == 1); }
	{ Flat f("a wrong one and a slow one", { wrong(A, -40), good(B, -60, 6000) }); CHECK(f.online(5 * min)); CHECK(f.m.in == B); CHECK(f.m.took < 20000, "%llu ms", (unsigned long long)f.m.took); }
	{ Flat f("one that throws us out, and a slow one", { good(A, -40), good(B, -60, 6500) }); f.ap(A).throws = 4000; CHECK(f.online(5 * min)); CHECK(f.m.in == B); CHECK(f.m.took < 20000, "%llu ms", (unsigned long long)f.m.took); }
	{ Flat f("the only one, wrong", { wrong(A, -40) }); CHECK(!f.online(20 * min)); CHECK(f.told("passed over") == 0); CHECK(f.c.card.joins == f.m.rounds); f.ap(A).key = 7; CHECK(f.online(min)); CHECK(f.told("passed over") == 0); }
	{ Flat f("all wrong", { wrong(A, -40), wrong(B, -60) }); CHECK(!f.online(10 * min)); int a = 0, b = 0; for (auto t : f.c.card.tried) a += t == A, b += t == B; CHECK(a >= 12 && b >= 12, "%d, %d", a, b);
	  f.ap(B).key = 7; CHECK(f.online(40000)); CHECK(f.m.in == B); }
	{ Flat f("the right password after a wrong one", { good(A, -40), good(B, -60) }); f.m.key = 9; CHECK(!f.online(15000)); f.m.leave(); f.m.key = 7; f.m.since = 0; int n = f.told("passed over"); CHECK(f.online(min)); CHECK(f.m.in == A); CHECK(f.told("passed over") == n); CHECK(f.m.took < 400); }
	{ Flat f("mended in the meantime", { wrong(A, -40), good(B, -60) }); CHECK(f.online(min)); f.ap(A).key = 7; run(2 * min); f.m.leave(); CHECK(f.online(min)); CHECK(f.m.in == A);
	  f.ap(A).mute = true; f.m.leave(); CHECK(f.online(min)); CHECK(f.m.in == B); CHECK(f.told("set aside for 60 s") == 2, "a finished handshake did not clear it"); }
	{ Flat f("wrong again and again", { wrong(A, -40), good(B, -60) }); for (int i = 0; i < 6; i++) { CHECK(f.online(min)); CHECK(f.m.in == B); run(31 * min); f.m.leave(); }
	  CHECK(f.told("aside for 60 s") == 1); CHECK(f.told("aside for 120 s") == 1); CHECK(f.told("aside for 600 s") == 1); CHECK(f.told("aside for 1800 s") == 3);
	  CHECK(f.online(min)); run(100 * min); f.m.leave(); CHECK(f.online(min)); CHECK(f.told("aside for 60 s") == 2, "never forgotten"); }
	{ Flat f("the good one goes, the other is all there is", { good(A, -40), good(B, -60) }); f.ap(A).mute = true; CHECK(f.online(min)); CHECK(f.m.in == B); f.ap(A).mute = false; run(2000);
	  f.lose(B); f.m.since = now; run(20000); CHECK(f.m.in == A); CHECK(f.m.took < 6000, "%llu ms", (unsigned long long)f.m.took); }
	{ Flat f("the good one went long ago", { wrong(A, -40), good(B, -60), good(C, -70) }); CHECK(f.online(min)); f.ap(A).key = 7; f.ap(C).on = false; run(55000); f.lose(B); run(12000);  f.m.since = 0; CHECK(f.m.in == A || f.online(5000)); CHECK(f.m.in == A); }
	{ Flat f("the card's own trouble", { good(A, -40), good(B, -60) }); f.c.card.dies = true; f.m.round(); run(3000); f.c.card.dies = false; CHECK(f.online(min)); CHECK(f.told("set aside") == 0); }
	{ Flat f("another network chosen after 3 s", { good(A, -40, 6000), good(B, -60) }); f.m.round(); run(3000); f.m.leave(); CHECK(f.told("set aside") == 0); }
	{ Flat f("Wi-Fi switched off in the handshake", { good(A, -40, 6000), good(B, -60) }); f.m.round(); run(1000); CHECK(f.c.phase == AnxWiFiController::kAssociated);
	  f.c.leaving = true; f.c.be->disconnect(3); f.c.phase = AnxWiFiController::kIdle;      /* as setPOWER does it */
	  run(20000); f.m.leave(); CHECK(f.told("set aside") == 0); f.ap(A).shake = 60; CHECK(f.online(min)); CHECK(f.m.in == A); }
	{ Flat f("a night asleep", { wrong(A, -40), good(B, -60) }); CHECK(f.online(min)); f.m.leave(); f.ap(A).key = 7; slept += 8 * 60 * min; CHECK(f.online(min)); CHECK(f.m.in == A); CHECK(f.told("passed over") == 1); }
	{ Flat f("the stronger one had only the old password against it", { good(A, -40), good(B, -80) }); f.m.key = 9; CHECK(!f.online(11000)); f.m.leave(); CHECK(f.c.aside.seconds((const uint8_t *)"\0\0\0\0\0\3", clockMs()));
	  f.m.key = 7; f.ap(A).on = false; CHECK(f.online(min)); CHECK(f.m.in == B); f.ap(A).on = true; f.c.back.begin(); f.m.hear(); CHECK(f.c.back.best == -40, "%d", f.c.back.best); }
	{ Flat f("left while it is passed over", { wrong(A, -40), good(B, -60) }); f.online(min); f.m.leave(); f.m.round(); run(5); int l = f.c.card.leaves, n = f.m.failed; CHECK(f.c.passing); f.m.leave(); run(1000);
	  CHECK(f.c.card.leaves == l); CHECK(f.m.failed == n); CHECK(f.c.phase == 0); CHECK(f.online(min)); CHECK(f.m.in == B); }
	{ Flat f("the old link's end while it is passed over", { wrong(A, -40), good(B, -60) }); f.online(min); static uint8_t d[64]; d[kLN_IEEEReason] = 8; f.m.in = 0; int n = f.m.failed; f.c.reqLeave(d, false); CHECK(f.online(min)); CHECK(f.m.in == B); CHECK(f.m.failed == n + 1); }
	{ Flat f("called off", { wrong(A, -40), good(B, -60) }); f.online(min); f.m.leave(); f.m.round(); run(5); f.m.gen++; f.m.joining = false; int n = f.m.failed; f.c.reqLeave(nullptr, true); run(100); CHECK(f.m.failed == n); CHECK(f.c.phase == 0); }
	{ Flat f("open network", { good(A, -40), good(B, -60) }); f.m.auth = kAuthUpperNone; CHECK(f.online(min)); CHECK(f.m.in == A); }
	{ Flat f("not a goal for a move", { wrong(A, -40), good(B, -80) }); CHECK(f.online(min)); f.c.back.begin(); f.m.hear(); CHECK(!f.c.back.best); run(2 * min); f.c.back.begin(); f.m.hear(); CHECK(f.c.back.best == -40); }
	{ Flat f("other names and protections don't count", {}); AnxSetAside s; WiFiJoinParams p; bzero(&p, sizeof p); p.bssid[5] = A; p.ssidLen = 4; memcpy(p.ssid, "home", 4); p.security = kWiFiSecWPA2PSK; p.hasPMK = 1;
	  struct { bool valid; uint64_t heardMs; WiFiScanResult r; } l[2]; bzero(l, sizeof l); for (int i = 0; i < 2; i++) { l[i].valid = true; l[i].heardMs = now; l[i].r.bssid[5] = A + i; l[i].r.ssidLen = 4; memcpy(l[i].r.ssid, "home", 4); l[i].r.security = kWiFiSecWPA2PSK; }
	  auto fresh = [&] { s = AnxSetAside(); s.begins(p, now); s.up(false); CHECK(s.ends(true, 15, now)); };
	  fresh(); CHECK(s.passOver(l, 2, p, now)); CHECK(!s.passOver(l, 2, p, now)); fresh(); CHECK(!s.passOver(l, 1, p, now));
	  fresh(); l[1].r.ssid[0] = 'H'; CHECK(!s.passOver(l, 2, p, now)); l[1].r.ssid[0] = 'h'; fresh(); l[1].r.security = kWiFiSecWPA3SAE; CHECK(!s.passOver(l, 2, p, now)); l[1].r.security = kWiFiSecWPA2PSK;
	  fresh(); l[1].heardMs = 0; CHECK(!s.passOver(l, 2, p, now)); fresh(); l[1].heardMs = now - 61000; CHECK(!s.passOver(l, 2, p, now)); l[1].heardMs = now;
	  fresh(); CHECK(!s.passOver(l, 2, p, now + 60000)); fresh(); p.ssid[0] = 'x'; CHECK(!s.passOver(l, 2, p, now)); p.ssid[0] = 'h';
	  /* more than there are places for: the oldest go, and nothing else breaks */
	  for (int i = 0; i < 40; i++) { p.bssid[4] = (uint8_t)(i + 1); s.begins(p, now + i); s.up(false); s.ends(true, 15, now + i); } CHECK(s.has(p.bssid, now + 40)); p.bssid[4] = 1; CHECK(!s.has(p.bssid, now + 40)); }
	if (!bad) printf("aside: who failed waits, and nobody is shut out\n");
	return bad != 0;
}
