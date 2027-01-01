/* SPDX-License-Identifier: MIT */
/* The next reader. Apple's Bluetooth service (26C62) can end at any moment, by itself, by hand or by a crash, and launchd starts
 * it again at once, with the same adapter still in. What the old one left in the chip is then the new one's: the end of an event
 * whose beginning is gone, results of a search nobody asked for any more, or a chip that swallows the answer to the first RESET
 * because it was searching (seen with a real adapter, once in 26 times). The service sends one RESET, waits 10 s and then leaves
 * the adapter alone for good. So between two readers we have the adapter for a moment and bring the chip to its beginning.
 * Only once the old reader is gone: one that closed its adapter and lives on may open it again at once.
 * No IOKit here: test/test_again.c plays the kernel. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum {
	BTAGAIN_QUICK_MS = 2,           /* a process that ends is gone at once, and launchd as quick */
	BTAGAIN_QUICK_FOR_MS = 300,
	BTAGAIN_SOON_MS = 20,           /* how often we look whether the old reader is gone, at first */
	BTAGAIN_LATE_MS = 1000,         /* and after BTAGAIN_FIRST_MS: a service that is stopped in order closes first and may take its time */
	BTAGAIN_FIRST_MS = 30000,
	BTAGAIN_ECHO_MS = 1000,         /* closed so soon after we had it, and no reader seen: that was still us. The
	                                 * interfaces of a configuration that ends close the device in their own time, from macOS's threads */
	BTAGAIN_UNKNOWN_MS = 1500,      /* a reader nobody saw may still be there and open it again: it had it for less than a second, no search yet */
	BTAGAIN_SEEN_MS = 10000,        /* so long after we had it we look often who takes it */
	BTAGAIN_SLOW_MS = 250,          /* a chip that takes longer, or never answers, is seen as gone by the launcher meanwhile (hidden),
	                                 * and its count of short runs begins anew. So that is not done for good: */
	BTAGAIN_SLOWS = 6,              /* so many in a row, each soon after the one before, then the chip is left as it is for a while */
	BTAGAIN_SOON_AFTER_MS = 120000, /* the launcher's own limit for a short run */
	BTAGAIN_REST_MS = 600000,
	BTAGAIN_TRIES = 7,              /* to open it, 20 ms to 1.3 s apart: a dying process closes one thing after the other */
};

struct btagain {
	bool left;                      /* a reader closed the adapter, and nobody brought the chip to its beginning since */
	int by;                         /* its process, 0: not known */
	uint8_t tries;
	uint32_t times;                 /* closed so often: a close while we are at it counts anew */
	uint64_t at, next;
	bool blind;                     /* brought to its beginning after a reader nobody saw, and none was seen since: on a busy PC the
	                                 * echo comes later than BTAGAIN_ECHO_MS, and each time would bring the next (seen, 10 in a row) */
	bool busy;                      /* we have it ourselves: a close nobody else is known for is our own */
	uint64_t had;                   /* we had it until then */
	uint8_t slows;                  /* these two outlive the adapter: it may have been enumerated anew because it never answered */
	uint64_t slow;
};
enum btagain_next { BTAGAIN_NO, BTAGAIN_LATER, BTAGAIN_NOW };
enum btagain_end {
	BTAGAIN_DONE,                   /* the chip is at its beginning, or is enumerated anew */
	BTAGAIN_TAKEN,                  /* could not be opened */
	BTAGAIN_BROKEN,                 /* broken off: a sleep, macOS goes down */
};

static inline void btagain_new(struct btagain *a, uint64_t now) { a->left = a->blind = a->busy = false; a->had = now; }
static inline void btagain_began(struct btagain *a) { a->busy = true; }
static inline void btagain_closed(struct btagain *a, int by, uint64_t now)
{
	if (!by && (a->busy || a->blind || now - a->had < BTAGAIN_ECHO_MS))
		return;
	if (a->slows >= BTAGAIN_SLOWS && now - a->slow < BTAGAIN_REST_MS)
		return;
	a->left = true;
	if (by)
		a->blind = false;
	a->by = by;
	a->tries = 0;
	a->times++;
	a->at = now;
	a->next = now + (by ? 0 : BTAGAIN_UNKNOWN_MS);
}
/* `alive`: the process that closed it still runs; `open`: somebody has the adapter; `off`: asleep or going down */
static inline enum btagain_next btagain_look(struct btagain *a, uint64_t now, bool alive, bool open, bool off)
{
	if (open)
		a->left = a->blind = false;        /* too late, the new reader is there. Its own end counts anew */
	if (!a->left)
		return BTAGAIN_NO;
	return off || alive || now < a->next ? BTAGAIN_LATER : BTAGAIN_NOW;
}
/* `times`: as it was when we began, at `since` */
static inline void btagain_ended(struct btagain *a, enum btagain_end how, uint32_t times, uint64_t since, uint64_t now)
{
	a->had = now;
	a->busy = false;
	if (how == BTAGAIN_DONE) {
		if (now - since < BTAGAIN_SLOW_MS)
			a->slows = 0;
		else {
			a->slows = a->slows && now - a->slow < BTAGAIN_SOON_AFTER_MS ? a->slows + 1 : 1;
			a->slow = now;
		}
	}
	if (a->times != times)
		return;
	if (how == BTAGAIN_DONE)
		a->blind = !a->by;
	if (how == BTAGAIN_DONE || (how == BTAGAIN_TAKEN && ++a->tries >= BTAGAIN_TRIES))
		a->left = false;
	a->next = now + (how == BTAGAIN_TAKEN ? 10u << a->tries : 0);
}
static inline uint32_t btagain_wait(const struct btagain *a, uint64_t now) { return now - a->at < BTAGAIN_QUICK_FOR_MS ? BTAGAIN_QUICK_MS : now - a->at < BTAGAIN_FIRST_MS ? BTAGAIN_SOON_MS : BTAGAIN_LATE_MS; }
