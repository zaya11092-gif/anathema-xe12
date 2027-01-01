/*
 * card_silent.h: is a card that answers nothing but ones really gone? A slot that lost its power, or an empty one, reads as ones for good.
 * A healthy card can do so for a moment too, while its link to the PC recovers: a hole of 50 ms under traffic, planted in a VM, made a
 * restart of 2 s out of nothing, for under load two looks come within microseconds. So the time counts, not the number of looks:
 * half a second, as rtw89_sta.c's silent_twice(). SPDX-License-Identifier: MIT
 */
#pragma once
#include <stdint.h>

enum { kCardSilentMs = 500 };

/* at every look: `since` is the driver's (0 = it answered last time; set it to 0 at each start), `now` in ms. true = it is gone */
static inline int cardSilent(uint64_t *since, int ones, uint64_t now)
{
	if (!ones) {
		*since = 0;
		return 0;
	}
	if (!*since)
		*since = now ? now : 1;
	return now - *since >= kCardSilentMs && now > *since;
}
