/*
 * 802.11v: whether the access point speaks BSS transition, and the element that tells it that we do.
 * Plain C, so the kexts and the host test build the same file.
 *
 * Copyright (c) 2026 the Anathema project. SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef ANX_BTM_CAP_H
#define ANX_BTM_CAP_H
#include <stdint.h>
#include <stddef.h>

enum { ANX_BTM_CAP_LEN = 5 };

/* Extended Capabilities (127), bit 19, into OUT, which has ROOM bytes: ANX_BTM_CAP_LEN, or 0 where the front end doesn't follow requests (ON),
 * the access point (IES: its beacon or probe response) doesn't send any, or there is no room */
static inline size_t anx_btm_cap(uint8_t *out, size_t room, int on, const uint8_t *ies, size_t len)
{
	size_t o = 0;
	if (!on || !ies || room < ANX_BTM_CAP_LEN)
		return 0;
	while (len - o >= 2 && len - o - 2 >= ies[o + 1]) {
		if (ies[o] == 127 && ies[o + 1] >= 3) {
			if (!(ies[o + 4] & 8))
				return 0;
			out[0] = 127; out[1] = 3;
			out[2] = 0; out[3] = 0; out[4] = 8;
			return ANX_BTM_CAP_LEN;
		}
		o += 2 + (size_t)ies[o + 1];
	}
	return 0;
}
#endif
