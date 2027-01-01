/* SPDX-License-Identifier: MIT */
/* Compile once per candidate revision with AMD's MIT register definitions.
 * This verifies layout independently of the device ID. No live MMIO. */
#include <stdint.h>
#include <assert.h>
#include DCN_OFFSETS
#include DCN_MASKS
#include HUB_OFFSETS
#define R(x) R_(x)
#ifdef DCN21
#define R_(x) mm##x
#else
#define R_(x) reg##x
#endif
#include "../xkpi_regs_dcn.h"

/* Additional fields consumed from supplied words in scanout/apu_primary.h.
 * No offsets or chip assignments needed for the offline comparison. */
#define APU_FIELD(reg, field, mask) _Static_assert(reg##__##field##_MASK == (mask), #reg " " #field)
#define APU_PRIMARY(n) \
	APU_FIELD(HUBP##n##_DCHUBP_CNTL, HUBP_VTG_SEL, 0xf0); \
	APU_FIELD(HUBP##n##_DCSURF_SURFACE_CONFIG, ROTATION_ANGLE, 0x300); \
	APU_FIELD(HUBP##n##_DCSURF_SURFACE_CONFIG, H_MIRROR_EN, 0x400); \
	APU_FIELD(HUBP##n##_DCSURF_TILING_CONFIG, SW_MODE, 0x1f); \
	APU_FIELD(HUBP##n##_DCSURF_PRI_VIEWPORT_START, PRI_VIEWPORT_X_START, 0x3fff); \
	APU_FIELD(HUBP##n##_DCSURF_PRI_VIEWPORT_START, PRI_VIEWPORT_Y_START, 0x3fff0000); \
	APU_FIELD(HUBPREQ##n##_DCSURF_SURFACE_CONTROL, PRIMARY_SURFACE_DCC_EN, 2); \
	APU_FIELD(HUBPREQ##n##_VMID_SETTINGS_0, VMID, 0xf); \
	APU_FIELD(HUBPREQ##n##_DCSURF_FLIP_CONTROL, SURFACE_FLIP_PENDING, 0x100); \
	APU_FIELD(HUBPREQ##n##_DCSURF_SURFACE_INUSE, SURFACE_INUSE_ADDRESS, 0xffffffffu); \
	APU_FIELD(HUBPREQ##n##_DCSURF_SURFACE_INUSE_HIGH, SURFACE_INUSE_ADDRESS_HIGH, 0xffff); \
	APU_FIELD(HUBPREQ##n##_DCSURF_SURFACE_EARLIEST_INUSE, SURFACE_EARLIEST_INUSE_ADDRESS, 0xffffffffu); \
	APU_FIELD(HUBPREQ##n##_DCSURF_SURFACE_EARLIEST_INUSE_HIGH, SURFACE_EARLIEST_INUSE_ADDRESS_HIGH, 0xffff); \
	APU_FIELD(CURSOR0_##n##_CURSOR_CONTROL, CURSOR_ENABLE, 1)
APU_PRIMARY(0);
APU_PRIMARY(1);
APU_PRIMARY(2);
APU_PRIMARY(3);

/* DCN 2.1 has the addresses but no VMID fields in these two words. */
#ifndef DCN21
#define APU_INUSE_VMID(n) \
	APU_FIELD(HUBPREQ##n##_DCSURF_SURFACE_INUSE_HIGH, SURFACE_INUSE_VMID, 0xf0000000u); \
	APU_FIELD(HUBPREQ##n##_DCSURF_SURFACE_EARLIEST_INUSE_HIGH, SURFACE_EARLIEST_INUSE_VMID, 0xf0000000u)
APU_INUSE_VMID(0);
APU_INUSE_VMID(1);
APU_INUSE_VMID(2);
APU_INUSE_VMID(3);
#endif

/* The decoder applies the masks checked for pipe 0 in xkpi_regs_dcn.h
 * to every pipe. Check the other three against the same definitions. */
#define SAME_MASK(unit, field) \
	_Static_assert(unit##0##field##_MASK == unit##1##field##_MASK && \
	               unit##0##field##_MASK == unit##2##field##_MASK && \
	               unit##0##field##_MASK == unit##3##field##_MASK, #field)
SAME_MASK(OTG, _OTG_CONTROL__OTG_MASTER_EN);
SAME_MASK(HUBP, _DCHUBP_CNTL__HUBP_BLANK_EN);
SAME_MASK(HUBP, _DCSURF_SURFACE_CONFIG__SURFACE_PIXEL_FORMAT);
SAME_MASK(HUBP, _DCSURF_PRI_VIEWPORT_DIMENSION__PRI_VIEWPORT_WIDTH);
SAME_MASK(HUBP, _DCSURF_PRI_VIEWPORT_DIMENSION__PRI_VIEWPORT_HEIGHT);
SAME_MASK(HUBPREQ, _DCSURF_SURFACE_PITCH__PITCH);
/* xkpi_fbguard_decode uses the entire low word. Equality across pipes alone would miss a narrower field. */
_Static_assert(HUBPREQ0_DCSURF_PRIMARY_SURFACE_ADDRESS__PRIMARY_SURFACE_ADDRESS_MASK == 0xffffffffu, "low address");
SAME_MASK(HUBPREQ, _DCSURF_PRIMARY_SURFACE_ADDRESS__PRIMARY_SURFACE_ADDRESS);
SAME_MASK(HUBPREQ, _DCSURF_PRIMARY_SURFACE_ADDRESS_HIGH__PRIMARY_SURFACE_ADDRESS_HIGH);

#define HUB(x) H_(x)
#ifdef HUB10
#define H_(x) mmMC_VM_##x
#define SEGMENT 0
#elif defined(HUB23)
#define H_(x) mmMMMC_VM_##x
#define SEGMENT 1
#else
#define H_(x) regMMMC_VM_##x
#define SEGMENT 0
#endif
#define VERIFY(x, value) _Static_assert(HUB(x) == value && HUB(x##_BASE_IDX) == SEGMENT, #x)
#ifdef HUB10
VERIFY(FB_LOCATION_BASE,0x82c);
VERIFY(FB_LOCATION_TOP,0x82d);
VERIFY(FB_OFFSET,0x817);
VERIFY(AGP_BASE,0x830);
VERIFY(AGP_BOT,0x82f);
VERIFY(AGP_TOP,0x82e);
VERIFY(SYSTEM_APERTURE_LOW_ADDR,0x831);
VERIFY(SYSTEM_APERTURE_HIGH_ADDR,0x832);
#else
VERIFY(FB_LOCATION_BASE,0x8ec);
VERIFY(FB_LOCATION_TOP,0x8ed);
VERIFY(FB_OFFSET,0x8d7);
VERIFY(AGP_BASE,0x8f0);
VERIFY(AGP_BOT,0x8ef);
VERIFY(AGP_TOP,0x8ee);
VERIFY(SYSTEM_APERTURE_LOW_ADDR,0x8f1);
VERIFY(SYSTEM_APERTURE_HIGH_ADDR,0x8f2);
#endif

int main(void)
{
	const uint32_t regs[4][8] = { PIPE(0), PIPE(1), PIPE(2), PIPE(3) };
	const uint32_t first[8] = { 0x5f3,0x5e5,0x5ea,0x607,0x60a,0x60b,0x1b41,0x5e9 };
	for (unsigned p=0;p<4;++p)
		for (unsigned i=0;i<8;++i)
			assert(regs[p][i] == first[i] + p * (i==6 ? 0x80 : 0xdc));
	return 0;
}
