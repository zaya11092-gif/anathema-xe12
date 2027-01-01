/* SPDX-License-Identifier: MIT */
/* scanout/xtx_guard.h on a synthetic register BAR and made-up addresses. Builds as C and as C++. */
#include "../scanout/xtx_guard.h"
#include "../scanout/xtx_console.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define MIB ((uint64_t)1 << 20)
#define DCN 0x34c0u
#define HUB 0x1a000u
#define DWORDS 0x20000u
#define LOW_BAR 0x90000000u
#define HIGH_BAR ((uint64_t)0x40 << 32)
#define UHD ((uint64_t)3840 * 2160 * 4)

static uint32_t bar[DWORDS];
static uint32_t reads, fail_at;
static struct xtx_guard_regs io;
static struct xtx_guard_state state;
static struct xtx_guard_memory memory;
static struct xtx_guard_plan plan;

static int
rd(void *context, uint32_t dword, uint32_t *value)
{
	assert(context == bar && dword < DWORDS);
	if (++reads == fail_at)
		return (0);
	*value = bar[dword];
	return (1);
}

static uint32_t *hubp(uint32_t n, uint32_t reg) { return (&bar[DCN + reg + n * XTX_HUBP_STRIDE]); }
static uint32_t *otg(uint32_t n) { return (&bar[DCN + XTX_OTG_CONTROL + n * XTX_OTG_STRIDE]); }

/* Construct a settled primary. Tests below also change each copy separately. */
static void
settle(uint32_t n)
{
	*hubp(n, XTX_EARLIEST) = *hubp(n, XTX_INUSE) = *hubp(n, XTX_SURFACE_ADDR);
	*hubp(n, XTX_EARLIEST_HIGH) = *hubp(n, XTX_INUSE_HIGH) = *hubp(n, XTX_SURFACE_ADDR_HIGH);
}

static void
light(uint32_t n, uint32_t width, uint32_t height, uint32_t pitch, uint64_t offset)
{
	const uint64_t address = ((uint64_t)0x8000 << 24) + offset;

	*hubp(n, XTX_HUBP_CNTL) = n << 4;
	*otg(n) = 1;
	*hubp(n, XTX_SURFACE_CONFIG) = 8;
	*hubp(n, XTX_VIEWPORT_SIZE) = height << 16 | width;
	*hubp(n, XTX_SURFACE_PITCH) = pitch - 1;
	*hubp(n, XTX_SURFACE_ADDR) = (uint32_t)address;
	*hubp(n, XTX_SURFACE_ADDR_HIGH) = (uint32_t)(address >> 32);
	settle(n);
}

/* 24 GiB behind a 256 MiB BAR0, the boot picture at its start and on pipe 0 */
static void
card(uint64_t bar0)
{
	uint32_t n;

	memset(bar, 0, sizeof(bar));
	bar[HUB + XTX_FB_BASE] = 0x8000;
	bar[HUB + XTX_FB_TOP] = 0x85ff;
	for (n = 0; n < XTX_PIPES; n++)
		*hubp(n, XTX_HUBP_CNTL) = 1;
	light(0, 3840, 2160, 3840, 0);
	io.read = rd;
	io.context = bar;
	io.bar_bytes = sizeof(bar);
	io.dcn_base = DCN;
	io.mmhub_base = HUB;
	memory.vram_bytes = 24576 * MIB;
	memory.bar0 = bar0;
	memory.bar0_bytes = 256 * MIB;
	memory.boot_fb = bar0;
	memory.boot_fb_bytes = UHD;
	reads = fail_at = 0;
}

static enum xtx_guard_result
run(void)
{
	static const struct xtx_guard_state zero_state = { 0, 0, 0, { { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
	    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
	    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } } };
	enum xtx_guard_result r;

	memset(&state, 0xa5, sizeof(state));
	memset(&plan, 0xa5, sizeof(plan));
	r = xtx_guard_sample(&io, &state);
	if (r != XTX_GUARD_OK) {
		assert(memcmp(&state, &zero_state, sizeof(state)) == 0);
		return (r);
	}
	r = xtx_guard_make_plan(&state, &memory, &plan);
	if (r != XTX_GUARD_OK)
		assert(!plan.keep_bytes && !plan.lit && !plan.boot_fb_here && !plan.training_overlap);
	return (r);
}

static int
kept(uint64_t bytes, uint32_t lit, int here)
{
	return (run() == XTX_GUARD_OK && plan.keep_bytes == ((bytes + 4095) & ~(uint64_t)4095) && plan.lit == lit &&
	    plan.boot_fb_here == here);
}

static void
boot_fb(uint64_t bar0)
{
	static const uint32_t offsets[] = { 0, 0x90, 0x4000, 0xffffff };
	uint32_t i;

	for (i = 0; i < 4; i++) {
		card(bar0);
		bar[HUB + XTX_FB_OFFSET] = offsets[i];	/* no CPU address, must not matter */
		assert(kept(UHD, 1, 1));
		memory.boot_fb = bar0 + 64 * MIB;
		assert(kept(64 * MIB + UHD, 1, 1));
		memory.boot_fb = bar0 + 224 * MIB;
		memory.boot_fb_bytes = 32 * MIB;
		assert(kept(256 * MIB, 1, 1));
		memory.boot_fb_bytes++;
		assert(run() == XTX_GUARD_PARTIAL_BOOT_FB);
		memory.boot_fb = bar0 - 4096;
		assert(run() == XTX_GUARD_PARTIAL_BOOT_FB);
		memory.boot_fb_bytes = 512 * MIB;
		assert(run() == XTX_GUARD_PARTIAL_BOOT_FB);
		memory.boot_fb = UINT64_MAX - 100;
		assert(run() == XTX_GUARD_PARTIAL_BOOT_FB);
		/* a second GPU's, touching the window on either side */
		memory.boot_fb = bar0 + 256 * MIB;
		memory.boot_fb_bytes = UHD;
		assert(kept(UHD, 1, 0));
		memory.boot_fb = bar0 - UHD;
		assert(kept(UHD, 1, 0));
	}
	/* BAR0 larger than VRAM: the tail of the window is no memory */
	card(HIGH_BAR);
	memory.bar0_bytes = 32768 * MIB;
	memory.boot_fb += 24576 * MIB - 4096;
	assert(run() == XTX_GUARD_PARTIAL_BOOT_FB);
}

static void
surfaces(void)
{
	uint32_t n, i;

	for (n = 0; n < XTX_PIPES; n++) {
		card(LOW_BAR);
		*hubp(0, XTX_HUBP_CNTL) = 1;
		*otg(0) = 0;
		light(n, 1920, 1080, 2048, 1024 * MIB + 8192);	/* past BAR0 is fine, a pipe reads VRAM itself */
		assert(kept(1024 * MIB + 8192 + 2048 * 1080 * 4, 1, 1));
		*hubp(n, XTX_VIEWPORT_START) = 1080u << 16 | 128;	/* the lower of two pictures */
		assert(kept(1024 * MIB + 8192 + 2048 * 2160 * 4, 1, 1));
		*hubp(n, XTX_VIEWPORT_START) = 129;	/* past the end of the row */
		assert(run() == XTX_GUARD_BAD_SURFACE);
		*hubp(n, XTX_VIEWPORT_START) = 0;
		*hubp(n, XTX_SURFACE_CONFIG) = 24;
		assert(kept(1024 * MIB + 8192 + 2048 * 1080 * 8, 1, 1));
		for (i = 0; i < 0x800; i++) {
			const uint32_t bytes = xtx_guard_pixel_bytes(i & 0x7f);

			*hubp(n, XTX_SURFACE_CONFIG) = i;
			assert((run() == XTX_GUARD_OK) == (!(i & 0x700) && bytes != 0));
		}
		*hubp(n, XTX_SURFACE_CONFIG) = 8;
		*hubp(n, XTX_TILING_CONFIG) = 27;
		assert(run() == XTX_GUARD_BAD_SURFACE);
		*hubp(n, XTX_TILING_CONFIG) = 0;
		*hubp(n, XTX_SURFACE_CONTROL) = 2;
		assert(run() == XTX_GUARD_BAD_SURFACE);
		*hubp(n, XTX_SURFACE_CONTROL) = 0;
		*hubp(n, XTX_VIEWPORT_SIZE) = 1920;
		assert(run() == XTX_GUARD_BAD_SURFACE);
		*hubp(n, XTX_VIEWPORT_SIZE) = 1080u << 16;
		assert(run() == XTX_GUARD_BAD_SURFACE);
		/* the largest that the registers can say, in a card too small for it */
		*hubp(n, XTX_SURFACE_CONFIG) = 26;
		*hubp(n, XTX_VIEWPORT_START) = 0x3fff0000;
		*hubp(n, XTX_VIEWPORT_SIZE) = 0x3fff3fff;
		*hubp(n, XTX_SURFACE_PITCH) = 0x3fff;
		assert(kept(1024 * MIB + 8192 + (uint64_t)16384 * 32766 * 8, 1, 1));
		memory.vram_bytes = 4096 * MIB;
		assert(run() == XTX_GUARD_OUTSIDE_VRAM);
	}
	/* wholly or partly outside VRAM, at both ends, to the byte */
	card(LOW_BAR);
	light(0, 1024, 1024, 1024, 24576 * MIB - 4 * MIB);
	assert(kept(24576 * MIB, 1, 1));
	*hubp(0, XTX_SURFACE_ADDR) += 256;
	settle(0);
	assert(run() == XTX_GUARD_OUTSIDE_VRAM);
	light(0, 1024, 1024, 1024, 24576 * MIB);
	assert(run() == XTX_GUARD_OUTSIDE_VRAM);
	light(0, 1024, 1024, 1024, (uint64_t)0 - 256);
	assert(run() == XTX_GUARD_OUTSIDE_VRAM);
	*hubp(0, XTX_SURFACE_ADDR) = 0x1000;	/* system memory */
	*hubp(0, XTX_SURFACE_ADDR_HIGH) = 0;
	settle(0);
	assert(run() == XTX_GUARD_OUTSIDE_VRAM);
}

static void
point(uint32_t n, uint32_t mode, uint32_t pitch, uint32_t width, uint32_t height, uint64_t offset)
{
	const uint64_t address = ((uint64_t)0x8000 << 24) + offset;

	*hubp(n, XTX_CURSOR_CONTROL) = 0x5000014 | pitch << 16 | mode << 8 | 1;	/* the other fields don't matter */
	*hubp(n, XTX_CURSOR_SIZE) = width << 16 | height;
	*hubp(n, XTX_CURSOR_ADDR) = (uint32_t)address;
	*hubp(n, XTX_CURSOR_ADDR_HIGH) = (uint32_t)(address >> 32);
}

/* Separate the GPU memory-controller address from the CPU window. The second GPU's
 * display lies outside the relocated BAR. Never count its address as XTX storage. */
static void
training(void)
{
	const uint64_t bar0 = 0x1000000000ULL;
	const uint64_t boundary = 32 * MIB;
	card(bar0);
	memory.bar0_bytes = 32768 * MIB;
	memory.boot_fb = bar0 + memory.bar0_bytes;
	assert(kept(UHD, 1, 0) && plan.training_overlap);
	light(0, 1024, 768, 1024, boundary);
	assert(kept(boundary + 3 * MIB, 1, 0) && !plan.training_overlap);
	point(0, 2, 0, 64, 64, boundary - 256);
	assert(run() == XTX_GUARD_OK && plan.training_overlap);
	point(0, 2, 0, 64, 64, boundary);
	assert(run() == XTX_GUARD_OK && !plan.training_overlap);
	memory.boot_fb = bar0 + boundary - 1;
	assert(run() == XTX_GUARD_OK && plan.training_overlap);
	memory.boot_fb++;
	assert(run() == XTX_GUARD_OK && !plan.training_overlap);
	memory.boot_fb = bar0 + memory.vram_bytes;
	assert(run() == XTX_GUARD_PARTIAL_BOOT_FB);
}

/* A generous allocation hides changes to the first pixel, pitch and dimensions from the reservation. */
static void
console_picture(void)
{
	static const uint32_t pitches[] = { 1985, 2000 };
	const struct xtx_guard_console c = { 4096, 1920, 1080, 8192, 32 };
	struct xtx_guard_console other;
	uint32_t i, n;
	const uint64_t start = 40 * MIB, pixel = start + c.offset, span = 10 * MIB;

	for (n = 0; n < XTX_PIPES; n++) {
		card(HIGH_BAR);
		*hubp(0, XTX_HUBP_CNTL) = 1;
		*otg(0) = 0;
		if (n & 1)
			memory.bar0_bytes = 32 * 1024 * MIB;
		memory.boot_fb += start;
		memory.boot_fb_bytes = span;
		light(n, 1920, 1080, 2048, pixel);
		assert(kept(start + span, 1, 1));
		assert(xtx_guard_matches_console(&state, &memory, &c));
		other = c;
		other.offset += 4;
		assert(!xtx_guard_matches_console(&state, &memory, &other));
		other = c;
		other.width += (uint64_t)1 << 32;
		assert(!xtx_guard_matches_console(&state, &memory, &other));
		other = c;
		other.depth = 24;
		assert(!xtx_guard_matches_console(&state, &memory, &other));
		light(n, 1920, 1080, 2048, pixel - 4);
		assert(kept(start + span, 1, 1) && !xtx_guard_matches_console(&state, &memory, &c));
		light(n, 1920, 1080, 1920, pixel);
		assert(kept(start + span, 1, 1) && !xtx_guard_matches_console(&state, &memory, &c));
		/* Both decoded pitches would round down to 1984 on the APU path.
		 * This comparison and the footprint use the full Navi 31 pitch. */
		for (i = 0; i < sizeof(pitches) / sizeof(*pitches); i++) {
			const uint64_t row = 4 * pitches[i];
			light(n, 1920, 1080, pitches[i], pixel);
			other = c;
			other.row_bytes = row;
			assert(kept(start + span, 1, 1) && xtx_guard_matches_console(&state, &memory, &other));
			other.row_bytes = 7936;
			assert(!xtx_guard_matches_console(&state, &memory, &other));
			/* Now let the primary determine the end, past the smaller console. */
			memory.boot_fb_bytes = c.offset + other.row_bytes * c.height;
			assert(kept(pixel + row * c.height, 1, 1));
			memory.boot_fb_bytes = span;
		}
		light(n, 1919, 1080, 2048, pixel);
		assert(kept(start + span, 1, 1) && !xtx_guard_matches_console(&state, &memory, &c));
		light(n, 1920, 1079, 2048, pixel);
		assert(kept(start + span, 1, 1) && !xtx_guard_matches_console(&state, &memory, &c));
		light(n, 1920, 1080, 2048, pixel);
		*hubp(n, XTX_SURFACE_CONFIG) = 10;	/* same bytes per pixel, different format */
		assert(kept(start + span, 1, 1) && !xtx_guard_matches_console(&state, &memory, &c));
		*hubp(n, XTX_SURFACE_CONFIG) = 8;
		memory.boot_fb_bytes = c.offset + c.row_bytes * c.height;
		assert(run() == XTX_GUARD_OK && xtx_guard_matches_console(&state, &memory, &c));
		memory.boot_fb_bytes--;
		assert(run() == XTX_GUARD_OK && !xtx_guard_matches_console(&state, &memory, &c));
	}
	/* Tight, unpadded console. No picture and two identical pictures are both ambiguous. */
	card(LOW_BAR);
	other = c;
	other.offset = 0;
	other.row_bytes = 7680;
	memory.boot_fb_bytes = other.row_bytes * other.height;
	light(0, 1920, 1080, 1920, 0);
	assert(run() == XTX_GUARD_OK && xtx_guard_matches_console(&state, &memory, &other));
	point(0, 1, 0, 32, 32, 128 * MIB);
	assert(run() == XTX_GUARD_OK && !xtx_guard_matches_console(&state, &memory, &other));
	*hubp(0, XTX_CURSOR_CONTROL) = 0;
	light(1, 1920, 1080, 1920, 0);
	assert(run() == XTX_GUARD_OK && plan.lit == 2 && !xtx_guard_matches_console(&state, &memory, &other));
	*hubp(1, XTX_HUBP_CNTL) = 1;
	assert(run() == XTX_GUARD_OK && plan.lit == 1 && !xtx_guard_matches_console(&state, &memory, &other));
	*otg(0) = *otg(1) = 0;
	*hubp(0, XTX_HUBP_CNTL) = 1;
	assert(run() == XTX_GUARD_OK && !plan.lit && !xtx_guard_matches_console(&state, &memory, &other));
	/* Same relative offset, but the CPU allocation lies beyond the current BAR0. */
	memory.boot_fb += 300 * MIB;
	light(0, 1920, 1080, 1920, 300 * MIB);
	assert(run() == XTX_GUARD_OK && !plan.boot_fb_here && !xtx_guard_matches_console(&state, &memory, &other));
	/* At 14 bits, 16383 is a width and 16383 encodes a pitch of 16384 pixels. */
	card(HIGH_BAR);
	memory.bar0_bytes = 32 * 1024 * MIB;
	other.width = other.height = 16383;
	other.row_bytes = 65536;
	memory.boot_fb_bytes = other.row_bytes * other.height;
	light(0, 16383, 16383, 16384, 0);
	assert(run() == XTX_GUARD_OK && xtx_guard_matches_console(&state, &memory, &other));
	assert(!xtx_guard_matches_console(NULL, &memory, &c));
	assert(!xtx_guard_matches_console(&state, NULL, &c));
	assert(!xtx_guard_matches_console(&state, &memory, NULL));
}

static void
cursors(void)
{
	static const uint32_t regs[] = { XTX_CURSOR_SIZE, XTX_CURSOR_ADDR, XTX_CURSOR_ADDR_HIGH };
	struct xtx_guard_state before;
	uint32_t n, i, mode, pitch, was;

	for (n = 0; n < XTX_PIPES; n++) {
		card(LOW_BAR);
		*hubp(0, XTX_HUBP_CNTL) = 1;
		*otg(0) = 0;
		light(n, 3840, 2160, 3840, 0);
		for (mode = 0; mode < 8; mode++)
			for (pitch = 0; pitch < 4; pitch++) {
				point(n, mode, pitch, 64, 48, 1024 * MIB);
				if (mode > 5 || pitch == 3)
					assert(run() == XTX_GUARD_BAD_CURSOR);
				else
					assert(kept(1024 * MIB + ((uint64_t)64 << pitch) * 48 * (mode < 4 ? 4 : 8), 1, 1));
			}
		point(n, 2, 0, 65, 64, 1024 * MIB);	/* wider than its rows */
		assert(run() == XTX_GUARD_BAD_CURSOR);
		point(n, 2, 0, 0, 64, 1024 * MIB);
		assert(run() == XTX_GUARD_BAD_CURSOR);
		point(n, 2, 0, 64, 0, 1024 * MIB);
		assert(run() == XTX_GUARD_BAD_CURSOR);
		point(n, 5, 2, 256, 511, 1024 * MIB);	/* the largest */
		assert(kept(1024 * MIB + 256 * 511 * 8, 1, 1));
		point(n, 2, 0, 64, 64, 4096);	/* inside the picture's memory */
		assert(kept(UHD, 1, 1));
		point(n, 2, 0, 64, 64, 24576 * MIB - 16384);
		assert(kept(24576 * MIB, 1, 1));
		*hubp(n, XTX_CURSOR_ADDR) += 256;
		assert(run() == XTX_GUARD_OUTSIDE_VRAM);
		*hubp(n, XTX_CURSOR_ADDR_HIGH) = 0;	/* system memory */
		assert(run() == XTX_GUARD_OUTSIDE_VRAM);

		/* unreadable: always with the control register, with the others only when they count */
		point(n, 2, 0, 64, 64, 1024 * MIB);
		for (i = 0; i < 3; i++) {
			was = *hubp(n, regs[i]);
			*hubp(n, regs[i]) = UINT32_MAX;
			assert(run() == XTX_GUARD_UNREADABLE);
			*hubp(n, XTX_CURSOR_CONTROL) &= ~1u;
			assert(kept(UHD, 1, 1));
			*hubp(n, XTX_CURSOR_CONTROL) |= 1;
			*hubp(n, regs[i]) = was;
		}
		was = *hubp(n, XTX_CURSOR_CONTROL);
		*hubp(n, XTX_CURSOR_CONTROL) = UINT32_MAX;
		assert(run() == XTX_GUARD_UNREADABLE);
		*hubp(n, XTX_CURSOR_CONTROL) = was;

		/* the comparison: the image, not the place */
		assert(run() == XTX_GUARD_OK);
		before = state;
		*hubp(n, XTX_CURSOR_CONTROL) ^= 1u << 24;
		assert(run() == XTX_GUARD_OK && xtx_guard_same(&before, &state));
		*hubp(n, XTX_CURSOR_ADDR) += 4096;
		assert(run() == XTX_GUARD_OK && !xtx_guard_same(&before, &state));
		point(n, 2, 0, 64, 32, 1024 * MIB);
		assert(run() == XTX_GUARD_OK && !xtx_guard_same(&before, &state));
		point(n, 3, 0, 64, 64, 1024 * MIB);
		assert(run() == XTX_GUARD_OK && !xtx_guard_same(&before, &state));
		*hubp(n, XTX_CURSOR_CONTROL) = 0;
		assert(run() == XTX_GUARD_OK && !xtx_guard_same(&before, &state));
		before = state;
		*hubp(n, XTX_CURSOR_ADDR) ^= 4096;
		assert(run() == XTX_GUARD_OK && xtx_guard_same(&before, &state));

		/* a pipe that shows nothing fetches no cursor */
		point(n, 7, 3, 0, 0, 0);
		*hubp(n, XTX_HUBP_CNTL) = 1;
		assert(kept(UHD, 0, 1));
	}
}

static void
pairing(void)
{
	struct xtx_guard_state before;
	uint32_t n, m, k;

	for (n = 0; n < XTX_PIPES; n++)
		for (m = 0; m < XTX_PIPES; m++) {
			if (n == m)
				continue;
			card(LOW_BAR);
			*hubp(0, XTX_HUBP_CNTL) = 1;
			*otg(0) = 0;
			light(n, 1920, 2160, 3840, 0);
			assert(kept(UHD, 1, 1));
			light(m, 1920, 2160, 3840, 64 * MIB);
			*otg(m) = 0;
			*hubp(m, XTX_HUBP_CNTL) = n << 4;	/* fed to pipe n's timing generator */
			assert(run() == XTX_GUARD_UNPAIRED_PIPE);
			for (k = 0x5e0; k < 0x620; k++)
				*hubp(m, k) = 0;
			assert(run() == XTX_GUARD_UNPAIRED_PIPE);
			/* two pairs are two pictures; a blanked pipe under a running generator shows nothing */
			light(m, 1920, 2160, 3840, 64 * MIB);
			assert(kept(64 * MIB + UHD, 2, 1));
			before = state;
			/* Both generators keep running. A different selection can be another live generator or out of range. */
			for (k = 0; k < 16; k++) {
				if (k == m)
					continue;
				*hubp(m, XTX_HUBP_CNTL) = k << 4;
				assert(run() == XTX_GUARD_UNPAIRED_PIPE);
				assert(!xtx_guard_same(&before, &state));
			}
			*hubp(m, XTX_HUBP_CNTL) = 1;
			assert(kept(UHD, 1, 1));
			before = state;
			*hubp(m, XTX_HUBP_CNTL) |= 15 << 4;
			assert(kept(UHD, 1, 1) && xtx_guard_same(&before, &state));
		}
	/* all idle: blanked, reset or with leftovers. Only the boot framebuffer counts */
	for (k = 0; k < 3; k++) {
		card(LOW_BAR);
		for (n = 0; n < XTX_PIPES; n++) {
			light(n, 3840, 2160, k == 2 ? 7 : 3840, 0);
			if (k == 2)
				*hubp(n, XTX_SURFACE_ADDR) = UINT32_MAX;
			*hubp(n, XTX_HUBP_CNTL) = k == 0;
			*otg(n) = 0;
		}
		assert(kept(UHD, 0, 1));
		memory.boot_fb = memory.boot_fb_bytes = 0;
		assert(kept(0, 0, 0));
	}
}

static void
flips(void)
{
	static const struct { uint32_t reg, mask; } checks[] = {
		{ XTX_FLIP_CONTROL, 0x100 }, { XTX_VMID, 0xf },
		{ XTX_EARLIEST, UINT32_MAX }, { XTX_EARLIEST_HIGH, 0xf000ffff },
		{ XTX_INUSE, UINT32_MAX }, { XTX_INUSE_HIGH, 0xf000ffff }
	};
	uint32_t n, i, b;

	for (n = 0; n < XTX_PIPES; n++) {
		card(HIGH_BAR);
		light(n, 1024, 768, 1280, 8192 * MIB + 0x12000);
		assert(run() == XTX_GUARD_OK && plan.keep_bytes < 12288 * MIB);
		for (i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
			uint32_t *word = hubp(n, checks[i].reg), was = *word;

			for (b = 0; b < 32; b++) {
				uint32_t bit = 1u << b;

				*word = was ^ bit;
				assert(run() == ((checks[i].mask & bit) ? XTX_GUARD_BAD_SURFACE : XTX_GUARD_OK));
			}
			*word = UINT32_MAX;
			assert(run() == XTX_GUARD_UNREADABLE);
			*word = was;
		}
		/* The old surface is outside the requested reservation. Both in-use words agree with
		 * each other and flip pending is clear, but they still disagree with the request. */
		*hubp(n, XTX_INUSE_HIGH) += 1;
		*hubp(n, XTX_EARLIEST_HIGH) += 1;
		assert(run() == XTX_GUARD_BAD_SURFACE);
		/* Even matching addresses in the same nonzero context are outside this model. */
		for (i = 1; i <= 15; i++) {
			*hubp(n, XTX_VMID) = i;
			*hubp(n, XTX_INUSE_HIGH) = *hubp(n, XTX_EARLIEST_HIGH) = *hubp(n, XTX_SURFACE_ADDR_HIGH) | (i << 28);
			assert(run() == XTX_GUARD_BAD_SURFACE);
		}
		*hubp(n, XTX_VMID) = 0;
		settle(n);
		assert(run() == XTX_GUARD_OK);
		*hubp(n, XTX_HUBP_CNTL) |= 1;
		for (i = 0; i < sizeof(checks) / sizeof(checks[0]); i++)
			*hubp(n, checks[i].reg) = UINT32_MAX;
		assert(run() == XTX_GUARD_OK);
		*otg(n) = 0;
		assert(run() == XTX_GUARD_OK);
	}
}

static void
unreadable(void)
{
	static const uint32_t surface[] = { XTX_SURFACE_CONFIG, XTX_TILING_CONFIG, XTX_VIEWPORT_START, XTX_VIEWPORT_SIZE,
	    XTX_SURFACE_PITCH, XTX_SURFACE_CONTROL, XTX_SURFACE_ADDR, XTX_SURFACE_ADDR_HIGH };
	uint32_t n, i, total, was;

	card(LOW_BAR);
	assert(run() == XTX_GUARD_OK);
	total = reads;
	assert(total == 3 + XTX_PIPES * 14 + 6);	/* one lit pipe */
	for (n = 1; n <= total; n++) {	/* each read failing in turn */
		reads = 0;
		fail_at = n;
		assert(run() == XTX_GUARD_UNREADABLE && reads == n);
	}
	card(LOW_BAR);
	for (i = 0; i < 3; i++) {
		static const uint32_t hub[] = { XTX_FB_BASE, XTX_FB_TOP, XTX_FB_OFFSET };

		was = bar[HUB + hub[i]];
		bar[HUB + hub[i]] = UINT32_MAX;
		assert(run() == XTX_GUARD_UNREADABLE);
		bar[HUB + hub[i]] = was;
	}
	for (n = 0; n < XTX_PIPES; n++) {
		was = *hubp(n, XTX_HUBP_CNTL);
		*hubp(n, XTX_HUBP_CNTL) = UINT32_MAX;
		assert(run() == XTX_GUARD_UNREADABLE);
		*hubp(n, XTX_HUBP_CNTL) = was;
		was = *otg(n);
		*otg(n) = UINT32_MAX;
		assert(run() == XTX_GUARD_UNREADABLE);
		*otg(n) = was;
		for (i = 0; i < 8; i++) {	/* a lit pipe's surface; a blanked one's leftovers don't matter */
			was = *hubp(n, surface[i]);
			*hubp(n, surface[i]) = UINT32_MAX;
			assert(run() == (n == 0 ? XTX_GUARD_UNREADABLE : XTX_GUARD_OK));
			*hubp(n, surface[i]) = was;
		}
	}
	memset(bar, 0xff, sizeof(bar));
	assert(run() == XTX_GUARD_UNREADABLE);

	/* registers past the end of the BAR, or around the end of the numbers, never reach the callback */
	card(LOW_BAR);
	io.bar_bytes = 4 * (uint64_t)(HUB + XTX_FB_BASE) + 3;
	assert(run() == XTX_GUARD_UNREADABLE && reads == 0);
	card(LOW_BAR);
	io.dcn_base = UINT32_MAX - XTX_HUBP_CNTL + 1;
	io.bar_bytes = UINT64_MAX;
	assert(run() == XTX_GUARD_UNREADABLE && reads == 3);
}

static void
inputs(void)
{
	card(LOW_BAR);
	assert(xtx_guard_sample(&io, NULL) == XTX_GUARD_BAD_INPUT && xtx_guard_sample(NULL, &state) == XTX_GUARD_BAD_INPUT);
	io.read = NULL;
	assert(run() == XTX_GUARD_BAD_INPUT);
	card(LOW_BAR);
	io.dcn_base = 0;
	assert(run() == XTX_GUARD_BAD_INPUT);
	card(LOW_BAR);
	io.mmhub_base = 0;
	assert(run() == XTX_GUARD_BAD_INPUT);
	card(LOW_BAR);
	assert(run() == XTX_GUARD_OK && xtx_guard_make_plan(&state, &memory, NULL) == XTX_GUARD_BAD_INPUT &&
	    xtx_guard_make_plan(NULL, &memory, &plan) == XTX_GUARD_BAD_INPUT &&
	    xtx_guard_make_plan(&state, NULL, &plan) == XTX_GUARD_BAD_INPUT);
#define BAD(field, value) do { card(LOW_BAR); memory.field = (value); assert(run() == XTX_GUARD_BAD_INPUT); } while (0)
	BAD(vram_bytes, 0);
	BAD(vram_bytes, 24576 * MIB - 1);
	BAD(bar0, 0);
	BAD(bar0, LOW_BAR + 4096);
	BAD(bar0_bytes, 0);
	BAD(bar0_bytes, 192 * MIB);
	BAD(boot_fb, 0);
	BAD(boot_fb_bytes, 0);

	/* the hub's window must hold all of VRAM */
	card(LOW_BAR);
	bar[HUB + XTX_FB_TOP]--;
	assert(run() == XTX_GUARD_BAD_FB_LOCATION);
	bar[HUB + XTX_FB_TOP] = 0x7fff;
	assert(run() == XTX_GUARD_BAD_FB_LOCATION);
}

static void
comparison(void)
{
	struct xtx_guard_state before;
	uint32_t *change[8], i;

	card(LOW_BAR);
	assert(run() == XTX_GUARD_OK);
	before = state;
	assert(run() == XTX_GUARD_OK && xtx_guard_same(&before, &state));
	change[0] = hubp(0, XTX_SURFACE_ADDR);
	change[1] = hubp(0, XTX_VIEWPORT_START);
	change[2] = hubp(0, XTX_SURFACE_PITCH);
	change[3] = otg(3);
	change[4] = &bar[HUB + XTX_FB_BASE];
	change[5] = &bar[HUB + XTX_FB_TOP];
	change[6] = &bar[HUB + XTX_FB_OFFSET];
	change[7] = hubp(2, XTX_SURFACE_ADDR);	/* blanked: no change */
	for (i = 0; i < 8; i++) {
		*change[i] ^= 1;
		if (i == 0) settle(0);
		assert(xtx_guard_sample(&io, &state) == XTX_GUARD_OK && xtx_guard_same(&before, &state) == (i == 7));
		*change[i] ^= 1;
		if (i == 0) settle(0);
	}
}

static void
efi(void)
{
	struct xtx_guard_efi hint;
	const uint64_t limit = (uint64_t)1 << 32;

	card(LOW_BAR);
	bar[HUB + XTX_FB_OFFSET] = 0;
	memory.boot_fb += 224 * MIB;
	memory.boot_fb_bytes = 32 * MIB;
	assert(run() == XTX_GUARD_OK);
	assert(xtx_guard_make_efi(&state, &memory, &hint) == XTX_GUARD_OK);
	assert(hint.base == LOW_BAR && hint.bytes == 256 * MIB);
	assert(hint.display.lit == 1 && hint.display.boot_fb_here && hint.display.training_overlap);

	/* A valid surface can be out of reach of the small CPU window. */
	light(0, 1024, 768, 1024, 256 * MIB);
	assert(kept(259 * MIB, 1, 1));
	assert(xtx_guard_make_efi(&state, &memory, &hint) == XTX_GUARD_EFI_RANGE);
	assert(!hint.base && !hint.bytes && !hint.display.keep_bytes && !hint.display.lit &&
	    !hint.display.boot_fb_here && !hint.display.training_overlap);

	/* The cursor alone can extend a prefix one page beyond BAR0. */
	card(LOW_BAR);
	point(0, 1, 0, 32, 16, 256 * MIB);
	assert(kept(256 * MIB + 4096, 1, 1));
	assert(xtx_guard_make_efi(&state, &memory, &hint) == XTX_GUARD_EFI_RANGE && !hint.bytes);
	memory.bar0 = HIGH_BAR;
	memory.bar0_bytes = 32768 * MIB;
	memory.boot_fb = 0;
	memory.boot_fb_bytes = 0;
	assert(xtx_guard_make_efi(&state, &memory, &hint) == XTX_GUARD_OK);
	assert(hint.base == HIGH_BAR && hint.bytes == 256 * MIB + 4096 && !hint.display.boot_fb_here);
	memory.bar0 = UINT64_MAX - memory.bar0_bytes + 1;
	assert(xtx_guard_make_efi(&state, &memory, &hint) == XTX_GUARD_EFI_RANGE && !hint.base && !hint.bytes);

	card(HIGH_BAR);
	memory.bar0_bytes = 32768 * MIB;
	light(0, 1024, 768, 1024, limit - 3 * MIB - 4096);
	assert(kept(limit - 4096, 1, 1));
	assert(xtx_guard_make_efi(&state, &memory, &hint) == XTX_GUARD_OK);
	assert(hint.base == HIGH_BAR && hint.bytes == limit - 4096);
	light(0, 1024, 768, 1024, limit - 3 * MIB);
	assert(kept(limit, 1, 1));
	assert(xtx_guard_make_efi(&state, &memory, &hint) == XTX_GUARD_EFI_RANGE && !hint.bytes);

	card(LOW_BAR);
	memory.vram_bytes = 64 * MIB;
	light(0, 1024, 768, 1024, 53 * MIB);
	assert(kept(56 * MIB, 1, 1));
	assert(xtx_guard_make_efi(&state, &memory, &hint) == XTX_GUARD_OK && hint.bytes == 56 * MIB);
	memory.vram_bytes -= 4096;
	assert(xtx_guard_make_efi(&state, &memory, &hint) == XTX_GUARD_EFI_RANGE && !hint.bytes);
	memory.boot_fb = 0;
	assert(xtx_guard_make_efi(&state, &memory, &hint) == XTX_GUARD_BAD_INPUT && !hint.base && !hint.bytes);
	memory.boot_fb_bytes = 0;
	state.pipe[0].blank = 1;
	assert(xtx_guard_make_efi(&state, &memory, &hint) == XTX_GUARD_OK && !hint.base && !hint.bytes);
	assert(xtx_guard_make_efi(&state, &memory, NULL) == XTX_GUARD_BAD_INPUT);
	assert(xtx_guard_make_efi(NULL, &memory, &hint) == XTX_GUARD_BAD_INPUT && !hint.bytes);
	assert(xtx_guard_make_efi(&state, NULL, &hint) == XTX_GUARD_BAD_INPUT && !hint.bytes);
}

int
main(void)
{
	boot_fb(LOW_BAR);
	boot_fb(HIGH_BAR);
	console_picture();
	surfaces();
	cursors();
	training();
	pairing();
	flips();
	unreadable();
	inputs();
	comparison();
	efi();
	puts("Standalone Navi 31 display guard passed");
	return (0);
}
