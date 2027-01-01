/* SPDX-License-Identifier: MIT */
/* btname.h: when an adapter carries the other name, and when it gets its own back */
#include <stdio.h>
#include "../btname.h"

int main(void)
{
	unsigned bad = 0, n = 0;
#define IS(what, want) do { n++; if ((what) != (want)) bad++, printf("BAD line %d: " #what "\n", __LINE__); } while (0)
	for (int i = 0; i < 8; i++)             /* on every machine: not switched off, one value or both missing */
		IS(btname_wanted(i & 1, i & 2, i & 4), i == 0 || i == 2 || i == 4);
	IS(btname_next(false, false, false, 0), BTNAME_WAIT);
	IS(btname_next(false, true, false, 1000), BTNAME_WAIT);
	IS(btname_next(false, false, true, BTNAME_MS - 1), BTNAME_WAIT);
	IS(btname_next(false, true, true, 0), BTNAME_BACK_WRITTEN);
	IS(btname_next(false, true, true, BTNAME_MS), BTNAME_BACK_WRITTEN);
	IS(btname_next(false, false, false, BTNAME_MS), BTNAME_BACK_LATE);
	IS(btname_next(false, true, false, BTNAME_MS), BTNAME_BACK_LATE);
	IS(btname_next(true, true, true, BTNAME_MS), BTNAME_LEFT);
	IS(btname_next(true, false, false, 0), BTNAME_LEFT);
	IS(btname_service("pid 462, bluetoothd"), 462);
	IS(btname_service("pid 462, bluetoothdx"), 0);
	IS(btname_service("bid 462, bluetoothd"), 0);
	IS(btname_service("pid 99999999999999999999, bluetoothd"), 0);
	IS(btname_service("pid 90, blued"), false);
	IS(btname_service(", bluetoothd"), false);
	IS(btname_service(0), false);
	uint64_t ran = 0;                       /* 10 minutes without the service: the name stays */
	for (int i = 0; i < 1200; i++)
		ran = btname_ran(ran, false, 500);
	IS(btname_next(false, false, false, ran), BTNAME_WAIT);
	ran = btname_ran(ran, true, 3600000);   /* the machine slept an hour */
	IS(btname_next(false, false, false, ran), BTNAME_WAIT);
	int looks = 0;                          /* then the service runs and writes nothing */
	for (; btname_next(false, false, false, ran) == BTNAME_WAIT && looks < 1000; looks++)
		ran = btname_ran(ran, true, 500);
	IS(looks, 238);
	IS(btname_put(false, false), true);     /* an adapter without a name, as Intel's: named all the same */
	IS(btname_put(true, true), true);
	IS(btname_put(true, false), false);
	IS(btname_undo(false, true), BTNAME_REMOVE);
	IS(btname_undo(true, true), BTNAME_RESTORE);
	IS(btname_undo(false, false), BTNAME_KEEP);
	IS(btname_undo(true, false), BTNAME_KEEP);
	printf("name: %u checks, %u failed\n", n, bad);
	return bad != 0;
}
