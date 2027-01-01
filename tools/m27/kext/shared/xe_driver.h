// Is AnathemaXe among this macOS's drivers? AnathemaFB and AnathemaAccel ask before they treat one of its chips as anything special: anametal is
// also set for other cards, and without AnathemaXe there is nothing behind an accelerator on these chips. SPDX-License-Identifier: MIT
//
// The kernel's driver catalogue answers, not a service of AnathemaXe: which of the drivers of one device starts first is open. The drivers of a
// collection come into the catalogue together, before the first of them is matched. AnathemaXe loaded by hand later changes nothing for a
// framebuffer or an accelerator that has decided. Callable where a driver may sleep (probe, start): it takes the catalogue's read lock, as each match does.
#pragma once
#include <IOKit/IOCatalogue.h>
#include <IOKit/IOKitKeys.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSOrderedSet.h>
#include <libkern/c++/OSString.h>
#include "xe_chips.h"

static inline bool xeDriverThere()
{
	OSDictionary *m = OSDictionary::withCapacity(1);
	OSString *id = OSString::withCString("net.summyt.anathema.xe");
	bool there = false;
	if (m && id && gIOCatalogue && m->setObject("CFBundleIdentifier", id)) {
		SInt32 generation = 0;
		if (OSOrderedSet *found = gIOCatalogue->findDrivers(m, &generation)) {
			there = found->getCount() != 0;
			found->release();
		}
	}
	if (id) id->release();
	if (m) m->release();
	return there;
}

// the switch: anametal is set and AnathemaXe is there. Everything else on these chips is as if we had no driver for them
static inline bool xeOn(uint16_t vendor, uint16_t device, uint32_t anametal)
{
	return anametal && xeChip(vendor, device) && xeDriverThere();
}
