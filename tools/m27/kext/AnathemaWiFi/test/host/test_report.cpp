/*
 * What a card says of a received frame, bit by bit (one maker per build: -DINTEL, -DMEDIATEK, on test_keynum.cpp's stand-ins): a protected frame is handed on only if the report calls it
 * whole, opened with CCMP and its check right. Every other cipher, every error, alone and with each other bit, 0 and all ones: not.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#include <initializer_list>
#define KEYNUM_ONLY_PARTS
#include "test_keynum.cpp"

static uint64_t pnNow = 1000;
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
/* a frame as it lies behind the report; IV: with its CCMP header */
static uint32_t air(uint8_t *f, const uint8_t *to, uint8_t fc1, bool iv, uint16_t type = 0x0800)
{
	uint32_t n = 26;
	const uint64_t pn = ++pnNow;
	memset(f, 0, 26); f[0] = 0x88; f[1] = fc1;
	memcpy(f + 4, to, 6); memcpy(f + 10, ap, 6); memcpy(f + 16, other, 6);
	f[22] = (uint8_t)(seq << 4); f[23] = (uint8_t)(seq >> 4); seq++;
	if (iv) {
		const uint8_t h[8] = { (uint8_t)pn, (uint8_t)(pn >> 8), 0, (uint8_t)(0x20 | (to[0] & 1) << 6), (uint8_t)(pn >> 16), (uint8_t)(pn >> 24) };
		memcpy(f + n, h, 8); n += 8;
	}
	const uint8_t llc[8] = { 0xaa, 0xaa, 3, 0, 0, 0, (uint8_t)(type >> 8), (uint8_t)type };
	memcpy(f + n, llc, 8); memset(f + n + 8, 0x5a, 40);
	return n + 48;
}

#if defined(INTEL)
static int tolds;
static char told[2048];
/* STATUS as the card writes it. The 8000 family's own report ends in the same place by way of rx_legacy.h (test_rx_legacy.c) */
static unsigned says(B *b, const uint8_t *to, uint32_t status, uint8_t fc1 = 0x42)
{
	uint8_t p[64 + 200] = {};
	const uint32_t d = b->gen3 ? IWL_RX_DESC_SIZE_V3 : IWL_RX_DESC_SIZE_V1, n = air(p + d, to, fc1, fc1 & 0x40);
	const unsigned before = handed;
	p[0] = (uint8_t)n;
	put32(p + RX_MPDU_STATUS_OFF, status);
	b->handleRxMpdu(p, d + n);
	return handed - before;
}
static void reports(B *b, const char *card)
{
	enum { WHOLE = 3, OPENED = 1 << 11 | 1 << 6, CCM = 2 << 8, GCM = 5 << 8, GOOD = WHOLE | OPENED | CCM };
	const bool g9000 = !strcmp(card, "9260");
	for (const uint8_t *to : { me, all }) {
		const char *whom = to == me ? "us" : "all";
		T(says(b, to, GOOD) == 1, "to %s: a good frame was not handed on", whom);
		T(says(b, to, 0) == 0, "to %s: a report of 0", whom);
		T(says(b, to, ~0u) == 0, "to %s: a report of all ones", whom);
		for (uint32_t c = 0; c < 8; c++)
			if (c != 2)
				T(says(b, to, WHOLE | OPENED | c << 8) == (g9000 && c == 5 && to == all), "%s, to %s: opened with cipher %u", card, whom, c);
		if (g9000 && to == all) {                       /* Intel's own driver takes GCM there too: with both bits and keys only */
			T(says(b, to, WHOLE | GCM | 1 << 11) == 0, "group GCM without MIC OK");
			T(says(b, to, WHOLE | GCM | 1 << 6) == 0, "group GCM without DEC");
			T(says(b, to, WHOLE | GCM) == 0, "group GCM without either");
			b->keysSet = false;
			T(says(b, to, WHOLE | OPENED | GCM) == 0, "group GCM without a key of ours");
			b->keysSet = true;
		}
		T(strstr(told, to == me ? "data frame to us opened under cipher 5, our keys are 2: not taken" : g9000 ? "9000 card, data frame to all opened under cipher 5, our keys are 2: taken" : "data frame to all opened under cipher 5, our keys are 2: not taken"), "%s, to %s: nothing said of the other ciphers", card, whom);
		T(tolds == (to == me ? 7 : 14), "%s, to %s: said %d times", card, whom, tolds);
		for (int need : { 0, 1, 6, 11 }) {                     /* each bit that says all is well, missing, with every other bit set */
			T(says(b, to, GOOD & ~(1u << need)) == 0, "to %s: without bit %d", whom, need);
			for (int i = 0; i < 32; i++)
				if (i != need)
					T(says(b, to, (GOOD | 1u << i) & ~(1u << need)) == 0, "to %s: without bit %d, with bit %d", whom, need, i);
		}
		T(says(b, to, GOOD, 0x02) == 0, "to %s: a frame in clear was believed as the report says it was opened", whom);
		T(says(b, to, GOOD) == 1, "to %s: a good frame afterwards", whom);
	}
}
#else
enum { ETHER = 1, NO_PN = 2, CLEAR = 4, NO_FC = 8 };
/* D1, D2: words 1 and 2 of the report, without the groups; HOW: the chip made an Ethernet frame of it, ... */
static unsigned says(B *b, const uint8_t *to, uint32_t d1, uint32_t d2, int how = 0, uint16_t type = 0x0800)
{
	uint8_t p[24 + 32 + 200] = {}, f[200];
	const unsigned before = handed, early = b->eapolLen;
	const uint8_t fc1 = how & CLEAR ? 0x02 : 0x42;
	uint32_t n = air(f, to, fc1, false, type), o = 24;
	if (d1 != ~0u) d1 |= kApWcid | (to[0] & 1 ? 1u << 21 : 0);
	if (!(how & NO_FC)) { d1 |= MT_RXD1_NORMAL_GROUP_4; put32(p + o, 0x88 | (uint32_t)fc1 << 8); o += 16; }
	if (!(how & NO_PN)) { d1 |= MT_RXD1_NORMAL_GROUP_1; memcpy(p + o, &pnNow, 6); o += 16; }
	if (how & ETHER) {
		d2 |= MT_RXD2_NORMAL_HDR_TRANS;
		memcpy(p + o, to, 6); memcpy(p + o + 6, other, 6); p[o + 12] = (uint8_t)(type >> 8); p[o + 13] = (uint8_t)type;
		n = 14 + 40;
	} else {
		memcpy(p + o, f, n);
	}
	put32(p + 4, d1); put32(p + 8, d2);
	b->eapolLen = 0;
	b->handleFrame(p, o + n);
	const bool key = b->eapolLen != 0;
	b->eapolLen = early;
	return handed - before + key;
}
static void reports(B *b)
{
	enum : uint32_t { CCMP = 4u << 16, ERR1 = 7u << 25 | 3u << 23, ERR2 = 7u << 23 };
	give(b, 1);
	for (int how : { 0, (int)ETHER })
	for (const uint8_t *to : { me, all }) {
		const char *whom = to == me ? "us" : "all";
		T(says(b, to, CCMP, 0, how) == 1, "way %d, to %s: a good frame was not handed on", how, whom);
		T(says(b, to, 0, 0, how) == 0, "way %d, to %s: a report of 0", how, whom);
		T(says(b, to, ~0u, ~0u, how) == 0, "way %d, to %s: a report of all ones", how, whom);
		T(says(b, to, CCMP, 0, how | NO_PN) == 0, "way %d, to %s: opened, but without its number", how, whom);
		for (uint32_t c = 0; c < 32; c++)
			if (c != 4)
				T(says(b, to, c << 16, 0, how) == 0, "way %d, to %s: opened with cipher %u", how, whom, c);
		for (int e = 0; e < 32; e++) {
			for (int word = 1; word < 3; word++) {
				if (!((word == 1 ? ERR1 : ERR2) >> e & 1)) continue;
				const uint32_t e1 = word == 1 ? 1u << e : 0, e2 = word == 2 ? 1u << e : 0;
				T(says(b, to, CCMP | e1, e2, how) == 0, "way %d, to %s: word %d says error %d", how, whom, word, e);
				for (int i = 16; i < 32; i++)
					T(says(b, to, CCMP | e1 | 1u << i, e2, how) == 0, "way %d, to %s: word %d says error %d, with bit %d", how, whom, word, e, i);
			}
		}
		/* before there are keys the key agreement comes in clear; under a key the chip has not opened it is none */
		b->keysSet = false;
		T(says(b, to, 0, 0, how, 0x888e) == 0, "way %d, to %s: a protected frame that was not opened, before the keys", how, whom);
		if (to == me)
			T(says(b, to, 0, 0, how | CLEAR, 0x888e) == 1, "way %d: the key agreement in clear", how);
		/* (asked before the keys too: with keys the rule for messages in clear stops it as well) */
		if (how && to == me) {
			T(says(b, to, 0, 0, how | NO_FC, 0x888e) == 1, "the key agreement as an Ethernet frame, without its frame control");
			T(says(b, to, 1u << 23, 0, how | NO_FC, 0x888e) == 0, "an Ethernet frame under another key, before the keys");
		}
		b->keysSet = true;
		T(says(b, to, 0, 0, how, 0x888e) == 0, "way %d, to %s: a protected frame that was not opened, with keys", how, whom);
		if (how)
			T(says(b, to, 1u << 23, 0, how | NO_FC, 0x888e) == 0, "to %s: an Ethernet frame under another key, without its frame control", whom);
		/* not asked for: a frame in clear that the report calls opened with CCMP. Nothing public says whether the chip leaves
		 * the Protected bit in a frame it opened, and a wrong guess would lose every good frame */
		T(says(b, to, CCMP, 0, how) == 1, "way %d, to %s: a good frame afterwards", how, whom);
	}
	T(says(b, me, CCMP, 0, ETHER | NO_FC) == 1, "an Ethernet frame without its frame control");
}
#endif

int main()
{
	static Host host;
	kitQuiet = !getenv("LOUD");
#if defined(INTEL)
	kitOnLog = [](const char *s) { if (strstr(s, "cipher report")) { tolds++; strncat(told, s, sizeof told - 1 - strlen(told)); } };
	for (int g = 0; g < 3; g++) {           /* 9260, AX200, AX210 */
	IOPCIDevice *pci = fakePci(kCards[g]);
	tolds = 0; told[0] = 0;
	B *b = (B *)anxwifi_intel_create((IOService *)pci, (OSObject *)pci, &host);
	KIT_CHECK(b, "no backend: %s", kitLastLog);
	*const_cast<bool *>(&b->gen3) = g == 2;
#else
	{
	IOPCIDevice *pci = new IOPCIDevice;
	B *b = new B((IOService *)pci, pci, &host, 0x7961);
	b->regs = regs;
	b->wl = IOWorkLoop::workLoop();
	b->pnLock = IOSimpleLockAlloc(); b->txLock = IOSimpleLockAlloc(); b->remapLock = IOSimpleLockAlloc();
	b->mcuLock = IOLockAlloc(); b->evLock = IOLockAlloc();
	KIT_CHECK(b->allocRings(), "no rings");
	b->resetRings();
#endif
	memcpy(b->mac, me, 6);
	memcpy(b->cur.r.bssid, ap, 6);
	b->linkState = kLinkUp;
	b->keysSet = b->assocDone = true;
	anx_ccmp_replay_reset(&b->rxPtk, 0);
#if defined(INTEL)
	reports(b, kCards[g].name);
#else
	reports(b);
#endif
	}
	printf("test_report: %d failed\n", bad2);
	return bad2 != 0;
}
