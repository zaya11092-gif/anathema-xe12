/*
 * 802.11v through one maker's backend (host test, after wpa3_cases.h): the ability is announced where both sides have it, a request to move goes
 * up only if it is one to follow, and the answer goes out before the farewell that is asked for after it, sealed where the link is.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#pragma once
static const Bytes kAsk = B({ 10, 7, 5, 5, 100, 0, 200, 52, 13, 2, 3, 3, 3, 3, 3, 0, 0, 0, 0, 115, 36, 9 }), kCan = B({ 127, 3, 0, 0, 8 });

static void moveAsks(bool pmf)
{
	const uint8_t other[6] = { 2, 9, 9, 9, 9, 9 };
	Bytes was;
	auto anew = [&](const char *name, bool can) {
		begin(name, false, pmf ? kRequired : kPlain, 0, pmf ? 8 : 2);
		was = AP.ies;
		if (can) AP.ies = kCan + AP.ies;                /* in front: the Realtek rig has one that says no */
	};
	auto genuine = [&](const Bytes &b) { if (pmf) AP.ours(0xd0, b); else AP.clear(0xd0, b); };
	auto said = [&] { const Ap::Sent *s = AP.last(0x00); size_t n = 0, at = 0; if (s) while ((at = s->body.find(kCan, at)) != Bytes::npos) n++, at++; return n; };
	for (int i = 0; i < 4; i++) {
		anew("802.11v announced", i & 1);
		int r = go("correct horse", 0, i & 2 ? kJoinMoves : 0);
		T(r == kWiFiOK && said() == (i == 3), "case %d: join %d, said %zu times", i, r, said());
		leave(); AP.ies = was;
	}
	anew("802.11v asked", true);
	AP.atAssoc = [] { AP.clear(0xd0, kAsk); };
	T(go("correct horse", 0, kJoinMoves) == kWiFiOK, "%s", kitLastLog);
	run(50);
	T(CL.asks.empty(), "passed up before there was a link");
	genuine(kAsk); run(50);
	T(CL.asks.size() == 1 && CL.asks[0].first == kAsk && CL.asks[0].second == pmf, "%zu requests came up, %zu bytes", CL.asks.size(), CL.asks.empty() ? 0 : CL.asks[0].first.size());
	CL.asks.clear();
	genuine(kAsk.substr(0, 3)); run(50);
	T(CL.asks.size() == 1 && CL.asks[0].first.size() == 3, "a short one is the front end's to refuse: %zu", CL.asks.size());
	CL.asks.clear();
	/* none of these is one to follow */
	AP.clear(0xd0, kAsk, kAll); AP.clear(0xd0, kAsk, other);
	if (pmf) { AP.clear(0xd0, kAsk); AP.to(AP.signedGroup(0xd0, kAsk, 4 + AP.ik(), ++AP.ipn[AP.ik()]), false); }
	else {
		Bytes f = AP.frame(0xd0, kAsk); f.replace(10, 6, Bytes((const char *)other, 6)); AP.to(f, false);
		f = AP.frame(0xd0, kAsk); f.replace(16, 6, Bytes((const char *)other, 6)); AP.to(f, false);
		f = AP.frame(0xd0, kAsk); f[1] |= 4; AP.to(f, false);
		f = AP.frame(0xd0, kAsk); f[22] |= 1; AP.to(f, false);
	}
	genuine(B({ 10, 8, 5, 0, 0 })); genuine(B({ 5, 7, 5, 0, 0 })); genuine(B({ 10 }));
	run(50);
	T(CL.asks.empty() && joined(), "%zu that are not to be followed came up", CL.asks.size());

	/* the answer, and at once the farewell */
	const Bytes yes = B({ 10, 8, 5, 0, 0, 2, 3, 3, 3, 3, 3 }), no = B({ 10, 8, 6, 7, 0 });
	auto send = [&](const Bytes &b) { return B0->sendAction((const uint8_t *)b.data(), b.size()); };
	auto right = [&](const Ap::Sent *s, const Bytes &b) { return s && s->body == b && s->marked == pmf && s->open == pmf; };
	T(send(Bytes(33, 10)) == kWiFiErrInval && send(B({ 10 })) == kWiFiErrInval && B0->sendAction(nullptr, 5) == kWiFiErrInval, "an answer of an odd length");
	const unsigned n = AP.count(0xd0);
	run(50); T(AP.count(0xd0) == n, "something was sent for it");
	T(send(no) == kWiFiOK, "refused"); run(50);
	T(AP.count(0xd0) == n + 1 && right(AP.last(0xd0), no) && joined(), "the refusal: %u frames", AP.count(0xd0) - n);
	run(50); T(AP.count(0xd0) == n + 1, "sent twice");
	T(send(yes) == kWiFiOK && B0->disconnect(3) == kWiFiOK, "refused"); run(100);
	const Ap::Sent *a = AP.last(0xd0), *f = AP.last(0xc0);
	T(right(a, yes) && f && a < f && !joined(), "the answer %s", !right(a, yes) ? "is not right or missing" : "came after the farewell");
	T(send(no) == kWiFiErrNotUp, "an answer without a link was taken");
	/* one that was left over belongs to the old link */
	T(go("correct horse", 0, kJoinMoves) == kWiFiOK, "again: %s", kitLastLog); run(20);
	const unsigned m = AP.count(0xd0);
	T(send(no) == kWiFiOK, "refused"); leave();
	T(go("correct horse", 0, kJoinMoves) == kWiFiOK, "a third time: %s", kitLastLog); run(100);
	T(AP.count(0xd0) == m, "the old link's answer went out on the new one");
	leave(); AP.ies = was; AP.atAssoc = nullptr;
}
static void allMoveAsks() { moveAsks(false); moveAsks(true); what = ""; }
