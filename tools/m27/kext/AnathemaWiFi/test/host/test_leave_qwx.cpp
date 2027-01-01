/* A leave while the keys are agreed on, in the Qualcomm driver (host test): the card and the access point of test_wpa3_qwx.cpp, the cases
 * of leave_cases.h. Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause */
#define main wpa3_main
#include "test_wpa3_qwx.cpp"
#undef main
#define LEAVE_BACKEND QwxBackend
#include "leave_cases.h"
#include "leave_wpa3.h"
static void rigCard() {}
static bool rigOffAir() { return false; }
static bool rigKeys() { return card.key; }

int main()
{
	{ const struct itimerval t = { { 0, 0 }, { 300, 0 } }; signal(SIGVTALRM, circles); setitimer(ITIMER_VIRTUAL, &t, nullptr); }
	kitQuiet = !getenv("LOUD");
	allLeaves();
	printf(bad ? "test_leave_qwx: %d FAILED\n" : "test_leave_qwx: ok, the next join began after %llu ms at most\n", bad ? (unsigned long long)bad : (unsigned long long)slowest);
	fflush(stdout); _exit(bad != 0);
}
