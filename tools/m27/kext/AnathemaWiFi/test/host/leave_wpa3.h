/* leave_cases.h over a rig of wpa3_cases.h. SPDX-License-Identifier: BSD-3-Clause */
#pragma once
static void rigCard();
static void rigStart(bool wpa3)
{
	begin(what, false, wpa3 ? kRequired : kPlain, 0, wpa3 ? 8 : 2);
	rigCard();
	BE = B0;
	rigNetwork();
	AP.anew();
	static std::function<void(const Bytes &, bool)> to;
	to = AP.to;
	static bool wrapped;
	if (wrapped) return;                            /* begin() keeps the access point's way to us */
	wrapped = true;
	AP.to = [f = to](const Bytes &x, bool dec) {
		/* message 3 is the one with an answer wanted, a MIC and the bit "install" */
		const size_t at = x.find(B({ 0x88, 0x8e }));
		if (at != Bytes::npos && at + 9 < x.size() && ((uint8_t)x[at + 7] & 1) && ((uint8_t)x[at + 8] & 0xc0) == 0xc0 && rigThree) rigThree();
		f(x, dec);
	};
}
static void rigLater(unsigned ms, std::function<void()> f) { AP.in(ms, f); }
static void rigSilent(bool on) { AP.atAssoc = on ? std::function<void()>([] { AP.up = true; }) : nullptr; }
static void rigAgain() { AP.there = AP.answered = AP.up = false; rigNetwork(); }
static void rigRekey(bool pair) { if (pair) AP.rekeyPair(); else AP.rekeyGroup(); }
static unsigned rigFarewells() { return AP.count(0xc0); }
static unsigned rigAuths() { return AP.count(0xb0); }
