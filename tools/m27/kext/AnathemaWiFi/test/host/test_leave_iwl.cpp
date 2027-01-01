/* A leave while the keys are agreed on, in the Intel driver (host test): the cards and access points of test_sae_drv.cpp, the cases of
 * leave_cases.h. Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause */
#include <unistd.h>
#define SAE_RIG_ONLY
#include "test_sae_drv.cpp"
static const char *what = "";
#define LEAVE_BACKEND IwlBackend
#include "leave_cases.h"

static Wpa3 *A; static const FakeCard *C;
static bool silent;
static void rigNetwork()
{
	Bss &s = BE->bss[0];
	memset(&s, 0, sizeof s);
	s.valid = true;
	memcpy(s.r.bssid, kAp, 6);
	memcpy(s.r.ssid, "net", 3); s.r.ssidLen = 3;
	s.r.channel = 6; s.r.rssi = -50; s.r.security = kWiFiSecWPA2PSK; s.r.beaconInterval = 100; s.r.capability = 0x11;
	Bytes r = A->rsn() + A->xe;
	memcpy(s.ies, r.data(), r.size()); s.r.iesLen = (uint16_t)r.size();
	s.seenAt = nowMs();
}
static void rigStart(bool wpa3)
{
	delete A;
	A = new Wpa3(*C, false, 0, wpa3 ? kRequired : kPlain);
	silent = false;
	BE = A->b;
	if (!wpa3) { A->akm = 2; anx_wpa_pmk_from_passphrase(A->pmk, "correct horse", (const uint8_t *)"net", 3); }
	A->first = [wpa3](uint8_t sub, const uint8_t *q, uint32_t n) {
		if (sub == 0x00) A->up = silent;        /* silent: message 1, and nothing after it */
		if ((sub & 0x0c) == 8 && n > 8 + 99 && q[6] == 0x88 && !A->up && q[8 + 98] && rigThree) rigThree();
		return wpa3 && sub == 0xb0 && A->auth(q, n);
	};
	rigNetwork();
	BE->lastBeaconMs = nowMs();
}
static void rigLater(unsigned ms, std::function<void()> f) { A->in(ms, f); }
static void rigSilent(bool on) { silent = on; }
static void rigAgain() { A->there = A->answered = A->up = false; A->replay = 0; A->kid = 0; rigNetwork(); }
static void rigRekey(bool pair) { if (pair) A->rekeyPair(); else A->rekeyGroup(); }
static unsigned rigFarewells() { return A->count(0xc0); }
static unsigned rigAuths() { return A->count(0xb0); }
static bool rigOffAir() { return false; }
/* the firmware forgets a station's keys with the station */
static bool rigKeys()
{
	bool in = false;
	for (auto &c : A->cmds) {
		if (c.id == WIDE_ID(DATA_PATH_GROUP, SEC_KEY_CMD)) in = ((const iwl_sec_key_cmd *)c.b.data())->action == FW_CTXT_ACTION_ADD;
		if (c.id == ADD_STA_KEY) in = !(((const iwl_mvm_add_sta_key_cmd_v1 *)c.b.data())->key_flags & STA_KEY_NOT_VALID);
		if (c.id == REMOVE_STA || c.id == WIDE_ID(MAC_CONF_GROUP, STA_REMOVE_CMD)) in = false;
	}
	return in;
}

int main(int argc, char **argv)
{
	kitQuiet = !getenv("LOUD");
	for (auto &c : cardList(argc > 1 ? argv[1] : nullptr)) {
		C = &c; card = c.name;
		allLeaves();
	}
	printf(bad ? "test_leave_iwl: %d FAILED\n" : "test_leave_iwl: ok, the next join began after %llu ms at most\n", bad ? (unsigned long long)bad : (unsigned long long)slowest);
	fflush(stdout); _exit(bad != 0);
}
