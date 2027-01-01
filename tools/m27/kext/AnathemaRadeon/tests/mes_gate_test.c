/* SPDX-License-Identifier: MIT */
/* The ip_block_mask picks blocks by position. When discovery leaves VCN or JPEG out, MES moves up: stop then. */
#include <stdio.h>
#include <string.h>
#include "mes_bits.inc"
enum { XKPI_GC9 = 9, XKPI_GC115 = 115 };
enum { AMD_IP_BLOCK_TYPE_GFX = 1, AMD_IP_BLOCK_TYPE_MES };
struct version { int type; };
struct amdgpu_ip_block { const struct version *version; struct { int valid; } status; };
struct amdgpu_device { int num_ip_blocks; struct amdgpu_ip_block ip_blocks[16]; };
struct drm_device { struct amdgpu_device adev; };
#define drm_to_adev(d) (&(d)->adev)
static struct { int gc; } chip, *xkpi_chip = &chip;
static struct { unsigned ip_block_mask; } stage, *active = &stage;

static int
gate(struct drm_device *ddev)
{
#include "mes_gate.inc"
	return (0);
}

static const struct version gfx = { AMD_IP_BLOCK_TYPE_GFX }, mes = { AMD_IP_BLOCK_TYPE_MES };
static int failed;

/* MES at position `at` of `n` blocks */
static void
check(const char *what, int gc, unsigned mask, int n, int at, int valid, int stop)
{
	static struct drm_device d;
	int i;

	memset(&d, 0, sizeof d);
	chip.gc = gc;
	stage.ip_block_mask = mask;
	d.adev.num_ip_blocks = n;
	for (i = 0; i < n; i++) {
		d.adev.ip_blocks[i].version = i == at ? &mes : &gfx;
		d.adev.ip_blocks[i].status.valid = i == at ? valid : 1;
	}
	if (gate(&d) != stop) {
		printf("FAILED %s: expected %s\n", what, stop ? "a stop" : "to go on");
		failed = 1;
	}
}

int
main(void)
{
	check("MES in its slot", XKPI_GC115, B_MES, 11, MES_SLOT, 1, 0);
	check("MES moved up one", XKPI_GC115, B_MES, 10, MES_SLOT - 1, 1, 1);
	check("MES moved up two", XKPI_GC115, B_MES, 9, MES_SLOT - 2, 1, 1);
	check("no block at the slot", XKPI_GC115, B_MES, MES_SLOT, -1, 1, 1);
	check("MES not valid", XKPI_GC115, B_MES, 11, MES_SLOT, 0, 1);
	check("stage without MES", XKPI_GC115, B_COMMON, 9, MES_SLOT - 2, 1, 0);
	check("GC 9 is not asked", XKPI_GC9, B_MES, 9, -1, 1, 0);
	if (!failed)
		printf("mes gate: 7 cases ok\n");
	return (failed);
}
