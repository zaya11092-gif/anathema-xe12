/*
 * A key number used again (group keys take turns, 1, 2, 1): until the card has answered it still opens frames of the key that had
 * the number before, so the count of received frames must not start over earlier. One maker per build: -DINTEL, -DQUALCOMM; each
 * driver's own source on kit.h, the card behind it is made up and hands on old frames while a key is on its way.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#define KEYNUM_ONLY_PARTS
#define anx_wpa_input testWpaInput                      /* the handshake says what the test wants */
#include "test_keynum.cpp"
#undef anx_wpa_input
static uint8_t wpaKey, wpaNumber = 1;
extern "C" int testWpaInput(struct anx_wpa *w, const uint8_t *, size_t, uint8_t *, size_t *n)
{
	*n = 99; w->gtk_idx = wpaNumber; w->gtk_len = 16; memset(w->gtk, ++wpaKey, 16); memset(w->gtk_rsc, 0, sizeof w->gtk_rsc);
	return ANX_WPA_EV_SEND | ANX_WPA_EV_INSTALL_GTK;
}

static B *b;
static const char *name;
static unsigned oldIn, otherIn, otherSent, cmds, sleeps;        /* handed on while the card had not answered */
static bool refuse, late, pair, removed, noKeyBefore;
static uint64_t oldPn, otherPn, newPn;                  /* NEWPN: a frame of the new key, before the driver knows of the answer */
static unsigned newIn;
static unsigned num = 1;                                /* the number that gets a new key; the other one is in use */
#undef T
#define T(c, ...) do { if (!(c)) { bad2++; printf("FAIL %s: ", name); printf(__VA_ARGS__); puts(""); } } while (0)

/* recorded frames of the key that had the number, and new ones of the key in use */
static void meanwhile()
{
	oldIn += pair ? rx(b, me, 0, oldPn) : rx(b, all, num, oldPn);
	if (!pair) { otherSent++; otherIn += rx(b, all, 3 - num, ++otherPn); }
}

/* an access point that uses the new key as soon as it has the answer to it, and sends a broadcast whenever the driver waits */
static uint32_t queued()
{
#if defined(INTEL)
	return b->dataWrite;
#else
	return card.nth;
#endif
}
static bool apOn;
static uint32_t apFrom;
static uint64_t apPn;
static unsigned apIn;
static void apSends() { if (apOn && queued() != apFrom) apIn += rx(b, all, num, ++apPn); }
/* a group key change by the access point, from its first message on; how many of its broadcasts were lost */
static unsigned apChanges()
{
	apFrom = queued(); apPn = apIn = 0; apOn = true; b->eapolLen = 99;
#if defined(INTEL)
	b->groupRekey();
#else
	b->rekey();
#endif
	T(queued() == apFrom + 1, "%u answers to the new key", queued() - apFrom);
	apSends(); apOn = false;
	return (unsigned)apPn - apIn;
}

static void answered() { if (newPn) newIn += pair ? rx(b, me, 0, newPn) : rx(b, all, 1, newPn); }

#if defined(INTEL)
static void tick()
{
	static bool busy;
	sleeps++;
	if (busy || !b || !b->cmdWaiting || b->fwDead) return;
	busy = true;
	const uint8_t *c = b->cmdBuf.va((b->cmdWrite - 1) & (b->cmdQueueSize - 1));
	uint8_t a[16] = { c[0], c[1], c[2], c[3] };
	bool key = c[0] == ADD_STA_KEY && c[1] != DATA_PATH_GROUP, sec = WIDE_ID(c[1], c[0]) == WIDE_ID(DATA_PATH_GROUP, SEC_KEY_CMD);
	uint32_t act = 0;
	const auto *g1 = (const iwl_mvm_add_sta_key_cmd_v1 *)(c + sizeof(iwl_cmd_header_wide));
	if (key && g1->key_flags & STA_KEY_NOT_VALID) act = FW_CTXT_ACTION_REMOVE;
	if (sec) memcpy(&act, c + sizeof(iwl_cmd_header_wide), 4);
	b->wl->closeGate();
	if (pair && (key || sec) && act == FW_CTXT_ACTION_REMOVE) { meanwhile(); removed = true; }
	else if (key || sec) {
		cmds++;
		apSends();
		if (!pair) meanwhile(); else noKeyBefore = removed;     /* the card has no pairwise key now: nothing to hand on */
	}
	if (c[0] == ADD_STA || c[0] == ADD_STA_KEY) a[4] = refuse ? 2 : 1;
	b->handlePacket(a, 8);
	if ((key || sec) && !refuse && act != FW_CTXT_ACTION_REMOVE) answered();
	b->wl->openGate();
	busy = false;
}
#else
static uint64_t lateAt;
static int onKey(bool, unsigned) { cmds++; apSends(); meanwhile(); if (refuse) return 5; late = true; lateAt = kitNs + 8000000; answered(); return 0; }
/* the answer has overtaken a frame, which is in another ring */
static int onIntr() { if (!late || kitNs < lateAt) return 0; late = false; meanwhile(); return 1; }
static void tick() { sleeps++; if (b) apSends(); }
#endif

#if defined(INTEL)
/* a frame the driver opened itself with the old key just before the new one came: its pass ends when somebody waits for it */
static bool inFlight;
static void passEnds() { if (inFlight) { inFlight = false; oldIn += rx(b, all, 1, oldPn); } }
#endif

/* whatever the card still has in its ring comes in now */
static void ringEnds()
{
#if defined(QUALCOMM)
	kitNs += 20000000; b->service(true);
#endif
}

static int put(uint8_t n, uint8_t fill, uint64_t from = 0)
{
	uint8_t k[16], r[8] = {};
	memset(k, fill, sizeof k);
	for (int i = 0; i < 6; i++) r[i] = (uint8_t)(from >> 8 * i);
	int ret = b->installKey(false, n, k, 16, r);
	ringEnds();
	return ret;
}
static unsigned many(unsigned n, uint64_t from, unsigned count, const uint8_t *to = all)
{
	unsigned in = 0;
	for (unsigned i = 0; i < count; i++) in += rx(b, to, n, from + i);
	return in;
}

static void group()
{
	uint8_t fill = 1;
	pair = refuse = false; oldPn = 1; otherPn = 0;
	T(put(1, fill++) == kWiFiOK && many(1, 1000, 20) == 20, "the first key");
	T(put(2, fill++) == kWiFiOK && many(2, 100, 20) == 20, "the second key");
	for (int round = 0; round < 3; round++) {
		/* the numbers of the last key 1 are recorded, 1000 to 1019 */
		oldIn = otherIn = otherSent = cmds = 0; oldPn = 1010; otherPn = 5000 * (round + 1);
		T(put(1, fill++) == kWiFiOK && cmds == 1, "round %d: %u key commands", round, cmds);
		T(!oldIn, "round %d: %u recorded frames of an old key were handed on", round, oldIn);
		T(otherSent && otherIn == otherSent, "round %d: %u of %u frames of the key in use came in meanwhile", round, otherIn, otherSent);
		T(many(1, 1, 20) == 20, "round %d: the new key's first frames", round);
		T(!rx(b, all, 1, 20), "round %d: a replay of the new key", round);
		T(many(1, 1000, 20) == 20, "round %d: the new key's later frames", round);
	}
	/* it starts where the access point says */
	oldIn = 0; oldPn = 1010;
	T(put(1, fill++, 500) == kWiFiOK && !oldIn, "a start given: %u recorded frames", oldIn);
	T(!rx(b, all, 1, 500) && rx(b, all, 1, 501) == 1, "the start number was not kept");
	T(many(1, 1000, 20) == 20, "after the start");
	/* a frame of the new key that comes before its count has started, above all numbers of the old one: once at the most */
	newPn = 9001; newIn = 0;
	T(put(1, fill++, 9000) == kWiFiOK, "a high start");
	newPn = 0;
	newIn += rx(b, all, 1, 9001) + rx(b, all, 1, 9001);
	T(newIn == 1, "a frame of the new key was handed on %u times", newIn);
	T(put(1, fill++) == kWiFiOK && many(1, 1000, 20) == 20, "a low start again");
	/* the same by the access point's own handshake, which takes the two numbers in turn */
	T(put(2, fill++) == kWiFiOK && many(2, 1000, 20) == 20, "the other number's key");
	wpaKey = 0x90; oldPn = 1010;
	for (int i = 0; i < 4; i++) {
		num = wpaNumber = i & 1 ? 2 : 1;
		oldIn = otherIn = otherSent = 0; otherPn = 2000 + 1000 * i;
		unsigned lost = apChanges();
		T(!lost && !oldIn, "the access point's change %d: %u broadcasts lost, %u recorded frames", i, lost, oldIn);
		T(otherSent && otherIn == otherSent, "the access point's change %d: %u of %u frames of the key in use", i, otherIn, otherSent);
		T(many(num, 1000, 20) == 20, "after the access point's change %d", i);
		ringEnds();
	}
	num = wpaNumber = 1;
	T(put(1, fill++) == kWiFiOK && many(1, 1000, 20) == 20, "a key by hand again");
#if defined(INTEL)
	if (strcmp(name, "9260")) return;       /* only ADD_STA_KEY says no */
#endif
	/* the card refuses: the old key stays, with its count, and nothing is deaf */
	refuse = true; oldIn = 0;
	T(put(1, fill++) != kWiFiOK && !oldIn, "refused: %u recorded frames", oldIn);
	refuse = false;
	T(!rx(b, all, 1, 1010), "refused: a recorded frame afterwards");
	T(rx(b, all, 1, 1020) == 1, "refused: the number is deaf");
	T(put(1, fill++) == kWiFiOK && many(1, 1, 20) == 20, "the next key after a refused one");
}

int main()
{
	static Host host;
	kitQuiet = !getenv("LOUD");
	kitOnSleep = tick;
	uint8_t k[16];
#if defined(INTEL)
	for (const FakeCard &c : kCards) {
		name = c.name;
		IOPCIDevice *pci = fakePci(c);
		b = nullptr;
		B *n = (B *)anxwifi_intel_create((IOService *)pci, (OSObject *)pci, &host);
		KIT_CHECK(n, "no backend: %s", kitLastLog);
		memcpy(n->mac, me, 6);
		n->transInit();
		memcpy(n->cur.r.bssid, ap, 6);
		n->up = n->staAdded = n->macAdded = n->macAssoc = n->keysSet = true;
		n->fwDead = false; n->linkState = kLinkUp;
		n->dataQueue = 1;
		b = n;
		group();
		/* pairwise: the old key leaves the card first, and until then the count goes on */
		memset(k, 0x71, 16); pair = true; oldPn = 1;
		T(b->installKey(true, 0, k, 16, nullptr) == kWiFiOK && many(0, 1000, 20, me) == 20, "the pairwise key");
		oldPn = 1010; oldIn = 0; removed = noKeyBefore = false; memset(k, 0x72, 16);
		b->removePairwiseKey();
		T(b->installKey(true, 0, k, 16, nullptr) == kWiFiOK, "the new pairwise key");
		T(removed && noKeyBefore && !oldIn, "pairwise: removed %d, before the new one %d, %u recorded frames", removed, noKeyBefore, oldIn);
		T(many(0, 1, 20, me) == 20, "the new pairwise key's first frames");
		if (strcmp(name, "9260")) continue;
		/* a card that leaves the group's frames to the driver */
		pair = false; b->swGroup = true; cmds = 0; oldIn = 0; oldPn = 1010;
		T(put(1, 0x51) == kWiFiOK && many(1, 1000, 20) == 20, "the driver's own key");
		inFlight = true; kitOnAction = passEnds;
		T(put(1, 0x52) == kWiFiOK && !cmds, "the driver's next key");
		passEnds(); kitOnAction = nullptr;
		T(!oldIn, "the driver's own keys: a recorded frame was handed on");
		T(many(1, 1, 20) == 20, "the driver's next key's first frames");
	}
#else
	name = "WCN6855";
	IOPCIDevice *pci = new IOPCIDevice;
	B *n = new B((IOService *)pci, pci, &host);
	n->evLock = IOLockAlloc(); n->cardLock = IOLockAlloc(); n->wl = IOWorkLoop::workLoop(); n->card = &card;
	n->poller = IOTimerEventSource::timerEventSource(pci, nullptr);
	card.b = b = n;
	memcpy(b->mac, me, 6); memcpy(b->cur.r.bssid, ap, 6);
	b->linkState = kLinkUp; b->keysSet = b->assocDone = true;
	cardKey = onKey; cardIntr = onIntr;
	group();
	/* pairwise. The first key of a link has none before it: no rest, and no frame is lost */
	pair = true; oldPn = 1; oldIn = 0; memset(k, 0x71, 16); sleeps = 0;
	T(b->installKey(true, 0, k, 16, nullptr) == kWiFiOK && !sleeps, "the first pairwise key took %u rests", sleeps);
	T(oldIn == 1, "a frame that came with the first pairwise key was lost");
	late = false;
	T(many(0, 1000, 20, me) == 20, "the pairwise key");
	oldPn = 1010; oldIn = 0; memset(k, 0x72, 16);
	int r = b->installKey(true, 0, k, 16, nullptr);
	ringEnds();
	T(r == kWiFiOK && !oldIn, "pairwise: %u recorded frames were handed on", oldIn);
	T(many(0, 1, 20, me) == 20, "the new pairwise key's first frames");
	T(many(0, 1000, 20, me) == 20, "its later frames");
	newPn = 3000; newIn = 0; memset(k, 0x74, 16);
	T(b->installKey(true, 0, k, 16, nullptr) == kWiFiOK, "one more pairwise key");
	newPn = 0; ringEnds();
	newIn += rx(b, me, 0, 3000) + rx(b, me, 0, 3000);
	T(newIn == 1, "a frame of the new pairwise key was handed on %u times", newIn);
	memset(k, 0x75, 16);
	T(b->installKey(true, 0, k, 16, nullptr) == kWiFiOK && many(0, 1000, 20, me) == 20, "and another");
	ringEnds();
	refuse = true; oldIn = 0; memset(k, 0x73, 16);
	T(b->installKey(true, 0, k, 16, nullptr) != kWiFiOK && !oldIn && !rx(b, me, 0, 1010) && rx(b, me, 0, 1020) == 1, "a refused pairwise key");
	/* a group key that did not get there: the front end's own supplicant is no better off than ours, the link is made anew */
	WiFiKey w{}; w.index = 2; w.cipher = kCipherCCMP; w.keyLen = 16; memset(w.key, 0x61, 16);
	pair = false; b->up = true; b->events = 0;
	T(b->setKey(w) != kWiFiOK && b->events & EV_DEAUTH && b->deauthReason == 1, "a refused group key and the link stays");
	refuse = false; b->events = 0;
	T(b->setKey(w) == kWiFiOK && !(b->events & EV_DEAUTH), "a good group key and the link goes");
	b->eapolLen = 99; wpaKey = 0x80;
	b->rekey();
	T(b->linkState == kLinkUp, "a new group key from the access point and the link goes");
	refuse = true;
	uint32_t sent = card.nth - card.nulls;
	b->rekey();
	T(b->linkState == kLinkDown, "a refused group key from the access point and the link stays");
	T(card.nth - card.nulls == sent, "a refused group key was answered as if it were in");
#endif
	printf("test_keyreset: %d failed\n", bad2);
	return bad2 != 0;
}
