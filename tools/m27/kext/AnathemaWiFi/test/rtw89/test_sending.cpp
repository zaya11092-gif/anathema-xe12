/*
 * The pairwise key changes, and the link ends, while macOS sends without a pause (host test): Rtw89Backend.cpp on kit.h, rtw89_sta.c
 * and Realtek's code below it, and a card that looks at every frame when it sends it (sending_card.c).
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#include "../host/kit.h"
#define anx_wpa_input testWpaInput                      /* the handshake says what the test wants */
#define anx_wpa_wants_snonce testWpaWants
#ifndef REALTEK                                         /* (test_secrets.cpp takes this file in, and needs the real ones) */
#define anx_wpa_default_ie testWpaIe
#define anx_wpa_reset testWpaReset
#define anx_wpa_pmk_from_passphrase testWpaPmk
#endif
#include "../../src/rtw89/Rtw89Backend.cpp"
#ifdef CARD_8852A
enum { DEVICE = 0x8852 };
#else
enum { DEVICE = 0xc852 };
#endif
#include <pthread.h>
#include <unistd.h>
#ifdef OLD_DRIVER                                       /* a driver from before send(): shows what this test finds in it */
#define SEND tx
#else
#define SEND send
#endif

extern "C" {
extern struct card_counts { unsigned long data, clear, keyless, eapol, bye, early, lost, back, thrown, orphans, open; } card_seen;
extern unsigned card_asked, card_answers, card_changes, card_soon;
extern void (*card_on_mgmt)(void), card_pull(bool out), card_ones(void (*fatal)(void)), (*card_answer)(const uint8_t *f, unsigned len);
extern int card_lose, card_dumb, card_stuck, card_has_key, card_slow;
int card_scanning(void); uint64_t rtw_os_now_ns(void); void host_settle(void); extern void (*host_on_worker_sleep)(void); int card_begin(void); int card_associate(uint8_t bssid[6]); void card_time(unsigned); unsigned card_keeps(void); unsigned card_waiting(void); unsigned card_unreported(void); void card_anew(void);
void card_second(void); unsigned card_limit(unsigned set); bool card_given_up(void); extern uint64_t (*host_clock)(void); void card_on_sleep(void (*)(void)); void card_commands(unsigned);
extern void (*card_data)(const uint8_t *eth, unsigned len); void card_hold(bool);
void card_airs(const uint8_t *to, const uint8_t *from, const uint8_t *net, unsigned qos, bool sealed, unsigned pn, const uint8_t *body, unsigned n);
void card_numbers(const void **key, unsigned long long *ours, unsigned long long *its, bool set);
bool anx_fw_get(const char *, const uint8_t **, size_t *) { return false; }
bool anx_fw_need(const char *const *, unsigned) { return true; }
}
void rtw_xnu_reserve() {} void rtw_xnu_detach() {} void rtw_xnu_kick() {} void rtw_xnu_run(bool) {}
bool rtw_xnu_attach(IOPCIDevice *, void (*)(void *), void *, IOUSBHostInterface *) { return true; }
void rtw_xnu_counts(struct rtw_xnu_counts *c) { memset(c, 0, sizeof *c); }

static int bad, wpaSays;
static uint8_t groupNumber = 1;
static bool keyData;                     /* the answer is no message 4: it has key data */
int testWpaInput(struct anx_wpa *w, const uint8_t *in, size_t len, uint8_t *out, size_t *n)
{
	if (wpaSays & ANX_WPA_EV_INSTALL_PTK)
		for (unsigned i = 0; i < 16; i++) w->ptk[32 + i] = (uint8_t)rand();
	if (wpaSays & ANX_WPA_EV_INSTALL_GTK) {
		w->gtk_idx = groupNumber; w->gtk_len = 16;
		for (unsigned i = 0; i < 16; i++) w->gtk[i] = (uint8_t)rand();
	}
	memset(out, 0x11, 99); *n = 99;
	static const uint8_t head[7] = { 2, 3, 0, 95, 2, 0x03, 0x0a };    /* message 4: only that may leave in clear once the keys are set */
	memcpy(out, head, 7); out[97] = 0; out[98] = keyData;
	if (len >= 17) memcpy(out + 9, in + 9, 8);
	return wpaSays;
}
int testWpaWants(const struct anx_wpa *, const uint8_t *, size_t) { return 0; }
#ifndef REALTEK
/* (no join of this test comes as far as these) */
void testWpaIe(struct anx_wpa *) {}
void testWpaReset(struct anx_wpa *, const uint8_t *, const uint8_t *, size_t) {}
int testWpaPmk(uint8_t *, const char *, const uint8_t *, size_t) { return -1; }
#endif

struct Client : WiFiBackendClient {
	unsigned fatal = 0, space = 0;
	void wifiScanResult(const WiFiScanResult &) override {}
	void wifiScanDone(int) override {}
	unsigned downs = 0; int why = 0; void (*onDown)() = nullptr;
	void wifiLinkChanged(uint32_t s, int r) override { if (s == kLinkDown) { downs++; why = r; if (onDown) onDown(); } }
	void wifiRxPacket(const uint8_t *, size_t) override {}
	void wifiTxSpace() override { space++; }
	void wifiFatalError(int) override { fatal++; }
} cl;
static Rtw89Backend *b;
static bool load = true;
static unsigned long offered;
static unsigned per = 40, every = 1; static uint64_t due;       /* the card sends PER frames every EVERY ms */

/* the driver's threads: raced with while the keys change, waited for where frames and milliseconds are counted, or a busy PC decides */
static bool settled = true;

/* the card's time: the backend's sleeps and those of Realtek's code below it */
static uint64_t cardMs() { return rtw_os_now_ns() / 1000000; }

static void offer(unsigned n)
{
	static const uint8_t e[100] = { 2, 9, 9, 9, 9, 9, 0, 0xe0, 0x4c, 0x12, 0x34, 0x56, 8, 0, 0x45 };
	for (; load && n; n--) if (b->SEND(e, sizeof e) != kWiFiOK) break; else offered++;
}
/* A slow card sends each frame that was due since its last turn. Its time passes in the sleeps of the driver's threads too: were it to stand
 * still in those, a burst would follow, and the driver would measure a fast link */
static void slowCard()
{
	static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;
	pthread_mutex_lock(&one);
	unsigned n = 0;
	if (every <= 1 || !card_keeps()) due = cardMs() + every;
	for (; cardMs() >= due; due += every) n += per;
	if (n) card_time(n);
	pthread_mutex_unlock(&one);
}
static void tick()                                      /* somebody sleeps: macOS sends, the card sends */
{
	static bool busy;
	if (busy) return;
	busy = true;
	offer(30);
	if (!b->pushLock->held) b->service();
	if (settled) host_settle(); else usleep(30);    /* the driver's own threads */
	slowCard();
	card_time(every > 1 ? 0 : per);
	offer(30);
	busy = false;
}
#define T(c, ...) do { if (!(c)) { bad++; printf("FAIL: "); printf(__VA_ARGS__); putchar('\n'); } } while (0)

static void fill() { for (int i = 0; i < 6; i++) { offer(128); if (!b->pushLock->held) b->service(); if (settled) host_settle(); else usleep(30); } }
static int key(uint8_t n)
{
	WiFiKey k = {}; k.pairwise = 1; k.cipher = kCipherCCMP; k.keyLen = 16; k.key[0] = n; k.key[1] = (uint8_t)rand(); k.key[2] = (uint8_t)rand();
	return b->setKey(k);
}
static void joined(bool keyed = true)
{
	load = false;
	card_anew();
#ifndef OLD_DRIVER
	b->startAnew = false;
#endif
	b->events = 0; b->up = true;
	bzero(b->inUse, sizeof b->inUse);
	int r = card_associate(b->cur->r.bssid);
	T(!r, "association: %d", r);
	b->setLink(kLinkAssociating, 0); b->setLink(kLinkKeying, 0);
	load = true;
	unsigned long was = offered; fill();
	T(offered == was, "data taken before the key");
	if (!keyed) return;
	r = key(1);
	T(!r && b->linkState == kLinkUp, "first key: %d", r);
}
static bool clean(const char *what)
{
	bool ok = !card_seen.clear && !card_seen.keyless;
	T(!card_seen.early, "%s: %lu new keys before the card had finished with the old one", what, card_seen.early);
	T(ok, "%s: %lu frames of the wrong kind, %lu at the wrong moment, of %lu", what, card_seen.clear, card_seen.keyless, card_seen.data);
	memset(&card_seen, 0, sizeof card_seen);
	return ok;
}
/* the driver is stopped, or the card pulled out, in the middle of the question: that ends within a second, and the order is still there */
static void cut(bool gone)
{
	static int step; static bool pulled;
	if (b->linkState != kLinkDown) b->doDisconnect(3, true);
	joined();
	load = false; while (card_keeps()) IOSleep(1);
	step = 0; pulled = gone; card_asked = card_answers = 0;
	uint64_t t0 = kitNs;
	card_on_mgmt = [] { if (++step == 2) { if (pulled) card_pull(true); b->post(pulled ? EV_FW_ERROR : EV_QUIT); } };
	b->checkAp();
	card_on_mgmt = NULL;
	T(step >= 2 && kitNs - t0 <= 1100000000ull, "%s in the middle of the question: %d asked, %llu ms", gone ? "pulled out" : "stopped", step, (unsigned long long)(kitNs - t0) / 1000000);
	T(b->events & (gone ? EV_FW_ERROR : EV_QUIT), "the order got lost in the question");
	b->events = 0;
}
/* the queue as long as it can get, and frames in the card: the last new key lets go of it in its own time */
static unsigned fillCard()
{
	unsigned kept = 0;
	load = true;
	for (int i = 0; i < 500 && kept <= 40; i++) { card_limit(1024); offer(300); b->service(); IOSleep(1); kept = card_keeps() + card_unreported(); }
	load = false;
	return kept;
}
/* macOS leaves after message 1 and asks for the next network at once: that join is taken, the link before it is no news by then, and the next one
 * begins within a second. (The join meant here is one the backend refuses as soon as it begins, which ends the test) */
static uint64_t leftAt, begunAt; static int nextJoin;
static void leaves()
{
	tick();
	if (leftAt && kitNs - leftAt > 300000000000ull) b->quitting = true;      /* (nothing begins any more: a fault) */
	if (leftAt || (b->events & EV_EAPOL)) return;           /* (message 1 is not read yet) */
	leftAt = kitNs;
	b->disconnect(8);
	WiFiJoinParams p = {}; p.ssidLen = 1; p.ssid[0] = 'n'; p.security = 0x7f;
	nextJoin = b->join(p);
	cl.downs = 0;
	cl.onDown = [] { begunAt = kitNs; b->quitting = true; };
}
static void leavesInHandshake()
{
	joined(false);
	load = false; leftAt = begunAt = 0; nextJoin = -1; b->quitting = false;
	wpaSays = ANX_WPA_EV_SEND; b->eapolLen = 99; b->events = EV_EAPOL;
	auto was = kitOnSleep; kitOnSleep = leaves;
	unsigned long bye = card_seen.bye;
	int r = b->shake();
	uint64_t t = kitNs - leftAt;
	T(leftAt && r == kWiFiErrTimeout && t < 1000000000ull, "left after message 1: the handshake went on for %llu ms (%d)", (unsigned long long)t / 1000000, r);
	T(nextJoin == kWiFiOK, "the join behind a leave was refused: %d", nextJoin);
	T(b->linkState == kLinkDown && !cl.downs, "the end of the old link was told as the new join's (%u)", cl.downs);
	if (nextJoin == kWiFiOK) b->ctlLoop();
	T(begunAt && begunAt - leftAt < 1000000000ull && cl.downs == 1 && cl.why == kWiFiErrUnsupported, "the next join did not begin within 1 s (%u, %d)", cl.downs, cl.why);
	T(card_seen.bye == bye + 1, "%lu goodbyes to the access point", card_seen.bye - bye);
	uint64_t next = begunAt - leftAt;
	/* the same with the link up and the driver's thread not awake yet */
	cl.onDown = nullptr; b->quitting = false; b->ctlBusy = false;
	joined(); load = false; b->events = 0; bye = card_seen.bye;
	kitOnSleep = tick; while (card_keeps()) IOSleep(1);
	kitOnSleep = leaves; leftAt = 0; b->events = 0;
	leaves(); b->ctlLoop();
	T(nextJoin == kWiFiOK && cl.downs == 1 && cl.why == kWiFiErrUnsupported && card_seen.bye == bye + 1, "leave and join with the link up: %d, %u, %d, %lu goodbyes", nextJoin, cl.downs, cl.why, card_seen.bye - bye);
	/* and while the join before still looks for its network: that it was not found is no news either */
	cl.onDown = nullptr; b->quitting = false; b->ctlBusy = false; leftAt = 0; b->events = 0;
	WiFiJoinParams p = {}; p.ssidLen = 1; p.ssid[0] = 'x'; p.channel = 36;
	T(b->join(p) == kWiFiOK, "join");
	b->ctlLoop();
	T(nextJoin == kWiFiOK && cl.downs == 1 && cl.why == kWiFiErrUnsupported, "leave and join while the first one looks for its network: %d, %u, %d", nextJoin, cl.downs, cl.why);
	cl.onDown = nullptr; b->quitting = false; b->ctlBusy = false; kitOnSleep = was; b->events = 0;
	memset(&card_seen, 0, sizeof card_seen);
	printf("left after message 1: over after %llu ms, the next join began after %llu ms\n", (unsigned long long)t / 1000000, (unsigned long long)next / 1000000);
}

/* Our message 4 got lost: the access point has not put the key in and repeats message 3 in clear. That is answered, in clear as the first time,
 * with the keys and their packet numbers as they were. Nothing else in clear gets through, and this neither once the access point has used the key */
static unsigned dataSeen;
static void message4Lost()
{
	static const uint8_t me[6] = { 0, 0xe0, 0x4c, 0x12, 0x34, 0x56 }, other[6] = { 2, 9, 9, 9, 9, 9 }, all[6] = { 255, 255, 255, 255, 255, 255 };
	uint8_t ap[6], m3[8 + 99 + 40] = { 0xaa, 0xaa, 3, 0, 0, 0, 0x88, 0x8e, 2, 3, 0, 135, 2, 0x13, 0xca, 0, 16 }, x[sizeof m3];
	const void *k0, *k; unsigned long long ours, its = 77, o, i;
	unsigned seen = 0;
	joined(false);
	WiFiKey first = {}; first.pairwise = 1; first.cipher = kCipherCCMP; first.keyLen = 16; first.key[0] = 0x31;
	T(b->setKey(first) == kWiFiOK && b->linkState == kLinkUp, "first key");
	load = false; while (card_keeps()) IOSleep(1);
	memcpy(ap, b->cur->r.bssid, 6);
	card_numbers(&k0, &ours, &its, true);
	card_data = [](const uint8_t *eth, unsigned n) { dataSeen++; b->handleData(eth, n); };
	wpaSays = ANX_WPA_EV_SEND | ANX_WPA_EV_DONE;
	auto came = [&] { bool e = dataSeen != seen; seen = dataSeen; if (b->events & EV_EAPOL) { b->events = 0; b->rekey(); } return e; };
	auto sent = [&](unsigned long n, unsigned long open, const char *what) {
		for (int j = 0; j < 50 && card_keeps(); j++) IOSleep(1);
		T(card_seen.eapol == n && card_seen.open == open, "%s: %lu answers, %lu of them in clear", what, card_seen.eapol, card_seen.open);
		card_seen.eapol = card_seen.open = 0;
	};
	memset(&card_seen, 0, sizeof card_seen);
	for (int j = 0; j < 3; j++) {
		card_airs(me, ap, ap, 7, false, 0, m3, sizeof m3);
		T(came(), "message 3, repeated in clear (%d), is dropped", j + 1);
		sent(1, 1, "message 3 repeated in clear");
	}
	wpaSays = ANX_WPA_EV_BAD_MIC;                           /* a stranger's: handed on, for only its MIC tells, and not answered */
	card_airs(me, ap, ap, 7, false, 0, m3, sizeof m3); came();
	sent(0, 0, "message 3 with a wrong MIC");
	T(b->linkState == kLinkUp, "a stranger's message 3 ends the link");
	if (b->linkState != kLinkUp) return;
	wpaSays = ANX_WPA_EV_SEND | ANX_WPA_EV_DONE;
	card_hold(true);                                        /* the answer waits for the end of a scan */
	card_airs(me, ap, ap, 7, false, 0, m3, sizeof m3); came();
	card_hold(false); sent(1, 1, "the answer behind a scan");
	T(b->setKey(first) == kWiFiOK, "the key once more");    /* macOS's own handshake puts it in again */
	card_numbers(&k, &o, &i, false);
	T(k == k0 && o == ours && i == 77, "the key was put in again: packet numbers %llu (was %llu), %llu (was 77)", o, ours, i);
	keyData = true;
	card_airs(me, ap, ap, 7, false, 0, m3, sizeof m3); came(); sent(1, 0, "an answer that is not message 4");
	keyData = false;
	auto refused = [&](const char *what, const uint8_t *to, const uint8_t *from, const uint8_t *net, unsigned qos, const uint8_t *body, unsigned n) {
		card_airs(to, from, net, qos, false, 0, body, n);
		T(!came(), "in clear, and let through: %s", what);
		sent(0, 0, what);
	};
	refused("a key message from another sender", me, other, ap, 7, m3, sizeof m3);
	refused("one from another network", me, ap, other, 7, m3, sizeof m3);
	refused("one to all", all, ap, ap, 7, m3, sizeof m3);
	refused("one in an A-MSDU", me, ap, ap, 0x87, m3, sizeof m3);
	refused("a short one", me, ap, ap, 7, m3, 8 + 98);
	memcpy(x, m3, sizeof x); x[6] = 8; x[7] = 0;
	refused("a data frame", me, ap, ap, 0, x, sizeof x);
	memcpy(x, m3, sizeof x); x[13] = 0; x[14] = 0x8a;
	refused("message 1", me, ap, ap, 7, x, sizeof x);
	memcpy(x, m3, sizeof x); x[9] = 0;
	refused("EAP", me, ap, ap, 7, x, sizeof x);
	card_airs(me, ap, ap, 7, false, 0, m3, sizeof m3); seen = dataSeen; b->events = 0;     /* (this one is not answered) */
	card_airs(me, ap, ap, 7, true, 78, m3, sizeof m3);
	T(came(), "message 3 under the key is dropped"); sent(1, 0, "message 3 under the key");
	refused("message 3 when the access point has used the key", me, ap, ap, 7, m3, sizeof m3);
	b->doDisconnect(3, false); IOSleep(1);
	joined(); load = false; while (card_keeps()) IOSleep(1);
	memset(&card_seen, 0, sizeof card_seen);
	card_airs(me, ap, ap, 7, false, 0, m3, sizeof m3);
	T(came(), "message 3 again, on the next link, is dropped"); sent(1, 1, "the next link");
	b->doDisconnect(3, false); IOSleep(1); b->events = 0;
	memset(&card_seen, 0, sizeof card_seen);
	puts("message 4 lost: looked at");
}

/* The card reports an error that only a full reset cures. That takes the driver's list of keys away first, and stops the card after that, with
 * sleeps in between: macOS goes on sending in them, an answer to a new handshake may come too, and the card still sends */
extern "C" { void card_error(uint32_t err); bool card_between(void); void card_other_thread(void); extern void (*card_sent)(const uint8_t *f, unsigned len, bool enc); int rtw_sta_tx(const uint8_t *eth, size_t len); }
static unsigned between, bareData, bareEapol, sentBetween;
static void looks(const uint8_t *f, unsigned len, bool enc)     /* (the card's lock is held) */
{
	if ((f[0] & 0x0c) != 8 || !(f[1] & 0x40)) return;
	sentBetween++;
	if (enc) return;
	bool eapol = false;
	for (unsigned i = 24; i + 8 <= len && i <= 34; i += 2) eapol |= f[i] == 0xaa && f[i + 6] == 0x88 && f[i + 7] == 0x8e;
	(eapol ? bareEapol : bareData)++;
}
static void resetSleeps()
{
	static const uint8_t d[100] = { 2, 9, 9, 9, 9, 9, 0, 0xe0, 0x4c, 0x12, 0x34, 0x56, 8, 0, 0x45 }, e[113] = { 2, 0, 0, 0, 0, 1, 0, 0xe0, 0x4c, 0x12, 0x34, 0x56, 0x88, 0x8e, 2, 3, 0, 95, 2, 0x13, 0x02 };
	if (!card_between()) return;
	between++;
	for (int i = 0; i < 8; i++) rtw_sta_tx(d, sizeof d);
	rtw_sta_tx(e, sizeof e);
	if (getenv("OTHER_THREAD")) card_other_thread();
	usleep(300);                                            /* (whoever else could send gets the time to) */
	card_time(40);
}
static int resets(uint32_t err)
{
	joined(); fill();
	card_sent = looks; sentBetween = bareData = bareEapol = 0;
	host_on_worker_sleep = resetSleeps;
	card_error(err);
	for (int i = 0; i < 20000 && !card_given_up(); i++) { rtw_os_now_ns(); usleep(100); if (i % 10 == 0) IOSleep(1); }
	T(card_given_up(), "the reset never ended");
	card_time(~0u);
	printf("reset %x: %u sleeps between the keys and the end, %u sent under a key or meant to be, bare: %u data, %u EAPOL\n", err, between, sentBetween, bareData, bareEapol);
	T(between, "nothing to see: no sleep in between");
	T(!bareData && !bareEapol, "%u data and %u EAPOL frames without their key", bareData, bareEapol);
	return bad;
}
static void newKey() { wpaSays = ANX_WPA_EV_SEND | ANX_WPA_EV_INSTALL_PTK | ANX_WPA_EV_DONE; b->eapolLen = 99; b->rekey(); }

/* The access point uses a new group key as soon as it has our answer: that leaves once the card has said that the key is in, and it leaves
 * all the same when the card refuses the key or never says anything. (200 ms of a change: this card never calls its queues
 * empty, and Realtek's code waits that long for it before an old key goes) */
static void groupKeys()
{
	joined(); load = false; while (card_keeps()) IOSleep(1);
	auto change = [&](const char *what, unsigned most) {
		card_changes = card_soon = 0; memset(&card_seen, 0, sizeof card_seen);
		wpaSays = ANX_WPA_EV_SEND | ANX_WPA_EV_INSTALL_GTK; b->eapolLen = 99;
		uint64_t t = cardMs(); b->rekey(); t = cardMs() - t;
		for (int j = 0; j < 50 && (card_keeps() || !card_seen.eapol); j++) IOSleep(1);
		T(card_seen.eapol == 1, "%s: %lu answers", what, card_seen.eapol);
		T(t <= most, "%s: %llu ms until the answer", what, (unsigned long long)t);
		T(b->linkState == kLinkUp, "%s: the link ended", what);
		return card_soon;
	};
	for (int i = 0; i < 40; i++) {
		groupNumber = (uint8_t)(1 + (i & 1)); card_slow = i % 4 * 5;
		T(!change("a new group key", 300), "the answer to group key %d left before the card had the key", i);
		IOSleep(20);
	}
	card_slow = 0; groupNumber = 5; change("a group key that is refused", 100);
	groupNumber = 3; card_slow = 5000; change("a group key the card says nothing about", 1200);
	card_slow = 0; b->doDisconnect(3, false); IOSleep(1); b->events = 0;
	memset(&card_seen, 0, sizeof card_seen); groupNumber = 1;
	puts("group keys: looked at");
}

int main()
{
	kitQuiet = !getenv("LOUD");
	if (!card_begin()) { puts("test_sending: not run (RTW89_FW not set)"); return 0; }
	IOPCIDevice pci;
	b = new Rtw89Backend(&pci, &cl, rtw89_card_find(DEVICE));
	KIT_CHECK(b->attach(), "attach");
	kitOnSleep = tick; card_on_sleep(tick); host_on_worker_sleep = slowCard; host_clock = [] { return kitNs; };
	memcpy(b->mac, "\x00\xe0\x4c\x12\x34\x56", 6);
	if (getenv("RESET")) { resets((uint32_t)strtoul(getenv("RESET"), nullptr, 0)); printf("%d FAILED\n", bad); fflush(stdout); _exit(bad != 0); }
	leavesInHandshake();
	message4Lost();
	groupKeys();
	if (getenv("MESSAGE4")) { printf("%d FAILED\n", bad); fflush(stdout); _exit(bad != 0); }
	joined();

	settled = false;
	uint64_t longest = 0;
	int n = getenv("KEYS") ? atoi(getenv("KEYS")) : 1000;
	for (int i = 0; i < n && b->linkState == kLinkUp; i++) {
		fill();
		card_slow = i % 4 * 5; card_commands((unsigned)rand() % 256);
		uint64_t t = kitNs; newKey(); t = kitNs - t;
		if (t > longest) longest = t;
		IOSleep(1);
	}
	T(b->linkState == kLinkUp, "the link did not live through the new keys");
	while (card_keeps()) { load = false; IOSleep(1); }
	load = true;
	T(card_seen.eapol == (unsigned long)n, "%lu of %d answers sent", card_seen.eapol, n);
	T(card_seen.data > 100ul * (unsigned)n, "only %lu frames sent", card_seen.data);
	T(longest < 1000000000ull, "%llu ms for a new key", (unsigned long long)longest / 1000000);
	printf("%d new keys: %lu frames looked at, %llu ms at most for one\n", n, card_seen.data, (unsigned long long)longest / 1000000);
	clean("new keys");
	unsigned long was = offered; IOSleep(1); IOSleep(1);
	T(offered > was, "nothing goes on after a new key");

	for (int i = 0; i < 200; i++) { fill(); T(key((uint8_t)i) == kWiFiOK, "setKey"); IOSleep(1); }
	clean("200 new keys by setKey()");

	settled = true;
	{       /* a new group key: sending goes on */
		uint8_t g[16] = { 7 }, rsc[6] = {};
		load = false; for (int i = 0; i < 20000 && card_waiting(); i++) IOSleep(1);	/* the raced keys leave as many waiting in the driver as the PC was busy, up to thousands */
		T(!card_waiting(), "%u frames wait for ever", card_waiting());
		load = true; fill();
		T(b->installKey(false, 1, g, 16, rsc) == kWiFiOK, "group key"); for (int i = 0; i < 10; i++) IOSleep(1);	/* what there is still room for does not count */
		was = offered; for (int i = 0; i < 40 && offered == was; i++) IOSleep(1);   /* (512 frames wait) */
		T(offered > was, "a new group key holds sending");
		clean("a new group key");
	}
	for (int i = 0; i < 200; i++) {
		fill();
		b->doDisconnect(3, i & 1);
		for (int j = 0; j < 5; j++) IOSleep(1);
		T(b->SEND("\2\0\0\0\0\1\2\0\0\0\0\2\x08\0 ", 15) != kWiFiOK, "a frame taken after leaving");
		T(!(b->events & EV_FW_ERROR), "a card that sent all is started anew");
		joined();
	}
	T(card_seen.bye >= 100, "%lu farewells of 100", card_seen.bye);
	clean("leaving 200 times");
	/* the card answers commands but keeps its frames, and sends them later all the same */
	fill(); card_stuck = 1;
	b->doDisconnect(3, false);
	card_stuck = 0; for (int j = 0; j < 100; j++) IOSleep(1);
	clean("leaving a card that keeps its frames");
	T(b->events & EV_FW_ERROR, "a card that keeps its frames is not started anew");
	joined();
	fill(); card_stuck = 1;
	newKey();
	card_stuck = 0; for (int j = 0; j < 100; j++) IOSleep(1);
	clean("a new key for a card that keeps its frames");
	T(b->linkState == kLinkDown, "still up after a key that could not be changed");
	/* reports that get lost, and a slow link */
	struct { const char *what; int lose, dumb; unsigned per, every; bool stays, thrown; uint64_t most; } odd[] = {
		{ "the last report lost", -1, 0, 40, 1, true, false, 700 },
		{ "one report in ten lost", 10, 0, 40, 1, true, false, 700 },
		{ "all reports lost", 1, 0, 40, 1, true, false, 700 },
		{ "one in ten lost, no word from the card", 10, 1, 40, 1, false, false, 1700 },
		{ "a full queue, 3 ms a frame", 0, 0, 1, 3, true, false, 3300 },
		{ "a full queue, 30 ms a frame", 0, 0, 1, 30, true, true, 2700 },
	};
	for (auto &o : odd) {
		joined();
		load = false; while (card_keeps()) IOSleep(1);
		memset(&card_seen, 0, sizeof card_seen);
		card_lose = o.lose; card_dumb = o.dumb; per = o.per; every = o.every;
		uint64_t longest = 0;
		for (int i = 0; i < 10 && b->linkState == kLinkUp; i++) {
			fillCard();
			uint64_t t = nowMs(); newKey(); t = nowMs() - t;
			if (t > longest) longest = t;
		}
		T(o.stays == (b->linkState == kLinkUp), "%s: the link %s", o.what, o.stays ? "went" : "stays up without proof");
		T(longest <= o.most, "%s: %llu ms for a new key", o.what, (unsigned long long)longest);
		T((card_seen.thrown != 0) == o.thrown || !o.stays, "%s: %lu frames thrown away", o.what, card_seen.thrown);
		T(!card_seen.orphans || !o.stays, "%s: %lu frames in the card while its key changed", o.what, card_seen.orphans);
		printf("%s: %llu ms at most for a new key, %lu lost, %lu taken back, %lu thrown away\n", o.what, (unsigned long long)longest, card_seen.lost, card_seen.back, card_seen.thrown);
		clean(o.what);
		if (!o.stays) { per = 40; every = 1; continue; }
		unsigned kept = fillCard();
		T(kept > 40, "%s: only %u frames in the card on leaving", o.what, kept);
		uint64_t t = cardMs(); b->doDisconnect(3, false); t = cardMs() - t;
		T(!(b->events & EV_FW_ERROR), "%s: leaving starts the card anew", o.what);
		printf("    leaving %llu ms\n", (unsigned long long)t);
		clean(o.what); per = 40; every = 1;
	}
	{       /* no report at all for a while, no new key: macOS sends until the rings are full, and then goes on */
		joined();
		card_lose = 1; load = true;
		for (int i = 0; i < 300; i++) IOSleep(1);
		unsigned long full = card_seen.data;
		for (int i = 0; i < 300; i++) IOSleep(1);
		T(card_seen.data == full, "the rings never got full");
		card_lose = 0;
		int s = 0;
		for (; s < 8 && card_seen.data == full; s++) { for (int i = 0; i < 1000; i++) IOSleep(1); card_second(); IOSleep(1); IOSleep(1); }
		T(card_seen.data > full && s <= 4, "nothing goes any more after reports were lost, %d s", s);
		T(b->linkState == kLinkUp && !(b->events & EV_FW_ERROR), "lost reports end the link");
		printf("rings full of lost reports: sending goes on after %d s\n", s);
		clean("rings full of lost reports");
		/* a card that keeps its frames: thrown away after ten seconds */
		fill(); card_stuck = 1;
		for (s = 0; s < 20 && !card_given_up(); s++) { for (int i = 0; i < 1000; i++) IOSleep(1); card_second(); }
		T(s >= 10 && s <= 15, "a card that sends nothing: %d s", s);
	}
	{       /* more at once than the card may have, and then macOS has nothing more: no later frame pushes them along */
		joined();
		load = false; while (card_keeps()) IOSleep(1);
		unsigned long all = 0; unsigned ms = 0;
		for (int i = 0; i < 10; i++) {
			memset(&card_seen, 0, sizeof card_seen);
			card_limit(32); was = offered;
			load = true; offer(300); load = false; b->service();
			all = offered - was;
			for (ms = 0; ms < 200 && card_seen.data < all; ms++) IOSleep(1);
			if (card_seen.data != all) break;
		}
		T(all > 100 && card_seen.data == all, "of %lu frames handed over at once %lu are sent after %u ms", all, card_seen.data, ms);
		clean("many at once");
	}
	{       /* a slow link, sending all the time: the answer to message 1 finds few frames before it */
		joined(); clean("before the slow link"); card_limit(64);        /* (as after a start) */
		per = 1; every = 30; load = true;
		uint64_t worst = 0, begin = nowMs(); unsigned behind = 0;
		for (int i = 0; i < 20; i++) {
			for (int j = 0; j < 3000; j++) IOSleep(1);
			if (card_keeps() > behind) behind = card_keeps();
			uint64_t t = nowMs(); newKey(); t = nowMs() - t;
			if (t > worst) worst = t;
		}
		/* 32 of data, and what doesn't ask for the limit: it has 8 places (tx_meter.h) */
		T(b->linkState == kLinkUp && behind <= 40 && worst < 1300 && !card_seen.thrown, "a slow link: %u frames before the answer, %llu ms for a new key, %lu thrown away",
		    behind, (unsigned long long)worst, card_seen.thrown);
		T(card_seen.data * 30 > (nowMs() - begin) * 9 / 10, "a slow link: only %lu sent in %llu ms", card_seen.data, (unsigned long long)(nowMs() - begin));
		printf("a slow link, sending all the time: %u frames before the answer, %llu ms for a new key\n", behind, (unsigned long long)worst);
		per = 40; every = 1;
		for (int j = 0; j < 2000; j++) IOSleep(1);
		T(card_limit(0) >= 60, "fast again, but only %u frames at once", card_limit(0));
		clean("a slow link");
	}
	{       /* more than the card may have at once, and then macOS sends nothing any more: the rest goes out all the same */
		joined();
		load = false; while (card_keeps()) IOSleep(1);
		memset(&card_seen, 0, sizeof card_seen);
		card_limit(16);
		unsigned long before = offered;
		load = true; offer(300); load = false; b->service();
		before = offered - before;
		uint64_t since = nowMs();
		for (int i = 0; i < 5000 && card_seen.data < before; i++) IOSleep(1);
		printf("%lu frames at once, then none: sent in %llu ms\n", card_seen.data, (unsigned long long)(nowMs() - since));
		T(before > 100 && card_seen.data == before, "of %lu frames sent at once only %lu went out", before, card_seen.data);
		clean("many frames at once, then none");
	}
	{     /* the card's power goes in the middle of a scan: nobody waits for the scan's end (40 s) with the new start */
		joined();
		load = false; while (card_keeps()) IOSleep(1);
		WiFiScanRequest q = {};
		b->events = 0;
		auto was = kitOnSleep; auto clock = host_clock; kitOnSleep = NULL;
		static uint64_t t0; static auto real = [] { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; };
		t0 = real(); host_clock = []() -> uint64_t { return kitNs + (real() - t0); };
		uint64_t since = nowMs();
		card_ones([] { b->post(EV_FW_ERROR); });
		b->doScan(q);
		since = nowMs() - since;
		card_ones(NULL);
		kitNs = host_clock(); kitOnSleep = was; host_clock = clock;
		T((b->events & EV_FW_ERROR) && since <= 5000, "no power in the middle of a scan: %s after %llu ms", b->events & EV_FW_ERROR ? "noticed" : "not noticed", (unsigned long long)since);
		b->events = 0;
		/* this test joins next without the new start that the front end makes then, and that ends the scan: so wait for the scan's worker */
		for (int i = 0; i < 5000 && card_scanning(); i++) usleep(1000);
		T(!card_scanning(), "no power in the middle of a scan: it doesn't end");
		card_anew();
	}
	{       /* a scan without an end: nobody knows on which channel the card is now, so the access point is asked. Not when a scan ends well */
		joined();
		load = false; while (card_keeps()) IOSleep(1);
		WiFiScanRequest q = {};
		b->events = 0;
		/* (40 s without anything to do; and time passes while the end of the scan waits for its last frame) */
		auto was = kitOnSleep; auto clock = host_clock; kitOnSleep = NULL;
		static uint64_t t0; static auto real = [] { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; };
		t0 = real(); host_clock = []() -> uint64_t { return kitNs + (real() - t0); };
		int r = b->doScan(q);
		kitNs = host_clock(); kitOnSleep = was; host_clock = clock;
		T(r == kWiFiErrTimeout, "a scan without an end: %d", r);
		T(b->linkState == kLinkUp && (b->events & EV_BEACON_MISS), "a scan without an end, and nobody asks the access point");
		T(b->apLifeFrom, "a scan without an end, and what came before it still counts");
		card_answer = [](const uint8_t *f, unsigned n) { b->handleMgmt(f, n, -50, 36); };
		card_asked = 0; card_answers = 3;               /* two answers lost: a good link stays */
		b->checkAp();
		T(b->linkState == kLinkUp && card_asked == 3, "left an access point that answered question 3 (%u asked)", card_asked);
		card_asked = card_answers = 0;
		b->checkAp();
		T(b->linkState == kLinkDown && card_asked == 3, "still up without an answer (%u asked)", card_asked);
		memset(&card_seen, 0, sizeof card_seen);        /* (the empty frame that ends a scan goes out in the clear, as it may) */
		/* a good link without a single frame for 5 minutes: asked every 30 s, two of three answers lost each time, and never left */
		joined();
		load = false; while (card_keeps()) IOSleep(1);
		for (int i = 1; i <= 10; i++) {
			card_asked = 0; card_answers = 3;
			b->checkAp();
			T(b->linkState == kLinkUp && card_asked == 3, "left a silent but good link at question %d", i);
		}
		cut(false);                                     /* macOS stops the driver in the middle of the question */
	}
	joined();
	fill();                                                 /* up, but no key was ever set */
	b->doDisconnect(3, false); IOSleep(1);
	b->keysSet = false; b->setLink(kLinkUp, 0);
	was = offered; offer(5);
	T(offered == was, "frames taken before the key");
	b->setLink(kLinkDown, 0);
	joined();
	cut(true);
	fill(); b->probed = false; b->fatal();                  /* the firmware is gone, macOS goes on sending */
	T(b->SEND("\2\0\0\0\0\1\2\0\0\0\0\2\x08\0 ", 15) != kWiFiOK, "a frame taken after the crash");
	printf(bad ? "%d FAILED\n" : "test_sending: ok\n", bad);
	fflush(stdout); _exit(bad != 0);
}
