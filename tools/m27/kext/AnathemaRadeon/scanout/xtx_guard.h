/* SPDX-License-Identifier: MIT */
/* What the firmware shows on a Navi 31 card, and how much VRAM must be left alone because of it. For DCN 3.2.0 with MMHUB 3.0.0.
 *
 * Stands alone: C11 or C++, no other header of the project, no allocation, no register writes. The caller confirms the two IP
 * versions, takes the segment bases from IP discovery and reads registers through its own callback. Every doubt is a refusal: any
 * result but XTX_GUARD_OK invalidates the plan. Even a valid plan never authorizes access to VRAM.
 *
 * The register numbers and field layouts are facts of the hardware. tests/xtx_guard_regs.c compares them with AMD's MIT headers. */
#ifndef XTX_GUARD_H
#define XTX_GUARD_H
#include <stddef.h>
#include <stdint.h>

/* dword offsets: DCN's from discovery segment 2, MMHUB's from segment 0. Pipe n's are n strides on. */
enum {
	XTX_PIPES = 4,
	XTX_HUBP_STRIDE = 0xdc,
	XTX_OTG_STRIDE = 0x80,

	XTX_SURFACE_CONFIG = 0x5e5,	/* 6:0 format, 9:8 rotation, 10 mirror */
	XTX_TILING_CONFIG = 0x5e7,	/* 4:0 swizzle mode, 0: linear */
	XTX_VIEWPORT_START = 0x5e9,	/* 13:0 x, 29:16 y */
	XTX_VIEWPORT_SIZE = 0x5ea,	/* 13:0 width, 29:16 height */
	XTX_HUBP_CNTL = 0x5f3,		/* 0 blank, 7:4 timing generator */
	XTX_SURFACE_PITCH = 0x607,	/* 13:0 pixels - 1 */
	XTX_SURFACE_ADDR = 0x60a,
	XTX_SURFACE_ADDR_HIGH = 0x60b,	/* 15:0 */
	XTX_SURFACE_CONTROL = 0x61a,	/* 1 DCC */

	/* Primary surface status, DCN 3.2 */
	XTX_VMID = 0x609,		/* 3:0 */
	XTX_FLIP_CONTROL = 0x61b,	/* 8 flip pending */
	XTX_INUSE = 0x620,
	XTX_INUSE_HIGH = 0x621,		/* 15:0 address, 31:28 VMID */
	XTX_EARLIEST = 0x624,
	XTX_EARLIEST_HIGH = 0x625,	/* same fields */

	XTX_CURSOR_CONTROL = 0x678,	/* 0 enable, 10:8 mode, 17:16 pitch: 64 << n pixels */
	XTX_CURSOR_ADDR = 0x679,
	XTX_CURSOR_ADDR_HIGH = 0x67a,	/* 15:0 */
	XTX_CURSOR_SIZE = 0x67b,	/* 8:0 height, 24:16 width */
	XTX_OTG_CONTROL = 0x1b41,	/* 0 master enable */

	XTX_FB_OFFSET = 0x8d7,		/* all three: 23:0, in 16 MiB */
	XTX_FB_BASE = 0x8ec,
	XTX_FB_TOP = 0x8ed		/* inclusive */
};

enum xtx_guard_result {
	XTX_GUARD_OK = 0,
	XTX_GUARD_BAD_INPUT,		/* the caller's own values make no sense */
	XTX_GUARD_UNREADABLE,		/* a register outside the BAR, a failed read, or all ones */
	XTX_GUARD_BAD_FB_LOCATION,	/* the memory hub's window doesn't hold the card's VRAM */
	XTX_GUARD_UNPAIRED_PIPE,	/* a pipe fetches for another pipe's timing generator, perhaps */
	XTX_GUARD_BAD_SURFACE,		/* geometry or layout that can't be sized: format, tiling, DCC, rotation */
	XTX_GUARD_OUTSIDE_VRAM,		/* a lit pipe's surface or cursor isn't wholly in VRAM */
	XTX_GUARD_PARTIAL_BOOT_FB,	/* the boot framebuffer is half in BAR0, or in BAR0 but past the end of VRAM */
	XTX_GUARD_BAD_CURSOR,		/* a lit pipe's cursor is on, but its size, pitch or mode make no sense */
	XTX_GUARD_EFI_RANGE		/* the display footprint cannot be represented by the EFI reservation */
};

/* 1 and *value set, or 0 when the register can't be read. dword counts from the start of the register BAR. */
typedef int (*xtx_guard_read)(void *context, uint32_t dword, uint32_t *value);

struct xtx_guard_regs {
	xtx_guard_read read;
	void *context;
	uint64_t bar_bytes;		/* the register BAR's length */
	uint32_t dcn_base;		/* DCN's segment 2, in dwords */
	uint32_t mmhub_base;		/* MMHUB's segment 0, in dwords */
};

struct xtx_guard_pipe {
	uint32_t blank;
	uint16_t running, timing;	/* whether its own timing generator runs, and which generator this pipe selects */
	uint32_t config, tiling, start, size, pitch, control;	/* raw */
	uint64_t address;		/* in the GPU's memory space */
	uint32_t cursor, cursor_size;	/* raw */
	uint64_t cursor_address;
};

struct xtx_guard_state {
	uint32_t fb_base, fb_top, fb_offset;	/* in 16 MiB */
	struct xtx_guard_pipe pipe[XTX_PIPES];
};

struct xtx_guard_memory {
	uint64_t vram_bytes;
	uint64_t bar0, bar0_bytes;	/* the CPU's only window onto VRAM, from VRAM offset 0 */
	uint64_t boot_fb, boot_fb_bytes;	/* the firmware's framebuffer as the CPU sees it; both 0: none */
};

struct xtx_guard_plan {
	uint64_t keep_bytes;		/* leave VRAM [0, keep_bytes) alone; 4 KiB granular */
	uint32_t lit;			/* pipes that show something */
	int boot_fb_here;		/* address overlap only. This does not establish ownership. */
	int training_overlap;		/* a live range touches the first 32 MiB of VRAM */
};

static inline int
xtx_guard_read1(const struct xtx_guard_regs *io, uint32_t base, uint32_t offset, uint32_t *value)
{
	const uint64_t dword = (uint64_t)base + offset;

	return (dword <= UINT32_MAX && dword < io->bar_bytes / 4 && io->read(io->context, (uint32_t)dword, value));
}

/* This planner only handles direct VRAM addresses. A virtual address in
 * another context can have the same low 48 bits as the requested picture. */
static inline int
xtx_guard_in_use(uint64_t requested, uint32_t lo, uint32_t hi)
{
	return (!(hi & 0xf0000000u) && (((uint64_t)(hi & 0xffff) << 32) | lo) == requested);
}

/* Takes the state from the registers. On a refusal *state is all zeros. */
static inline enum xtx_guard_result
xtx_guard_sample(const struct xtx_guard_regs *io, struct xtx_guard_state *state)
{
	static const struct xtx_guard_state none = { 0, 0, 0, { { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
	    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
	    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } } };
	static const uint32_t surface[] = { XTX_SURFACE_CONFIG, XTX_TILING_CONFIG, XTX_VIEWPORT_START, XTX_VIEWPORT_SIZE,
	    XTX_SURFACE_PITCH, XTX_SURFACE_CONTROL, XTX_SURFACE_ADDR, XTX_SURFACE_ADDR_HIGH };
	static const uint32_t cursor[] = { XTX_CURSOR_SIZE, XTX_CURSOR_ADDR, XTX_CURSOR_ADDR_HIGH };
	static const uint32_t status[] = { XTX_FLIP_CONTROL, XTX_VMID, XTX_EARLIEST, XTX_EARLIEST_HIGH,
	    XTX_INUSE, XTX_INUSE_HIGH };
	const uint32_t ones = UINT32_MAX;
	struct xtx_guard_state now = none;
	uint32_t n, i, cntl, otg, v[8];

	if (!state)
		return (XTX_GUARD_BAD_INPUT);
	*state = none;
	if (!io || !io->read || !io->bar_bytes || !io->dcn_base || !io->mmhub_base)
		return (XTX_GUARD_BAD_INPUT);
	/* a card that is gone, or whose display is out of reach, reads as all ones */
	if (!xtx_guard_read1(io, io->mmhub_base, XTX_FB_BASE, &now.fb_base) || now.fb_base == ones ||
	    !xtx_guard_read1(io, io->mmhub_base, XTX_FB_TOP, &now.fb_top) || now.fb_top == ones ||
	    !xtx_guard_read1(io, io->mmhub_base, XTX_FB_OFFSET, &now.fb_offset) || now.fb_offset == ones)
		return (XTX_GUARD_UNREADABLE);
	now.fb_base &= 0xffffff;
	now.fb_top &= 0xffffff;
	now.fb_offset &= 0xffffff;
	for (n = 0; n < XTX_PIPES; n++) {
		struct xtx_guard_pipe *p = &now.pipe[n];

		if (!xtx_guard_read1(io, io->dcn_base, XTX_HUBP_CNTL + n * XTX_HUBP_STRIDE, &cntl) || cntl == ones ||
		    !xtx_guard_read1(io, io->dcn_base, XTX_OTG_CONTROL + n * XTX_OTG_STRIDE, &otg) || otg == ones)
			return (XTX_GUARD_UNREADABLE);
		p->blank = cntl & 1;
		p->timing = cntl >> 4 & 15;
		p->running = otg & 1;
		for (i = 0; i < 8; i++)
			/* an idle pipe's leftovers may be anything; a lit one's surface registers can't be all ones */
			if (!xtx_guard_read1(io, io->dcn_base, surface[i] + n * XTX_HUBP_STRIDE, &v[i]) ||
			    (v[i] == ones && p->running && !p->blank))
				return (XTX_GUARD_UNREADABLE);
		p->config = v[0];
		p->tiling = v[1];
		p->start = v[2];
		p->size = v[3];
		p->pitch = v[4];
		p->control = v[5];
		p->address = (uint64_t)(v[7] & 0xffff) << 32 | v[6];
		if (p->running && !p->blank) {
			/* Reserving just the requested surface can miss the one still being scanned out. */
			for (i = 0; i < sizeof(status) / sizeof(status[0]); i++)
				if (!xtx_guard_read1(io, io->dcn_base, status[i] + n * XTX_HUBP_STRIDE, &v[i]) || v[i] == ones)
					return (XTX_GUARD_UNREADABLE);
			if ((v[0] & 0x100) || (v[1] & 0xf) || !xtx_guard_in_use(p->address, v[2], v[3]) ||
			    !xtx_guard_in_use(p->address, v[4], v[5]))
				return (XTX_GUARD_BAD_SURFACE);
		}
		if (!xtx_guard_read1(io, io->dcn_base, XTX_CURSOR_CONTROL + n * XTX_HUBP_STRIDE, &p->cursor) || p->cursor == ones)
			return (XTX_GUARD_UNREADABLE);
		for (i = 0; i < 3; i++)
			if (!xtx_guard_read1(io, io->dcn_base, cursor[i] + n * XTX_HUBP_STRIDE, &v[i]) ||
			    (v[i] == ones && (p->cursor & 1) && p->running && !p->blank))
				return (XTX_GUARD_UNREADABLE);
		p->cursor_size = v[0];
		p->cursor_address = (uint64_t)(v[2] & 0xffff) << 32 | v[1];
	}
	*state = now;
	return (XTX_GUARD_OK);
}

/* the RGB formats the display controller is given for a desktop; 0: another one, such as planar video with a second surface */
static inline uint32_t
xtx_guard_pixel_bytes(uint32_t format)
{
	switch (format) {
	case 1:		/* ARGB1555 */
	case 3:		/* RGB565 */
		return (2);
	case 8:		/* ARGB8888 */
	case 10:	/* ARGB2101010 */
		return (4);
	case 24:	/* ARGB16161616F */
	case 26:	/* ARGB16161616 */
		return (8);
	default:
		return (0);
	}
}

/* The most memory a pipe's cursor can take up; 0 when its registers make no sense. Modes 1 to 3 take four bytes a pixel, 4 and 5
 * (floating point) eight. Monochrome, mode 0, takes less than the four it is counted with. */
static inline uint32_t
xtx_guard_cursor_bytes(const struct xtx_guard_pipe *p)
{
	const uint32_t mode = p->cursor >> 8 & 7, pitch = p->cursor >> 16 & 3;
	const uint32_t width = p->cursor_size >> 16 & 0x1ff, height = p->cursor_size & 0x1ff;

	if (mode > 5 || pitch > 2 || !width || !height || width > (uint32_t)64 << pitch)
		return (0);
	return (((uint32_t)64 << pitch) * height * (mode < 4 ? 4 : 8));
}

/* Where [at, at + bytes) lies in the window [base, base + size): 1 inside, with *end its end from the window's start; 0 outside;
 * -1 across an edge, or an address that wraps around. bytes and size aren't 0. */
static inline int
xtx_guard_within(uint64_t base, uint64_t size, uint64_t at, uint64_t bytes, uint64_t *end)
{
	if (size > UINT64_MAX - base || bytes > UINT64_MAX - at)
		return (-1);
	if (at >= base + size || at + bytes <= base)
		return (0);
	if (at < base || at + bytes > base + size)
		return (-1);
	*end = at - base + bytes;
	return (1);
}

/* A long PSP memory training operation can overwrite this prefix before initialization.
 * The caller must independently establish whether that operation is possible. */
#define XTX_TRAIN_BYTES (32ULL << 20)

/* The VRAM to leave alone. On a refusal *plan is all zeros. */
static inline enum xtx_guard_result
xtx_guard_make_plan(const struct xtx_guard_state *state, const struct xtx_guard_memory *memory, struct xtx_guard_plan *plan)
{
	uint64_t keep = 0, end = 0, base;
	uint32_t n, running = 0, lit = 0, cursor;
	int where, training = 0;

	if (!plan)
		return (XTX_GUARD_BAD_INPUT);
	plan->keep_bytes = 0;
	plan->lit = 0;
	plan->boot_fb_here = 0;
	plan->training_overlap = 0;
	/* a PCI BAR is a power of two, aligned to its size */
	if (!state || !memory || !memory->vram_bytes || (memory->vram_bytes & 4095) || !memory->bar0 || !memory->bar0_bytes ||
	    (memory->bar0_bytes & (memory->bar0_bytes - 1)) || (memory->bar0 & (memory->bar0_bytes - 1)) ||
	    !memory->boot_fb != !memory->boot_fb_bytes)
		return (XTX_GUARD_BAD_INPUT);

	base = (uint64_t)state->fb_base << 24;
	if (state->fb_top < state->fb_base ||
	    memory->vram_bytes > ((uint64_t)state->fb_top - state->fb_base + 1) << 24)
		return (XTX_GUARD_BAD_FB_LOCATION);

	for (n = 0; n < XTX_PIPES; n++)
		running |= state->pipe[n].running;
	for (n = 0; n < XTX_PIPES; n++) {
		const struct xtx_guard_pipe *p = &state->pipe[n];
		const uint32_t x = p->start & 0x3fff, y = p->start >> 16 & 0x3fff;
		const uint32_t width = p->size & 0x3fff, height = p->size >> 16 & 0x3fff;
		const uint32_t pitch = (p->pitch & 0x3fff) + 1, pixel = xtx_guard_pixel_bytes(p->config & 0x7f);

		if (p->blank)
			continue;
		if (!p->running) {
			/* A timing generator can be fed by other pipes than its own, such as when two share a wide picture.
			 * With all of them stopped nothing is fetched. */
			if (running)
				return (XTX_GUARD_UNPAIRED_PIPE);
			continue;
		}
		/* Two running generators do not prove two direct pairs. */
		if (p->timing != n)
			return (XTX_GUARD_UNPAIRED_PIPE);
		if (!width || !height || x + width > pitch || !pixel || (p->config & 0x700) || (p->tiling & 0x1f) ||
		    (p->control & 2))
			return (XTX_GUARD_BAD_SURFACE);
		/* below 2^32 bytes: 14 bits of pitch, 15 of rows and 3 of pixel size */
		if (xtx_guard_within(base, memory->vram_bytes, p->address, (uint64_t)pitch * pixel * (y + height), &end) != 1)
			return (XTX_GUARD_OUTSIDE_VRAM);
		training |= p->address - base < XTX_TRAIN_BYTES;
		if (end > keep)
			keep = end;
		lit++;
		if (!(p->cursor & 1))
			continue;
		cursor = xtx_guard_cursor_bytes(p);
		if (!cursor)
			return (XTX_GUARD_BAD_CURSOR);
		if (xtx_guard_within(base, memory->vram_bytes, p->cursor_address, cursor, &end) != 1)
			return (XTX_GUARD_OUTSIDE_VRAM);
		training |= p->cursor_address - base < XTX_TRAIN_BYTES;
		if (end > keep)
			keep = end;
	}

	if (memory->boot_fb_bytes) {
		where = xtx_guard_within(memory->bar0, memory->bar0_bytes, memory->boot_fb, memory->boot_fb_bytes, &end);
		if (where < 0 || (where && end > memory->vram_bytes))
			return (XTX_GUARD_PARTIAL_BOOT_FB);
		if (where && end > keep)
			keep = end;
		training |= where && memory->boot_fb - memory->bar0 < XTX_TRAIN_BYTES;
		plan->boot_fb_here = where;
	}
	plan->keep_bytes = (keep + 4095) & ~(uint64_t)4095;	/* VRAM is a multiple of it */
	plan->lit = lit;
	plan->training_overlap = training;
	return (XTX_GUARD_OK);
}

/* An offline candidate for the EFI framebuffer metadata consumed by
 * amdgpu_gmc_efifb_size. A zero size means there is no hint to supply.
 * The footprint can be valid even when this particular method cannot cover it. */
struct xtx_guard_efi {
	uint64_t base;
	uint32_t bytes;
	struct xtx_guard_plan display;
};

static inline enum xtx_guard_result
xtx_guard_make_efi(const struct xtx_guard_state *state, const struct xtx_guard_memory *memory, struct xtx_guard_efi *out)
{
	static const struct xtx_guard_efi empty = { 0, 0, { 0, 0, 0, 0 } };
	struct xtx_guard_plan display;
	enum xtx_guard_result result;
	uint64_t keep;

	if (!out)
		return (XTX_GUARD_BAD_INPUT);
	*out = empty;
	result = xtx_guard_make_plan(state, memory, &display);
	if (result != XTX_GUARD_OK)
		return (result);
	keep = display.keep_bytes;
	/* GMC 11 uses BAR0 on a discrete card. The EFI reader takes a 32-bit
	 * end offset. amdgpu_gmc_get_vbios_allocations drops the reservation
	 * when less than 8 MiB would remain free. Never shorten the prefix. */
	if (keep && (memory->bar0 > UINT64_MAX - memory->bar0_bytes || keep > memory->bar0_bytes ||
	    keep > UINT32_MAX || keep > memory->vram_bytes || memory->vram_bytes - keep < (8ULL << 20)))
		return (XTX_GUARD_EFI_RANGE);
	out->base = keep ? memory->bar0 : 0;
	out->bytes = (uint32_t)keep;
	out->display = display;
	return (XTX_GUARD_OK);
}

/* 1 when both samples show the same picture and cursor from the same memory; an idle pipe's leftovers don't matter, nor do those of a
 * cursor that is off */
static inline int
xtx_guard_same(const struct xtx_guard_state *a, const struct xtx_guard_state *b)
{
	uint32_t n;

	if (a->fb_base != b->fb_base || a->fb_top != b->fb_top || a->fb_offset != b->fb_offset)
		return (0);
	for (n = 0; n < XTX_PIPES; n++) {
		const struct xtx_guard_pipe *p = &a->pipe[n], *q = &b->pipe[n];

		if (p->blank != q->blank || p->running != q->running)
			return (0);
		if (!p->blank && p->running && p->timing != q->timing)
			return (0);
		if (!p->blank && (p->config != q->config || p->tiling != q->tiling || p->start != q->start ||
		    p->size != q->size || p->pitch != q->pitch || p->control != q->control || p->address != q->address))
			return (0);
		if (!p->blank && (((p->cursor ^ q->cursor) & 1) || ((p->cursor & 1) && (((p->cursor ^ q->cursor) & 0x30700) ||
		    p->cursor_size != q->cursor_size || p->cursor_address != q->cursor_address))))
			return (0);
	}
	return (1);
}
#endif
