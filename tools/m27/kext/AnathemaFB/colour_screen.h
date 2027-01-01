// SPDX-License-Identifier: MIT
// Colour tables ("Invert colors", Night Shift) for a framebuffer macOS draws straight into and whose card has no table we
// can set. Without a table nothing is between macOS and the screen. While one is in use, the memory behind macOS's mappings
// is exchanged for ordinary RAM (IOMemoryMap::redirect), and a timer brings what changed there through the table to the screen.
#pragma once
#include <IOKit/IOService.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <pexpert/pexpert.h>
#include "colour.h"
#include "colour_policy.h"
#include "refresh_pace.h"

// What getApertureRange returns in place of the plain range: every mapping made of it belongs to the memory object that is
// exchanged, also one made while a table is in use (a WindowServer that starts anew).
class AnathemaFBAperture : public IOMemoryDescriptor
{
	OSDeclareDefaultStructors(AnathemaFBAperture)
	IOMemoryDescriptor *plain;      // the range as it is, never exchanged by itself
	IOMemoryMap *mine;              // our own mapping: the handle for the exchange
	bool out;                       // the memory is exchanged: macOS draws into the RAM
	// An exchange leaves `mine` with another descriptor, the mappings made before stay listed with theirs: all that ever gave one
	static const uint32_t kGave = 16;
	IOMemoryDescriptor *gave[kGave];
	uint32_t gaves;
	IOLock *lock;                   // no mapping is made during an exchange
	// The kernel's text console paints through one of the kernel's mappings, holding a spin lock: it cannot take a page fault. Before
	// an exchange, and as long as the memory is exchanged, it gets the card's memory in a mapping of ours that never changes.
	IOMemoryMap *card;              // that mapping, with every page entered
	struct { IOMemoryMap *map; IOByteCount offset; } kernel[kGave];         // what the kernel mapped, held so that an address stays theirs
	uint32_t kernels;
	bool unknown;                   // the kernel has a mapping that found no place in the list: no exchange
	bool painted;                   // the console was sent to `card`: it stays for ever
	uint64_t clearAt;               // a character begun at the old address is painted by then
	static const uint32_t kPaintMS = 500;
	bool consoleAside();            // true: the console had to be moved just now
	bool ready();                   // makes `card`
	void enter();                   // the kernel's mappings: every page is there again
	friend class AnathemaFBColourScreen;
	friend struct Screen;           // colour_screen_test.cpp
	IOMemoryDescriptor *now() { return mine->getMemoryDescriptor(); }
	void flush();
public:
	static AnathemaFBAperture *make(IOMemoryDescriptor *range, IOByteCount bytes);
	void free() override;
	addr64_t getPhysicalSegment(IOByteCount offset, IOByteCount *length, IOOptionBits options = 0) override;
	IOReturn prepare(IODirection d = kIODirectionNone) override { return plain->prepare(d); }
	IOReturn complete(IODirection d = kIODirectionNone) override { return plain->complete(d); }
	IOMemoryMap *makeMapping(IOMemoryDescriptor *owner, task_t task, IOVirtualAddress at, IOOptionBits options,
	                         IOByteCount offset, IOByteCount length) override;
protected:
	// never reached, makeMapping goes to the range itself; the kernel does not export its own under the headers' names
	IOReturn doMap(vm_map_t, IOVirtualAddress *, IOOptionBits, IOByteCount, IOByteCount) override { return kIOReturnUnsupported; }
	IOReturn doUnmap(vm_map_t, IOVirtualAddress, IOByteCount) override { return kIOReturnUnsupported; }
};

class AnathemaFBColourScreen : public OSObject
{
	OSDeclareDefaultStructors(AnathemaFBColourScreen)
	friend struct Screen;            // colour_screen_test.cpp
	IOWorkLoop *loop;
	IOTimerEventSource *timer;
	IOLock *lock;                   // rules, fresh, tries: setTable comes from another thread
	AnaColourRules<FBColour> rules; // which table counts
	FBColour use;
	bool fresh, awake;
	int (*load)(void *, const AnaRamp *, bool);     // the chip's own table, null: none, or it did not keep what was written
	void *chip;
	uint32_t tries;
	FBColourPolicy policy;
	FBRefreshPace pace;
	uint32_t band, due;             // where the next pass begins; bands it writes in any case
	uint64_t backAt;                // no way back is tried before this time
	bool cut;                       // the last pass ran out of time
	const char *who;
	uint32_t logged;
	bool said;                      // the last logged table changed something
	IOService *owner;

	AnathemaFBAperture *aper;       // the present one
	uint32_t w, h, stride;
	uint32_t *sent;                 // what the screen shows, before the table
	uint32_t *line;
	IOBufferMemoryDescriptor *ram;
	IOMemoryMap *screen;            // aper->card: the card's memory, whatever macOS's mappings point to

	static void tick(OSObject *owner, IOTimerEventSource *t);
	static IOReturn setOnLoop(OSObject *me, void *range, void *mode, void *out, void *);
	static IOReturn vramOnLoop(OSObject *me, void *whole, void *out, void *, void *);
	static IOReturn stopOnLoop(OSObject *me, void *, void *, void *, void *);
	static IOReturn wakeOnLoop(OSObject *me, void *on, void *, void *, void *);
	bool on();
	bool off(bool show);            // show: bring what was drawn last to the screen
	void drop();
	void shape(uint32_t w, uint32_t h, uint32_t stride);
	bool exchange(IOMemoryDescriptor *with, bool readBack);
	bool onCard();                  // our mapping leads to the card's memory
	bool answers();
	static const uint32_t kBand = 4, kPassUS = 60000, kLastUS = 500000;
	bool look(bool all, uint32_t limitUS);
	bool byChip(bool all);          // the chip has done it, nothing is left to do here
public:
	static bool wanted(bool chip = false);   // ancolour=0: no, 1: yes; without it only for a chip with a table of its own
	static AnathemaFBColourScreen *make(IOService *owner, const char *who, bool chip = false);      // null too when not wanted
	void free() override;
	// The range macOS is to map, for a mode of 32-bit pixels. Takes the reference on `range`, returns one.
	IODeviceMemory *aperture(IODeviceMemory *range, uint64_t bytes, uint32_t width, uint32_t height, uint32_t rowBytes);
	IODeviceMemory *vram(IODeviceMemory *whole);     // for getVRAMRange, after aperture()
	IOReturn setTable(uint32_t channels, uint32_t count, uint32_t width, const void *data);
	// A chip with a table of its own gets it, and only if that one fails the picture is copied through ours. `load` comes from the timer's
	// thread, once a second while a table is in use: `all` a new one, or the chip may have lost it; else it looks whether it is still there.
	// null: nothing changes the picture any more. Before the first table and before anything is drawn.
	enum { kTaken, kLater, kNever };         // kLater: the output does not run now
	void hardware(int (*load)(void *chip, const AnaRamp *t, bool all), void *chip);
	void again();                   // the output was set up anew
	void setAwake(bool yes);        // no: the card's memory is not to be touched; yes: everything is drawn anew
	void setLit(bool yes);          // only the display sleeps or wakes, the card stays on
	void setFrames(bool yes);       // macOS draws this screen with Metal
	void stop();                    // macOS's mappings point to the card again, the timer is gone
};
