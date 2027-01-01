/* SPDX-License-Identifier: MIT */
/* The number a Bluetooth controller is shown under. Apple's Bluetooth service (26C62) drives a USB controller only when the
 * vendor and product of its node are on its list, and every maker's chip speaks the same HCI. The list as observed: all of
 * 0a12 and 0a5c, 0b05:190e, and seven numbers of MediaTek's MT7922. Those seven are NOT left as they are: for them the service
 * starts a MediaTek loader of its own, which wants a file macOS doesn't have ("MtkLoadRomPatch: please assign a rom patch",
 * STATUS 114), and Bluetooth stays off, whether the chip runs or not. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { BTID_SHOWN = 0x0a120001 };

/* makers all of whose controllers the service takes as they are: this driver has no business with them */
static inline bool btid_untouched(uint32_t vendor) { return vendor == 0x0a12 || vendor == 0x0a5c; }

/* vendor << 16 | product: the service takes it, and as an ordinary controller */
static inline bool btid_plain(uint32_t ids)
{
	return btid_untouched(ids >> 16) || ids == 0x0b05190e;
}

/* a Bluetooth controller by its class and on no list of ours: may it be asked what it is? Not where a loader or Apple's own
 * driver knows better: Intel's others and Qualcomm's (0cf3) are no use before their firmware, Realtek and MediaTek have rows */
static inline bool btid_ask(uint32_t ids)
{
	uint32_t v = ids >> 16;
	if (v == 0x8087)
		return ids == 0x808707da;       /* the 6235's: runs from its ROM */
	return !btid_untouched(v) && v != 0x05ac && v != 0x0cf3 && v != 0x0bda && v != 0x0e8d;
}

/* the manufacturer's name in the device itself, "MediaTek Inc." */
static inline bool btid_mediatek(const char *s)
{
	static const char n[] = "mediatek";
	unsigned i = 0;
	while (s && n[i] && (s[i] | 0x20) == n[i])
		i++;
	return !n[i];
}

/* what the node should say: its own number when the service takes it for what it is */
static inline uint32_t btid_shown(uint32_t ids) { return btid_plain(ids) ? ids : (uint32_t)BTID_SHOWN; }
