/* SPDX-License-Identifier: MIT */
/* Exercise the display guard against independent CPU and GPU windows. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../lkpi/xkpi_fbguard.h"

#define MIB (1ULL << 20)

/* The pitch field counts pixels minus one. A format change can leave
 * the footprint identical without preserving what is displayed. */
static void desktop_pitch(void)
{
	const uint32_t viewport = (768U << 16) | 1024;
	struct xkpi_fbguard_in in = { .vram_size = 256 * MIB, .fb_base_mc = 0x8000000000ULL };
	struct xkpi_fbguard_out out;
	in.pipe[0] = xkpi_fbguard_decode(0, 8, viewport, 1023, 0, 0x80, 1);
	assert(in.pipe[0].addr == in.fb_base_mc && in.pipe[0].pitch == 1024);
	assert(xkpi_fbguard_plan(&in, &out) && out.scanning == 1 && out.reserve_end == 3 * MIB);
	struct xkpi_fbguard_in before = in;
	in.pipe[0] = xkpi_fbguard_decode(0, 9, viewport, 1023, 0, 0x80, 1);
	assert(xkpi_fbguard_plan(&in, &out) && out.reserve_end == 3 * MIB);
	assert(!xkpi_fbguard_same(before.pipe, in.pipe));

	in.pipe[0] = xkpi_fbguard_decode(0, 8, viewport, 1151, 0, 0x80, 1);
	assert(xkpi_fbguard_plan(&in, &out) && out.reserve_end == 1152 * 768 * 4);
	in.pipe[0] = xkpi_fbguard_decode(0, 8, viewport, 1022, 0, 0x80, 1);
	assert(!xkpi_fbguard_plan(&in, &out) && !out.ok);
}

/* Keep the low 32 bits and only the bottom 16 of the high word. */
static void desktop_address(void)
{
	for (unsigned i = 0; i < 64; i++) {
		uint64_t bit = 1ULL << i;
		for (unsigned invert = 0; invert < 2; invert++) {
			uint64_t raw = invert ? ~bit : bit;
			struct xkpi_pipe p = xkpi_fbguard_decode(0, 8, 0, 0, (uint32_t)raw, (uint32_t)(raw >> 32), 1);
			assert(p.addr == (raw & 0xffffffffffffULL));
		}
	}
}

int main(void)
{
	desktop_address();
	desktop_pitch();
	struct xkpi_fbguard_in in = {0};
	struct xkpi_fbguard_out out;
	in.vram_size = 24576 * MIB;
	in.bar0_size = 256 * MIB;
	in.bar0_base = 0x900000000ULL;
	in.fb_base_mc = 0x8000000000ULL;
	in.gop_addr = in.bar0_base + 224 * MIB;
	in.gop_size = 32 * MIB;
	assert(xkpi_fbguard_plan(&in, &out) && out.gop_counted && out.reserve_end == 256 * MIB);
	/* The device owns enough VRAM, but the CPU cannot see the last page. */
	in.gop_size += 4096;
	assert(!xkpi_fbguard_plan(&in, &out) && !out.ok);
	in.gop_addr = in.bar0_base - 4096;
	assert(!xkpi_fbguard_plan(&in, &out));
	in.gop_addr = in.bar0_base + in.bar0_size;
	assert(xkpi_fbguard_plan(&in, &out) && !out.gop_counted);
	/* Another GPU owns the boot display. Only the UMA scanout needs space. */
	in.vram_size = 512 * MIB;
	in.aper_base = 0x700000000ULL;
	in.pipe[0] = xkpi_fbguard_decode(0, 8, (2160u << 16) | 3840, 4095, 0, 0x80, 1);
	assert(xkpi_fbguard_plan(&in, &out) && !out.gop_counted && out.reserve_end == 4096ULL * 2160 * 4);
	in.gop_addr = in.aper_base + 64 * MIB;
	in.gop_size = 16 * MIB;
	assert(xkpi_fbguard_plan(&in, &out) && out.gop_counted && out.reserve_end == 80 * MIB);
	in.gop_addr = UINT64_MAX - 1;
	assert(!xkpi_fbguard_plan(&in, &out));
	in.gop_size = 0;
	in.pipe[0].addr = in.fb_base_mc - 4096;
	assert(!xkpi_fbguard_plan(&in, &out));
	in.pipe[0].addr = in.fb_base_mc;
	in.pipe[0].width = 0;
	assert(!xkpi_fbguard_plan(&in, &out));
	in.pipe[0].width = 3840;
	in.pipe[0].height = UINT32_MAX;
	in.pipe[0].pitch = UINT32_MAX;
	assert(!xkpi_fbguard_plan(&in, &out));
	/* The check after amdgpu's start: any one thing the panel is read by, changed in any pipe, is not "as before". */
	struct xkpi_pipe was[XKPI_FBGUARD_PIPES] = {0}, now[XKPI_FBGUARD_PIPES];
	for (int i = 0; i < XKPI_FBGUARD_PIPES; i++)
		for (int field = 0; field < 7; field++) {
			memcpy(now, was, sizeof(now));
			assert(xkpi_fbguard_same(was, now));
			switch (field) {
			case 0: now[i].otg_enabled++; break;
			case 1: now[i].hubp_blank++; break;
			case 2: now[i].addr++; break;
			case 3: now[i].pitch++; break;
			case 4: now[i].width++; break;
			case 5: now[i].height++; break;
			default: now[i].format++; break;
			}
			assert(!xkpi_fbguard_same(was, now));
		}
	puts("Radeon desktop display guard passed");
	return 0;
}
