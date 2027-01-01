/* Host test of src/wpa/rx_rules.h: which key messages in clear a protected link takes and answers in clear.
 * SPDX-License-Identifier: BSD-3-Clause */
#include <stdio.h>
#include <stdlib.h>
#include "../src/wpa/rx_rules.h"

static int fails;
static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

static const uint8_t own[6] = { 0x02, 1, 2, 3, 4, 5 }, ap[6] = { 0x0a, 1, 2, 3, 4, 5 };
enum { kThree = 0x13ca, kFour = 0x030a, kLen = 14 + 99 };

/* a key message of the access point, COUNTER in every byte's place of its own */
static void make(uint8_t f[kLen], unsigned info, uint8_t counter)
{
	memset(f, 0, kLen);
	memcpy(f, own, 6); memcpy(f + 6, ap, 6);
	f[12] = 0x88; f[13] = 0x8e; f[14] = 2; f[15] = 3; f[18] = 2;
	f[19] = (uint8_t)(info >> 8); f[20] = (uint8_t)info;
	for (int i = 0; i < 8; i++) f[23 + i] = (uint8_t)(counter + i);
}
static int takes(struct anx_clear4 *c, unsigned info, uint8_t counter)
{
	uint8_t f[kLen];
	make(f, info, counter);
	return anx_clear4_rx(c, f, sizeof f, own, ap);
}
static int leaves(const struct anx_clear4 *c, unsigned info, uint8_t counter)
{
	uint8_t f[kLen];
	make(f, info, counter);
	return anx_clear4_tx(c, f + 14, 99);
}

int main(void)
{
	struct anx_clear4 c;
	uint8_t f[kLen];
	unsigned i, n;
	anx_clear4_reset(&c);
	check("nothing leaves in clear before a message 3", !leaves(&c, kFour, 1));
	check("message 1, a group key and message 1 with a check value", !takes(&c, 0x008a, 1) && !takes(&c, 0x1382, 1) && !takes(&c, 0x018a, 1));
	check("... and nothing leaves for them", !leaves(&c, kFour, 1));
	/* of all 65536 kinds only those with pairwise, install, ack and MIC */
	for (i = n = 0; i < 65536; i++) {
		int want = (i & 0x01c8) == 0x01c8;
		anx_clear4_reset(&c);
		n += takes(&c, i, 1) != want || c.asked != want;
	}
	check("of all kinds of key message only message 3", !n);
	/* one changed byte of the addresses, the type or the kind of packet, and one cut short */
	for (i = n = 0; i < 16; i++) {
		if (i == 14) continue;                          /* (the version of 802.1X says nothing) */
		anx_clear4_reset(&c); make(f, kThree, 1); f[i] ^= 1;
		n += anx_clear4_rx(&c, f, sizeof f, own, ap) || c.asked;
	}
	check("only to us, from the access point, an EAPOL-Key frame", !n);
	for (i = n = 0; i < kLen; i++) {
		uint8_t *cut = malloc(i ? i : 1);               /* (its end is where the sanitizer looks) */
		anx_clear4_reset(&c); make(f, kThree, 1); memcpy(cut, f, i);
		n += anx_clear4_rx(&c, cut, i, own, ap) || c.asked;
		free(cut);
	}
	check("not cut short", !n);

	anx_clear4_reset(&c);
	check("message 3", takes(&c, kThree, 1));
	check("its message 4 leaves in clear, a second one too", leaves(&c, kFour, 1) && leaves(&c, kFour, 1) && leaves(&c, 0x0308, 1));
	for (i = n = 0; i < 65536; i++) n += leaves(&c, i, 1) != ((i & 0x03c8) == 0x0308);
	check("of all kinds of answer only message 4", !n);
	for (i = n = 0; i < 8; i++) { make(f, kFour, 1); f[23 + i] ^= 0x80; n += anx_clear4_tx(&c, f + 14, 99); }
	check("... with the counter of that message 3", !n);
	for (i = 97; i < 99; i++) { make(f, kFour, 1); f[14 + i] = 1; n += anx_clear4_tx(&c, f + 14, 99); }
	make(f, kFour, 1); n += anx_clear4_tx(&c, f + 14, 98); f[15] = 0; n += anx_clear4_tx(&c, f + 14, 99);
	check("... without data, whole, an EAPOL-Key frame", !n);
	check("a message 3 again: its counter counts, not the last one's", takes(&c, kThree, 9) && leaves(&c, kFour, 9) && !leaves(&c, kFour, 1));

	anx_clear4_keyed(&c);
	check("the access point used the key: no message 4 leaves in clear", !leaves(&c, kFour, 9));
	check("... no message 3 is taken", !takes(&c, kThree, 10) && !leaves(&c, kFour, 10));
	anx_clear4_reset(&c);
	check("a new link", !leaves(&c, kFour, 10) && takes(&c, kThree, 1) && leaves(&c, kFour, 1));
	puts(fails ? "FAILED" : "all passed");
	return fails != 0;
}
