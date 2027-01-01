// What AnathemaRadeon (3D), AnathemaFB (screen) and AnathemaGA (accelerator) say to each other about one Radeon: properties on its PCI device.
#pragma once
#include <stdint.h>
#include "intel_desk.h"         // kIntelDeskLate, kIntelDeskWaitMs: the wait in WindowServer's open is the same one
// OSData RadeonScreens: memory nobody but the display pipe draws in, set aside while AnathemaRadeon started and found the picture unharmed after
// it. There only while that holds: without it AnathemaFB doesn't move the screen away from the firmware's memory.
#define kRadeonScreensKey "AnathemaRadeonScreens"
#define kRadeonGPUKey "AnathemaRadeonGPU"          // programs may use the 3D side (radeonapps=1)
// true: that isn't decided yet, WindowServer's open waits (as with intel_desk.h). There from AnathemaRadeon's probe on: every driver of a device
// is probed before one is started, so a framebuffer is never there without it
#define kRadeonDeskWait "AnathemaRadeonWait"
struct RadeonScreens { uint64_t off, room; uint32_t n, version; };       // offsets from the start of the card's memory
static const uint32_t kRadeonScreensVersion = 1;
// Barcelo is Cezanne with another PCI id (AnathemaRadeon/README.md) but never ran here: with the boot argument radeonbarcelo=1 every driver
// takes it as Cezanne, without it none does, whatever radeon=, radeonapps= and anfb= say. Asked in this one place, so that they never disagree
#ifdef KERNEL
#include <pexpert/pexpert.h>
static inline bool radeonBarceloAsked() { uint32_t v = 0; return PE_parse_boot_argn("radeonbarcelo", &v, sizeof(v)) && v == 1; }
#else
static inline bool &radeonBarceloAsked() { static bool asked; return asked; }       // the host tests set it
#endif
static inline bool radeonBarcelo(uint16_t vendor, uint16_t device) { return vendor == 0x1002 && device == 0x15e7; }
// The laptop chips with DCN 2.1 whose screen AnathemaFB may take: Cezanne, and Barcelo when asked for
static inline bool radeonPanelChip(uint16_t vendor, uint16_t device)
{
	return (vendor == 0x1002 && device == 0x1638) || (radeonBarcelo(vendor, device) && radeonBarceloAsked());
}
// What AnathemaRadeon's probe leaves alone even when radeon= names a stage
static inline bool radeonLeftAlone(uint16_t vendor, uint16_t device) { return radeonBarcelo(vendor, device) && !radeonBarceloAsked(); }
// The 860M: its screen stays the firmware's, programs get the 3D side with radeon= and radeonapps=
static inline bool radeonAppsOnlyChip(uint16_t vendor, uint16_t device) { return vendor == 0x1002 && device == 0x1114; }
// An accelerator may come: AnathemaAccel keeps its software Metal off the card until that is decided (metal_policy.h)
static inline bool radeonDeskAsked(uint16_t vendor, uint16_t device, uint32_t apps) { return (radeonPanelChip(vendor, device) || radeonAppsOnlyChip(vendor, device)) && (apps == 1 || apps == 2); }
// The chips whose panel is ours without a word on the command line; what turns it off: radeon=off or anfb=0. Both leave
// the screen to IONDRV; anfb=1 with radeon=off: the panel without the 3D side
static inline bool radeonDeskDefault(uint16_t vendor, uint16_t device) { return radeonPanelChip(vendor, device); }
// What AnathemaRadeon found out (bit 0: screens, bit 1: programs may) and what it then says. late (kIntelDeskLate): WindowServer was let through
// before and draws in software; an accelerator that appears under it now would take the picture away from it
struct RadeonOffer { bool screens, gpu; };
static inline RadeonOffer radeonDeskOffer(int have, bool late) { return { (have & 1) && !late, (have & 3) == 3 && !late }; }
