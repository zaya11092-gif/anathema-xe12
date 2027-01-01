/*
 * A busy access point loses its answers (host test): each driver's own doJoin() on kit.h, compiled once per driver (INTEL,
 * INTEL1, MEDIATEK, QUALCOMM, REALTEK). The access point here hears a request only while the firmware keeps the radio on its
 * channel, loses the first N answers of either exchange, or refuses. Counted: requests, how long until the driver gives up,
 * whether it still knows the network afterwards, and how fast it lets go when macOS wants something else. And the 4-way
 * handshake with an access point that has another password, and with a slow one that has the right one.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#include "kit.h"
#include "fake_wpa2.h"
#include <stdio.h>
static struct Air {
	int loseAuth = 0, loseAssoc = 0, refuseAuth = 0, refuseAssoc = 0, away = 0;     /* AWAY: requests sent when the radio had left the channel */
	int auths = 0, assocs = 0, stays = 0; bool joined = false, needsStay = false;
	uint64_t stayEnds = 0, answerAt = 0, firstAssoc = 0; uint8_t what = 0; uint16_t status = 0;
	uint64_t orderAt = 0; int order = 0;            /* macOS wants to: 1 leave, 2 join another, 3 switch off, 4 scan */
	void stay(uint32_t ms) { stays++; stayEnds = kitNs + ms * 1000000ull; needsStay = true; }
	void sent(uint8_t fc0)
	{
		fc0 &= 0xfc;
		if (fc0 != 0xb0 && fc0 != 0x00) return;
		bool auth = fc0 == 0xb0; int n = auth ? ++auths : ++assocs;
		if (!auth && n == 1) firstAssoc = kitNs;
		if (needsStay && kitNs >= stayEnds) { away++; return; }
		if (n <= (auth ? loseAuth : loseAssoc)) return;
		what = fc0; status = auth ? refuseAuth : refuseAssoc; answerAt = kitNs + 5000000;
		if (!auth && !status) joined = true;
	}
} air;

/* the card's own search: what is there is heard at its start, and it ends SCANMS later */
static uint64_t scanEnds; static unsigned scanMs, scans; static void (*scanStarts)();
static void scanBegins() { scans++; scanEnds = kitNs + scanMs * 1000000ull; if (scanStarts) scanStarts(); }

#if defined(INTEL) || defined(INTEL1)
#include "../../src/iwl/IwlBackend.cpp"
#include "fake_card.h"
#ifdef INTEL1
typedef IwlGen1Backend Base; enum { kCard = 0 };
#else
typedef IwlBackend Base; enum { kCard = 1 };
#endif
struct Drv : Base {
	using Base::Base;
	int sendCmd(uint16_t id, uint8_t, const void *data, uint32_t, void *resp, uint32_t *n, uint32_t) override
	{
		if (resp && n) { bzero(resp, *n); *(uint32_t *)resp = 1; }
		if (id == WIDE_ID(LONG_GROUP, SCAN_REQ_UMAC)) scanBegins();
		if (id == WIDE_ID(MAC_CONF_GROUP, SESSION_PROTECTION_CMD)) {
			auto *s = (const iwl_mvm_session_prot_cmd *)data;
			if (s->action == FW_CTXT_ACTION_ADD) { air.stay(s->duration_tu * 1024 / 1000); post(EV_SESSION_START); } else air.stayEnds = 0;
		}
#ifdef INTEL1
		if (id == TIME_EVENT_CMD) {
			auto *s = (const iwl_time_event_cmd *)data;
			if (s->action == FW_CTXT_ACTION_ADD) { air.stay(s->duration * 1024 / 1000); post(EV_SESSION_START); } else air.stayEnds = 0;
		}
#endif
		return 0;
	}
	int sendFrame(const uint8_t *h, uint32_t, const uint8_t *, uint32_t, bool, bool, bool) override { air.sent(h[0]); return 0; }
	int addContexts(const Bss &) override { return 0; }
	int addStation(bool) override { return 0; }
	int addDataQueue() override { return 0; }
	void removeContexts() override {}
	void setAssociated() override {}
};
static Drv *make(FakeClient *cl) { auto *p = fakePci(kCards[kCard]); auto *b = new Drv((IOService *)p, p, cl, iwl_pci_lookup(kCards[kCard].device));
	b->pnLock = IOSimpleLockAlloc(); b->txLock = IOSimpleLockAlloc(); b->ctlThread = current_thread();
#ifdef INTEL1
	b->nChan = 1; b->chan[0] = 1;          /* what its ROM lets it search */
#endif
	return b; }
#elif defined(MEDIATEK)
#define main lost_main
#define T lost_T
#include "test_lost.cpp"
#undef main
#undef T
struct Drv : Mt76Backend {
	using Mt76Backend::Mt76Backend;
	int mcu(uint32_t cmd, const void *data, uint32_t, bool, void *resp, uint32_t *n, uint32_t, bool) override
	{
		if (resp && n) bzero(resp, *n);
		if (cmd == (uint32_t)MCU_CE_CMD(MCU_CE_CMD_GET_TXPWR)) ((struct mt7921_txpwr_event *)resp)->ch = 11;
		if (cmd == (uint32_t)MCU_CE_CMD(MCU_CE_CMD_START_HW_SCAN)) scanBegins();
		if (cmd == (uint32_t)MCU_UNI_CMD(MCU_UNI_CMD_ROC)) {
			auto *q = (const struct mt7921_roc_acquire *)data;
			if (q->tag == UNI_ROC_ACQUIRE) { air.stay(q->maxinterval); post(EV_ROC); } else air.stayEnds = 0;
		}
		return 0;
	}
	int sendMgmt(uint8_t fc0, const uint8_t *, uint32_t) override { air.sent(fc0); return 0; }
};
static Drv *make(FakeClient *cl) { auto *p = new IOPCIDevice; auto *b = new Drv((IOService *)p, p, cl, 0x7961); b->regs = regs; b->mcuLock = IOLockAlloc(); b->remapLock = IOSimpleLockAlloc();
	b->txLock = IOSimpleLockAlloc(); b->pnLock = IOSimpleLockAlloc(); b->wl = IOWorkLoop::workLoop(); KIT_CHECK(b->allocRings(), "no rings"); b->resetRings(); return b; }
#elif defined(QUALCOMM)
#define main lost_main
#define T lost_T
#include "test_lost_qwx.cpp"
#undef main
#undef T
extern "C" {
int qwx_card_scan(qwx_softc *, const uint8_t *, uint8_t, const uint8_t *, int, int) { scanBegins(); return 0; } void qwx_card_reg_update(qwx_softc *) {}
int qwx_card_channel_ok(qwx_softc *, uint8_t) { return 1; } int qwx_card_auth(qwx_softc *, const struct qwx_join *) { return 0; }
int qwx_card_assoc(qwx_softc *) { return 0; } int qwx_card_run(qwx_softc *, uint16_t) { return 0; }
}
typedef QwxBackend Drv;
static Drv *make(FakeClient *cl) { auto *p = new IOPCIDevice; auto *b = new Drv(p, p, cl); b->card = &card; card.b = b; b->cardLock = IOLockAlloc();
	cardTxMgmt = [](const uint8_t *f) { air.sent(f[0]); }; return b; }
#elif defined(REALTEK)
#include "../../src/rtw89/Rtw89Backend.cpp"
struct FakeClient : WiFiBackendClient {
	void wifiScanResult(const WiFiScanResult &) override {} void wifiScanDone(int) override {} void wifiLinkChanged(uint32_t, int) override {}
	void wifiRxPacket(const uint8_t *, size_t) override {} void wifiFatalError(int) override {} void wifiTxSpace() override {}
};
extern "C" {
bool anx_fw_get(const char *, const uint8_t **, size_t *) { return false; } bool anx_fw_need(const char *const *, unsigned) { return true; }
int rtw_sta_join(const struct rtw_sta_bss *) { return 0; } int rtw_sta_authenticated(void) { return 0; }
int rtw_sta_assoc_body(uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t) { return 20; }
int rtw_sta_associated(uint16_t, const uint8_t *, size_t) { return 0; } int rtw_sta_authorize(void) { return 0; } int rtw_sta_leave(int) { return 0; }
int rtw_sta_scan(const struct rtw_sta_scan *) { scanBegins(); return 0; }
int rtw_sta_waiting(void) { return 0; } void rtw_sta_wait_begin(void) {} void rtw_sta_drop(void) {}
int rtw_sta_tx_mgmt(uint16_t fc, const uint8_t *, size_t) { air.sent((uint8_t)fc); return 0; }
}
void rtw_xnu_reserve() {} bool rtw_xnu_attach(IOPCIDevice *, void (*)(void *), void *, IOUSBHostInterface *) { return true; } void rtw_xnu_detach() {} void rtw_xnu_kick() {}
void rtw_xnu_run(bool) {} void rtw_xnu_counts(struct rtw_xnu_counts *) {}
typedef Rtw89Backend Drv; static const struct rtw89_card kFake = {};
static Drv *make(FakeClient *cl) { auto *p = new IOPCIDevice; auto *b = new Drv(p, cl, &kFake); b->txLock = IOLockAlloc(); b->pushLock = IOLockAlloc();
	b->bss = (Bss *)calloc(kMaxScan, sizeof(Bss)); b->cur = (Bss *)calloc(1, sizeof(Bss)); return b; }
#endif

/* The 4-way handshake after it: message 1 at FIRST ms, said again every second, TIMES in all. RIGHT: it has our password and says
 * message 3 (the first LOST3 of them get lost). Else it has another one, and like many says nothing at all about that */
static struct Shake { bool on = false, right = false; int first = 50, times = 4, lost3 = 0; } shake;
static struct { fw2::Authenticator ap; uint64_t nextAt = 0; int ones = 0, threes = 0; } lock;
static int jtBad; static Drv *b; static const char *what;
#define T(c, ...) do { if (!(c)) { jtBad++; printf("FAIL %s: ", what); printf(__VA_ARGS__); putchar('\n'); } } while (0)
static void tick()
{
	if (air.answerAt && kitNs >= air.answerAt) {
		air.answerAt = 0;
		IOLockLock(b->evLock);
		memset(b->mgmtFrame, 0, 30); b->mgmtFrame[0] = air.what ? 0xb0 : 0x10; b->mgmtLen = 30;
		if (air.what) { b->mgmtFrame[26] = 2; b->mgmtFrame[28] = air.status; } else { b->mgmtFrame[26] = air.status; b->mgmtFrame[28] = 1; }
		IOLockUnlock(b->evLock);
		b->post(air.what ? EV_AUTH : EV_ASSOC);
	}
#ifdef QUALCOMM
	card.tick();            /* it reports what was sent */
#endif
	if (shake.on && b->linkState == kLinkKeying) {
		if (!lock.nextAt) lock.nextAt = kitNs + shake.first * 1000000ull;
		if (kitNs >= lock.nextAt) {
			lock.nextAt = kitNs + 1000000000;
			lock.ap.send = [](const fw2::Bytes &f, bool) {
				IOLockLock(b->evLock); memcpy(b->eapolFrame, f.data(), f.size()); b->eapolLen = (uint32_t)f.size(); IOLockUnlock(b->evLock); b->post(EV_EAPOL);
			};
			if (lock.ones < shake.times) { lock.ones++; lock.ap.sendMsg1(); }
			else if (shake.right && ++lock.threes > shake.lost3 && lock.threes <= 4) { memcpy(lock.ap.ptk, b->wpa.tptk, 48); lock.ap.sendMsg3(false); }
		}
	}
	if (scanEnds && kitNs >= scanEnds) {
		scanEnds = 0;
#ifdef REALTEK
		b->scanError = 0;
#endif
		b->post(EV_SCAN_DONE);
	}
	if (air.orderAt && kitNs >= air.orderAt) {
		air.orderAt = 0;
		WiFiJoinParams p; bzero(&p, sizeof p); p.ssidLen = 5; memcpy(p.ssid, "other", 5);
		WiFiScanRequest q; bzero(&q, sizeof q);
		if (air.order == 1) b->disconnect(8); else if (air.order == 2) b->join(p); else if (air.order == 3) b->up = false; else b->startScan(q);
	}
}
struct Out { int r; unsigned ms; bool known; };
static const uint8_t *rsn; static uint32_t rsnLen;       /* given: the network has a password, and this is what it says about itself */
static Out run(const char *w, Air a)
{
	what = w; air = a; static FakeClient cl; kitOnSleep = nullptr;
	b = make(&cl); if (!b->evLock) b->evLock = IOLockAlloc();          /* never freed: only half of it is set up */
	b->up = true; b->bss[0].valid = true; b->bss[0].seenAt = nowMs(); auto &r = b->bss[0].r;
	memcpy(r.bssid, "\x0a\xaa\xaa\xaa\xaa\xaa", 6); r.ssidLen = 4; memcpy(r.ssid, "home", 4); r.channel = 11; r.rssi = -40; r.beaconInterval = 100;
	WiFiJoinParams p; bzero(&p, sizeof p); p.ssidLen = 4; memcpy(p.ssid, "home", 4); p.security = kWiFiSecOpen;
	if (rsn) { memcpy(b->bss[0].ies, rsn, rsnLen); r.iesLen = rsnLen; p.security = kWiFiSecWPA2PSK; p.flags = kJoinExternalSupplicant; }
	if (shake.on) { p.flags = 0; p.hasPMK = true; memset(p.pmk, 7, sizeof p.pmk); lock.nextAt = 0; lock.ones = lock.threes = 0; memset(lock.ap.anonce, 9, 32); }
	kitOnSleep = tick; uint64_t t = kitNs; if (air.orderAt) air.orderAt += kitNs;
	Out o; o.r = b->doJoin(p); o.ms = (unsigned)((kitNs - t) / 1000000); kitOnSleep = nullptr;
	o.known = b->bss[0].valid;
	printf("  %-34s %5u ms, asked %d + %d times, stays %d, %s%s\n", w, o.ms, air.auths, air.assocs, air.stays, air.joined ? "joined" : "not joined", o.known ? "" : ", forgotten");
	return o;
}
int main()
{
	kitQuiet = !getenv("LOUD");
	for (int n = 0; n <= 5; n++) {
		char s[40]; snprintf(s, sizeof s, "%d first answers lost", n); Air a; a.loseAuth = n; Out o = run(s, a);
		T(air.joined && o.known, "gave the access point up"); T(air.auths == n + 1 && !air.away, "asked %d times, %d of them off the channel", air.auths, air.away);
		snprintf(s, sizeof s, "%d second answers lost", n); a = {}; a.loseAssoc = n; o = run(s, a);
		T(air.joined && o.known, "gave the access point up"); T(air.assocs == n + 1 && !air.away, "asked %d times, %d of them off the channel", air.assocs, air.away);
	}
	{ Air a; a.loseAuth = a.loseAssoc = 5; Out o = run("5 and 5 lost", a); T(air.joined && !air.away, "gave up"); T(o.ms < 6500, "%u ms: macOS stops waiting at 15 s", o.ms); }
	{ Air a; a.loseAuth = 99; Out o = run("gone", a); T(o.r == kWiFiErrTimeout && !o.known, "result %d", o.r); T(o.ms >= 2000 && o.ms <= 3000, "gave up after %u ms", o.ms); T(!air.away, "off the channel"); }
	{ Air a; a.refuseAuth = 17; Out o = run("refused", a); T(o.r == kWiFiErrAuth && air.auths == 1 && o.ms < 100, "result %d after %u ms and %d requests", o.r, o.ms, air.auths); }
	{ Air a; a.refuseAssoc = 17; Out o = run("refused at the second", a); T(o.r == kWiFiErrAuth && air.assocs == 1 && o.ms < 100, "result %d after %u ms and %d requests", o.r, o.ms, air.assocs); }
	static const char *const orders[] = { 0, "macOS leaves", "macOS joins another", "switched off" };
	for (int k = 1; k <= 3; k++) for (int second = 0; second < 2; second++) {
		Air a; (second ? a.loseAssoc : a.loseAuth) = 99; a.order = k; a.orderAt = 100000000; Out o = run(orders[k], a);
		T(o.r && o.ms <= 600 + 100, "went on for %u ms", o.ms); T(o.known, "the access point is forgotten though it was not asked for long");
	}
	{ Air a; a.loseAuth = 5; a.order = 4; a.orderAt = 100000000; run("macOS looks around meanwhile", a); T(air.joined, "gave up for a scan"); }
	/* one with another password: ended at the limit, not before, for it can't be told from a slow one. The next one's turn is the front
	 * end's part (AnxWiFi80211/test/test_set_aside.sh). Qualcomm's driver takes four seconds of silence after
	 * message 2 for the end, and asks one that said message 1 only once a second time: that goes on until macOS ends it */
#ifdef QUALCOMM
	enum { kLeast = 6900, kOnce = 14500 };
#else
	enum { kLeast = 9900, kOnce = 10500 };
#endif
	const fw2::Bytes ie = fw2::Authenticator::apRsne(); rsn = ie.data(); rsnLen = (uint32_t)ie.size(); shake.on = true;
	static const struct { const char *what; int times; unsigned most; } falses[] = {
		{ "another password", 4, 10500 },
		{ "another password, says it for ever", 99, 10500 }, { "silent after joining", 0, 10500 }, { "says it once", 1, kOnce } };
	for (auto &f : falses) { shake.right = false; shake.first = 50; shake.times = f.times; Out o = run(f.what, Air()); T(o.r && o.ms <= f.most && o.ms >= kLeast, "result %d after %u ms", o.r, o.ms); }
	/* and an honest one that is slow is not cut off: the first messages 1 or 3 get lost */
	shake = { true, true, 50, 1, 0 }; { Out o = run("the right password", Air()); T(!o.r, "result %d after %u ms", o.r, o.ms); }
	shake = { true, true, 3100, 1, 0 }; { Out o = run("message 1 after 3 s", Air()); T(!o.r, "result %d after %u ms", o.r, o.ms); }
	shake = { true, true, 50, 1, 2 }; { Out o = run("two messages 3 lost", Air()); T(!o.r, "result %d after %u ms", o.r, o.ms); }
	shake = { true, true, 6100, 1, 0 }; { Out o = run("message 1 after 6 s", Air()); T(!o.r, "result %d after %u ms", o.r, o.ms); }
	shake.on = false; rsn = nullptr; rsnLen = 0;
#ifdef REALTEK          /* the cards behind Rtw89Backend.cpp: a WPA2 password by way of macOS, which knows no protected management frames */
	#define RSN(n, ...) 48, n, 1, 0, 0, 15, 0xac, 4, 1, 0, 0, 15, 0xac, 4, __VA_ARGS__
	static const struct { const char *what; uint8_t len, ie[40]; bool asks; } kinds[] = {
		{ "WPA2", 22, { RSN(20, 1, 0, 0, 15, 0xac, 2, 0, 0) }, true },
		{ "WPA2, protection possible", 22, { RSN(20, 1, 0, 0, 15, 0xac, 2, 0x80, 0) }, true },
		{ "WPA2, no capabilities", 20, { RSN(18, 1, 0, 0, 15, 0xac, 2) }, true },
		{ "WPA2 and WPA3", 26, { RSN(24, 2, 0, 0, 15, 0xac, 8, 0, 15, 0xac, 2, 0x80, 0) }, true },
		{ "WPA3 only", 22, { RSN(20, 1, 0, 0, 15, 0xac, 8, 0xc0, 0) }, false },
		{ "WPA2, protection required", 22, { RSN(20, 1, 0, 0, 15, 0xac, 2, 0xc0, 0) }, false },
		{ "company login", 22, { RSN(20, 1, 0, 0, 15, 0xac, 1, 0, 0) }, false },
		{ "a count beyond the end", 22, { RSN(20, 0xff, 0xff, 0, 15, 0xac, 8, 0xc0, 0) }, true },
	};
	for (auto &k : kinds) {
		rsn = k.ie; rsnLen = k.len; Air a; Out o = run(k.what, a);
		if (k.asks) T(air.auths == 1 && air.assocs == 1 && o.r != kWiFiErrUnsupported, "result %d, asked %d + %d times", o.r, air.auths, air.assocs);
		else T(o.r == kWiFiErrUnsupported && !air.auths && o.known, "result %d, asked %d times", o.r, air.auths);
	}
	/* joined with WPA2: a network with WPA3 alone is refused at once, one with both is joined, and of two access points the one that can be had, but the
	 * stronger one if that has both. Joined with WPA3: always the stronger one */
	static const uint32_t kAsks[3] = { kWiFiSecWPA3SAE, kWiFiSecWPA3SAE | kWiFiSecWPA2PSK, kWiFiSecWPA2PSK };
	static const uint8_t kRsn[3][28] = {
		{ 48, 20, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 8, 0xc0, 0 },
		{ 48, 24, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 4, 2, 0, 0, 0x0f, 0xac, 2, 0, 0x0f, 0xac, 8, 0x80, 0 },
		{ 48, 20, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 2, 0, 0 } };
	static const int kWho[5][2] = { { 0, -1 }, { 1, -1 }, { 2, -1 }, { 0, 2 }, { 1, 2 } }, kTaken[5] = { -1, 0, 0, 1, 0 };
	for (int k = 0; k < 5; k++) {
		air = {}; what = "WPA3"; b->up = true; memset(b->bss, 0, 2 * sizeof(Bss));
		for (int i = 0; i < 2 && kWho[k][i] >= 0; i++) {
			auto &r = b->bss[i].r; const int w = kWho[k][i]; b->bss[i].valid = true; b->bss[i].seenAt = nowMs(); memcpy(r.bssid, "\x0a\xaa\xaa\xaa\xaa\xaa", 6); r.bssid[5] = (uint8_t)i;
			r.ssidLen = 4; memcpy(r.ssid, "home", 4); r.channel = 11; r.rssi = (int8_t)(-40 - 20 * i); r.beaconInterval = 100; r.security = kAsks[w];
			r.iesLen = 2u + kRsn[w][1]; memcpy(b->bss[i].ies, kRsn[w], r.iesLen); r.ies = b->bss[i].ies;
		}
		WiFiJoinParams p; bzero(&p, sizeof p); p.ssidLen = 4; memcpy(p.ssid, "home", 4); p.security = kWiFiSecWPA3SAE;
		const Bss *w3best = b->findBss(p); T(w3best && !w3best->r.bssid[5], "case %d: with WPA3 not the stronger access point", k);
		p.security = kWiFiSecWPA2PSK; p.flags = kJoinExternalSupplicant;
		kitOnSleep = tick; int r = b->doJoin(p); kitOnSleep = nullptr;
		if (kTaken[k] < 0) T(r == kWiFiErrUnsupported && !air.auths, "a WPA3 network: result %d, asked %d times", r, air.auths);
		else T(!r && air.joined && b->cur->r.bssid[5] == kTaken[k], "case %d: result %d, joined %d, access point %d", k, r, air.joined, b->cur->r.bssid[5]);
	}
	puts("  WPA3 alone refused, WPA2 beside it joined, the right one of two");
#endif
	/* a join that has to look for its network first: heard on the first channel, the search over all channels ends MS later (a stick, a busy PC, firmware that never
	 * says the end: more than the 6 s after which an older result is not trusted). What this search heard is joined; what only an older one heard is not */
	static bool there;
	scanStarts = [] { if (there) { b->bss[0].valid = true; b->bss[0].seenAt = nowMs(); } };
	for (unsigned ms : { 3000u, 7000u, 20000u }) for (int k = 0; k < 2; k++) {
		air = {}; what = "searched first"; b->up = true; memset(b->bss, 0, 2 * sizeof(b->bss[0])); there = !k; scanEnds = 0; scanMs = ms; scans = 0; kitNs += 60000000000ull;
		auto &r = b->bss[0].r; memcpy(r.bssid, "\x0a\xaa\xaa\xaa\xaa\xaa", 6); r.ssidLen = 4; memcpy(r.ssid, "home", 4); r.channel = 1; r.rssi = -40; r.beaconInterval = 100;
		b->bss[0].valid = k; b->bss[0].seenAt = nowMs() - 7000;      /* (k: it was there before, and is gone) */
		WiFiJoinParams p; bzero(&p, sizeof p); p.ssidLen = 4; memcpy(p.ssid, "home", 4); p.security = kWiFiSecOpen;
		kitOnSleep = tick; int e = b->doJoin(p); kitOnSleep = nullptr;
		printf("  search of %5u ms, %-12s result %d, %u searches, %s\n", ms, k ? "gone:" : "heard:", e, scans, air.joined ? "joined" : "not joined");
		if (k) T(e == kWiFiErrNotFound && !air.auths && scans, "a network that is gone: result %d, asked %d times", e, air.auths);
		else T(!e && air.joined && scans <= 2, "heard %u ms before the end: result %d after %u searches", ms, e, scans);
	}
	printf(jtBad ? "%d FAILED\n" : "test_join_tries: ok\n", jtBad);
	return jtBad != 0;
}
