/*
 * What a station takes from its access point once the keys are set: everything else must have been decrypted.
 * Plain C, so the kext and the host test build the same file.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef ANX_RX_RULES_H
#define ANX_RX_RULES_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

/*
 * Key messages in clear once the pairwise key is in. Our message 4 may get lost: the access point has no key then, repeats message 3 in clear
 * and can read only an answer in clear [802.11, 12.7.6.4]. That message 3 and its message 4 are all that passes, and only until the access point
 * has sent something under the key. A message 1 above all is not answered: it has no MIC, anybody can write one, and our message 2 in clear is
 * what a password is guessed with. The MIC of message 3 is checked above (anx_wpa_input(), or macOS), which answers a good one alone; so the
 * answer is looked at as well before it leaves in clear.
 * The receiving side writes this, the sending side only reads it: a counter read half way sends the answer under the key, and the access
 * point asks again.
 */
struct anx_clear4 {
	volatile uint8_t keyed;                 /* the access point has used the pairwise key */
	volatile uint8_t asked;                 /* COUNTER is a message 3's that came in clear */
	volatile uint8_t counter[8];            /* its replay counter: message 4 repeats it */
};

/* a new link */
static inline void anx_clear4_reset(struct anx_clear4 *c)
{
	c->asked = 0;
	c->keyed = 0;
}

/* a frame to us alone came under the pairwise key, with a fresh packet number */
static inline void anx_clear4_keyed(struct anx_clear4 *c)
{
	c->keyed = 1;
	c->asked = 0;
}

/* an unencrypted Ethernet frame: 1 if it goes on while the keys are set */
static inline int anx_clear4_rx(struct anx_clear4 *c, const uint8_t *eth, size_t len, const uint8_t own[6], const uint8_t ap[6])
{
	const uint8_t *p = eth + 14;
	/* EAPOL-Key with its fixed part whole, to us and from the access point itself; pairwise, install, ack, MIC */
	if (c->keyed || len < 14 + 99 || eth[12] != 0x88 || eth[13] != 0x8e || memcmp(eth, own, 6) || memcmp(eth + 6, ap, 6) ||
	    p[1] != 3 || (p[5] & 0x01) != 0x01 || (p[6] & 0xc8) != 0xc8)
		return 0;
	c->asked = 0;
	__sync_synchronize();
	for (int i = 0; i < 8; i++)
		c->counter[i] = p[9 + i];
	__sync_synchronize();
	c->asked = 1;
	return 1;
}

/* an EAPOL packet of ours (what follows the ethertype) while the keys are set: 1 if it leaves in clear, as message 4 to that message 3 */
static inline int anx_clear4_tx(const struct anx_clear4 *c, const uint8_t *p, size_t len)
{
	/* pairwise, MIC, secure; no install, no ack; no key data, which message 2 has */
	if (!c->asked || c->keyed || len < 99 || p[1] != 3 || (p[5] & 0x03) != 0x03 || (p[6] & 0xc8) != 0x08 || p[97] || p[98])
		return 0;
	for (int i = 0; i < 8; i++)
		if (c->counter[i] != p[9 + i])
			return 0;
	return 1;
}

#endif
