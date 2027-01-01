// SPDX-License-Identifier: MIT
#ifndef RP_VERSION_REPORT_H
#define RP_VERSION_REPORT_H

#include "radeon_probe.h"
#include "amd/soc15_hw_ip.h"

// Use the same formatter in P0 and the host test. Preserve the original
// field order and trailing space for readers of the Versions property.
typedef int rp_print_fn(char *, size_t, const char *, ...) __attribute__((format(printf, 3, 4)));

static inline void rp_format_versions(const struct rp_result *r, char *out, size_t size, rp_print_fn *print)
{
	static const struct { unsigned id; const char *name; } keys[] = {
		{GC_HWID, "GC"}, {DMU_HWID, "DCN"}, {MP0_HWID, "PSP"}, {MP1_HWID, "SMU"},
		{SDMA0_HWID, "SDMA"}, {VCN_HWID, "VCN"}, {VPE_HWID, "VPE"}, {NBIF_HWID, "NBIF"},
		{MMHUB_HWID, "MMHUB"}
	};
	if (!size) return;
	size_t at = 0;
	out[0] = 0;
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		int v = rp_version(r, keys[i].id);
		if (v < 0) continue;
		int n = print(out + at, size - at, "%s %d.%d.%d ", keys[i].name, v >> 16, (v >> 8) & 255, v & 255);
		if (n < 0 || (size_t)n >= size - at) {
			out[at] = 0;  // Only publish complete fields.
			break;
		}
		at += n;
	}
}

// An inventory summary after a successful parse. Counts describe retained
// rows across all dies, not working engines. Publish only a complete string.
static inline int rp_format_ip_summary(const struct rp_result *r, char *out, size_t size, rp_print_fn *print)
{
	if (!size) return 0;
	out[0] = 0;
	if (r->count < 0 || r->count > RP_MAX_BLOCKS) return 0;
	unsigned rows = 0, marked = 0;
	for (int i = 0; i < r->count; ++i) {
		const struct rp_block *b = &r->block[i];
		if (b->hw_id != VCN_HWID) continue;
		++rows;
		if (b->harvest) ++marked;
	}
	int v = rp_version(r, OSSSYS_HWID);
	int n = v < 0 ? print(out, size, "OSSSYS none VCN rows %u marked %u", rows, marked) :
	    print(out, size, "OSSSYS %d.%d.%d VCN rows %u marked %u", v >> 16, (v >> 8) & 255, v & 255, rows, marked);
	if (n <= 0 || (size_t)n >= size) {
		out[0] = 0;
		return 0;
	}
	return 1;
}

// Report the parsed dword indices, without reading registers or picking
// a layout. A zero base can be present. The count tells us if it exists.
static inline int rp_format_display_bases(const struct rp_result *r, char *out, size_t size, rp_print_fn *print)
{
	static const struct { unsigned id, segment; const char *label; } fields[] = {
		{DMU_HWID, 2, "dwords DCN[2]"}, {MMHUB_HWID, 0, " MMHUB[0]"}, {MMHUB_HWID, 1, " MMHUB[1]"}
	};
	if (!size) return 0;
	out[0] = 0;
	if (r->count <= 0 || r->count > RP_MAX_BLOCKS) return 0;
	size_t at = 0;
	for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
		const struct rp_block *b = NULL;
		unsigned rows = 0;
		for (int j = 0; j < r->count; j++) {
			const struct rp_block *p = &r->block[j];
			if (p->hw_id != fields[i].id || p->die || p->instance) continue;
			b = p;
			++rows;
		}
		const unsigned seg = fields[i].segment;
		const char *why = NULL;
		if (!b) why = "none";
		else if (rows > 1) why = "multiple";
		else if (b->harvest) why = "marked";
		else if (b->num_base <= seg) why = "missing";
		int n = why ? print(out + at, size - at, "%s %s", fields[i].label, why) :
		    print(out + at, size - at, "%s 0x%x", fields[i].label, seg == 2 ? b->base2 : seg == 1 ? b->base1 : b->base0);
		if (n <= 0 || (size_t)n >= size - at) {
			out[0] = 0;
			return 0;
		}
		at += n;
	}
	return 1;
}
#endif
