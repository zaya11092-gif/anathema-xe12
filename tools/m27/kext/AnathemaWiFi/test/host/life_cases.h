/*
 * The access point's beacons stay away (host test): what shows that it lives, what doesn't, and how soon it is left once it is
 * silent. The rule: src/mlme/ap_life.h. Comes after wpa3_cases.h; the test says what its driver does:
 *   lifeQuiet()        ms since the last sign of life
 *   lifeMiss()         the card reports missing beacons
 *   LIFE_ASKS          questions before it leaves, 0: it only counts the time
 *   LIFE_DEAD, LIFE_DIED (from, to): when a dead one is left, after the last beacon; and one whose data went on, after that
 *   LIFE_CHIP_NUMBERS  the chip sorts replayed data out itself
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#pragma once
#include "../../src/wpa/rx_rules.h"

static int lifeGen = 0;
static uint64_t lastSent;                                       /* when SEND was last called */
static unsigned asks() { return AP.count(0x40); }
static unsigned saidStay() { unsigned n = 0; for (const char *p = kitAllLog; (p = strstr(p, "staying, and asking on")); p++) n++; return n; }
/* SEND every EACH ms, from now on, FOR ms */
static void every(unsigned each, unsigned fr, std::function<void()> send, int gen = 0)
{
	if (!gen) gen = ++lifeGen;
	if (gen != lifeGen || !joined()) return;
	lastSent = nowMs(); send();
	if (fr >= each) AP.in(each, [=] { every(each, fr - each, send, gen); });
}
static Bytes sealedData(uint64_t n, const uint8_t *dst = nullptr, int key = 0)
{
	return AP.frame(0x08, B({ (int)(n & 255), (int)(n >> 8 & 255), 0, 0x20 | key << 6, (int)(n >> 16 & 255), 0, 0, 0 }) + B({ 0xaa, 0xaa, 3, 0, 0, 0, 8, 0 }) +
	    Bytes(60, 5) + Bytes(8, 9), dst, 0x42);
}
static void data() { AP.to(sealedData(++AP.pn), true); }
/* a message 3 in clear, as the access point repeats it that missed our message 4: it passes (src/wpa/rx_rules.h), and proves nothing. SEND says if it
 * counted. C: the driver's state, if the test can see it */
static bool clearThird(struct anx_clear4 *c, std::function<bool(const Bytes &)> send)
{
	Bytes k(99, 0); k[0] = 2; k[1] = 3; k[3] = 95; k[4] = 2; k[5] = 0x13; k[6] = (char)0xca;
	const Bytes f = AP.frame(0x08, B({ 0xaa, 0xaa, 3, 0, 0, 0, 0x88, 0x8e }) + k, nullptr, 2);
	if (c) anx_clear4_reset(c);
	const bool counted = send(f);
	T(!c || c->asked, "the message 3 did not pass: it shows nothing");
	return counted;
}
static uint64_t groupPn = 1 << 20;
/* ends after MS or when the link ends */
static void lifeWatch(uint64_t end)
{
	if (joined() && nowMs() < end) { AP.in(5, [end] { lifeWatch(end); }); return; }
	B0->quitting = true; B0->post(EV_QUIT);
}
static unsigned lasts(unsigned ms)
{
	const uint64_t t = nowMs();
	lifeWatch(t + ms); B0->ctlLoop(); B0->quitting = false; B0->events &= ~EV_QUIT;
	return (unsigned)(nowMs() - t);
}
/* a new link; one genuine frame, the last beacon with it, and 6.1 s later the card says that the beacons are missing */
static void quietLink(const char *name, Net net = kPlain, int akm = 2, bool report = true)
{
	lifeGen++;
	begin(name, false, net, 0, akm);
	int r = go();
	T(r == kWiFiOK && joined(), "no join: %d, %s", r, kitLastLog);
	run(50); kitAllLog[0] = 0; AP.sent.clear();
	rigBeacon(); data(); run(5);
	T(lifeQuiet() < 50, "a genuine frame is no sign of life (%llu ms)", (unsigned long long)lifeQuiet());
	if (report) AP.in(6100, [] { if (joined()) lifeMiss(); });
}
static void leftIn(unsigned t, unsigned from, unsigned to, const char *what)
{
	T(!joined() && CL.downs == 1, "%s: it stays (%u ms, %u questions)", what, t, asks());
	T(t >= from && t <= to, "%s: left after %u ms", what, t);
	T(strstr(kitAllLog, "link lost"), "%s: %s", what, kitLastLog);
}

static void holds(const char *name, Net net, int akm, std::function<void()> send)
{
	quietLink(name, net, akm);
	every(500, 30000, send);
	unsigned t = lasts(30000);
	T(joined() && !CL.downs, "left after %u ms although it lives: %s", t, kitLastLog);
	if (LIFE_ASKS) T(asks() >= 15 && asks() <= 40 && saidStay() == 1, "%u questions in 24 s, said %u times", asks(), saidStay());
	if (!joined()) return;
	lifeGen++;                                              /* and now it dies */
	const uint64_t died = lastSent; const unsigned n = asks();
	lasts(12000);
	leftIn((unsigned)(nowMs() - died), LIFE_DIED, "died later");
	T(asks() >= n + LIFE_ASKS, "only %u questions after that", asks() - n);
}
/* SEND isn't a sign of life: the link ends as if nothing came. BEFORE: sent with the last beacon */
static void provesNothing(const char *name, Net net, int akm, std::function<void()> send, std::function<void()> before = nullptr)
{
	quietLink(name, net, akm);
	if (before) before();
	const unsigned long long rep = lifeQuiet();
	AP.in(300, [=] { every(500, 20000, send); });
	unsigned mid = 0; AP.in(3000, [&] { mid = (unsigned)lifeQuiet(); });
	unsigned t = lasts(20000);
	T(mid >= 2900 + rep, "taken for a sign of life: silent for %u ms after 3 s", mid);
	leftIn(t, LIFE_DEAD, "nothing genuine came");
	T(asks() == LIFE_ASKS && !saidStay(), "%u questions", asks());
}

static void allLife()
{
	const Bytes action = B({ 21, 0, 0, 0 });                /* a protected action frame nobody here knows */
	quietLink("a dead access point");
	leftIn(lasts(20000), LIFE_DEAD, "dead"); T(asks() == LIFE_ASKS && !saidStay(), "%u questions", asks());

	holds("only data arrives", kPlain, 2, data);
	holds("only data arrives, protected frames required", kRequired, 8, data);
	holds("only protected management frames arrive", kRequired, 8, [=] { AP.ours(0xd0, action); });

	static Bytes old;
#ifndef LIFE_CHIP_NUMBERS
	provesNothing("replayed data", kPlain, 2, [] { static uint64_t of; if (old.empty() || of != AP.replay + AP.pn) { old = sealedData(AP.pn); of = AP.replay + AP.pn; } AP.to(old, true); });
#endif
	provesNothing("data that can't be decrypted", kPlain, 2, [] { AP.to(sealedData(AP.pn + 100), false); });
	provesNothing("data in clear", kPlain, 2, [] { AP.to(AP.frame(0x08, B({ 0xaa, 0xaa, 3, 0, 0, 0, 8, 0 }) + Bytes(60, 5), nullptr, 2), false); });
	provesNothing("group addressed data", kPlain, 2, [] { AP.to(sealedData(++groupPn, kAll, 1 + (int)AP.kid), true); });
	provesNothing("frames without data", kPlain, 2, [] { AP.to(AP.frame(0x48, Bytes(), nullptr, 2), false); });
	provesNothing("somebody else's data", kPlain, 2, [] { Bytes f = sealedData(AP.pn + 100); f[15] ^= 1; AP.to(f, true); });
	provesNothing("block ack requests", kPlain, 2, [] { Bytes f = AP.frame(0x80, Bytes(), nullptr, 0).substr(0, 16) + B({ 5, 0, 0, 0 }) + Bytes(4, 0); f[0] = (char)0x84; AP.to(f, false); });
	auto again = [=] { AP.to(AP.sealed(0xd0, action, AP.pn, AP.cardOpens), AP.cardOpens); };
	provesNothing("replayed management frames", kRequired, 8, again, again);
	provesNothing("management frames under a wrong key", kRequired, 8, [=] { static const uint8_t k[16] = { 1 }; AP.to(AP.sealed(0xd0, action, AP.pn + 100, AP.cardOpens, k), false); });
	provesNothing("management frames in clear", kRequired, 8, [=] { AP.clear(0xd0, action); });
	provesNothing("group addressed management frames", kRequired, 8, [=] { AP.to(AP.signedGroup(0xd0, action, 4 + AP.kid, ++AP.ipn[AP.kid & 1] + 10), false); });
}
