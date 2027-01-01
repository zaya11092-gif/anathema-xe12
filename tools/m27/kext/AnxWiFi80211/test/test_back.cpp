/* host test, built by test_back.sh: hours of a made-up flat in a second. SPDX-License-Identifier: BSD-3-Clause */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "apple80211_types.h"
#include "wifi_backend.h"
#include "join_key.h"
#include "anx_scan_plan.h"
#include "anx_back_to_strong.h"
#include "anx_btm.h"
#include "anx_join_trace.h"
#include "anx_set_aside.h"
#include "anx_station_mac.h"
#include "fatal.inc"
#include "move.inc"
using namespace anxwifi;

static int bad;
static const char *scene = "";
#define CHECK(c) do { if (!(c)) { printf("back: %s: line %d: %s\n", scene, __LINE__, #c); bad++; } } while (0)
static int lines = 0;
#define ALOG(...) do { lines++; if (getenv("SAY")) { printf("%llu ", (unsigned long long)now); printf(__VA_ARGS__); puts(""); } } while (0)
/* a wait that says what never came, instead of standing still */
#define UNTIL(c) do { uint64_t w = now + 1200000; while (!(c) && now < w) run(1); CHECK(c); if (!(c)) return 1; } while (0)
typedef int IOReturn;
enum { kIOReturnSuccess = 0 };

static uint64_t now;
static uint64_t uptimeMs() { return now; }
static uint64_t clockMs() { return now; }
static std::multimap<uint64_t, std::function<void()>> todo;
static void after(uint64_t ms, std::function<void()> f) { todo.emplace(now + ms, f); }
static void run(uint64_t ms)
{
	uint64_t end = now + ms;
	while (!todo.empty() && todo.begin()->first <= end) {
		auto f = todo.begin()->second;
		if (todo.begin()->first > now) now = todo.begin()->first;
		todo.erase(todo.begin());
		f();
	}
	if (end > now) now = end;
}
static void IOSleep(unsigned ms) { run(ms); }

struct Ap { uint8_t id, ch; int rssi; bool on; const char *ssid; uint32_t sec; bool refuses; };
static std::vector<Ap> air;
struct AnxWiFiController;
static AnxWiFiController *ctl;

/* one request at a time, as every backend of ours */
struct Card {
	enum { kNone, kScan, kJoin, kLeave } req = kNone;
	bool scanning = false, aborted = false, loseDone = false, mute = false, slowStart = false, on = true;
	uint64_t leftMs = 0; int scans = 0, allScans = 0, leaves = 0, reason = 0; uint8_t in = 0, want = 0; unsigned gen = 0;
	uint32_t state = kLinkDown; WiFiScanRequest q; int jitter = 0;
	uint8_t mac[6] = { 2, 0, 0, 0, 0, 1 }, joinedAs = 0;   /* as every backend: taken only without a scan and a link; zeros: its own */
	int setMacAddress(const uint8_t *m) { static const uint8_t zero[6] = {}; if (req != kNone || scanning || in) return kWiFiErrBusy; if (memcmp(m, zero, 6)) memcpy(mac, m, 6); else mac[5] = 1; return 0; }
	bool isPoweredOn() { return on; }
	int startScan(const WiFiScanRequest &r);
	void abortScan() { aborted = true; }
	int join(const WiFiJoinParams &p);
	int disconnect(uint16_t r);
	struct Sent { uint64_t ms; std::vector<uint8_t> b; }; std::vector<Sent> sent; uint32_t flags = 0; bool deaf = false; int astray = 0;
	int sendAction(const uint8_t *b, size_t l) { if (!in || req == kLeave) { astray++; return kWiFiErrUnsupported; } sent.push_back({ now, { b, b + l } }); return 0; }
	void work();
	void scanEnds();
	void step(int left) { after(10, [this, left] { if (aborted || left <= 1) scanEnds(); else step(left - 1); }); }
	Ap *ap(uint8_t id) { for (auto &a : air) if (a.id == id) return &a; return nullptr; }
	int getLinkInfo(WiFiLinkInfo *i) { memset(i, 0, sizeof *i); if (Ap *a = ap(in)) { i->rssi = (int8_t)(a->rssi + jitter); i->channel = a->ch; i->bssid[5] = in; i->security = link; } return 0; }
	uint32_t link = 0;                      /* what the driver joined with, 0: it does not say */
	int getStats(WiFiStats *s) { memset(s, 0, sizeof *s); return 0; }
	void vanish() { if (in) { in = 0; loss(4); } }
	void loss(int r);
};
struct IOTimerEventSource { uint64_t at = 0; std::function<void()> f; unsigned gen = 0;
	void setTimeoutMS(unsigned ms) { unsigned g = ++gen; after(ms, [this, g] { if (g == gen) f(); }); }
	void cancelTimeout() { gen++; } };
struct Interface { void post(int ev, void *d, size_t l); };
struct AnxWiFiController {
	WiFiCapabilities caps = [] { WiFiCapabilities c{}; c.securities = ~0u; return c; }();
	Card card, *be = &card; Interface i, *iface = &i; IOTimerEventSource jt, lt, mt, *joinTimer = &jt, *lqmTimer = &lt, *moveTimer = &mt;
	bool radioOn = true, scanActive = false, scanWaits = false, looking = false, moving = false, testJoined = false;
	bool joinSecured = false, joinSAE = false, sent211 = false, leaving = false;
	uint32_t backendLink = kLinkDown; bool oldLink = false; void joinBegins();
	uint64_t lookingMs = 0, movingMs = 0; uint32_t lqmCount = 0; WiFiStats lqmPrev{}; void *testCall = nullptr;
	static void testLinkUpCall(void *, void *) {}
	uint8_t joinBssid[6] = {}, joinName[32] = {}, joinNameLen = 0, curChannel = 0, lastChannel = 6;
	enum JoinPhase { kIdle, kJoining, kAssociated, kConnected } phase = kIdle;
	AnxScanPlan scanPlan{}; WiFiScanRequest scanReq{}; AnxBackToStrong back;
	AnxSetAside aside; bool passing = false; void setAside(bool, int);
	AnxBtm btm; bool btmLooking = false, btmCut = false, btmGoing = false, going = false; uint64_t btmSaidMs = 0;
	void onMoveAsked(const uint8_t *, size_t, bool); void moveLook(); bool moveDecide(); void moveTick(IOTimerEventSource *); void moveEnds();
	const uint8_t *ies = nullptr; size_t iesLen = 0; void onScanResult(const WiFiScanResult &r);
	AnxJoinTrace trace; std::vector<std::string> said; void say(const char *line) { if (line) { said.push_back(line); ALOG("%s", line); } }
	std::vector<uint8_t> rsn; void moveEvent(const uint8_t *data, size_t len, bool sealed) { const struct { const uint8_t *data; size_t len; int a; } slot = { data, len, sealed }, *s = &slot; (void)s; MOVE; }    /* as drainGated */
	struct Bss { bool valid; uint64_t heardMs; WiFiScanResult r; const uint8_t *ies; uint32_t iesLen; } bss[1] = {}; const Bss *findBss(const uint8_t *b) { if (Ap *a = card.ap(b[5])) { bss[0].r.security = a->sec; bss[0].ies = rsn.data(); bss[0].iesLen = (uint32_t)rsn.size(); return bss; } return nullptr; } static const int kMaxBss = 1; void keepJoined(const WiFiJoinParams &, const uint8_t *, size_t) {}
	void stopScan(); void onScanDone(int); void backLook(); void backMove(); void postJoinFailure(uint16_t, int); void onLink(uint32_t, int);
	void lqmStart(); void lqmTick(IOTimerEventSource *);
	AnxStationMac stationMac; bool mockBackend = false; IOReturn setStationMac(const uint8_t *); int giveStationMac();
	IOReturn reqScan(const uint8_t *); IOReturn reqScanAbort(); IOReturn reqAssociate(const uint8_t *); IOReturn reqLeave(const uint8_t *, bool);
	void result(const Ap &a);
	AnxWiFiController() { ctl = this; stationMac.begin(card.mac); lt.f = [this] { lqmTick(&lt); }; mt.f = [this] { moveTick(&mt); }; jt.f = [this] { if (phase == kJoining || phase == kAssociated) { leaving = true; be->disconnect(15); postJoinFailure(1, 4); phase = kIdle; } }; }
	/* as drainGated */
	void fatal(int e) { FATAL; stopScan(); }
};
#define thread_call_allocate(a, b) ((void *)nullptr)
#define thread_call_enter(a) ((void)0)
#define thread_call_t void *
#define anxwifi_mock_set_mac(b, m) ((void)0)

/* macOS: after a loss it scans and joins the strongest that has not just refused it */
struct Mac {
	std::vector<Ap> found; std::map<uint8_t, uint64_t> no; uint8_t in = 0; int lost = 0, joins = 0, scansDone = 0, aborted = 0, reason = -1, deauths = 0;
	bool autoJoin = true, joining = false, menu = false; uint8_t only = 0; uint64_t lostMs = 0, gap = 0; std::vector<uint64_t> lostAt;
	uint8_t last = 0; bool narrow = false;       /* after a loss it listens on the channel it was on first, and takes what is there (seen in macOS 27.3) */
	int scan(uint8_t ch = 0) { static uint8_t d[kSR_Size]; memset(d, 0, sizeof d); found.clear(); asked = ch; if (ch) { *(uint32_t *)(d + kSR_ChanCount) = 1; ((apple80211_channel *)(d + kSR_Channels))->channel = ch; } return ctl->reqScan(d); }
	void look() { if (in || joining || !autoJoin || !ctl->radioOn) return; uint8_t ch = narrow ? last : 0; if (scan(ch)) after(500, [this] { look(); }); else narrow = false; }
	void join(Ap a)
	{
		static uint8_t d[kAC_Size]; memset(d, 0, sizeof d);
		*(uint32_t *)(d + kAC_AuthUpper) = a.sec & kWiFiSecWPA3SAE ? (uint32_t)kAuthUpperWPA3SAE : a.sec ? (uint32_t)kAuthUpperWPA2PSK : (uint32_t)kAuthUpperNone;
		*(uint32_t *)(d + kAC_SSIDLen) = (uint32_t)strlen(a.ssid); memcpy(d + kAC_SSID, a.ssid, strlen(a.ssid));
		apple80211_key *k = (apple80211_key *)(d + kAC_Key); k->cipher = 6; k->key_len = 32; k->key[0] = 1; if (a.sec & kWiFiSecWPA3SAE) { k->cipher = 10; k->key_len = 8; memcpy(k->key, "password", 8); }
		*(uint32_t *)(d + kAC_CandCount) = 1; d[kAC_Cands + 4 + 5] = a.id; d[kAC_Cands + 0x10] = a.ch;
		joining = true; joins++;
		if (ctl->reqAssociate(d)) { joining = false; refused++; after(1000, [this] { look(); }); }
	}
	/* it chooses by what it remembers too, not only by what the last scan heard (seen in macOS 27.3) */
	bool keeps = false; std::map<uint8_t, Ap> kept; uint8_t asked = 0; int whole = 0;
	int refused = 0;
	void done(uint32_t st)
	{
		if (st) aborted++; else scansDone++;
		if (in || joining || !autoJoin) return;
		Ap *b = nullptr;
		if (keeps) { found.clear(); for (auto &k : kept) found.push_back(k.second); }
		for (auto &a : found) if (!strcmp(a.ssid, "home") && no[a.id] <= now && (!b || a.rssi > b->rssi)) b = &a;
		/* ... but not on a channel it had not named: then it listens on all of them at once */
		if (keeps && asked && b && b->ch != asked) { whole++; narrow = false; after(10, [this] { look(); }); return; }
		if (b) join(*b); else after(1000, [this] { look(); });
	}
	void event(int ev, void *d)
	{
		if (ev == kEvScanDone) done(*(uint32_t *)d);
		else if (ev == kEvDeauthReceived) { deauths++; reason = ((anx_ev_deauth *)d)->ieee_reason; }
		else if (ev == kEvConnectComplete) {
			joining = false;
			if (((anx_ev_connect_complete *)d)->status) { no[ctl->joinBssid[5]] = now + 30000; after(500, [this] { look(); }); }
			else { in = ctl->joinBssid[5]; last = ctl->curChannel; if (lostMs) gap = now - lostMs; }
		} else if (ev == kEvLinkStatus && !((anx_ev_link_status *)d)->link_up && in) { in = 0; lost++; lostMs = now; narrow = true; lostAt.push_back(now); after(700, [this] { look(); }); }
	}
};
static Mac *mac;
void Interface::post(int ev, void *d, size_t) { mac->event(ev, d); }
static const Ap *heardNow;
/* as onScanResult does: the lines about our own looks are the source's, then macOS is told */
void AnxWiFiController::onScanResult(const WiFiScanResult &r)
{
	Bss one = { true, now, r, rsn.data(), (uint32_t)rsn.size() }, *b = &one;
#include "heard.inc"
	Ap a = *heardNow; a.rssi = told.rssi;
	if (scanActive) { mac->found.push_back(a); mac->kept[a.id] = a; }
}
void AnxWiFiController::result(const Ap &a)
{
	WiFiScanResult r; memset(&r, 0, sizeof r);
	r.bssid[5] = a.id; r.channel = a.ch; r.rssi = (int8_t)a.rssi; r.security = a.sec; r.ssidLen = (uint8_t)strlen(a.ssid); memcpy(r.ssid, a.ssid, r.ssidLen);
	heardNow = &a; onScanResult(r);
}
int Card::startScan(const WiFiScanRequest &r)
{
	if (req != kNone || scanning) return kWiFiErrBusy;
	q = r; req = kScan; scans++; allScans += !r.nChannels; aborted = false;
	unsigned g = ++gen; after(slowStart ? 60 : 1, [this, g] { if (g == gen) work(); });
	return 0;
}
int Card::join(const WiFiJoinParams &p)
{
	if (req != kNone) return kWiFiErrBusy;
	want = p.bssid[5]; flags = p.flags; req = kJoin; unsigned g = ++gen; after(scanning ? 100 : 1, [this, g] { if (g == gen) work(); });
	return 0;
}
int Card::disconnect(uint16_t r)
{
	leaves++; leftMs = now; reason = r; req = kLeave; unsigned g = ++gen; after(5, [this, g] { if (g == gen) work(); });
	return 0;
}
void Card::loss(int r) { state = kLinkDown; ctl->onLink(kLinkDown, r); }
void Card::scanEnds()
{
	for (auto a : air)
		for (int c = 0; a.on && c < (q.nChannels ? q.nChannels : 1); c++)
			if (!q.nChannels || q.channels[c] == a.ch) ctl->result(a);
	scanning = false;
	if (loseDone || deaf) { loseDone = false; return; }
	ctl->onScanDone(0);
}
void Card::work()
{
	if (scanning) { unsigned g = gen; after(20, [this, g] { if (g == gen) work(); }); return; }
	auto r = req; req = kNone;
	if (r == kScan) {
		scanning = true;
		step((q.nChannels ? q.nChannels * 110 : 4000) / 10);
	} else if (r == kLeave) {
		if (mute) return;
		in = 0; loss(reason);
	} else if (r == kJoin) {
		Ap *a = ap(want);
		if (!a || !a->on || a->refuses) { after(500, [this] { loss(1); }); return; }
		in = want; joinedAs = mac[5]; after(200, [this] { ctl->onLink(kLinkKeying, 0); if (ctl->phase) ctl->onLink(kLinkUp, 0); });
	}
}
#include "back.inc"

enum { A = 3, B = 4, C = 5 };
struct Flat {
	AnxWiFiController c; Mac m;
	Flat(const char *what, int a, int b, uint32_t sec = kWiFiSecWPA2PSK) { scene = what; todo.clear(); now = 1000; mac = &m; air = { { B, 1, b, true, "home", sec, false }, { A, 11, a, true, "home", sec, false } }; }
	Ap &ap(int id) { return *c.card.ap((uint8_t)id); }
	/* on the far one, because the near one was off for a moment */
	void onB() { bool was = ap(A).on; ap(A).on = false; m.look(); run(6000); CHECK(m.in == B); ap(A).on = was; m.lostMs = 0; }
	void off(int id) { ap(id).on = false; if (c.card.in == id) after(3000, [this, id] { if (c.card.in == id && !ap(id).on) c.card.vanish(); }); }
};

int main()
{
	const uint64_t min = 60000, hour = 60 * min;
	{ Flat f("-80 and -40", -40, -80); f.onB(); run(20000); CHECK(f.m.in == A); CHECK(f.m.lost == 1); CHECK(f.m.reason == 4); CHECK(f.m.gap < 6000);
	  run(8 * hour); CHECK(f.m.in == A); CHECK(f.m.lost == 1); CHECK(f.m.refused == 0); CHECK(f.c.card.scans < 8); }
	{ Flat f("every join is told, and who ended it", -40, -80); auto told = [&](const char *w) { int n = 0; for (auto &l : f.c.said) n += l.find(w) != std::string::npos; return n; };
	  f.c.back.off = true; f.onB(); run(min); CHECK(told("macOS offers") == f.m.joins); CHECK(told("link up after") == 1); CHECK(told("ended by") == f.m.joins - 1);
	  static uint8_t d[64]; d[kLN_IEEEReason] = 8; f.m.autoJoin = false; f.c.reqLeave(d, false); run(1000); CHECK(told("ended by macOS, reason 8") == 1); CHECK(told("ended by") == f.m.joins); CHECK(told("-80 dBm") >= 1); }
	{ Flat f("a link the card loses is told, with its reason", -90, -60); auto told = [&](const char *w) { int n = 0; for (auto &l : f.c.said) n += l.find(w) != std::string::npos; return n; };
	  f.onB(); CHECK(told("ended by the card") == 0); f.c.card.vanish(); run(5); CHECK(told("ended by the card, reason 4") == 1); CHECK(told("ended by") == 1);
	  run(10000); CHECK(f.m.in == B); CHECK(told("ended by") == 1); }
	{ Flat f("switched off", -40, -80); f.c.back.off = true; f.onB(); int n = f.c.card.scans; run(hour); CHECK(f.m.in == B); CHECK(f.c.card.scans == n); }
	{ Flat f("-73: good enough", -40, -73); f.onB(); int n = f.c.card.scans; run(2 * hour); CHECK(f.m.in == B); CHECK(f.c.card.scans == n); }
	for (uint32_t t = 0; t <= 45000; t += 2500) {
		Flat f("came nearer to our own a moment ago", -40, -80); f.ap(A).on = false; f.onB(); run(t); f.ap(B).rssi = -73; f.ap(A).on = true; run(10 * min); CHECK(f.m.in == B); CHECK(f.m.lost == 0); }
	{ Flat f("8 dB better only", -70, -78); f.onB(); int n = f.c.card.scans, all = f.c.card.allScans; run(hour); CHECK(f.m.in == B); CHECK(f.m.lost == 0);
	  CHECK(f.c.card.scans - n > 60 && f.c.card.scans - n < 130); CHECK(f.c.card.allScans - all >= 10 && f.c.card.allScans - all < 20); }
	{ Flat f("one weak reading", -40, -65); f.onB(); int n = f.c.card.scans; f.c.card.jitter = -20; run(5000); f.c.card.jitter = 0; run(25000); CHECK(f.m.in == B); CHECK(f.c.card.scans <= n + 1); n = f.c.card.scans;
	  for (int i = 0; i < 20; i++) { f.c.card.jitter = -20; run(5000); f.c.card.jitter = 0; run(25000); } CHECK(f.m.in == B); CHECK(f.c.card.scans == n); }
	{ scene = "the rule by itself"; AnxBackToStrong b; const uint8_t us[6] = { B }; b.joined((const uint8_t *)"home", 4, false, us, 1000);
	  CHECK(b.tick(-90, 6000)); CHECK(!b.tick(-60, 11000)); CHECK(!b.tick(-60, 16000)); CHECK(!b.tick(-76, 21000));   /* a first reading that is off */
	  b.joined((const uint8_t *)"home", 4, false, us, 30000); CHECK(b.tick(-80, 35000));
	  WiFiScanResult r; memset(&r, 0, sizeof r); r.bssid[0] = A; r.channel = 11; r.rssi = -40; r.security = kWiFiSecWPA2PSK; r.ssidLen = 4; memcpy(r.ssid, "home", 4);
	  auto scan = [&](uint64_t t) { b.begin(); b.heard(r, t); return b.ended(false, t); };
	  CHECK(!scan(35000)); CHECK(!scan(35200)); CHECK(!scan(35400)); CHECK(scan(39500)); }                          /* scans on top of each other are one look */
	{ Flat f("other protection, other name", -40, -80); f.ap(A).sec = kWiFiSecOpen; f.onB(); run(10 * min); CHECK(f.m.lost == 0); f.ap(A).sec = kWiFiSecWPA2PSK; f.ap(A).ssid = "hers"; run(10 * min); CHECK(f.m.lost == 0); }
	{ Flat f("WPA3 alone", -40, -80, kWiFiSecWPA3SAE); f.onB(); run(6 * min); CHECK(f.m.in == A); }
	{ Flat f("WPA3 and WPA2, by WPA2", -40, -80, kWiFiSecWPA3SAE | kWiFiSecWPA2PSK); f.c.card.link = kWiFiSecWPA2PSK; f.ap(A).sec = kWiFiSecWPA2PSK; f.onB(); run(6 * min); CHECK(f.m.in == A); }
	{ Flat f("WPA3, a neighbour with WPA2", -40, -80, kWiFiSecWPA3SAE); f.ap(A).sec = kWiFiSecWPA2PSK; f.onB(); run(10 * min); CHECK(f.m.lost == 0); }
	{ Flat f("open network", -40, -80, kWiFiSecOpen); f.onB(); f.ap(A).sec = kWiFiSecWEP; run(5 * min); CHECK(f.m.lost == 0); f.ap(A).sec = kWiFiSecOpen; run(6 * min); CHECK(f.m.in == A); }
	{ Flat f("heard once only", -40, -80); f.onB(); f.ap(A).on = false;
	  for (int i = 0; i < 60; i++) { UNTIL(f.c.looking); f.ap(A).on = i % 2; UNTIL(!f.c.looking); f.ap(A).on = false; } CHECK(f.m.lost == 0); }
	{ Flat f("on and off every 30 s", -40, -80); f.onB(); size_t losses = 0; std::vector<uint64_t> moves; uint64_t from = now;
	  for (int i = 0; i < 240; i++) { bool on = i % 2 == 0; if (on) f.ap(A).on = true; else f.off(A); int l = f.c.card.leaves; for (int k = 0; k < 300; k++) { run(100); if (f.c.card.leaves > l) { moves.push_back(now); l = f.c.card.leaves; } } }
	  CHECK(now - from == 120 * min); if (getenv("SAY")) for (auto t : moves) printf("move at %llu s\n", (unsigned long long)(t - from) / 1000); CHECK(moves.size() >= 5 && moves.size() <= 16); for (size_t i = 6; i < moves.size(); i++) CHECK(moves[i] - moves[i - 1] >= 10 * min); for (size_t i = 1; i < moves.size(); i++) CHECK(moves[i] - moves[i - 1] >= (i < 2 ? 1 : 2) * min); (void)losses; }
	{ Flat f("gone when we move", -40, -80); f.onB(); UNTIL(f.c.moving); f.ap(A).on = false; run(15000); CHECK(f.m.in == B); CHECK(f.m.gap < 8000); }
	{ Flat f("goes away after each move", -40, -80); f.onB(); uint64_t from = now; int n = f.c.card.leaves;
	  while (now - from < 2 * hour) { UNTIL(f.m.in == A); run(5000); f.off(A); run(10000); f.ap(A).on = true; } CHECK(f.c.card.leaves - n >= 8 && f.c.card.leaves - n <= 17); }
	{ Flat f("back to a short pause", -40, -80); f.onB(); run(20000); CHECK(f.m.in == A);
	  for (int i = 0; i < 4; i++) { f.off(A); run(12000); CHECK(f.m.in == B); f.ap(A).on = true; run(11 * min); CHECK(f.m.in == A); }
	  run(hour); f.off(A); run(12000); f.ap(A).on = true; run(40000); CHECK(f.m.in == A); f.off(A); run(12000); f.ap(A).on = true; run(100000); CHECK(f.m.in == A); }
	{ Flat f("the near one refuses", -40, -80); f.onB(); f.ap(A).refuses = true; run(24 * hour); CHECK(f.m.in == B); CHECK(f.m.lost >= 1 && f.m.lost <= 6);
	  Ap third = { C, 6, -45, true, "home", kWiFiSecWPA2PSK, false }; air.push_back(third); run(10 * min); CHECK(f.m.in == C); }
	{ Flat f("no automatic joining", -40, -80); f.onB(); f.m.autoJoin = false; run(5 * min); CHECK(f.m.in == 0); CHECK(f.m.lost == 1);
	  f.m.join(f.ap(B)); run(9 * hour); CHECK(f.m.in == B); CHECK(f.m.lost == 1); }
	{ Flat f("sleep in the middle of a move", -40, -80); f.onB(); UNTIL(f.c.moving); f.c.fatal(-9); f.c.card.gen++; f.c.card.req = Card::kNone; f.c.card.in = 0; CHECK(!f.c.moving); CHECK(!f.c.looking);
	  f.m.autoJoin = false; run(5 * min); f.m.autoJoin = true; f.ap(A).on = false; f.m.look(); run(6000); CHECK(f.m.in == B); f.ap(A).on = true; run(2 * min); CHECK(f.m.in == A); }
	{ Flat f("a new channel later", -40, -80); f.ap(A).on = false; f.onB(); run(20 * min); f.ap(A).ch = 6; f.ap(A).on = true; run(7 * min); CHECK(f.m.in == A); }
	{ Flat f("the end of a look is lost", -40, -80); f.onB(); UNTIL(f.c.looking); f.c.card.loseDone = true; run(50000); CHECK(f.m.in == A); }
	{ Flat f("macOS scans during a look", -90, -80); f.onB(); UNTIL(f.c.looking); int n = f.m.scansDone, ab = f.m.aborted; CHECK(f.m.scan() == 0); run(9000); CHECK(f.m.scansDone == n + 1); CHECK(f.m.aborted == ab); CHECK(f.m.found.size() >= 2);
	  UNTIL(f.c.looking); CHECK(f.m.scan() == 0); CHECK(f.c.reqScanAbort() == 0); CHECK(f.m.aborted == ab + 1); run(9000); CHECK(f.m.scansDone == n + 1); CHECK(f.m.scan() == 0); run(5000); CHECK(f.m.scansDone == n + 2);
	  UNTIL(f.c.looking); f.c.card.loseDone = true; f.c.card.scanning = true; CHECK(f.m.scan() == 0); run(100); f.c.card.scanning = true; run(25000); CHECK(!f.c.scanActive); f.c.card.scanning = false; }
	{ Flat f("the menu is open", -40, -80); f.onB(); for (int i = 0; i < 12 && f.m.lost == 0; i++) { f.m.scan(); run(5000); } CHECK(f.m.lost == 1); run(5000); CHECK(f.m.in == A); }
	{ Flat f("the menu alone is enough", -40, -80); f.onB(); f.c.card.jitter = 0; run(5100); UNTIL(!f.c.looking); int n = f.c.card.leaves; f.c.back.lookWait = 1000000; f.c.back.hits = 0; run(6000); f.m.scan(); run(5000); f.m.scan(); run(5000); CHECK(f.c.card.leaves == n + 1 || f.m.lost); }
	{ Flat f("a join while a look has not begun", -40, -80); f.onB(); f.c.card.slowStart = true; UNTIL(f.c.looking); f.c.reqLeave(nullptr, false); f.m.in = 0; f.c.card.req = Card::kScan; int r = f.m.refused; f.m.join(f.ap(A)); CHECK(f.m.refused == r); run(5000); CHECK(f.m.in == A); }
	{ Flat f("lost during a look", -90, -80); f.onB(); UNTIL(f.c.looking); run(100); f.c.card.vanish(); run(300); CHECK(!f.c.looking); CHECK(!f.c.card.scanning); run(10000); CHECK(f.m.in == B); CHECK(f.m.lost == 1); }
	{ Flat f("macOS leaves during a move", -40, -80); f.onB(); UNTIL(f.c.moving); f.m.autoJoin = false; int d = f.m.deauths, l = f.m.lost; f.c.reqLeave(nullptr, false); f.m.in = 0; run(20000); CHECK(f.m.deauths == d); CHECK(f.m.lost == l); CHECK(!f.c.moving); CHECK(f.c.phase == 0); }
	{ Flat f("the card never says that it left", -40, -80); f.onB(); f.c.card.mute = true; UNTIL(f.c.moving); run(14000); CHECK(f.m.lost == 1); }
	{ Flat f("told only once the card has left", -40, -80); f.onB(); UNTIL(f.c.moving); CHECK(f.m.lost == 0); CHECK(f.c.card.leaves == 1); run(10000); CHECK(f.m.in == A); CHECK(f.m.refused == 0); }
	{ Flat f("another address while connected, then the card's own", -90, -60); f.onB(); CHECK(f.c.card.joinedAs == 1);
	  for (uint8_t last : { 7, 1 }) { const uint8_t m[6] = { 2, 0, 0, 0, 0, last }; int l = f.m.lost; f.m.lostMs = 0; CHECK(f.c.setStationMac(m) == 0); run(10000);
	    CHECK(f.m.in == B); CHECK(f.m.lost == l + 1); CHECK(f.m.gap < 6000); CHECK(f.c.card.joinedAs == last); run(hour); CHECK(f.m.lost == l + 1); } CHECK(f.m.refused == 0); }
	{ Flat f("another address during a look", -90, -80); f.onB(); UNTIL(f.c.looking); const uint8_t m[6] = { 2, 0, 0, 0, 0, 7 }; CHECK(f.c.setStationMac(m) == 0); run(15000);
	  CHECK(f.m.in == B); CHECK(f.m.lost == 1); CHECK(f.c.card.joinedAs == 7); }
	/* ---- the access point asks us to move */
	auto entry = [](int id, int ch, int pref) { return std::vector<uint8_t>{ 52, 16, 0, 0, 0, 0, 0, (uint8_t)id, 0, 0, 0, 0, 81, (uint8_t)ch, 7, 3, 1, (uint8_t)pref }; };
	auto ask = [](Flat &f, uint8_t mode, std::vector<uint8_t> list = {}, unsigned beacons = 0, bool sealed = false) { static uint8_t token; std::vector<uint8_t> v = { 10, 7, ++token, mode, (uint8_t)beacons, (uint8_t)(beacons >> 8), 255 };
		v.insert(v.end(), list.begin(), list.end()); f.c.moveEvent(v.data(), v.size(), sealed); };
	auto said = [](Flat &f, int status, int target = 0) { if (f.c.card.sent.empty()) return false; auto &b = f.c.card.sent.back().b; return b[1] == 8 && b[3] == status && (status ? b.size() == 5 : b.size() == 11 && b[10] == target); };
	{ Flat f("asked to move", -60, -50); f.m.keeps = true; f.onB(); CHECK(f.c.card.flags & kJoinMoves); int s = f.c.card.scans; ask(f, 7, entry(A, 11, 255), 100); run(8000);
	  CHECK(said(f, 0, A)); CHECK(f.c.card.sent.size() == 1); CHECK(f.m.in == A); CHECK(f.m.lost == 1); CHECK(f.m.whole == 1); CHECK(f.m.gap < 2500); CHECK(f.c.card.scans > s); CHECK(f.m.refused == 0); run(4 * hour); CHECK(f.m.lost == 1); }
	{ Flat f("asked again and again", -60, -50); f.onB(); for (int i = 0; i < 3600; i++) { ask(f, 7, entry(f.m.in == A ? B : A, f.m.in == A ? 1 : 11, 255), 100); run(1000); }
	  CHECK(f.m.lost >= 6 && f.m.lost <= 10); CHECK(f.m.in); }
	{ Flat f("asked in an open network", -50, -60, 0); f.onB(); CHECK(!(f.c.card.flags & kJoinMoves)); int s = f.c.card.scans; ask(f, 7, entry(A, 11, 255), 50); run(9000); CHECK(said(f, 1)); CHECK(f.m.in == B); CHECK(f.m.lost == 0); CHECK(f.c.card.scans == s); }
	for (uint32_t sec : { 0u, (uint32_t)kWiFiSecWEP, (uint32_t)kWiFiSecWPAPSK, (uint32_t)kWiFiSecWPA2PSK | kWiFiSecWPAPSK }) { Flat f("asked to go to a weaker one", -40, -60); f.onB(); f.ap(A).sec = sec; ask(f, 7, entry(A, 11, 255), 50); run(9000); CHECK(said(f, 7)); CHECK(f.m.in == B); CHECK(f.m.lost == 0); }
	{ Flat f("asked to go to another name", -40, -60); f.onB(); f.ap(A).ssid = "evil"; ask(f, 7, entry(A, 11, 255), 50); run(9000); CHECK(said(f, 7)); CHECK(f.m.lost == 0); }
	for (bool silent : { false, true }) {   /* it did not finish a handshake a moment ago: not there, not even when we are asked to */
		Flat f("asked to go to a silent access point", -50, -60); f.onB(); WiFiJoinParams p; memset(&p, 0, sizeof p);
		p.security = kWiFiSecWPA2PSK; p.ssidLen = (uint8_t)strlen(f.ap(A).ssid); memcpy(p.ssid, f.ap(A).ssid, p.ssidLen);
		if (silent) { p.bssid[5] = A; f.c.aside.begins(p, now); f.c.aside.up(false); CHECK(f.c.aside.ends(true, kWiFiErrTimeout, now)); }
		p.bssid[5] = B; f.c.aside.begins(p, now); f.c.aside.up(true);
		ask(f, 7, entry(A, 11, 255), 50); run(9000); CHECK(said(f, silent ? 7 : 0, silent ? 0 : A)); CHECK(f.m.lost == !silent); }
	{ Flat f("asked with nobody there", -60, -50); f.onB(); f.ap(A).on = false; ask(f, 7, entry(A, 11, 255), 50); run(9000); CHECK(said(f, 7)); CHECK(f.m.lost == 0); ask(f, 1, entry(A, 11, 255)); run(9000); CHECK(f.c.card.sent.size() == 2); }
	{ Flat f("asked without a list", -50, -60); f.onB(); ask(f, 0); run(12000); CHECK(said(f, 0, A)); CHECK(f.m.in == A); CHECK(f.m.lost == 1); }
	{ Flat f("gone before it throws us out", -60, -50); f.onB(); uint64_t t = now; ask(f, 5, {}, 15); f.c.card.scanning = f.c.card.scanning; run(1536); CHECK(!f.c.card.sent.empty() && f.c.card.sent.back().ms - t < 1300); CHECK(f.m.lost <= 1); run(6000); CHECK(f.m.in); }
	{ Flat f("the card never says that the look has ended", -60, -50); f.onB(); f.c.card.deaf = true; ask(f, 7, entry(A, 11, 255), 30); run(3072); CHECK(said(f, 0, A)); CHECK(f.m.lost == 1); f.c.card.deaf = false; run(9000); CHECK(f.m.in == A); }
	{ Flat f("asked during a scan of macOS", -60, -50); f.onB(); int d = f.m.scansDone; CHECK(f.m.scan() == 0); run(50); ask(f, 7, entry(A, 11, 255), 100); run(15000); CHECK(f.m.scansDone + f.m.aborted > d); CHECK(said(f, 0, A)); CHECK(f.m.in == A); }
	{ Flat f("macOS scans while we look for the access point", -60, -50); f.onB(); f.ap(A).on = false; int d = f.m.scansDone; ask(f, 1, entry(A, 11, 255)); run(20); CHECK(f.m.scan(1) == 0); run(3000); CHECK(said(f, 7)); CHECK(f.m.scansDone == d + 1); CHECK(f.m.in == B); }
	{ Flat f("the link ends while we look", -60, -50); f.onB(); ask(f, 7, entry(A, 11, 255), 100); run(30); f.c.card.vanish(); run(9000); CHECK(f.c.card.sent.empty()); CHECK(!f.c.card.astray); CHECK(f.m.in == B); CHECK(f.m.lost == 1); CHECK(!f.c.btm.waiting); }
	{ Flat f("macOS leaves between answer and move", -60, -50); f.onB(); ask(f, 7, entry(A, 11, 255), 100); UNTIL(!f.c.card.sent.empty()); f.m.autoJoin = false; int l = f.c.card.leaves; f.c.reqLeave(nullptr, false); f.m.in = 0; run(9000); CHECK(f.c.card.leaves == l + 1); CHECK(!f.c.moving); }
	{ Flat f("the other one refuses", -60, -50); f.m.keeps = true; f.onB(); f.ap(A).refuses = true; ask(f, 7, entry(A, 11, 255), 100); run(20000); CHECK(f.m.in == B); CHECK(f.m.lost == 1); run(70000); ask(f, 7, entry(A, 11, 255), 100); run(20000); CHECK(said(f, 1) || said(f, 7)); CHECK(f.m.lost == 1); }
	{ Flat f("only the first scan of all channels is kept short", -60, -50); f.m.keeps = true; f.onB(); ask(f, 7, entry(A, 11, 255), 100); UNTIL(f.c.moving); f.m.autoJoin = false; run(500);
	  WiFiScanRequest q{}; f.c.back.lead(&q, now); CHECK(q.nChannels == 2 && q.channels[0] == 11 && q.channels[1] == 1); q = {}; f.c.back.lead(&q, now); CHECK(q.nChannels == 0);
	  for (int i = 0; i < 37; i++) q.channels[i] = (uint8_t)(i + 20); q.nChannels = 37; f.c.back.lead(&q, now); CHECK(q.nChannels == 38 && q.channels[37] == 11);
	  f.c.back.brief = true; q = {}; f.c.back.lead(&q, now + 11000); CHECK(q.nChannels == 0); }
	{ Flat f("a move of our own keeps no scan short", -40, -80); f.onB(); UNTIL(f.c.moving); WiFiScanRequest q{}; f.c.back.lead(&q, now); CHECK(q.nChannels == 0); }
	scene = "the timer of a move is on the work loop"; CHECK(MOVE_ON_LOOP);
	/* what the event says about protection, and what the join was, reach the rules */
	for (int pmf : { 0, 1 }) { Flat f("asked by a protected frame", -60, -50); f.onB(); f.c.rsn = { 48, 20, 1, 0, 0, 15, 172, 4, 1, 0, 0, 15, 172, 4, 1, 0, 0, 15, 172, 2, (uint8_t)(pmf ? 0x80 : 0), 0 }; ask(f, 7, entry(A, 11, 255), 100, true); run(9000); CHECK(said(f, pmf ? 0 : 7, A)); CHECK(f.m.in == (pmf ? A : B)); }
	{ Flat f("a WPA3 link asked to go to WPA2", -60, -50, kWiFiSecWPA3SAE); f.onB(); f.c.back.wpa3 = true; f.ap(A).sec = kWiFiSecWPA2PSK; ask(f, 7, entry(A, 11, 255), 100); run(9000); CHECK(said(f, 7)); CHECK(f.m.in == B); CHECK(f.m.lost == 0); }
	{ Flat f("asked before the link is up", -60, -50); f.onB(); f.c.phase = AnxWiFiController::kAssociated; int s = f.c.card.scans; ask(f, 7, entry(A, 11, 255), 100); run(200); f.c.phase = AnxWiFiController::kConnected; CHECK(f.c.card.sent.empty()); CHECK(f.c.card.scans == s); CHECK(!f.c.btm.waiting); }
	{ Flat f("the answer is out before we go, and no refusal after it", -60, -50); f.onB(); ask(f, 7, entry(A, 11, 255), 100); UNTIL(!f.c.card.sent.empty()); ask(f, 7, entry(A, 11, 255), 100); UNTIL(f.c.moving); CHECK(f.c.card.leftMs >= f.c.card.sent.back().ms + 50); CHECK(f.c.card.sent.size() == 1); CHECK(said(f, 0, A)); }
	{ Flat f("a flood of requests", -60, -50); f.onB(); f.ap(A).on = false; lines = 0; int s = f.c.card.scans; for (int i = 0; i < 6000; i++) { ask(f, 5, entry(A, 11, 255), 50); run(100); } CHECK(f.c.card.scans - s <= 7); CHECK(lines <= 220); CHECK(f.m.lost == 0); }
	{ Flat f("the driver's switch is off", -60, -50); f.c.back.off = true; f.onB(); CHECK(!(f.c.card.flags & kJoinMoves)); ask(f, 7, entry(A, 11, 255), 100); run(9000); CHECK(said(f, 1)); CHECK(f.m.lost == 0); }
	if (!bad) printf("back: the rule and its hooks hold\n");
	return bad != 0;
}
