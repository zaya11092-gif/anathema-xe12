/*
 * WPA3 and protected management frames in the Qualcomm driver (host test): QwxBackend.cpp on kit.h, a made-up card behind qwx_glue.h and a
 * whole access point (wpa3_ap.h). The cases: wpa3_cases.h, and below what is this card's own. What qwx.c does with a management frame
 * before and after: test_mgmt_qwx.c.
 *
 * The card does what the firmware does: it encrypts a protected management frame when it sends it, with the key it has then and under the
 * number in the header it is given; it decrypts one to us and leaves the header and the MIC; what it can't decrypt never gets to the
 * driver; frames to everybody come as they are. A data frame gets the pairwise key the card has when it goes out, whatever its header says:
 * the driver can't have one left in clear. Then the card reports whether it was acknowledged.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#include <signal.h>
#include <sys/time.h>
#include <deque>
#include "kit.h"
#include "../../src/qwx/QwxBackend.cpp"         /* first, so that it brings its own headers */
#include "wpa3_ap.h"
#define BACKEND QwxBackend
#define CARD_ANSWERS_BLOCK_ACK  /* the driver agrees to none; asked for in clear: own() */
#define startAnew up = true, B0->events &= ~EV_FW_ERROR, B0->macDirty
#define CARD_COUNTS_KEYS
/* message 4 acknowledged and lost inside the access point, else the key waits and there is no link. What the driver decides about an answer
 * is its mark, so key messages go out as marked there; what the chip makes of it: keyWaits() */
static void upUnheard();
#define CARD_UP_UNHEARD upUnheard()
#include "wpa3_cases.h"

struct mbuf { mbuf *next; uint8_t *p; int len; uint64_t note; };
struct qwx_softc {
	struct Tx { Bytes f; uint64_t at; bool data; unsigned nth; };
	std::deque<Tx> has;
	std::deque<std::pair<Bytes, bool>> air;                 /* what has come in since the last interrupt */
	bool key = false, joined = false, pmf = false; uint8_t k[16];
	unsigned slowMs = 0, dropped = 0, gone = 0, nth = 0; int refuse = 0;
	unsigned slowData = 0, watched = 0, sealed = 0, open = 0; int told = 0;         /* data frames that went out with a key, and without (not key messages) */
	enum { kTrue, kNever, kNo, kYes } reports = kTrue;                              /* of the watched frame: the truth, none, always "not acknowledged", always acknowledged */
	bool obeys = false;                                                             /* a key message goes out as its header says */
	bool mark = false;                                                              /* the last key message given to it was marked as protected */
} card;
/* the Kth thing asked of the card that needs memory is refused */
static bool no() { if (card.refuse < 0) return true; return card.refuse > 0 && !--card.refuse; }

static void onAir()
{
	while (!card.has.empty() && kitNs / 1000000 >= card.has.front().at) {
		auto x = card.has.front(); card.has.pop_front();
		if (!x.data && x.f[1] & 0x40) {
			if (!card.key) { card.gone++; continue; }       /* no key any more: it never goes out */
			T(card.pmf, "a protected frame, and the card doesn't know of the protection");
			T(x.f.size() >= 40, "%zu bytes, no room for the header and the MIC", x.f.size());
			uint64_t n = 0;
			for (int i : { 7, 6, 5, 4, 1, 0 }) n = n << 8 | (uint8_t)x.f[24 + i];
			Bytes w = x.f.substr(0, 24) + x.f.substr(32, x.f.size() - 40);
			const size_t len = w.size();
			w.resize(len + ANX_CCMP_MORE);
			w[1] &= ~0x40;
			anx_ccmp_mgmt_seal(card.k, n, (uint8_t *)&w[0], len);
			T(!memcmp(&w[24], &x.f[24], 8) && n, "the header of a protected frame");
			x.f = w;
		}
		if (!x.data) { AP.heard(x.f, false); continue; }
		const bool eapol = x.f.find(B({ 0xaa, 0xaa, 3, 0, 0, 0, 0x88, 0x8e })) != Bytes::npos;
		if (!eapol) (card.key ? card.sealed : card.open)++;
		const unsigned was = AP.loseM4 + AP.loseG2;
		AP.heard(x.f, card.key && !(eapol && card.obeys && !(x.f[1] & 0x40)));
		if (x.nth != card.watched || card.reports == qwx_softc::kNever) continue;
		card.told = card.reports == qwx_softc::kYes || (card.reports == qwx_softc::kTrue && AP.loseM4 + AP.loseG2 == was) ? 1 : -1;
		qwx_glue_tx_watched(B0);
	}
}
static void rx(const Bytes &f, bool dec)
{
	mbuf *m = new mbuf{};
	const bool data = (f[0] & 0x0c) == 8;
	Bytes w = f;
	if (data && dec) w = f.substr(0, 24) + f.substr(32, f.size() - 40);     /* as the chip hands them on */
	if (!data && !(f[4] & 1) && f[1] & 0x40 && !dec) {
		if (!card.key || w.size() < 41 || !anx_ccmp_mgmt_open(card.k, (uint8_t *)&w[0], w.size())) { card.dropped++; delete m; return; }
	}
	m->len = (int)w.size(); m->p = (uint8_t *)malloc(w.size()); memcpy(m->p, w.data(), w.size());
	if (data) qwx_glue_data_rx(B0, m, -50, dec ? kRxiHwDecrypted : 0);
	else qwx_glue_mgmt_rx(B0, m, -50, 36);
}
extern "C" {
bool anx_fw_get(const char *, const uint8_t **, size_t *) { return false; }
bool anx_fw_need(const char *const *, unsigned) { return true; }
const struct qwx_fw_image qwx_fw_images[1] = {};
struct qwx_softc *qwx_card_attach(void *, volatile void *, size_t, uint64_t) { return &card; }
void qwx_card_detach(qwx_softc *) {} void qwx_card_down(qwx_softc *c) { c->has.clear(); c->key = c->joined = false; } void qwx_card_dead(qwx_softc *) {}
int qwx_card_up(qwx_softc *, const uint8_t *) { return 0; } int qwx_card_is_dead(qwx_softc *) { return 0; }
int qwx_card_key(qwx_softc *c, int pairwise, uint8_t, const uint8_t *key, uint8_t len)
{
	if (no()) return ENOMEM;
	T(len == 16, "a key of %u bytes", len);
	/* as qwx_xnu.c: it waits up to 200 ms for the frames given before */
	for (int i = 0; pairwise && i < 10 && qwx_card_tx_waiting(c); i++) { onAir(); if (qwx_card_tx_waiting(c)) kitNs += 20000000; }
	T(pairwise || c->key, "the group key goes in before the pairwise one");
	keysIn[!!pairwise]++;
	if (pairwise) { memcpy(c->k, key, 16); c->key = true; }
	return 0;
}
int qwx_card_auth(qwx_softc *c, const qwx_join *j) { if (no()) return ENOMEM; c->pmf = j->pmf; c->joined = true; return 0; }
int qwx_card_assoc(qwx_softc *) { return no() ? ENOMEM : 0; } int qwx_card_run(qwx_softc *, uint16_t) { return no() ? ENOMEM : 0; }
void qwx_card_leave(qwx_softc *c) { c->gone += c->has.size(); c->has.clear(); c->key = c->joined = false; }
int qwx_card_tx_mgmt(qwx_softc *c, const uint8_t *f, size_t n) { if (no()) return ENOBUFS; c->has.push_back({ Bytes((const char *)f, n), kitNs / 1000000 + c->slowMs, false, 0 }); return 0; }
int qwx_card_tx_data(qwx_softc *c, const uint8_t *h, size_t hl, const uint8_t *b, size_t n)
{
	if (no()) return ENOBUFS;
	c->nth++;
	if (n > 2 && b[0] == 0x88 && b[1] == 0x8e) c->mark = h[1] & 0x40;
	c->has.push_back({ Bytes((const char *)h, hl) + Bytes((const char *)b, n), kitNs / 1000000 + c->slowData, true, c->nth });
	return 0;
}
static void upUnheard() { card.reports = qwx_softc::kYes; card.obeys = true; }
void qwx_card_tx_watch(qwx_softc *c) { c->watched = c->nth; c->told = 0; } int qwx_card_tx_watched(qwx_softc *c) { return c->told; }
static int count(qwx_softc *c, bool data) { int n = 0; for (auto &x : c->has) n += x.data == data; return n; }
int qwx_card_tx_waiting(qwx_softc *c) { return count(c, true); } int qwx_card_mgmt_waiting(qwx_softc *c) { return count(c, false); }
uint32_t qwx_card_tx_mark(qwx_softc *c) { return c->nth + 1; } int qwx_card_tx_before(qwx_softc *c, uint32_t) { return count(c, true); }
int qwx_card_tx_take_back(qwx_softc *, uint32_t, uint64_t) { return 0; } int qwx_card_tx_doubt(qwx_softc *, int) { return 0; }
int qwx_card_tx_flush(qwx_softc *) { return 0; } int qwx_card_tx_null(qwx_softc *) { return 0; }
int qwx_card_intr(qwx_softc *c) { if (c->air.empty()) return 0; while (!c->air.empty()) { auto a = c->air.front(); c->air.pop_front(); rx(a.first, a.second); } return 1; }
uint32_t qwx_card_fwver(qwx_softc *) { return 1; } int qwx_card_has_5ghz(qwx_softc *) { return 1; }
const uint8_t *qwx_card_mac(qwx_softc *) { static uint8_t m[6] = { 0, 3, 0x7f, 1, 2, 3 }; return m; } const char *qwx_card_name(qwx_softc *) { return "test"; }
void qwx_card_counts(qwx_softc *, qwx_counts *c, int) { if (c) *c = {}; }
int qwx_card_rssi(qwx_softc *) { return -50; } void qwx_card_scan_abort(qwx_softc *) {} void qwx_card_set_country(qwx_softc *, const char *) {}
void qwx_card_timeouts(qwx_softc *, uint64_t) {} uint64_t qwx_card_tx_errors(qwx_softc *) { return 0; } int qwx_card_tx_rate(qwx_softc *) { return 0; }
static uint64_t scanAt; static unsigned scanMs;
int qwx_card_scan(qwx_softc *, const uint8_t *, uint8_t, const uint8_t *, int, int) { scanAt = nowMs(); return 0; }
void qwx_card_reg_update(qwx_softc *) {} int qwx_card_switch(qwx_softc *, uint8_t) { return 0; } int qwx_card_bss(qwx_softc *, const qwx_bss_params *) { return 0; }
int qwx_card_channel_ok(qwx_softc *, uint8_t c) { return c == 36; }
uint8_t *qwx_frame_data(mbuf *m, int *len) { *len = m->len; return m->p; } void qwx_frame_free(mbuf *m) { free(m->p); delete m; }
const uint8_t *qwx_frame_iv(mbuf *) { return nullptr; } mbuf *qwx_frame_next(mbuf *m) { return m->next; } void qwx_frame_set_next(mbuf *m, mbuf *n) { m->next = n; }
void qwx_frame_note(mbuf *m, uint64_t n) { m->note = n; } uint64_t qwx_frame_noted(mbuf *m) { return m->note; }
}

static void tick()
{
	static bool busy;
	if (busy || B0->cardLock->held) return;
	busy = true;
	onAir();
	AP.tick();
	if (scanAt && nowMs() - scanAt >= scanMs) { scanAt = 0; B0->post(EV_SCAN_DONE); }
	B0->service(true);
	busy = false;
}
static void rigNetwork()
{
	Bss &s = B0->bss[0];
	memset(&s, 0, sizeof s);
	s.valid = true;
	memcpy(s.r.bssid, AP.mac, 6);
	memcpy(s.r.ssid, "net", 3); s.r.ssidLen = 3;
	s.r.channel = 36; s.r.band = kWiFiBand5GHz; s.r.rssi = -50; s.r.security = kWiFiSecWPA2PSK; s.r.beaconInterval = 100; s.r.capability = 0x11;
	Bytes r = AP.rsn() + AP.xe + AP.ies;
	memcpy(s.ies, r.data(), r.size()); s.r.iesLen = (uint16_t)r.size();
	s.seenAt = nowMs();
}
static void rigBeacon() { AP.clear(0x80, Bytes(8, 0) + B({ 100, 0, 0x11, 0 }) + AP.rsn() + AP.xe + AP.ies, kAll); }
static int rigRefuse(int k) { int was = card.refuse; card.refuse = k; return was; }
static uint64_t rigDropped() { return B0->stats.rxDropped + card.dropped; }
static void rigNew()
{
	if (!B0) {
		static IOPCIDevice pci;
		static uint8_t regs[0x200000] __attribute__((aligned(4096)));
		kitRegs = regs; kitRegsLen = sizeof regs;
		B0 = new QwxBackend(&pci, &pci, &CL);
		KIT_CHECK(B0->attach(), "attach");
		WiFiCapabilities q; B0->getCapabilities(&q);
		T(q.securities & kWiFiSecWPA3SAE, "attach() does not allow WPA3");
		kitOnSleep = tick;
		memcpy(B0->mac, "\x00\x03\x7f\x12\x34\x56", 6);
		memcpy(AP.us, B0->mac, 6); memcpy(AP.mac, "\2\0\0\0\0\1", 6);
		AP.ies = B({ 1, 8, 0x8c, 0x12, 0x98, 0x24, 0xb0, 0x48, 0x60, 0x6c });
		AP.now = nowMs;
		AP.to = [](const Bytes &f, bool dec) { card.air.push_back({ f, dec }); };
	}
	leave();
	for (int i = 0; i < 5; i++) IOSleep(1);
	card.air.clear(); card.has.clear(); card.slowMs = 0; card.refuse = 0;
	card.slowData = card.sealed = card.open = 0; card.reports = qwx_softc::kTrue; card.obeys = false;
	B0->startAnew = false; B0->events = 0;
}

/* ---- the pairwise key goes into the card once message 4 has got there ---- */
static const Bytes kIp = B({ 0xaa, 0xaa, 3, 0, 0, 0, 8, 0 }) + Bytes(60, 0x45);
static int txData()
{
	uint8_t e[74]; memcpy(e, AP.mac, 6); memcpy(e + 6, AP.us, 6); e[12] = 8; e[13] = 0; memset(e + 14, 0x45, 60);
	return B0->tx(e, sizeof e);
}
/* a frame the access point would send, held in the hand: nothing of it changes the access point */
static Bytes caught(std::function<void()> say)
{
	Bytes f; auto to = AP.to; const uint8_t n = AP.replay;
	AP.to = [&f](const Bytes &x, bool) { f = x; };
	say(); AP.to = to; AP.replay = n;
	return f;
}
static void sameKey()
{
	T(card.key && !memcmp(card.k, AP.ptk + 32, 16), "the card has another key than the access point");
	T(!card.open, "%u data frames went out in clear", card.open);
	const unsigned was = card.sealed, got = CL.data;
	T(txData() == kWiFiOK, "data is refused"); AP.carry(kIp); run(100);
	T(card.sealed == was + 1 && !card.open, "%u data frames sealed, %u in clear", card.sealed - was, card.open);
	T(CL.data == got + 1, "sealed data did not come through");
}
static void start(const char *name, bool wpa3)
{
	begin(name, false, wpa3 ? kRequired : kPlain, 0, wpa3 ? 8 : 2);
	AP.strict = true; keysIn[0] = keysIn[1] = 0;
}
/* the front end's own supplicant: answers, then gives the keys at once */
static struct anx_wpa w;
static void frontEnd()
{
	memset(&w, 0, sizeof w);
	anx_wpa_pmk_from_passphrase(w.pmk, "correct horse", (const uint8_t *)"net", 3);
	memcpy(w.spa, AP.us, 6); memset(w.snonce, 0x5a, 32);
	anx_wpa_default_ie(&w);
	const Bytes ies = AP.rsn() + AP.xe + AP.ies;
	anx_wpa_reset(&w, AP.mac, (const uint8_t *)ies.data(), ies.size());
	CL.supplicant = [](const uint8_t *p, size_t n) {
		uint8_t in[512], out[14 + 256]; size_t len = 0;
		memcpy(in, p, n);
		const int ev = anx_wpa_input(&w, in, n, out + 14, &len);
		memcpy(out, AP.mac, 6); memcpy(out + 6, AP.us, 6); out[12] = 0x88; out[13] = 0x8e;
		if (ev & ANX_WPA_EV_SEND) T(B0->tx(out, 14 + len) == kWiFiOK, "a key message is refused");
		if (ev & ANX_WPA_EV_DONE) {                             /* (as wpa_supplicant: with every message 3) */
			WiFiKey k = {}; k.pairwise = 1; k.cipher = kCipherCCMP; k.keyLen = 16; memcpy(k.key, anx_wpa_tk(&w), 16);
			T(B0->setKey(k) == kWiFiOK, "the pairwise key is refused");
		}
		if (ev & ANX_WPA_EV_INSTALL_GTK) {
			WiFiKey k = {}; k.index = (uint8_t)w.gtk_idx; k.cipher = kCipherCCMP; k.keyLen = 16; memcpy(k.key, w.gtk, 16);
			T(B0->setKey(k) == kWiFiOK, "the group key is refused");
		}
	};
}
static void keyWaits(bool wpa3)
{
	char name[80];
#define CASE(...) snprintf(name, sizeof name, __VA_ARGS__), start(name, wpa3)
	const int v = wpa3 ? 3 : 2;
	/* message 4 is long on its way: neither sealed nor waited for longer than need be */
	CASE("WPA%d, a slow card, message 4", v); card.slowData = 80;
	T(go() == kWiFiOK && took() < 1500 && AP.keyedUp && !AP.unread, "%s, %llu ms, %u sealed", kitLastLog, took(), AP.unread);
	KEYS(1, 1, "%u pairwise, %u group", keysIn[1], keysIn[0]); card.slowData = 0; run(20); sameKey(); leave();
	/* the report doesn't come, or says no although message 4 was heard: the key goes in all the same, and nobody waits for ever */
	for (int no = 0; no < 2; no++) for (unsigned lose = 0; lose < 3; lose++) {
		CASE("WPA%d, message 4 lost %u times, %s", v, lose, no ? "never acknowledged" : "never reported");
		card.reports = no ? qwx_softc::kNo : qwx_softc::kNever; AP.loseM4 = lose;
		T(go() == kWiFiOK && AP.fours == lose + 1 && !AP.unread, "%s, %u answers, %u sealed", kitLastLog, AP.fours, AP.unread);
		T(took() >= 1500 + 1000 * lose && took() < 2500 + 1000 * lose, "%llu ms", took());
		KEYS(1, 1, "%u pairwise, %u group", keysIn[1], keysIn[0]); run(20); sameKey(); leave();
	}
	/* while it waits: nothing but message 3 of our access point is taken in clear, and no data leaves */
	CASE("WPA%d, frames in clear while the key waits", v); AP.loseM4 = 1; card.slowData = 10;
	static unsigned refused, asked, seen, fours; refused = asked = seen = fours = 0;
	AP.atLost = [] {
		const Bytes three = caught([] { AP.three(); });
		Bytes f;
		AP.to(AP.bareData(kIp), false);
		f = caught([] { uint8_t k[48]; memcpy(k, AP.ptk, 48); AP.kid ^= 1; AP.eapol(0x008a, true, {}); AP.kid ^= 1; memcpy(AP.ptk, k, 48); }); AP.to(f, false);
		for (int at : { 24 + 8 + 40, 24 + 8 + 85 }) { f = three; f[(size_t)at] ^= 1; AP.to(f, false); }
		/* (one at a time: the driver holds one key message, and the last would hide the others) */
		for (int at : { 4 /* to all */, 9, 15, 21 }) { f = three; f[(size_t)at] ^= 1; AP.in((unsigned)at + 6, [f] { AP.to(f, false); }); }
		AP.to(caught([] { AP.one(); }), false);
		AP.in(50, [] { fours = AP.fours; });                    /* (message 3 comes again after a second) */
		for (unsigned ms = 5; ms < 900; ms += 50) AP.in(ms, [] {
			if (joined()) return;
			seen++; asked++; refused += txData() != kWiFiOK; });
	};
	T(go() == kWiFiOK, "%s", kitLastLog);
	T(fours == 1, "%u answers before message 3 came again", fours);
	T(seen > 10 && refused == asked, "%u of %u data frames taken before there was a key", asked - refused, asked);
	T(!CL.data, "%u data frames taken in clear", CL.data);
	T(!AP.uncalled && !AP.unread && AP.fours == 2, "%u answers nobody asked for, %u sealed, %u in all", AP.uncalled, AP.unread, AP.fours);
	card.slowData = 0; run(20); sameKey(); T(!CL.downs, "thrown out"); leave();
	/* acknowledged on the air and lost inside the access point: the key is in when it asks again, and the chip seals the answer. Marked as
	 * in clear all the same; the answer to a sealed message is marked as sealed */
	CASE("WPA%d, message 4 acknowledged and not heard", v); card.reports = qwx_softc::kYes; AP.loseM4 = 1;
	T(go() == kWiFiOK && took() < 1000, "%s, %llu ms", kitLastLog, took()); run(1200);
	T(AP.unread && !card.mark, "%u answers nobody could read, the last one marked %d", AP.unread, card.mark); leave();
	CASE("WPA%d, the mark of a group key's answer", v);
	T(go() == kWiFiOK, "%s", kitLastLog); AP.rekeyGroup(); run(300); T(AP.twos == 1 && card.mark, "%u answers, marked %d", AP.twos, card.mark); leave();
	/* it is called off meanwhile: no key goes in, none stays behind */
	CASE("WPA%d, a leave while the key waits", v); AP.loseM4 = 9;
	AP.atLost = [] { AP.atLost = nullptr; AP.in(300, [] { B0->disconnect(3); }); };
	T(go() == kWiFiErrTimeout && !joined() && took() < 1500, "%s, %llu ms", kitLastLog, took());
	KEYS(0, 0, "%u pairwise, %u group", keysIn[1], keysIn[0]); T(!B0->keyDue, "a key still waits"); run(100); clean();
	T(AP.count(0xb0) == (wpa3 ? 2 : 1), "%u authentication frames", AP.count(0xb0));
	/* it never hears one and throws us out: the join begins anew by itself, once */
	CASE("WPA%d, message 4 lost for good", v); AP.loseM4 = 4;
	T(go() == kWiFiOK && AP.threw == 1 && !CL.downs, "%s, thrown out %u times, told of %u", kitLastLog, AP.threw, CL.downs);
	KEYS(1, 1, "%u pairwise, %u group", keysIn[1], keysIn[0]); run(20); sameKey(); leave();
	/* it falls silent after message 2: four seconds are enough, the whole time for a handshake (ten) would be too long for a second try */
	CASE("WPA%d, no message 3", v); AP.silent3 = 1;
	T(go() == kWiFiOK && took() < 4500 && !CL.downs, "%s, %llu ms, told of %u ends", kitLastLog, took(), CL.downs);
	T(AP.count(0x00) == 2, "%u associations", AP.count(0x00)); run(20); sameKey(); leave();
	T(CL.downs == 1, "the end is told %u times", CL.downs);
	CASE("WPA%d, never a message 3", v); AP.silent3 = 9;
	T(go() == kWiFiErrTimeout && !joined() && took() < 9000, "%s, %llu ms", kitLastLog, took());
	T(AP.count(0x00) == 2, "%u associations", AP.count(0x00)); clean();
	AP.silent3 = 0; T(go() == kWiFiOK, "the next join: %s", kitLastLog); run(20); sameKey(); leave();
	if (wpa3) return;
	/* the front end's own supplicant gives the keys: they wait in the same way */
	for (unsigned lose = 0; lose < 3; lose++) {
		CASE("a supplicant of the front end, message 4 lost %u times", lose); frontEnd(); AP.loseM4 = lose; card.slowData = 30;
		static unsigned open; open = 0;
		CL.onLink = [](uint32_t s) { if (s == kLinkUp) open += !card.key; };
		WiFiJoinParams p = {}; memcpy(p.ssid, "net", 3); p.ssidLen = 3; p.flags = kJoinExternalSupplicant; p.security = kWiFiSecWPA2PSK;
		p.extraIEs = w.ie; p.extraIEsLen = (uint16_t)w.ie_len;
		rigNetwork(); AP.anew();
		T(B0->doJoin(p) == kWiFiOK, "%s", kitLastLog);
		for (unsigned i = 0; i < 100 && !joined(); i++) { if (AP.fours) T(txData() != kWiFiOK, "data is taken before there is a key"); run(50); }
		T(joined() && AP.fours == lose + 1 && !AP.unread && !open, "%s, %u answers, %u sealed", kitLastLog, AP.fours, AP.unread);
		KEYS(1, 1, "%u pairwise, %u group", keysIn[1], keysIn[0]); card.slowData = 0; sameKey();
		T(!B0->keyDue && !memcmp(B0->due, B0->due + 1, sizeof B0->due[0]) && !B0->due[4].keyLen, "a key stays behind"); leave();
	}
}

/* what is this card's own */
static void own()
{
	for (int k = 0; k < 2; k++) {
		begin("block ack asked for in clear", k); T(go() == kWiFiOK, "%s", kitLastLog); run(20); unsigned n = AP.count(0xd0); AP.clear(0xd0, B({ 3, 0, 9, 2, 0x10, 0, 0, 0x10, 0 })); run(100);
		T(AP.count(0xd0) == n, "answered"); lives("a block ack in clear");
	}
	/* a card that takes its time with management frames: ours at the end still goes out, before the key does */
	begin("a slow card", false); T(go() == kWiFiOK, "%s", kitLastLog); run(20);
	card.slowMs = 60; card.gone = 0; leave();
	T(!card.gone && AP.last(0xc0) && AP.last(0xc0)->open, "%u frames lost with the key", card.gone);
	/* one that never reports them does not hold us up for long */
	begin("a card that never sends it", false); T(go() == kWiFiOK, "%s", kitLastLog); run(20);
	card.slowMs = 100000; { uint64_t t = nowMs(); leave(); T(nowMs() - t < 300, "%llu ms", (unsigned long long)(nowMs() - t)); }
	/* it is told of the protection, and only then */
	begin("the card and WPA2", false, kPlain, 0, 2); T(go() == kWiFiOK && !card.pmf, "told of a protection there is not"); leave();
	/* what the card did open, looked at frame by frame. A refused one must not use up its number either: the genuine one after it counts */
	begin("believed", false); T(go() == kWiFiOK, "%s", kitLastLog); run(20);
	{ static const struct { const char *what; int at, bits; } no[] = { { "for another station", 9, 1 }, { "to everybody", 4, 1 }, { "with more to come", 1, 4 }, { "with an order bit", 1, 0x80 } };
	  for (auto &n : no) {
		Bytes f = AP.sealed(0xc0, kBye7, AP.pn + 50, true); f[n.at] ^= n.bits; uint8_t *p = (uint8_t *)&f[0]; uint32_t len = (uint32_t)f.size();
		T(!B0->believed(p, len) && B0->mgmtRxPn < AP.pn + 50, "one %s, number now %llu", n.what, (unsigned long long)B0->mgmtRxPn); }
	  Bytes f = AP.sealed(0xc0, kBye7, ++AP.pn, true); uint8_t *p = (uint8_t *)&f[0]; uint32_t len = (uint32_t)f.size();
	  B0->pmf.keyed = 0; T(!B0->believed(p, len), "one before there is a key"); B0->pmf.keyed = 1;
	  T(B0->believed(p, len) && len == 26 && p[0] == 0xc0 && p[24] == 7, "a genuine one: %u bytes left", len); }
	/* what is not robust goes out as it is, also under the key */
	{ const Bytes b(6, 0); B0->sendMgmt(0x00b0, (const uint8_t *)b.data(), 6); run(20); T(AP.last(0xb0) && !AP.last(0xb0)->marked, "an authentication frame went out protected"); }
	leave();
	/* a question the card did not take is not one without an answer */
	begin("a question not sent", false); T(go() == kWiFiOK, "%s", kitLastLog); run(20); AP.answers = false; AP.clear(0xc0, kBye7); run(20);
	{ const int asked = B0->pmf.asked; T(asked > 0 && B0->pmf.query, "it does not ask"); B0->pmf.query_sent = 0; card.refuse = -1; B0->saWork(false); card.refuse = 0;
	  T(B0->pmf.asked == asked, "%d counted, %d sent", (int)B0->pmf.asked, asked); }
	AP.answers = true; run(500); lives("the next one"); leave();
	/* the access point's own question in the middle of a scan does not make us count ours */
	begin("both ask during a scan", false); T(go() == kWiFiOK, "%s", kitLastLog); run(20); AP.answers = false; scanMs = 3000;
	AP.in(100, [] { AP.clear(0xc0, kBye7); }); AP.in(2000, [] { AP.ours(0xd0, B({ 8, 0, 7, 7 })); }); AP.in(2900, [] { AP.answers = true; });
	{ WiFiScanRequest q{}; B0->doScan(q); T(AP.count(0xd0) == 2, "%u frames in it, not one question and one answer", AP.count(0xd0)); }
	run(500); lives("after both"); leave(); scanMs = 0;
	/* a scan: the questions wait for its end, no missing answer counts meanwhile, and it isn't cut short */
	begin("a farewell in clear during a scan", false); T(go() == kWiFiOK, "%s", kitLastLog); run(20);
	AP.answers = false; scanMs = 3000;
	AP.in(100, [] { AP.clear(0xc0, kBye7); }); AP.in(1500, [] { AP.answers = true; });
	{ WiFiScanRequest q{}; uint64_t t = nowMs(); int r = B0->doScan(q); t = nowMs() - t;
	  T(r == kWiFiOK && t >= 3000 && t < 7000, "%d after %llu ms", r, (unsigned long long)t); T(AP.count(0xd0) == 1, "%u questions during it", AP.count(0xd0)); }
	run(500); T(AP.count(0xd0) >= 2, "it is not asked again"); lives("after the scan");
	/* a question of the access point is answered during one */
	{ unsigned n = AP.count(0xd0); AP.in(100, [] { AP.ours(0xd0, B({ 8, 0, 7, 7 })); }); WiFiScanRequest q{}; B0->doScan(q);
	  T(AP.count(0xd0) == n + 1 && AP.last(0xd0)->open && AP.last(0xd0)->body == B({ 8, 1, 7, 7 }), "its question during a scan: %u answers", AP.count(0xd0) - n); }
	leave(); scanMs = 0;
	/* a failed card ends the protection too, and with it what was left to say */
	begin("after the link", false); T(go() == kWiFiOK, "%s", kitLastLog); run(20); AP.clear(0xc0, kBye7); IOSleep(1); IOSleep(1); leave();
	T(!B0->pmf.on && !B0->sa.ask && !B0->sa.reply, "protection stays on after the link");
	T(!memmem(B0, sizeof *B0, AP.igtk[0], 16), "the key for all is still in memory");
}

/* a driver that turns in circles while the clock stands still: counted in the time of the processor, so that a busy PC is no failure */
static void circles(int) { printf("FAIL %s: turns in circles, 300 s of the processor\n", what); fflush(stdout); _exit(1); }
static unsigned long long lifeQuiet() { return B0->apLife ? nowMs() - B0->apLife : ~0ull; }
static void lifeMiss() { qwx_glue_beacon_miss(B0); }
#define LIFE_ASKS 3
#define LIFE_DEAD 6900, 7100
#define LIFE_DIED 5800, 7100
#define LIFE_CHIP_NUMBERS
#include "life_cases.h"
/* frames whose numbers the chip leaves to us, and a network without keys */
static void ownLife()
{
	quietLink("the numbers are ours to check", kPlain, 2, false);
	const uint8_t to[6] = { 255, 255, 255, 255, 255, 255 };
	auto in = [](int pn, int key, const uint8_t *dst) {
		const Bytes f = sealedData(pn, dst, key), w = f.substr(0, 24) + f.substr(32, f.size() - 40);
		B0->apLife = 0; B0->handleData((const uint8_t *)w.data(), (uint32_t)w.size(), kRxiHwDecrypted, (const uint8_t *)f.data() + 24); return B0->apLife != 0; };
	T(in(500, 0, nullptr), "a genuine frame does not count"); T(!in(500, 0, nullptr), "a replay counts"); T(!in(501, 1, nullptr), "one under a group key counts");
	T(!in(1 << 14, 1 + (int)AP.kid, to), "one to everybody counts");
	const Bytes c = AP.frame(0x08, B({ 0xaa, 0xaa, 3, 0, 0, 0, 8, 0 }) + Bytes(60, 5), nullptr, 2), g = AP.frame(0x08, B({ 0xaa, 0xaa, 3, 0, 0, 0, 8, 0 }) + Bytes(60, 5), to, 2);
	auto clear = [](const Bytes &f) { B0->apLife = 0; B0->handleData((const uint8_t *)f.data(), (uint32_t)f.size(), 0, nullptr); return B0->apLife != 0; };
	T(!clear(c), "one in clear counts");
	T(!clearThird(&B0->clear4, clear), "a message 3 in clear counts");
	B0->keysSet = false; T(!clear(c), "with the keys not in yet: one in clear counts"); T(!clearThird(&B0->clear4, clear), "with the keys not in yet: a message 3 in clear counts");
	B0->openNet = true; T(clear(c), "without keys: ours does not count"); T(!clear(g), "without keys: one to everybody counts"); B0->openNet = false; B0->keysSet = true;
	B0->apAskAt = B0->apLife = 1; leave(); T(!B0->apAskAt && !B0->apLife, "left over from the link before"); run(20);
}

int main()
{
	{ const struct itimerval t = { { 0, 0 }, { 300, 0 } }; signal(SIGVTALRM, circles); setitimer(ITIMER_VIRTUAL, &t, nullptr); }
	kitQuiet = !getenv("LOUD");
	if (getenv("BTM")) { allMoveAsks(); printf(bad ? "test_wpa3_qwx, 802.11v: %d FAILED\n" : "test_wpa3_qwx, 802.11v: ok\n", bad); fflush(stdout); _exit(bad != 0); }
	keyWaits(false); keyWaits(true);
	if (!getenv("KEYS_ONLY")) allWpa3(), own(), allLife(), ownLife(), allMoveAsks();
	printf(bad ? "test_wpa3_qwx: %d FAILED\n" : "test_wpa3_qwx: ok\n", bad);
	fflush(stdout); _exit(bad != 0);
}
