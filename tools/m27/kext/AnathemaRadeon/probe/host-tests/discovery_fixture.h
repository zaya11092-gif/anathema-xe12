// SPDX-License-Identifier: MIT
// Single-die discovery record with invented register bases, shared by the Linux host tests.
#pragma once
#include <string.h>
#include "../radeon_probe.h"

static uint8_t bin[RP_DISCOVERY_TMR_SIZE];
static size_t at;
static void w8(size_t o, unsigned v) { bin[o] = (uint8_t)v; }
static void w16(size_t o, unsigned v) { w8(o, v); w8(o + 1, v >> 8); }
static void w32(size_t o, uint32_t v) { w16(o, v); w16(o + 2, v >> 16); }
static uint16_t sum(size_t o, size_t n) { uint16_t s = 0; while (n--) s += bin[o++]; return s; }

struct ipdef { unsigned hw, inst, maj, min, rev, var, sub, nbase; };
// binary_header, ip_discovery_header (version iv, 64-bit bases if wide), one die; returns binary size
static size_t build(const struct ipdef *ips, int n, int iv, int wide)
{
	memset(bin, 0, sizeof(bin));
	size_t ih = 0x60, die = ih + 0x50;  // header 0x34 bytes, ip header 0x4c; leave gaps like the real table
	w32(ih, 0x53445049); w16(ih + 4, iv); w32(ih + 8, 0); w16(ih + 12, 1);
	w16(ih + 14, 0); w16(ih + 16, die);  // die_info[0]
	if (wide) w8(ih + 14 + 64, 1);       // base_addr_64_bit after die_info[16]
	w16(die, 0); w16(die + 2, n);
	at = die + 4;
	for (int i = 0; i < n; i++) {
		w16(at, ips[i].hw); w8(at + 2, ips[i].inst); w8(at + 3, ips[i].nbase);
		w8(at + 4, ips[i].maj); w8(at + 5, ips[i].min); w8(at + 6, ips[i].rev); w8(at + 7, ips[i].sub | ips[i].var << 4);
		at += 8;
		for (unsigned k = 0; k < ips[i].nbase; k++) {
			if (wide) { w32(at, 0x1000 * (i + 1) + k); w32(at + 4, 0xabc0); at += 8; }  // upper half: ASIC-specific bits
			else { w32(at, 0x1000 * (i + 1) + k); at += 4; }
		}
	}
	size_t ipsize = at - ih;
	w16(ih + 6, ipsize);
	// binary header: signature, version 1.0, checksum, size, table_list[IP_DISCOVERY]
	w32(0, 0x28211407); w16(4, 1); w16(6, 0);
	w16(12, ih); w16(14, sum(ih, ipsize)); w16(16, ipsize);
	w16(10, at);
	w16(8, sum(10, at - 10));
	return at;
}
