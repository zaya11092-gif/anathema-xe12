/* SPDX-License-Identifier: MIT */
/* Compare a single sampled Navi 31 primary with the boot console in the current BAR0.
 * Match geometry and first-pixel position only. The caller establishes the owner, direct routing
 * and settled state independently. A match gives no permission to access the picture. */
#ifndef XTX_CONSOLE_H
#define XTX_CONSOLE_H
#include "xtx_guard.h"

/* From the same observation as memory.boot_fb and memory.boot_fb_bytes. The offset runs from
 * the start of that allocation to the first pixel, in bytes. Keep the full console values. */
struct xtx_guard_console {
	uint64_t offset, width, height, row_bytes, depth;
};

static inline int
xtx_guard_matches_console(const struct xtx_guard_state *state, const struct xtx_guard_memory *memory,
    const struct xtx_guard_console *c)
{
	struct xtx_guard_plan plan;
	uint64_t base, pixel;
	uint32_t n;

	if (!c || xtx_guard_make_plan(state, memory, &plan) != XTX_GUARD_OK || !plan.boot_fb_here || plan.lit != 1)
		return (0);
	/* 14-bit width and height, 14-bit pitch in pixels minus one. Bound before multiplying. */
	if (c->depth != 32 || !c->width || c->width > 0x3fff || !c->height || c->height > 0x3fff ||
	    c->row_bytes > 0x10000 || c->row_bytes < c->width * 4 || ((memory->boot_fb | c->offset | c->row_bytes) & 3) ||
	    c->offset > memory->boot_fb_bytes || c->row_bytes * c->height > memory->boot_fb_bytes - c->offset)
		return (0);
	/* The plan covers the entire allocation in BAR0 and VRAM. Compare both starts relative to VRAM zero. */
	pixel = memory->boot_fb - memory->bar0 + c->offset;
	base = (uint64_t)state->fb_base << 24;
	for (n = 0; n < XTX_PIPES; n++) {
		const struct xtx_guard_pipe *p = &state->pipe[n];

		if (p->blank == 1 && !p->running)
			continue;
		if (p->blank || p->running != 1 || (p->config & 0x7f) != 8 || (p->start & 0x3fff3fff) || (p->cursor & 1) ||
		    (p->size & 0x3fff) != c->width || ((p->size >> 16) & 0x3fff) != c->height ||
		    ((p->pitch & 0x3fff) + 1) * 4 != c->row_bytes || p->address < base || p->address - base != pixel)
			return (0);
	}
	return (1);
}
#endif
