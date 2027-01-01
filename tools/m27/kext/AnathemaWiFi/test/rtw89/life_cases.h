/*
 * What only this driver has of a silent access point (host test, LIFE=1 of test_wpa3): questions that go on, a card that reports nothing.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#pragma once
static unsigned long long lifeQuiet() { return rtw_sta_ap_quiet_ms(); }
static void lifeMiss() { evBeaconLoss(B0); }
#define LIFE_ASKS 3
#define LIFE_DEAD 6900, 7100
#define LIFE_DIED 5800, 7100
#include "../host/life_cases.h"

/* Does the firmware count the beacons (the linux-firmware of today)? Where it doesn't the driver hears them itself, every one, and asks after
 * 5 s without any; where it does it is believed for 30 s */
#ifdef CARD_8852A
static const bool kCounts = false;
#else
static const bool kCounts = true;
#endif

/* An access point with nothing to say but its beacons, for MS; LOSS of 100 frames get lost, its answers and our questions too */
static void onlyBeacons(const char *name, unsigned loss, unsigned most, uint32_t ms = 60000)
{
	static uint32_t dice; static unsigned seen; dice = 1; seen = 0;
	auto lost = [=] { dice = dice * 1103515245 + 12345; return (dice >> 16) % 100 < loss; };
	quietLink(name, kPlain, 2, false);
	every(102, ms, [=] {
		const unsigned n = asks();
		bool answer = false;
		for (; seen < n; seen++) answer |= !lost() && !lost();
		if (!lost() || answer) rigBeacon();
	});
	lasts(ms); T(joined() && !CL.downs && asks() <= most, "%u of 100 lost: %u questions, %s", loss, asks(), joined() ? "it stays" : kitLastLog);
	printf("  only beacons for %u s, %u of 100 frames lost: %u questions, %s\n", ms / 1000, loss, asks(), joined() ? "it stays" : "LEFT");
	if (!joined()) return;
	lifeGen++; rigBeacon();					/* and now it is gone, and the firmware says nothing */
	const unsigned t = lasts(45000);
	leftIn(t, kCounts ? 30000 : 5000, kCounts ? 32500 : 7500, "gone");
	printf("  then it is gone: left after %u ms\n", t);
}

static void rtwLife()
{
	allLife();

	onlyBeacons("only beacons", 0, 0);
	onlyBeacons("only beacons, half of them lost", 50, 0);
	onlyBeacons("only beacons, four of five lost", 80, 3);

	/* data in the middle of a round is the answer */
	quietLink("data answers the first question", kPlain, 2, kCounts);	/* (else the driver asks at this moment by itself) */
	AP.in(6200, [] { data(); }); lasts(6900); T(joined() && asks() == 1, "%u questions", asks());

	/* a second between two rounds, and the last one ends with kApSilentMs, not up to a second later */
	T(apAskNext(10000, 11000) == 12000 && apAskNext(10000, 14500) == 14900 && apAskNext(10000, 15500) == 15500, "the next round: %llu, %llu, %llu",
	    (unsigned long long)apAskNext(10000, 11000), (unsigned long long)apAskNext(10000, 14500), (unsigned long long)apAskNext(10000, 15500));
	/* its data ends at any point of a round */
	for (unsigned phase = 0; phase < 2000; phase += 200) {
		quietLink("dies between two rounds"); every(100, 9000 + phase, data); lasts(20000);
		leftIn((unsigned)(nowMs() - lastSent), 5700, 6800, "dies between two rounds");
	}

	/* its beacons are back: nobody asks any more */
	quietLink("the beacons come back"); every(500, 9000, data); lasts(8000);
	T(joined() && saidStay() == 1, "not in the middle of it: %s", kitLastLog);
	rigBeacon(); lasts(1400);
	{ const unsigned n = asks(); every(500, 5000, data); lasts(5000); T(joined() && asks() == n, "%u more questions", asks() - n); }

	/* a frame that came before the card may have lost its channel says nothing */
	quietLink("a scan without an end", kPlain, 2, false);
	lasts(100); data(); lasts(20); B0->apLifeFrom = nowMs(); B0->post(EV_BEACON_MISS);
	leftIn(lasts(5000), 850, 1000, "the card is elsewhere"); T(asks() == 3, "%u questions", asks());

	/* a new link starts without a sign of life, and without questions left over */
	quietLink("a new link"); every(500, 9000, data); lasts(8000);
	T(joined() && B0->apAskAt, "nobody asks");
	leave(); T(!B0->apAskAt && !B0->apLifeFrom, "questions left over"); lifeGen++;
	/* (looked at before the first frame of the handshake) */
	{ auto was = AP.atAssoc; AP.atAssoc = [=] { was(); T(lifeQuiet() == ~0ull, "the link before still counts (%llu ms)", (unsigned long long)lifeQuiet()); }; }
	AP.sent.clear(); T(go() == kWiFiOK && joined(), "no join: %s", kitLastLog);
	T(!B0->apAskAt, "questions from the link before");
	/* its messages 1 and 3 came in clear, anybody can write them; and so can one who repeats message 3 */
	T(lifeQuiet() == ~0ull, "messages in clear count, from before the keys were in (%llu ms)", (unsigned long long)lifeQuiet());
	T(!clearThird(nullptr, [](const Bytes &f) { AP.to(f, false); return lifeQuiet() != ~0ull; }), "a message 3 in clear counts");

	/* a card that reports nothing is not believed for ever; frames that prove nothing don't put that off, genuine ones do */
	quietLink("a silent card, forged frames", kPlain, 2, false);
	every(500, 60000, [] { AP.to(sealedData(AP.pn + 100), false); });
	{ const unsigned t = lasts(45000); leftIn(t, 5000, 32500, "forged"); }
	quietLink("a silent card, genuine frames", kPlain, 2, false);
	every(500, 45000, data); lasts(45000); T(joined() && !asks(), "%u questions on a good link", asks());

	/* how often a good link is asked: never while beacons come; with a card that keeps them to itself, twice a minute, also when all
	 * that comes is for everybody (that proves nothing on a network with keys). Where the firmware counts none they all come to the driver;
	 * should they not, it lives from the answers, a question every six seconds */
	quietLink("a good link, beacons", kPlain, 2, false);
	every(500, 120000, [] { rigBeacon(); }); lasts(120000); T(joined() && !asks(), "%u questions on a good link", asks());
	quietLink("a good link, only broadcasts", kPlain, 2, false);
	every(100, 120000, [] {
		static unsigned seen; const unsigned n = asks();
		if (n > seen) rigBeacon(); else AP.to(sealedData(++groupPn, kAll, 1 + (int)AP.kid), true);
		seen = n;
	});
	lasts(120000); T(joined() && (kCounts ? asks() <= 4 : asks() >= 17 && asks() <= 21), "%u questions in two minutes", asks());
	printf("  only broadcasts for two minutes: %u questions\n", asks());
	leave(); run(20);
}
