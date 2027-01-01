/*
 * The access point goes to another channel (host test, MOVES=1 of test_wpa3): with it, or away from it, and never stuck. And somebody
 * near who announces that in its name. Here a frame arrives only where both are on the same channel.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#pragma once
extern "C" { unsigned card_tuned(void); unsigned card_wide(void); bool card_mute(void); extern unsigned card_lazy; unsigned card_keeps(void); }

static unsigned apOn = 36;              /* the channel of the access point */
static unsigned rogueOn = 0;            /* ... and of somebody who uses its address */
static Bytes csaEl;                     /* what it announces, in each beacon */
static int beaconGen = 0;
static struct { unsigned all, data; uint64_t first, data1, heard; } sentOn[256];     /* what the card sent on each channel */
static std::function<void(const Ap::Heard &)> rogueHears;

static Bytes movedIes(unsigned ch)
{
	Bytes i = AP.ies;
	for (size_t at = 0; at + 2 <= i.size(); at += 2 + (uint8_t)i[at + 1]) {
		if (i[at] == 61) { i[at + 2] = (char)ch; i[at + 3] = (ch - 36) / 4 % 2 ? 7 : 5; }
		if ((uint8_t)i[at] == 192) i[at + 3] = (char)(ch < 52 ? 42 : ch < 68 ? 58 : 155);
	}
	return i;
}
static Bytes beaconBody(unsigned ch, const char *name = "net", const Bytes &rsn = AP.rsn() + AP.xe, int cap = 0x11)
{ return Bytes(8, 0) + B({ 100, 0, cap, 0 }) + B({ 0, (int)strlen(name) }) + name + csaEl + rsn + movedIes(ch); }
/* the beacons, every 100 ms; TO: announced, it goes there after COUNT of them */
static void beat(int gen)
{
	if (gen != beaconGen) return;
	if (card_tuned() == apOn && !sentOn[apOn].heard) sentOn[apOn].heard = nowMs();
	AP.clear(0x80, beaconBody(apOn), kAll);
	AP.in(100, [gen] { beat(gen); });
}
static void beacons() { beat(++beaconGen); }
static Bytes csa(int mode, unsigned ch, int count) { return B({ 37, 3, mode, (int)ch, count }); }
static void announce(unsigned to, int count, int mode = 0)
{
	csaEl = csa(mode, to, count);
	if (count > 0) { AP.in(100, [=] { announce(to, count - 1, mode); }); return; }
	AP.in(100, [=] { apOn = to; csaEl.clear(); });
}
/* somebody's own beacons in its name on CH, while the access point stays where it is */
static void rogue(unsigned ch, const Bytes &body, int gen)
{
	if (gen != beaconGen) return;
	if (card_tuned() == ch) card_hears((const uint8_t *)AP.frame(0x80, body, kAll).data(), (unsigned)(24 + body.size()), false);
	AP.in(100, [=] { rogue(ch, body, gen); });
}
static void forge(unsigned to, int count = 2, int mode = 0)
{
	const Bytes was = csaEl; csaEl = csa(mode, to, count);
	AP.clear(0x80, beaconBody(apOn), kAll); csaEl = was;
}
/* what the system sends, all the time */
static void traffic(int gen)
{
	if (gen != beaconGen) return;
	uint8_t e[200] = { 2, 0, 0, 0, 0, 9, 0, 0xe0, 0x4c, 0x12, 0x34, 0x56, 8, 0 };
	if (joined()) B0->tx(e, sizeof e);
	AP.in(20, [gen] { traffic(gen); });
}

static void air_()
{
	AP.to = [](const Bytes &f, bool dec) {
		if (card_tuned() && card_tuned() != apOn) return;
		host_mem_spare = true; card_hears((const uint8_t *)f.data(), (unsigned)f.size(), dec); host_mem_spare = false;
	};
	card_sent = [](const uint8_t *f, unsigned n, bool enc) {
		T((f[0] & 0x0c) != 8 || !(f[1] & 0x40) || enc, "a data frame marked as protected goes out in clear");
		auto &s = sentOn[card_tuned() & 255];
		T(!card_mute(), "the card sends although it may not");
		if (!s.all++) s.first = nowMs();
		if ((f[0] & 0x0c) == 8 && !s.data++) s.data1 = nowMs();
		if (card_tuned() == apOn) onAir.push_back({ Bytes((const char *)f, n), enc });
		else if (rogueOn && card_tuned() == rogueOn && rogueHears) rogueHears({ Bytes((const char *)f, n), enc });
	};
}
static void link(const char *name, Net net = kPlain, int akm = 2)
{
	beaconGen++; apOn = 36; rogueOn = 0; csaEl.clear(); rogueHears = nullptr;
	begin(name, false, net, 0, akm);
	B0->moves = 0; memset(B0->movedAt, 0, sizeof B0->movedAt);
	int r = go();
	T(r == kWiFiOK && joined(), "no join: %d, %s", r, kitLastLog);
	memset(sentOn, 0, sizeof sentOn);
	kitAllLog[0] = 0;
	beacons(); AP.in(1, [g = beaconGen] { traffic(g); });
	run(300);
}
static unsigned channelShown() { WiFiLinkInfo li; B0->getLinkInfo(&li); return li.channel; }
/* it has left, says so, and a new join works at once */
static void left(const char *why)
{
	T(!joined() && CL.downs == 1, "it stays with nobody (%u downs, channel %u)", CL.downs, card_tuned());
	T(strstr(kitAllLog, why), "not because %s: %s", why, kitLastLog);
	rogueOn = 0;
	int r = go();
	beacons();
	T(r == kWiFiOK && joined() && card_tuned() == apOn, "no join after it: %d, %s", r, kitLastLog);
	lives("after the new join");
}
/* runs until the link has ended, MS at most; how long that was */
static void watch(uint64_t end)
{
	if (joined() && nowMs() < end) { AP.in(5, [end] { watch(end); }); return; }
	B0->quitting = true; B0->post(EV_QUIT);
}
static unsigned long long until(unsigned ms)
{
	const uint64_t t = nowMs();
	watch(t + ms);
	B0->ctlLoop();
	B0->quitting = false; B0->events &= ~EV_QUIT;
	return (unsigned long long)(nowMs() - t);
}

static void follows(const char *name, Net net, int akm, unsigned to, int count, int mode = 0, bool full = false)
{
	link(name, net, akm);
	const unsigned wide = card_wide(), auths = AP.count(0xb0), asked = AP.count(0xd0);
	T(sentOn[36].data > 5, "the rig sends nothing");
	announce(to, count, mode);
	static unsigned n;
	if (full) { card_lazy = 36; AP.in(80, [] { T(card_keeps(), "the card holds nothing"); }); }
	if (mode) {                             /* not a frame more, whoever wants to send it (each run() ends what the driver waits for: one only) */
		AP.in(120, [] { n = sentOn[36].all; });      /* (the next beacon says it) */
		AP.in((unsigned)count * 100 - 50, [] {
			T(sentOn[36].all == n && card_mute() && card_tuned() == 36, "%u frames after it, the card is %s and on %u", sentOn[36].all - n, card_mute() ? "mute" : "not mute", card_tuned());
		});
	}
	run(2500 + (unsigned)count * 100);
	T(!card_mute(), "the card stays mute");
	T(joined() && !CL.downs, "the link is gone: %s", kitLastLog);
	if (!joined()) return;
	T(sentOn[to].heard && sentOn[to].first >= sentOn[to].heard, "it sends there %d ms before the access point is heard", (int)(sentOn[to].heard - sentOn[to].first));
	T(card_tuned() == to && channelShown() == to, "the card is on %u, %u is shown", card_tuned(), channelShown());
	T(card_wide() == (to < 68 ? wide : 80), "%u MHz wide", card_wide());
	T(AP.count(0xb0) == auths, "it joined anew");
	T(sentOn[to].data > 20, "%u frames of the system on the new channel", sentOn[to].data);
	T((AP.count(0xd0) > asked) == (net != kPlain), "%u questions for the keys", AP.count(0xd0) - asked);
	if (net) T(sentOn[to].data1 > sentOn[to].first, "data before the proof");
	lives("after the move");
	if (net) { AP.ours(0xc0, kBye7); run(200); T(!joined(), "a real farewell after the move"); }
}

static void endless()
{
	link("announcement after announcement");
	static const unsigned way[] = { 44, 48, 40, 36 };
	for (unsigned c : way) {
		if (!joined()) break;
		announce(c, 2); run(2000);
	}
	T(!joined() && CL.downs == 1, "it goes on moving");
	T(sentOn[48].data && sentOn[40].data, "it left too early");
	left("one channel after the other");
	/* a minute later it may move again */
	run(61000);
	announce(44, 2); run(2000);
	T(joined() && card_tuned() == 44, "no move a minute later: %s", kitLastLog);
}

static void nobody(const char *name, Net net, int akm, int mode = 0)
{
	link(name, net, akm);
	forge(149, 2, mode);
	static unsigned n; AP.in(20, [] { n = sentOn[36].all; });
	const unsigned long long t = until(10000);
	T(t > 1500 && t < 3000, "left after %llu ms", t);
	if (mode) T(sentOn[36].all == n, "%u frames after it", sentOn[36].all - n);
	T(!sentOn[149].all, "%u frames sent where nobody was heard", sentOn[149].all);
	left("it is not there");
}

static void clone(const char *name, Net net, int akm, const std::function<Bytes()> &body, const char *why, unsigned long long within,
    std::function<void(const Ap::Heard &)> hears = nullptr)
{
	link(name, net, akm);
	rogueOn = 149; rogueHears = hears;
	rogue(149, body(), beaconGen);
	forge(149);
	/* an EAPOL frame goes past the queues of the system's data: it has to wait as well */
	for (unsigned ms = 100; ms < 2500; ms += 100)
		AP.in(ms, [] { static const uint8_t e[18] = { 2, 0, 0, 0, 0, 9, 0, 0xe0, 0x4c, 0x12, 0x34, 0x56, 0x88, 0x8e, 2, 3 }; if (card_tuned() == 149) B0->tx(e, sizeof e); });
	const unsigned long long t = until(10000);
	T(t < within, "left after %llu ms", t);
	T(!sentOn[149].data, "%u frames of the system went to somebody else", sentOn[149].data);
	if (!hears) T(!sentOn[149].all, "%u frames went to somebody else", sentOn[149].all);
	left(why);
}

static void allMoves()
{
	follows("a move, WPA2", kPlain, 2, 44, 5);
	follows("a move, WPA3", kRequired, 8, 149, 5);
	follows("a move, WPA2 with protected management frames", kRequired, 2, 44, 3);
	follows("a move at once (count 0)", kPlain, 2, 44, 0);
	follows("a move that wants silence, WPA2", kPlain, 2, 44, 10, 1);
	follows("a move that wants silence, WPA3", kRequired, 8, 149, 10, 1);
	follows("silence, with frames in the card", kRequired, 8, 44, 10, 1, true);
	nobody("a forged one that wants silence, nobody there", kRequired, 8, 1);
	nobody("a forged announcement, nobody there, WPA2", kPlain, 2);
	nobody("a forged announcement, nobody there, WPA3", kRequired, 8);
	clone("another name there", kPlain, 2, [] { return beaconBody(149, "nex"); }, "another network", 3000);
	clone("other security there", kRequired, 8, [] { Bytes r = AP.rsn(); r[19] = 2; return beaconBody(149, "net", r); }, "another network", 3000);
	clone("protected management frames gone", kRequired, 8, [] { Bytes r = AP.rsn(); r[20] = 0; return beaconBody(149, "net", r); }, "another network", 3000);
	clone("no security there", kPlain, 2, [] { return beaconBody(149, "net", Bytes(), 1); }, "another network", 3000);
	clone("the beacon names another channel", kPlain, 2, [] { return beaconBody(153); }, "it is not there", 3000);
	auto same = [] { return beaconBody(149); };
	clone("a clone that says nothing", kRequired, 8, same, "it doesn't prove", 3500, [](const Ap::Heard &) {});
	/* one that answers in clear, and one that seals the answer with a key of its own */
	for (bool sealed : { false, true })
		clone(sealed ? "a clone with other keys" : "a clone that answers in clear", kRequired, 8, same, "it doesn't prove", 3500, [sealed](const Ap::Heard &h) {
			Bytes w = h.f;
			if ((uint8_t)w[0] != 0xd0 || h.dec || w.size() < 40 || !anx_ccmp_mgmt_open(AP.ptk + 32, (uint8_t *)&w[0], w.size())) return;
			const Bytes body = B({ 8, 1, (uint8_t)w[34], (uint8_t)w[35] });     /* (it even knows the question) */
			static const uint8_t wrong[16] = { 1 };
			const Bytes f = sealed ? AP.sealed(0xd0, body, AP.pn + 9, false, wrong) : AP.frame(0xd0, body);
			AP.in(5, [f] { if (card_tuned() == 149) card_hears((const uint8_t *)f.data(), (unsigned)f.size(), false); });
		});
	endless();

	/* nonsense. What leaves the link as it was, and what ends it as it always did */
	link("far ahead");
	forge(44, 255);                         /* (in one run: the end of a run ends the waiting for a move, too) */
	AP.in(1500, [] { T(joined() && card_tuned() == 36, "it goes by an announcement 26 s ahead: %s", kitLastLog); announce(44, 3); });
	run(3500);
	T(joined() && card_tuned() == 44, "the real one after it: %s", kitLastLog);
	link("the present channel"); forge(36, 0); run(500); T(joined() && card_tuned() == 36, "%s", kitLastLog);
	link("heard from the next channel");
	{ csaEl = csa(0, 44, 0); const Bytes b = beaconBody(40); csaEl.clear(); AP.clear(0x80, b, kAll); run(500); }
	T(joined() && card_tuned() == 36 && !sentOn[44].all, "it went: %s", kitLastLog);
	link("one after the other: the first counts");
	announce(44, 3); AP.in(150, [] { forge(149, 0); }); run(2500);
	T(joined() && card_tuned() == 44 && !sentOn[149].all, "it is on %u: %s", card_tuned(), kitLastLog);
	for (unsigned ch : { 0u, 14u, 7u, 200u, 255u }) {
		char n[32]; snprintf(n, sizeof n, "channel %u", ch);
		link(n); forge(ch); const unsigned long long t = until(3000);
		if (!joined()) { T(t < 300, "%llu ms", t); left("leaving"); } else T(card_tuned() == 36, "it is on %u", card_tuned());
	}
	/* where silence is wanted: whoever forges that doesn't keep us silent for long */
	auto silent = [](const char *name, unsigned long long most) {
		const unsigned n = sentOn[36].all; const unsigned long long t = until(10000);
		T(t < most && sentOn[36].all <= n + 3, "%s: silent for %llu ms, %u frames", name, t, sentOn[36].all - n);
		T(!sentOn[44].all && !sentOn[48].all, "sent there"); left("quiet until then");
	};
	link("silence for 4 s"); forge(44, 40, 1); silent("at once", 200);
	link("silence, then for longer"); forge(44, 10, 1); AP.in(500, [] { forge(44, 20, 1); }); silent("then", 700);
	link("silence, then another channel"); forge(44, 10, 1); AP.in(500, [] { forge(48, 5, 1); }); silent("then", 700);
	link("silence that never ends");
	for (unsigned i = 0; i < 90; i++) AP.in(1 + i * 100, [] { if (joined()) forge(44, 10, 1); });
	silent("prolonged again and again", 700);
	link("silence for a channel we may not use"); forge(14, 5, 1); silent("at once", 200);
	link("switched off in the silence"); forge(44, 20, 1);
	{ static unsigned n; AP.in(300, [] { T(joined() && card_mute() && card_tuned() == 36, "not silent"); n = sentOn[36].all; B0->disconnect(3); }); const unsigned long long t = until(3000); T(t < 500 && sentOn[36].all == n, "%llu ms, %u frames", t, sentOn[36].all - n); }
	T(go() == kWiFiOK && joined() && !card_mute(), "no join after it: %s", kitLastLog); lives("after the new join");
	/* a radar that is found during a move announced before */
	link("a radar during a move"); forge(44, 20);
	{ static unsigned n; AP.in(200, [] { n = sentOn[36].all; forge(44, 3, 1); }); const unsigned long long t = until(3000); T(t < 400 && sentOn[36].all <= n + 3, "%llu ms, %u frames after it", t, sentOn[36].all - n); }
	left("quiet until then");
	/* the user leaves in the middle of it, and joins again */
	link("switched off while it listens"); forge(149, 1);
	{ AP.in(300, [] { T(joined() && card_tuned() == 149, "not there yet"); B0->disconnect(3); }); const unsigned long long t = until(3000); T(t < 500 && !sentOn[149].all, "%llu ms, %u frames", t, sentOn[149].all); }
	T(go() == kWiFiOK && joined(), "no join after it: %s", kitLastLog); lives("after the new join");
	/* a group key that comes while a move is announced */
	link("a new group key before the move", kRequired, 8); AP.strict = true; announce(44, 45); AP.in(300, [] { AP.rekeyGroup(); }); run(6500);
	T(joined() && card_tuned() == 44 && AP.twos && !AP.threw, "%u answers, thrown out %u times: %s", AP.twos, AP.threw, kitLastLog);
}
