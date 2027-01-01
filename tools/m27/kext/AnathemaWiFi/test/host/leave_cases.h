/*
 * macOS leaves a network while the keys are still being agreed on (wrong password, or it changed its mind), or while they are renewed, and
 * joins again at once. The next join has to be taken at once and begin within a second, nothing may say "joined" before it has begun, or "gone" once
 * it is taken (macOS would take either for the new join's), and the card may not keep a key of the link that was left. For any maker's backend; run by its own thread's loop, as in macOS.
 *
 * The test that includes this gives: rigStart() (a new network, WPA3 or not; BE is the backend, without a link), rigLater() (F after MS),
 * rigSilent() (the access point passes over message 2, or answers again), rigAgain() (it forgets the station), rigThree (called when it
 * sends message 3, before the driver has it), rigRekey(), rigFarewells() and rigAuths() (how many it heard) and rigKeys() (the card has a key)
 * and rigOffAir() (the card's time on the channel is over: a farewell can't be heard).
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#pragma once
static LEAVE_BACKEND *BE;
static std::function<void()> rigThree;
static void rigStart(bool wpa3), rigLater(unsigned ms, std::function<void()> f), rigSilent(bool on), rigAgain(), rigRekey(bool pair);
static unsigned rigFarewells(), rigAuths();
static bool rigKeys(), rigOffAir();

struct LeaveClient : WiFiBackendClient {
	std::vector<std::pair<uint32_t, uint64_t>> states;
	void wifiScanResult(const WiFiScanResult &) override {}
	void wifiScanDone(int) override {}
	void wifiLinkChanged(uint32_t s, int) override { states.push_back({ s, nowMs() }); }
	void wifiRxPacket(const uint8_t *, size_t) override {}
	void wifiFatalError(int) override { bad++; printf("FAIL %s: the card is given up\n", what); }
};
static LeaveClient LC;
static uint64_t leftAt, takenAt, anewAt, upAt; static size_t leftSaid; static bool keysLeft, anew, offAir; static unsigned byes, auths, turnedDown;
static uint64_t slowest;

static int ask(bool wpa3)
{
	static WiFiJoinParams p;
	memset(&p, 0, sizeof p);
	memcpy(p.ssid, "net", 3); p.ssidLen = 3;
	p.security = wpa3 ? kWiFiSecWPA3SAE : kWiFiSecWPA2PSK;
	strlcpy(p.passphrase, "correct horse", sizeof p.passphrase);
	return BE->join(p);
}
static void end() { BE->quitting = true; BE->post(EV_QUIT); }
static void leaveNow()
{
	if (leftAt) return;
	leftAt = nowMs(); leftSaid = LC.states.size(); byes = rigFarewells(); auths = rigAuths(); offAir = rigOffAir();
	T(BE->disconnect(3) == kWiFiOK, "the leave is refused");
}
/* every ms from the leave on: macOS tries to join again until it is taken; then until there is a link */
static void after(bool wpa3)
{
	if (nowMs() - leftAt > 20000) { end(); return; }
	if (!takenAt) {
		if (ask(wpa3) == kWiFiOK) { takenAt = nowMs(); rigSilent(false); rigAgain(); }
		else turnedDown++;
	} else if (!anew && rigAuths() != auths) {      /* the new join's first frame: all of the old link has to be gone by now */
		anew = true; anewAt = nowMs(); keysLeft = rigKeys(); byes = rigFarewells() - byes;
	} else if (anew && BE->linkState == kLinkUp) {
		upAt = nowMs();
		rigLater(50, end);
		return;
	}
	rigLater(1, [wpa3] { after(wpa3); });
}
static void loop() { BE->ctlLoop(); BE->quitting = false; BE->events &= ~EV_QUIT; }
/* Every case ends: whatever it waits for (message 3, the link) may never come. Times count from the case's beginning, the clock can start anywhere */
static const uint64_t kCaseMs = 60000;          /* simulated */
static uint64_t beganAt; static unsigned cases;
static void watch(unsigned n)
{
	if (n != cases) return;
	const uint64_t ran = nowMs() - beganAt;
	if (ran >= kCaseMs) {
		T(false, "the case did not end within %llu s of simulated time", (unsigned long long)(kCaseMs / 1000));
		if (ran >= 2 * kCaseMs) { printf("FAIL %s: nor when told to stop\n", what); fflush(stdout); _exit(1); }
		end();
	}
	rigLater(ran < kCaseMs ? 100 : (unsigned)kCaseMs, [n] { watch(n); });
}
/*
 * A PC that has been up a long time: the clock starts beyond 2^32 ms. LEAVE_UP_S=seconds moves it on by something else, 0 not at all.
 * kitNs is the rigs' clock; the ones on a made-up card take it from os_host.c's, which is moved on by the second call.
 */
#define FAR_NAME_(x) #x
#define FAR_NAME(x) FAR_NAME_(x)                        /* (rtw88, ath9k, ath10k rename the symbol by a macro) */
static void farDelay(uint32_t us) __attribute__((weakref(FAR_NAME(rtw_os_delay_us))));
static void clockOn()
{
	const char *e = getenv("LEAVE_UP_S");
	const uint64_t s = e ? strtoull(e, nullptr, 10) : 5000000;
	kitNs += s * 1000000000ull;
	for (uint64_t us = s * 1000000, n; farDelay && us; us -= n) { n = us < 4000000000u ? us : 4000000000u; farDelay((uint32_t)n); }
}
static void begins(const char *name, bool wpa3)
{
	what = name;
	cases++;
	leftAt = takenAt = anewAt = upAt = 0; keysLeft = anew = false; turnedDown = 0; rigThree = nullptr;
	rigStart(wpa3);
	LC.states.clear();
	BE->client = &LC;
	beganAt = nowMs();
	watch(cases);
}
static void ends()
{
	T(leftAt, "macOS never left");
	T(takenAt && !turnedDown, "the next join is refused %u times, taken after %lld ms", turnedDown, takenAt ? (long long)(takenAt - leftAt) : -1ll);
	T(anewAt && anewAt - leftAt < 1000, "the next join begins after %lld ms", anewAt ? (long long)(anewAt - leftAt) : -1ll);
	if (anewAt && anewAt - leftAt > slowest) slowest = anewAt - leftAt;
	T(upAt, "no link after it: %s", kitLastLog);
	T(!keysLeft, "the card still has a key of the link that was left");
	for (size_t i = leftSaid; i < LC.states.size(); i++) {
		const uint32_t s = LC.states[i].first; const uint64_t at = LC.states[i].second;
		T(s != kLinkUp || (anewAt && at >= anewAt), "\"joined\" is said %llu ms after the leave", (unsigned long long)(at - leftAt));
		T(s != kLinkDown || at <= takenAt || !upAt || at > upAt, "\"gone\" is said %llu ms after the new join was taken", (unsigned long long)(at - takenAt));
	}
	T(byes == !offAir, "%u farewells to the access point", byes);
}
static void keying(unsigned ms, bool wpa3)              /* MS after the handshake began */
{
	if (BE->linkState == kLinkKeying) rigLater(ms, [wpa3] { leaveNow(); after(wpa3); });
	else if (nowMs() - beganAt < kCaseMs) rigLater(1, [ms, wpa3] { keying(ms, wpa3); });
}

static void allLeaves()
{
	static char name[80];
	clockOn();
	for (int w = 0; w < 2; w++) {
		for (unsigned ms : { 0, 1, 50, 499, 700, 2500 }) {
			snprintf(name, sizeof name, "%s, left %u ms after message 1", w ? "WPA3" : "WPA2", ms);
			begins(name, w); rigSilent(true);
			T(ask(w) == kWiFiOK, "the first join is not taken");
			keying(ms, w); loop(); ends();
		}
		/* the answer that ends the handshake and the leave come together, or the leave finds the keys on their way into the card */
		for (int ms = -1; ms < 12; ms++) {
			snprintf(name, sizeof name, "%s, left %d ms after message 3", w ? "WPA3" : "WPA2", ms);
			begins(name, w);
			T(ask(w) == kWiFiOK, "the first join is not taken");
			rigThree = [ms, w] { if (leftAt) return; rigThree = nullptr; if (ms < 0) { leaveNow(); rigLater(5, [w] { after(w); }); } else rigLater((unsigned)ms, [w] { leaveNow(); after(w); }); };
			loop(); ends();
		}
		for (int k = 0; k < 4; k++) {
			snprintf(name, sizeof name, "%s, left %s a new %s key", w ? "WPA3" : "WPA2", k & 1 ? "just before" : "with", k & 2 ? "pairwise" : "group");
			begins(name, w);
			T(ask(w) == kWiFiOK, "the first join is not taken");
			rigLater(3000, [k, w] {
				T(BE->linkState == kLinkUp, "no link to leave: %s", kitLastLog);
				if (k & 1) leaveNow();
				rigRekey(k & 2);
				leaveNow();
				rigLater(5, [w] { after(w); });
			});
			loop(); ends();
		}
	}
}
