/*
 * The Intel driver's firmware says that it misses the access point's beacons (host test): a short silence is no lost link, a dead
 * access point still is one, after a fixed time. The cards and the access point of test_pmf_drv.cpp.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#define PMF_RIG_ONLY
#include "test_pmf_drv.cpp"

static uint64_t from, over;             /* the access point says nothing from ... to; over: when the link went */
static unsigned asked, wrong;
static unsigned firstReport;            /* ms */
static bool answers;                    /* it sends no beacons that we hear, but answers */
static Ap *AP;

static bool there() { return nowMs() < from || nowMs() >= over; }
static void probe(uint8_t sub)          /* a beacon or the answer to a probe request */
{
	Bytes f = B({ sub, 0, 0, 0 }) + Bytes((const char *)kUs, 6) + Bytes((const char *)kAp, 6) + Bytes((const char *)kAp, 6) + Bytes(2, 0);
	f += Bytes(8, 1) + B({ 100, 0, 0x11, 0, 0, 3, 'n', 'e', 't', 3, 1, 6 });
	AP->rx(f);
}
static void beacons() { if (there()) probe(0x80); AP->in(100, beacons); }
/* as the firmware does it: from the 20th on, every beacon that does not come is reported */
static void reports()
{
	if (AP->b->linkState == kLinkUp && nowMs() - from >= firstReport && !there()) {
		uint8_t p[4 + 28] = { MISSED_BEACONS_NOTIFICATION, LEGACY_GROUP, 0, 0x80 };
		p[4 + 4] = p[4 + 8] = (uint8_t)((nowMs() - from) / 100);
		AP->b->wl->closeGate(); AP->b->handlePacket(p, sizeof p); AP->b->wl->openGate();
	}
	AP->in(100, reports);
}
static std::function<void()> other;     /* what comes every 300 ms instead of beacons ... */
static unsigned otherFor;               /* ... for so long, ms */
static uint64_t lastOther;
static void others() { if (!there() && nowMs() - from < otherFor) { lastOther = nowMs(); other(); } AP->in(300, others); }
/* the link after a silence of MS; how long until it went, or 0 */
static uint64_t quiet(const FakeCard &c, unsigned ms, bool answer, unsigned watch, unsigned report = 2000)
{
	Ap a(c, kPlain, -1);
	AP = &a; asked = wrong = 0; answers = answer; firstReport = report;
	from = over = ~0ull;
	T(a.join() == kWiFiOK, "join");
	a.first = [](uint8_t sub, const uint8_t *q, uint32_t n) {
		if (sub != 0x40) return false;
		asked++;
		if (n < 5 || memcmp(q, "\0\3net", 5)) wrong++;
		if (there() || answers) AP->in(2, [] { probe(0x50); });
		return true;
	};
	from = nowMs(); over = from + ms;
	uint64_t gone = 0;
	std::function<void()> look = [&] { if (!gone && a.b->linkState != kLinkUp) gone = nowMs() - from; a.in(10, look); };
	kitAllLog[0] = 0;
	beacons(); reports(); look(); if (other) others();
	a.run(watch);
	T(!wrong, "%u probe requests without the network's name", wrong);
	T(!a.count(0xc0), "a farewell to an access point that is not heard");
	return gone;
}

int main(int argc, char **argv)
{
	kitQuiet = !getenv("LOUD");
	for (auto &c : cardList(argc > 1 ? argv[1] : nullptr)) {
		card = c.name;
		uint64_t g = quiet(c, 1500, false, 2500);
		T(!g && !asked, "1.5 s of silence: link gone after %llu ms, %u questions", (unsigned long long)g, asked);
		g = quiet(c, 2600, false, 6000);
		T(!g && asked >= 1 && asked <= 4, "2.6 s of silence: link gone after %llu ms, %u questions", (unsigned long long)g, asked);
		g = quiet(c, 60000, false, 6000);
		T(g >= 3900 && g <= 4300, "an access point that is off: link gone after %llu ms", (unsigned long long)g);
		T(asked >= 4 && asked <= 8, "an access point that is off: %u questions", asked);
		g = quiet(c, 5400, false, 7000, 5000);
		T(!g && asked, "it is asked 5 s late (a scan): link gone after %llu ms, %u questions", (unsigned long long)g, asked);
		g = quiet(c, 60000, true, 9500);
		T(!g && asked <= 27, "it answers, but its beacons are not heard: link gone after %llu ms, %u questions", (unsigned long long)g, asked);
	}
	/* data shows that it lives, when nobody else can have sent it (src/mlme/ap_life.h) */
	static const Bytes llc = B({ 0xaa, 0xaa, 3, 0, 0, 0, 8, 0 }) + Bytes(60, 5);
	static auto data = [](uint64_t n, int key, const uint8_t *to) {
		return Ap::frame(0x08, B({ (int)(n & 255), (int)(n >> 8 & 255), 0, 0x20 | key << 6, (int)(n >> 16 & 255), 0, 0, 0 }) + llc, to, 0x42); };
	static uint64_t n; static unsigned seq;
	static auto rx = [](Bytes f, uint32_t status) { seq++; f[22] = (char)(seq << 4); f[23] = (char)(seq >> 4); AP->rx(f, status); };
	/* (it passes, src/wpa/rx_rules.h: an access point repeats it that missed our message 4) */
	static auto third = [] {
		Bytes k(99, 0); k[0] = 2; k[1] = 3; k[3] = 95; k[4] = 2; k[5] = 0x13; k[6] = (char)0xca;
		anx_clear4_reset(&AP->b->clear4);
		rx(Ap::frame(0x08, B({ 0xaa, 0xaa, 3, 0, 0, 0, 0x88, 0x8e }) + k, kUs, 2), 3);
		T(AP->b->clear4.asked || AP->b->linkState != kLinkUp, "the message 3 did not pass: it shows nothing"); };
	struct { const char *what; bool counts, open, early; std::function<void()> send; } kinds[] = {
		{ "genuine data", true, false, false, [] { rx(data(++n, 0, kUs), kGood); } },
		{ "replayed data", false, false, false, [] { rx(data(1000, 0, kUs), kGood); } },
		{ "data to us under a group key", false, false, false, [] { rx(data(++n, 1, kUs), kGood); } },
		{ "data that could not be decrypted", false, false, false, [] { rx(data(++n, 0, kUs), kGood & ~IWL_RX_MPDU_STATUS_MIC_OK); } },
		{ "group addressed data", false, false, false, [] { rx(data(++n, 1, kAll), kGood); rx(data(n, 2, kAll), kGood); } },
		{ "data in clear", false, false, false, [] { rx(Ap::frame(0x08, llc, kUs, 2), 3); } },
		{ "data in clear before the keys are in", false, false, true, [] { rx(Ap::frame(0x08, llc, kUs, 2), 3); } },
		{ "a message 3 in clear", false, false, false, [] { third(); } },
		{ "a message 3 in clear before the keys are in", false, false, true, [] { third(); } },
		{ "data without keys", true, true, false, [] { rx(Ap::frame(0x08, llc, kUs, 2), 3); } },
		{ "group addressed data without keys", false, true, false, [] { rx(Ap::frame(0x08, llc, kAll, 2), 3); } },
	};
	for (auto &c : cardList(argc > 1 ? argv[1] : nullptr)) for (auto &k : kinds) {
		card = c.name; n = 2000; otherFor = k.counts ? 20000 : 60000;
		if (!strcmp(k.what, "replayed data")) n = 0;
		other = [&] { if (k.open) AP->b->openNet = true; if (k.open || k.early) AP->b->keysSet = false; if (!n) rx(data(++n + 1999, 0, kUs), kGood); else k.send(); };
		uint64_t g = quiet(c, 60000, false, k.counts ? 32000 : 6000);
		if (k.counts) T(g >= otherFor + 3000 && g <= lastOther - from + 8300, "%s: link gone after %llu ms", k.what, (unsigned long long)g);
		else T(g >= 3900 && g <= 4400, "%s: link gone after %llu ms", k.what, (unsigned long long)g);
	}
	printf("test_ask_iwl: %s\n", bad ? "FAILED" : "ok");
	return bad != 0;
}
