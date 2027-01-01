/*
 * 802.11v in a backend: which received action frame is handed to the front end (wifiMoveAsked()), and the place where its
 * answer (sendAction()) waits for the control thread.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef ANX_BTM_LINK_H
#define ANX_BTM_LINK_H
#include <string.h>
#include "btm_cap.h"

/* F: a management frame that passed the check of protected management frames where the link has them, without CCMP header and MIC. A whole one,
 * from our access point to us alone, that holds a request to move? To everybody it is never one to follow */
static inline bool anxBtmFrame(const uint8_t *f, size_t len, const uint8_t *mac, const uint8_t *bssid)
{
	return len >= 24 + 2 && (f[0] & 0xfc) == 0xd0 && !(f[1] & 4) && !(f[22] & 0x0f) && !memcmp(f + 4, mac, 6) &&
	    !memcmp(f + 10, bssid, 6) && !memcmp(f + 16, bssid, 6) && f[24] == 10 && f[25] == 7;
}

/* one answer, under the backend's lock for events. A newer one takes the place of one that was not sent yet */
struct AnxActionOut {
	uint8_t body[32];
	uint32_t len;
	bool put(const uint8_t *b, size_t n)
	{
		if (!b || n < 2 || n > sizeof body)
			return false;
		memcpy(body, b, n);
		len = (uint32_t)n;
		return true;
	}
	uint32_t take(uint8_t *out)
	{
		const uint32_t n = len;
		memcpy(out, body, n);
		len = 0;
		return n;
	}
	void drop() { len = 0; }
};
#endif
