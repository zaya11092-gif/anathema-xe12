/* SPDX-License-Identifier: MIT */
/* btagain.h: when the chip is brought to its beginning between two readers, and when not */
#include <stdio.h>
#include "../btagain.h"
static int bad, n;
#define CHECK(x) do { n++; if (!(x)) { printf("test_again.c:%d: %s\n", __LINE__, #x); bad = 1; } } while (0)

static struct btagain a;
static uint64_t t;
static enum btagain_next look(bool alive, bool open, bool off) { return btagain_look(&a, t, alive, open, off); }

int main(void)
{
	t = 500000;
	btagain_new(&a, t);
	btagain_closed(&a, 0, t + 5);   /* still our own close, from the load */
	CHECK(look(false, false, false) == BTAGAIN_NO);
	CHECK(look(false, false, false) == BTAGAIN_NO);         /* nobody had it yet */

	btagain_closed(&a, 400, t);     /* ended hard: at once */
	CHECK(look(false, false, false) == BTAGAIN_NOW);
	btagain_ended(&a, BTAGAIN_DONE, a.times, t, t + 10);
	t += 10;
	CHECK(look(false, false, false) == BTAGAIN_NO);         /* once is enough */

	btagain_closed(&a, 400, t);     /* closed, and still there: may open it again */
	CHECK(look(true, false, false) == BTAGAIN_LATER);
	CHECK(btagain_wait(&a, t) == BTAGAIN_QUICK_MS);         /* launchd starts the next one in the same milliseconds */
	CHECK(btagain_wait(&a, t + BTAGAIN_QUICK_FOR_MS) == BTAGAIN_SOON_MS);
	t += 60000;
	CHECK(look(true, false, false) == BTAGAIN_LATER);
	CHECK(btagain_wait(&a, t) == BTAGAIN_LATE_MS);
	CHECK(look(false, false, false) == BTAGAIN_NOW);        /* now it is gone */
	CHECK(look(true, true, false) == BTAGAIN_NO);           /* it opened it again */
	CHECK(look(false, false, false) == BTAGAIN_NO);

	btagain_closed(&a, 399, t);     /* an echo of our own close, or we would never come to an end */
	CHECK(look(false, false, false) == BTAGAIN_NOW);
	btagain_ended(&a, BTAGAIN_DONE, a.times, t, t);
	btagain_closed(&a, 0, t + 30);
	CHECK(look(false, false, false) == BTAGAIN_NO);
	btagain_closed(&a, 400, t + 30);        /* a reader that was seen counts at any time */
	CHECK(look(false, false, false) == BTAGAIN_LATER);
	t += 30;
	CHECK(look(false, false, false) == BTAGAIN_NOW);
	btagain_ended(&a, BTAGAIN_DONE, a.times, t, t);
	t += BTAGAIN_ECHO_MS;
	btagain_closed(&a, 0, t);       /* not known who: it may still be there */
	CHECK(look(false, false, false) == BTAGAIN_LATER);
	t += BTAGAIN_UNKNOWN_MS;
	CHECK(look(false, false, false) == BTAGAIN_NOW);

	btagain_ended(&a, BTAGAIN_DONE, a.times, t, t);
	t += 5 * BTAGAIN_ECHO_MS;
	btagain_closed(&a, 0, t);       /* a late echo of that: no second time, or it goes on for good */
	CHECK(!a.left);
	CHECK(look(false, true, false) == BTAGAIN_NO);          /* now somebody has it */
	btagain_closed(&a, 0, t);       /* and closes it */
	CHECK(a.left);
	t += BTAGAIN_UNKNOWN_MS;
	btagain_ended(&a, BTAGAIN_DONE, a.times, t, t);
	btagain_closed(&a, 400, t);     /* one that was seen counts, and after it an unknown one */
	btagain_ended(&a, BTAGAIN_DONE, a.times, t, t);
	t += BTAGAIN_ECHO_MS;
	btagain_closed(&a, 0, t);
	CHECK(a.left);
	btagain_ended(&a, BTAGAIN_DONE, a.times, t, t);
	btagain_new(&a, t);             /* another adapter */
	t += BTAGAIN_ECHO_MS;
	btagain_closed(&a, 0, t);
	CHECK(a.left);

	uint32_t mine = a.times;        /* our own close, heard while we settle and long after we had it last (SEEN: every 1.5 s for good) */
	t += BTAGAIN_UNKNOWN_MS;
	btagain_began(&a);
	btagain_closed(&a, 0, t + 10);
	btagain_ended(&a, BTAGAIN_DONE, mine, t, t + 14);
	CHECK(!a.left);
	CHECK(look(false, false, false) == BTAGAIN_NO);
	mine = a.times;
	btagain_began(&a);
	btagain_closed(&a, 402, t + 10);        /* one that was seen counts even then */
	btagain_ended(&a, BTAGAIN_DONE, mine, t, t + 14);
	CHECK(a.left);
	mine = a.times;
	btagain_began(&a);
	btagain_ended(&a, BTAGAIN_DONE, mine, t, t);
	CHECK(!a.left);                 /* and after the settling an unknown one counts again */
	t += BTAGAIN_ECHO_MS;
	btagain_closed(&a, 0, t);
	CHECK(a.left);

	btagain_closed(&a, 400, t);     /* in a sleep: afterwards */
	CHECK(look(false, false, true) == BTAGAIN_LATER);
	t += 3600000;
	CHECK(look(false, false, true) == BTAGAIN_LATER);
	CHECK(look(false, false, false) == BTAGAIN_NOW);
	btagain_ended(&a, BTAGAIN_BROKEN, a.times, t, t);          /* the next sleep came while we were at it */
	CHECK(look(false, false, true) == BTAGAIN_LATER);
	CHECK(look(false, false, false) == BTAGAIN_NOW);

	uint32_t was = a.times;         /* closed anew while we were at it */
	btagain_closed(&a, 401, t);
	btagain_ended(&a, BTAGAIN_DONE, was, t, t);
	CHECK(look(false, false, false) == BTAGAIN_NOW);

	uint64_t from = t;              /* can't be opened: a few times, further and further apart, then it is left */
	int tries = 0;
	while (look(false, false, false) != BTAGAIN_NO && t - from < 60000) {
		if (look(false, false, false) == BTAGAIN_NOW) {
			tries++;
			btagain_ended(&a, BTAGAIN_TAKEN, a.times, t, t);
		}
		t++;
	}
	CHECK(tries == BTAGAIN_TRIES);
	CHECK(t - from > 1000 && t - from < 3000);
	btagain_closed(&a, 402, t);     /* the next end counts from the beginning */
	CHECK(look(false, false, false) == BTAGAIN_NOW);
	CHECK(a.tries == 0);
	btagain_ended(&a, BTAGAIN_DONE, a.times, t, t);

	btagain_closed(&a, 403, t);
	btagain_new(&a, t);              /* another adapter */
	CHECK(look(false, false, false) == BTAGAIN_NO);
	btagain_closed(&a, 0, t + BTAGAIN_ECHO_MS - 1);
	CHECK(look(false, false, false) == BTAGAIN_NO);
	btagain_closed(&a, 0, t += BTAGAIN_ECHO_MS);    /* a reader nobody saw */
	t += BTAGAIN_UNKNOWN_MS;
	CHECK(look(false, false, false) == BTAGAIN_NOW);
	btagain_ended(&a, BTAGAIN_DONE, a.times, t, t + BTAGAIN_SLOW_MS - 1);

	for (int i = 0; i < 20; i++) {  /* slow each time, but seldom: always done */
		btagain_closed(&a, 500, t += BTAGAIN_SOON_AFTER_MS);
		CHECK(look(false, false, false) == BTAGAIN_NOW);
		btagain_ended(&a, BTAGAIN_DONE, a.times, t - BTAGAIN_SLOW_MS, t);
	}
	t += BTAGAIN_SOON_AFTER_MS;
	int done = 0;                   /* one service after the other can't use it, for an hour: the launcher's rests must come to bear */
	for (int i = 0; i < 120; i++) {
		btagain_closed(&a, 501, t += 30000);
		if (look(false, false, false) == BTAGAIN_NOW) {
			done++;
			btagain_ended(&a, BTAGAIN_DONE, a.times, t - 2000, t);
			btagain_new(&a, t);     /* never answered, enumerated anew */
		}
	}
	CHECK(done >= BTAGAIN_SLOWS * 4 && done <= BTAGAIN_SLOWS * 6);
	t += BTAGAIN_REST_MS;           /* five slow ones and a quick one: no rest */
	for (int i = 0; i < 40; i++) {
		btagain_closed(&a, 502, t += 1000);
		CHECK(look(false, false, false) == BTAGAIN_NOW);
		btagain_ended(&a, BTAGAIN_DONE, a.times, t - (i % 6 == 5 ? 17 : 1900), t);
	}
	printf("again: %d checks, %s\n", n, bad ? "FAILED" : "ok");
	return bad;
}
