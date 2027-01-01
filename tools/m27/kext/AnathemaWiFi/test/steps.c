// steps.c: the count that ends a planted fault whose test would never end. Linked (with -fsanitize-coverage=trace-pc-guard on the test and the
// driver code in it) only into such a build: every branch taken is a step, and after STEPS of them the run says so and ends red. A count, not a
// time: the same on a fast computer, a slow one and a loaded one. STEPS_SHOW=1 prints the number as it grows and at the end, to set the limit from.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint64_t steps, limit, every;

static void show(void) { fprintf(stderr, "steps: %llu\n", (unsigned long long)steps); }

void __sanitizer_cov_trace_pc_guard_init(uint32_t *a, uint32_t *b)
{
	if (!limit) {
		const char *e = getenv("STEPS");
		limit = e ? strtoull(e, 0, 0) : 0;
		if (!limit)
			limit = 8000000000ull;	/* the longest unchanged test takes 1.9e9, at some 100e6 a second */
		if (getenv("STEPS_SHOW")) {
			every = 50000000;	/* a test that leaves by _exit shows no last number */
			atexit(show);
		}
	}
	while (a < b)
		*a++ = 1;
}

void __sanitizer_cov_trace_pc_guard(uint32_t *g)
{
	(void)g;
	uint64_t at = __atomic_add_fetch(&steps, 1, __ATOMIC_RELAXED);
	if (every && at % every == 0)
		fprintf(stderr, "steps: %llu\n", (unsigned long long)at);
	if (at != limit)
		return;
	char s[80];
	int n = snprintf(s, sizeof s, "\nFAIL: no end after %llu steps of the test\n", (unsigned long long)limit);
	if (write(1, s, (size_t)n) == n)
		_exit(1);
	_exit(2);
}
