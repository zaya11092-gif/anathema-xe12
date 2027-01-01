// The Intel Xe-LP graphics chips AnathemaXe drives: the one list for AnathemaXe, AnathemaAccel and AnathemaFB. The kexts' Info.plist name the
// same ids (AnathemaXe/test/chips_test.sh compares them). All of it only with boot-arg anametal.
//
// Why these two are the same to AnathemaXe and Mesa (public tables, MIT): Mesa's include/pci_ids/iris_pci_ids.h gives 0xa7a8 and 0xa7ad the same
// device description, rpl_p (src/intel/dev/intel_device_info.c, intel_device_info_rpl_p), so the same workarounds; what is fused off is read from
// the chip. They are not the same variant: a7a8 is a Raptor Lake-P, a7ad a Raptor Lake-U, so nothing is concluded about the display engine.
//   a7ad  Core 3 100U: compute, desktop and page flips ran on it
//   a7a8  Core i5-13420H (3 dual subslices, 48 EUs, 1400 MHz): the start tests of AnathemaXe passed. The desktop was reported
//         from an earlier state with another variant of AnathemaFB; this display part never ran on it, so it still asks for anxefb=1
//
// 11th gen (Tiger Lake, 9a40/9a49/9a78) and 12th gen (Alder Lake-P, 46a6/46a8/4626/4628): added from Intel's public PCI id tables (Mesa
// iris_pci_ids.h) and the Linux xe/i915 driver. None of them has booted AnathemaXe yet: display=false, so the framebuffer stays on IONDRV
// unless anxefb=1. They share the clock code's RP_STATE_CAP register (0x145998, with 0x138170 as the fallback).
#pragma once
#include <stdint.h>

struct XeChip { uint16_t device; bool display; };       // display: hw_gen12.cpp has run on it
static const XeChip kXeChips[] = {{0xa7ad, true}, {0xa7a8, false}, {0x9a40, false}, {0x9a49, false}, {0x9a78, false}, {0x46a6, false}, {0x46a8, false}, {0x4626, false}, {0x4628, false}};

static inline const XeChip *xeChip(uint16_t vendor, uint16_t device)
{
	if (vendor == 0x8086) for (const XeChip &c : kXeChips) if (c.device == device) return &c;
	return nullptr;
}

// may our display part take the screen? Where it never ran only with boot-arg anxefb=1; else the firmware's picture stays, with IONDRV
static inline bool xeScreen(uint16_t vendor, uint16_t device, uint32_t anametal, uint32_t anxefb)
{
	const XeChip *c = xeChip(vendor, device);
	return c && anametal && (c->display || anxefb == 1);
}