// SPDX-License-Identifier: MIT
// host test of colour_screen.cpp: what is on the card while tables come and go, macOS draws, starts WindowServer anew, sleeps,
// changes the mode or lets go of the driver; without memory, and when xnu does not exchange. The kit ends the test at a hang.
#include "hosttest/colour/colour_kit.h"
#include "colour_screen.cpp"
#include "boot_screen.cpp"
#include <assert.h>

namespace kit { void (*sync)(); uint64_t now = 1, slow; int failAt, live, refuse; bool keep; unsigned lines; int task, bootArg = 1; void (*drawing)(); IOMemoryMap *fault; bool soon; Console console; void broke(const char *w) { printf("BROKE: %s\n", w); exit(1); } }
std::set<IOMemoryMap *> IOMemoryMap::all; int IOMemoryMap::made; IOMemoryMap *IOMemoryMap::last;
std::vector<Mem> IODeviceMemory::cards;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static void runTimer(IOTimerEventSource *t, uint32_t ms)
{
	const uint64_t end = kit::now + ms * 1000000ull;
	while (t->at && t->at <= end) {
		if (kit::now < t->at) kit::now = t->at;
		t->at = 0;
		t->fn(t->me, t);
	}
	if (kit::now < end) kit::now = end;
}

static void bootScreen()
{
	// Probe the boot adapter itself. A disabled table or a different parent class size leaves it out.
	auto *b = new AnathemaBootScreen();
	SInt32 score = 0;
	IONDRVFramebuffer::meta.bytes = sizeof(IONDRVFramebuffer);
	kit::bootArg = -1;
	CHECK(!b->probe(nullptr, &score));
	kit::bootArg = 0;
	CHECK(!b->probe(nullptr, &score));
	kit::bootArg = 1;
	IONDRVFramebuffer::meta.bytes++;
	CHECK(!b->probe(nullptr, &score) && !score);
	IONDRVFramebuffer::meta.bytes--;
	CHECK(b->probe(nullptr, &score) == b && score == 1);
	CHECK(b->start(nullptr) && !b->sleep);
	b->enabled = kIOReturnError;
	CHECK(b->enableController() == kIOReturnError && b->gammaWidth == -1 && b->gammaCount == -1 && b->gammaHeader == -1);
	b->enabled = 0;
	CHECK(!b->enableController() && b->gammaWidth == 16 && b->gammaCount == 256 && b->gammaHeader == 0);

	// Two rows of three pixels, each with a spare word. The parent reports another 128 bytes after them.
	Mem mem = std::make_shared<std::vector<uint8_t>>(32 + 128, 0x5a);
	IODeviceMemory::cards = {mem};
	auto range = [&](unsigned bytes) { return IODeviceMemory::withRange((addr64_t)mem->data(), bytes); };
	auto plain = [&](unsigned bytes, IOPixelAperture a = kIOFBSystemAperture) {
		auto *d = b->aperture = range(bytes);
		CHECK(b->getApertureRange(a) == d);
		d->release();
	};
	CHECK(!b->getApertureRange(kIOFBSystemAperture));
	plain(160, kIOFBSystemAperture + 1);
	b->modeResult = kIOReturnError; plain(160); b->modeResult = 0;
	b->infoResult = kIOReturnError; plain(160); b->infoResult = 0;
	b->pixel.bitsPerPixel = 16; plain(160); b->pixel.bitsPerPixel = 32;
	b->pixel.bitsPerComponent = 10; plain(160); b->pixel.bitsPerComponent = 8;
	plain(31);
	b->aperture = range(32);
	IOMemoryDescriptor *exact = b->getApertureRange(kIOFBSystemAperture);
	CHECK(dynamic_cast<AnathemaFBAperture *>(exact));
	exact->release();

	const uint32_t before[] = {0x00001020, 0x114080c0, 0x55ff00ff, 0xdead0000, 0x80123456, 0xfe7fff40, 0xffc39a00, 0xdead0001};
	const uint32_t after[]  = {0x00ff1040, 0x11bf8040, 0x55000040, 0xdead0000, 0x80ed3440, 0xfe80ff40, 0xff3c9a40, 0xdead0001};
	memcpy(mem->data(), before, sizeof(before));
	b->aperture = range(160);
	IOMemoryDescriptor *a = b->getApertureRange(kIOFBSystemAperture);
	CHECK(a && a->getLength() == 32);
	IOMemoryMap *cursor = a->createMappingInTask(kernel_task, 0, 0);
	CHECK(cursor && cursor->touch());
	kit::task = 1;
	b->video = range(32);
	IOMemoryDescriptor *v = b->getVRAMRange();
	kit::task = kernel_task;
	CHECK(v == a);
	IOMemoryMap *ws = v->createMappingInTask(1, 0, 0);
	CHECK(ws && ws->touch());
	uint8_t table[768];   // invert red, keep green, set blue
	for (unsigned i = 0; i < 256; i++) { table[i] = 255 - i; table[i + 256] = i; table[i + 512] = 0x40; }
	CHECK(b->setGammaTable(2, 256, 8, table) == kIOReturnBadArgument);
	CHECK(!b->setGammaTable(3, 256, 8, table, true));
	auto *timer = IOWorkLoop::attached;
	CHECK(timer);
	runTimer(timer, 200);
	CHECK(!b->shown && !memcmp(mem->data(), before, sizeof(before)));
	runTimer(timer, 800);
	CHECK(b->shown && !memcmp(mem->data(), after, sizeof(after)));
	for (unsigned y = 0; y < 2; y++) CHECK(!memcmp(ws->touch() + y * 16, before + y * 4, 12));
	// WindowServer draws one pixel while the table is in use. The picture keeps the other five.
	uint32_t changed = 0x7a86ca11, expected = 0x7a79ca40;
	memcpy(ws->touch() + 24, &changed, 4);
	runTimer(timer, 250);
	CHECK(!memcmp(mem->data(), after, 24) && !memcmp(mem->data() + 24, &expected, 4));
	CHECK(!b->setGammaTable(1, 256, 8, table + 256));
	runTimer(timer, 1000);
	CHECK(!b->shown && !memcmp(mem->data(), before, 24) && !memcmp(mem->data() + 24, &changed, 4));
	CHECK(!memcmp(mem->data() + 28, before + 7, 4));
	// Stop while the picture is transformed. Give the original mapping back before the parent stops.
	CHECK(!b->setGammaTable(3, 256, 8, table));
	runTimer(timer, 1000);
	CHECK(b->shown && timer->at && ws->touch() != mem->data());
	unsigned stops = 0;
	b->onStop = [&] {
		++stops;
		CHECK(!b->shown && !timer->at && ws->touch() == mem->data());
	};
	b->stop(nullptr);
	CHECK(stops == 1 && !b->shown && !timer->at && ws->touch() == mem->data());
	CHECK(!memcmp(mem->data(), before, 24) && !memcmp(mem->data() + 24, &changed, 4));
	cursor->release(); ws->release(); v->release(); a->release(); b->release();
	CHECK(!IOWorkLoop::attached);
	for (unsigned i = 32; i < mem->size(); i++) CHECK((*mem)[i] == 0x5a);
	IODeviceMemory::cards.clear();

	b = new AnathemaBootScreen();
	b->canStart = false;
	CHECK(!b->start(nullptr));
	b->release();
	CHECK(!IOWorkLoop::attached);

	// Without a colour service the parent still starts and receives both gamma calls.
	b = new AnathemaBootScreen();
	kit::failAt = 1;
	CHECK(b->start(nullptr) && !b->enableController() && b->gammaWidth == -1);
	CHECK(b->setGammaTable(3, 256, 8, table) == kIOReturnUnsupported);
	CHECK(b->setGammaTable(3, 256, 8, table, true) == kIOReturnError);
	b->stop(nullptr);
	b->release();
}

struct Screen {
	static const uint32_t W = 64, H = 16, S = 80 * 4;
	IOService *owner = new IOService; AnathemaFBColourScreen *c; Mem vram; IODeviceMemory *ap = nullptr; IOMemoryMap *ws = nullptr, *cursor = nullptr;
	IODeviceMemory *range(uint32_t h = H) { auto *d = new IODeviceMemory; d->_length = S * h; d->vram = vram; d->obj = std::make_shared<Obj>(Obj{vram, true, false, part ? 16u << 20 : S * h, d->pager}); IODeviceMemory::cards = { vram }; return d; }
	bool part = false;      // as Apple's boot driver: a part of a longer descriptor, 128 bytes longer than the picture; its video memory is the picture
	uint32_t rows = H;
	Screen(uint32_t h = H, bool part = false, bool shown = true) : c(AnathemaFBColourScreen::make(owner, "test")), vram(std::make_shared<std::vector<uint8_t>>(S * (part ? h : 4 * H))), part(part) { if (c && shown) map(h); }
	void map(uint32_t h = H) { mode(h); open(ws, 1); }
	// a new mode: the kernel maps the aperture anew, WindowServer keeps the mapping it has
	void mode(uint32_t h) { IODeviceMemory *old = ap; rows = h; auto *d = range(part ? h : 4 * H); if (part) d->_length += 128; ap = c->aperture(d, part ? S * h : S * 4 * H, W, h, S); if (old) old->release(); open(cursor, kernel_task); }
	// macOS: the cursor through the aperture, WindowServer through the whole video memory
	IODeviceMemory *video() { auto *d = range(part ? rows : H * 4); d->phase = phase; return c->vram(d); }
	addr64_t phase = 0;     // the picture does not lie at the start of the video memory
	void open(IOMemoryMap *&m, int task) { OSSafeReleaseNULL(m); kit::task = task; IOMemoryDescriptor *d = task ? video() : (ap->retain(), ap); kit::task = kernel_task; m = d->createMappingInTask(task, 0, 0); d->release(); if (m) m->touch(); }
	uint64_t pass()                  // the timer's next call: how long it took (0: no timer runs)
	{
		auto *t = c->timer; if (!t->at) return 0;
		if (kit::now < t->at) kit::now = t->at;
		const uint64_t b = kit::now; t->at = 0; t->fn(c, t); return kit::now - b;
	}
	void run(uint32_t ms) { runTimer(c->timer, ms); }
	void draw(IOMemoryMap *m, uint32_t x, uint32_t y, uint32_t v) { if (m) ((uint32_t *)(m->touch() + y * S))[x] = v; }
	IOMemoryDescriptor *left() { return c->aper->plain; }
	bool still() { return !c->timer->at; }
	uint64_t nextTick() { return c->timer->at; }
	uint32_t card(uint32_t x, uint32_t y) { return ((uint32_t *)(vram->data() + y * S))[x] & 0xffffff; }
	void table(bool invert) { uint16_t t[768]; for (int i = 0; i < 768; i++) t[i] = (uint16_t)(invert ? 65535 - i % 256 * 257 : i % 256 * 257); c->setTable(3, 256, 16, t); }
	// the fade before sleep ends in a table that is black all over; the kernel gives the last one again after every wake
	void fade(uint32_t part = 0, int by = 1) { uint16_t t[768]; for (int i = 0; i < 768; i++) t[i] = (uint16_t)(i % 256 * part); kit::task = by; c->setTable(3, 256, 16, t); kit::task = kernel_task; }
	void nap() { c->setAwake(false); run(3000); memset(vram->data(), 0x55, vram->size()); c->setAwake(true); }
	~Screen() { if (c) c->stop(); OSSafeReleaseNULL(ws); OSSafeReleaseNULL(cursor); OSSafeReleaseNULL(ap); OSSafeReleaseNULL(c); owner->release(); }
};

static struct { int ret, calls, looks; bool has; uint32_t top, low; } chip;
static int chipLoad(void *, const AnaRamp *t, bool all)
{
	chip.calls++;
	if (chip.ret) return chip.ret;
	if (!all) { chip.looks++; return 0; }
	chip.has = t; chip.top = t ? t->v[0][1023] : 65535; chip.low = t ? t->v[0][0] : 0;
	return 0;
}
static Screen *drawn; static int asked;
int main()
{
	bootScreen();
	CHECK(!kit::live);
	{   // a chip with a table of its own: it gets every table, the picture is never copied, and one look a second finds what was lost
		Screen s; s.c->hardware(chipLoad, nullptr); chip = {};
		s.table(false); s.run(3000); CHECK(chip.calls && !chip.has && s.still());                  // a straight line: nothing, and no timer
		s.draw(s.ws, 1, 1, 0x112233); s.table(true); s.run(10); CHECK(chip.has && chip.top == 0);     // at once, no wait as for the copy
		s.run(5000); CHECK(!s.owner->shown && s.card(1, 1) == 0x112233);
		const int n = chip.looks; s.run(10000); CHECK(chip.looks - n >= 9 && chip.looks - n <= 11);
		chip.has = false; s.c->again(); s.run(10); CHECK(chip.has);
		s.c->setAwake(false); s.run(5000); const int m = chip.calls; s.run(5000); CHECK(chip.calls == m);     // asleep: not touched
		chip.has = false; s.c->setAwake(true); s.run(10); CHECK(chip.has);
		s.mode(12); chip.has = false; s.run(10); CHECK(chip.has);
		// the output is off for long: a few tries, then quiet until it comes on again
		chip.ret = s.c->kLater; chip.has = false; s.c->setLit(false); s.c->again(); s.run(60000); CHECK(s.still());
		chip.ret = 0; s.c->setLit(true); s.run(10); CHECK(chip.has && chip.top == 0);
		s.fade(); s.run(1000); CHECK(chip.has && chip.top == 0 && chip.low == 0); s.run(25000); CHECK(chip.has && chip.low == 65535);      // black for ever: no
		s.c->stop(); CHECK(!chip.has); s.table(true); s.run(3000); CHECK(!chip.has && s.still());
	}
	{   // a chip that keeps nothing: the copy does it
		Screen s; s.c->hardware(chipLoad, nullptr); chip = {}; chip.ret = s.c->kNever;
		s.draw(s.ws, 1, 1, 0x112233); s.table(true); s.run(1000); CHECK(s.owner->shown && s.card(1, 1) == 0xeeddcc && chip.calls == 1);
		s.fade(); s.run(1000); CHECK(s.card(1, 1) == 0); s.run(25000); CHECK(s.card(1, 1) == 0xeeddcc);
	}
	{
		Screen s;
		s.draw(s.ws, 3, 3, 0x102030);
		CHECK(s.card(3, 3) == 0x102030);
		s.table(false); s.run(1000);
		CHECK(s.still() && !s.owner->shown);                             // nothing between macOS and the card, no timer
		for (int round = 0; round < 3; round++) {                              // on and off and on: old mappings still count
			s.draw(s.ws, 3, 3, 0x102030);
			s.table(true); s.run(1000);
			CHECK(s.owner->shown && s.card(3, 3) == 0xefdfcf);
			s.draw(s.ws, 4, 3, 0xffffff); s.draw(s.cursor, 5, 3, 0x0000ff); s.run(100);
			CHECK(s.card(4, 3) == 0 && s.card(5, 3) == 0xffff00);
			s.open(s.ws, 1); s.draw(s.ws, 6, 3, 0x00ff00); s.run(100);             // WindowServer starts anew meanwhile
			CHECK(s.card(6, 3) == 0xff00ff && s.card(3, 3) == 0xefdfcf);
			s.c->setAwake(false); s.draw(s.ws, 7, 3, 0x010101); s.run(500); CHECK(s.card(7, 3) != 0xfefefe);
			memset(s.vram->data(), 0x55, s.vram->size());                          // the card forgot its picture
			s.c->setAwake(true); s.run(100);
			CHECK(s.card(7, 3) == 0xfefefe && s.card(3, 3) == 0xefdfcf);
			s.table(false); s.run(100); CHECK(s.card(3, 3) == 0x102030);
			s.draw(s.ws, 8, 3, 0x123456); s.run(1000);
			CHECK(!s.owner->shown && s.still() && s.card(8, 3) == 0x123456 && s.card(4, 3) == 0xffffff);
			s.draw(s.ws, 9, 3, 0xabcdef); s.draw(s.cursor, 10, 3, 0xfedcba);
			CHECK(s.card(9, 3) == 0xabcdef && s.card(10, 3) == 0xfedcba);          // straight to the card again
			for (int x = 4; x < 11; x++) s.draw(s.ws, x, 3, 0);
		}
		s.table(true); s.run(1000); s.draw(s.ws, 1, 1, 0x112233);
		s.c->stop(); CHECK(s.card(1, 1) == 0x112233 && !s.owner->shown);       // stopped with the table on: right colours stay
		s.table(true);
	}
	CHECK(!kit::live);
	{   // the first table of all is the black one, and one that stood only for a moment after it
		kit::now = 1; Screen s; s.draw(s.ws, 2, 2, 0x102030);
		s.fade(); s.run(1000); s.nap(); s.fade(0, kernel_task); s.run(1000); CHECK(s.card(2, 2) == 0x102030);
		s.fade(); s.run(1000); s.table(false); s.run(100); s.fade(); s.run(1000); s.nap(); s.fade(0, kernel_task); s.run(1000); CHECK(s.card(2, 2) == 0x102030);
	}
	for (int tint = 0; tint < 2; tint++) {   // black before sleep, and no program sends a table after the wake: the picture is there
		Screen s; s.draw(s.ws, 2, 2, 0x102030);
		const uint32_t good = tint ? 0xefdfcf : 0x102030;
		if (tint) { s.table(true); s.run(1000); CHECK(s.card(2, 2) == good); }
		for (int night = 0; night < 3; night++) {
			for (uint32_t k = 250; k; k -= 50) { s.fade(k); s.run(20); }            // a fade in steps: none of them is what a wake goes back to
			s.fade(); s.run(1000); CHECK(s.card(2, 2) == 0);                       // the fade itself is shown
			s.nap(); s.fade(0, kernel_task); s.run(1000);
			CHECK(s.card(2, 2) == good && s.owner->shown == (tint == 1));
			s.draw(s.ws, 3, 2, 0x010101); s.run(100); CHECK(s.card(3, 2) == (tint ? 0xfefefeu : 0x010101u));
		}
		if (tint) { s.nap(); s.run(1000); CHECK(s.card(2, 2) == good); }        // a wake without a fade, nor the kernel's repeat
	}
	for (int tint = 0; tint < 2; tint++) {   // only the display sleeps: the kernel repeats nothing
		Screen s; const uint32_t good = tint ? 0xefdfcf : 0x102030;
		s.draw(s.ws, 2, 2, 0x102030); s.table(tint); s.run(1000);
		for (int night = 0; night < 3; night++) {
			s.fade(); s.run(1000); s.c->setLit(false); s.run(5000); CHECK(s.card(2, 2) == 0);
			s.c->setLit(true); s.run(1000); CHECK(s.card(2, 2) == good);
		}
		s.c->setLit(false); s.run(1000); s.c->setLit(true); s.run(1000); CHECK(s.card(2, 2) == good);           // no black table before
		s.fade(); s.run(1000); s.c->setLit(true); s.run(1000); s.c->setLit(true); s.run(1000); CHECK(s.card(2, 2) == 0);   // on already: black is meant
		s.table(tint); s.run(1000); s.fade(); s.run(1000); s.c->setLit(false); s.c->setLit(false); s.run(1000); CHECK(s.card(2, 2) == 0); s.c->setLit(true); s.run(1000); CHECK(s.card(2, 2) == good);   // said twice
		s.fade(200); s.run(1000); s.table(tint); s.run(20); s.c->setLit(false); s.c->setLit(true); s.run(1000); CHECK(s.card(2, 2) == good);   // a table from just before
		s.table(tint); s.run(1000); s.c->setLit(false); s.fade(); s.run(1000); s.c->setLit(true); s.run(1000); CHECK(s.card(2, 2) == 0);   // came during the sleep
		s.table(tint); s.run(1000); s.fade(); s.run(1000); s.c->setLit(false); s.table(!tint); s.run(1000); s.c->setLit(true); s.run(1000); CHECK(s.card(2, 2) == (tint ? 0x102030 : 0xefdfcf));
		s.table(tint); s.run(1000); s.fade(); s.run(1000); s.c->setLit(false); s.nap(); s.fade(0, kernel_task); s.run(1000); s.c->setLit(true); s.run(1000); CHECK(s.card(2, 2) == good);   // the PC slept as well
	}
	{   // what a program sets counts, also after a wake: black, a fade that goes on, other colours; and the kernel's repeat of any other table
		Screen s; s.draw(s.ws, 2, 2, 0x102030);
		s.fade(); s.run(1000); s.nap(); s.fade(0, kernel_task); s.run(500);
		s.fade(); s.run(1000); CHECK(s.card(2, 2) == 0);                       // black by a program
		s.nap(); s.fade(); s.run(1000); CHECK(s.card(2, 2) == 0);              // the same before the kernel's repeat
		s.fade(0, kernel_task); s.run(1000); CHECK(s.card(2, 2) == 0);         // a later black by the kernel (a table it held back for the screen's next picture)
		s.fade(257); s.run(1000); CHECK(s.card(2, 2) == 0x102030);
		s.fade(200); s.run(1000); s.fade(100); s.run(20); s.nap(); s.fade(100, kernel_task); s.run(20);      // asleep in the middle of a fade
		CHECK(s.card(2, 2) == 0x060c13);
		s.fade(50); s.run(20); CHECK(s.card(2, 2) == 0x030609); s.fade(); s.run(20); CHECK(s.card(2, 2) == 0);
		s.table(true); s.run(1000); s.nap(); s.table(true); s.run(1000); CHECK(s.card(2, 2) == 0xefdfcf);
		s.nap(); s.c->setTable(3, 1, 16, nullptr); s.run(20); CHECK(s.card(2, 2) == 0xefdfcf);             // a refused table changes nothing
		s.fade(); s.run(1000); s.nap(); s.c->setTable(3, 1, 16, nullptr); s.fade(0, kernel_task); s.run(1000); CHECK(s.card(2, 2) == 0xefdfcf);
		s.fade(); s.run(1000); s.nap(); s.c->stop(); CHECK(s.card(2, 2) == 0x102030 && !s.owner->shown);   // let go right after the wake
	}
	IOMemoryDescriptor *plain;
	{   // the driver lets go after a table was in use, macOS still draws: its mapping is faulted in again (the pages were taken away)
		Screen s; s.table(true); s.run(1000); s.table(false); s.run(1000);
		s.open(s.ws, 1); plain = s.left(); s.c->stop(); s.ap->release(); s.ap = nullptr;
		for (IOMemoryMap *m : IOMemoryMap::all) m->inTable = false;
		s.draw(s.ws, 1, 1, 0x112233); CHECK(s.card(1, 1) == 0x112233);
	}
	plain->release(); CHECK(!kit::live);                   // left behind on purpose, and nothing else
	{ Screen s(8); s.table(true); s.run(1000); s.mode(16); s.draw(s.ws, 2, 12, 0x010203); s.run(1000); CHECK(s.card(2, 12) == 0xfefdfc);
		s.mode(60); s.draw(s.ws, 3, 59, 0x010203); s.run(1000); CHECK(s.card(3, 59) == 0xfefdfc); s.mode(8); s.table(false); s.run(1000); s.draw(s.ws, 2, 5, 0x778899); s.run(1000); CHECK(s.card(2, 5) == 0x778899); }
	{   // the driver has other memory now: the old one goes back to what macOS mapped it for
		Screen s; s.table(true); s.run(1000); auto *d = s.range(2 * Screen::H); IODeviceMemory *n = s.c->aperture(d, Screen::S * 2 * Screen::H, Screen::W, Screen::H, Screen::S);
		CHECK(n != s.ap); s.draw(s.ws, 6, 6, 0x0a0b0c); CHECK(s.card(6, 6) == 0x0a0b0c); n->release();
	}
	{   // a card on which 4 rows take 50 ms: no call takes long, most of the time is free, and all of it arrives in the end
		Screen s(120, true); s.table(true); s.run(1000); CHECK(!s.still()); kit::slow = 50000000;
		uint64_t busy = 0, t0 = kit::now, most = 0;
		for (int i = 0; i < 60; i++) {
			s.draw(s.ws, 1, 2, 0x010203 + i); if (!i) for (int y = 3; y < 120; y++) s.draw(s.ws, 3, y, 0x010203);
			const uint64_t b = s.pass(); CHECK(b); if (b > most) most = b; busy += b;
		}
		CHECK(most < 500000000); CHECK(busy * 3 < kit::now - t0); CHECK(s.card(3, 119) == 0xfefdfc);
		s.table(false); for (int i = 0; i < 60 && !s.still(); i++) CHECK(s.pass() < 500000000);      // the way back too
		CHECK(s.still() && !s.owner->shown && s.card(3, 119) == 0x010203 && s.card(1, 2) == 0x010203 + 59);
		s.table(true); kit::slow = 0; s.run(1000); CHECK(!s.still()); kit::slow = 50000000;
		const uint64_t t1 = kit::now; s.c->stop(); OSSafeReleaseNULL(s.c); CHECK(kit::now - t1 < 1200000000); kit::slow = 0;    // and the end
	}
	{   // a card that has stopped answering when the table goes: no exchange until it answers again, one try a second
		Screen s(8); drawn = &s; s.table(true); s.run(1000); s.draw(s.ws, 2, 2, 0x102030); s.run(1000);
		kit::sync = [] { asked++; memset(drawn->vram->data(), 0xff, drawn->vram->size()); };
		s.table(false); asked = 0; s.run(5000); CHECK(asked && asked < 7 && s.owner->shown);
		kit::sync = nullptr; s.table(true); s.run(1000); CHECK(s.card(2, 2) == 0xefdfcf);
		s.table(false); s.run(3000); CHECK(s.still() && !s.owner->shown && s.card(2, 2) == 0x102030);
	}
	{ Screen s(8); s.mode(60); s.draw(s.ws, 3, 59, 0x010203); CHECK(s.card(3, 59) == 0x010203); s.table(true); s.run(1000); CHECK(s.card(3, 59) == 0xfefdfc); }     // a larger mode without a table
	for (int n = 1; n <= 3; n++) {      // no memory for the new size: macOS's picture without the table, not a black screen
		Screen s(8); s.table(true); s.run(1000); kit::failAt = n; kit::keep = false; s.mode(16); kit::failAt = 0; s.draw(s.ws, 2, 12, 0x010203); s.run(3000); CHECK(s.card(2, 12) == 0x010203 || s.card(2, 12) == 0xfefdfc);
	}
	CHECK(!kit::live);
	{ Screen s(Screen::H, true); s.draw(s.ws, 3, 3, 0x102030); s.table(true); s.run(1000); CHECK(s.owner->shown && s.card(3, 3) == 0xefdfcf); s.table(false); s.run(1000); CHECK(!s.owner->shown && s.card(3, 3) == 0x102030); }
	{   // Switching the software table on repaints the picture, even after an earlier table went idle.
		Screen s;
		for (int round = 0; round < 2; round++) {
			s.table(true);
			for (int i = 0; i < 4 && !s.owner->shown; i++) s.pass();
			CHECK(s.owner->shown);
			for (unsigned quiet = 1; quiet <= FBRefreshPace::kStillAfter; quiet++) {
				const uint64_t start = s.nextTick();
				CHECK(start);
				s.pass();
				// The next period, start to start, includes the time taken by the look.
				const uint64_t us = (s.nextTick() - start) / 1000;
				CHECK(us == (quiet < FBRefreshPace::kStillAfter ? FBRefreshPace::kFastUS : FBRefreshPace::kStillUS));
			}
			s.table(false); s.run(1000);
			CHECK(s.still() && !s.owner->shown);
		}
	}
	{   // A software table on the boot picture. Two distant edits share a four-row timer slice.
		Screen s(9, true);
		s.table(true); s.run(1000); CHECK(s.owner->shown);
		// Mark the high byte of each output word, including row padding, to detect rewrites.
		auto *card = s.vram->data();
		for (size_t i = 3; i < s.vram->size(); i += 4) card[i] = 0xa5;
		s.draw(s.ws, 0, 0, 0x123456);
		s.draw(s.cursor, Screen::W - 1, 3, 0x654321);
		s.draw(s.ws, 4, 8, 0x102030);
		s.run(100);
		CHECK(s.card(0, 0) == 0xedcba9 && s.card(Screen::W - 1, 3) == 0x9abcde && s.card(4, 8) == 0xefdfcf);
		for (uint32_t y = 0; y < 9; y++) for (uint32_t x = 0; x < Screen::S / 4; x++) {
			const bool wrote = (!x && !y) || (x == Screen::W - 1 && y == 3) || (x == 4 && y == 8);
			CHECK(card[y * Screen::S + x * 4 + 3] == (wrote ? 0 : 0xa5));
		}
		// A new table must repaint every visible pixel, even on unchanged rows.
		s.table(false); s.run(1000);
		CHECK(s.still() && !s.owner->shown);
		for (uint32_t y = 0; y < 9; y++) for (uint32_t x = 0; x < Screen::S / 4; x++)
			CHECK(card[y * Screen::S + x * 4 + 3] == (x < Screen::W ? 0 : 0xa5));
	}
	{   // drawn at the last moment before the memory is exchanged, both ways
		Screen s; drawn = &s;
		kit::drawing = [] { drawn->draw(drawn->ws, 1, 1, drawn->owner->shown ? 0x445566 : 0x102030); };
		s.table(true); s.run(1000); CHECK(s.card(1, 1) == 0xefdfcf);
		s.table(false); s.run(1000); CHECK(!s.owner->shown && s.card(1, 1) == 0x445566);
		kit::drawing = nullptr;
	}
	for (int who = 0; who < 4; who++) {   // a page fault of WindowServer, or of the kernel's cursor, that began just before the block and ends in the exchange (0, 1) or before it
		Screen s; drawn = &s; static IOMemoryMap *m; m = who & 1 ? s.cursor : s.ws; kit::soon = who > 1; s.draw(m, 1, 1, 0x102030);
		kit::drawing = [] { m->inTable = false; kit::fault = m; };
		s.table(true); s.run(1000); CHECK(s.owner->shown && !kit::fault); s.draw(m, 2, 1, 0x102030); s.run(100); CHECK(s.card(2, 1) == 0xefdfcf);
		s.table(false); s.run(1000); CHECK(!s.owner->shown && !kit::fault); s.draw(m, 3, 1, 0x445566); CHECK(s.card(3, 1) == 0x445566 && s.card(1, 1) == 0x102030);
		kit::drawing = nullptr;
	}
	{   // the kernel asks for the size of the video memory; a picture elsewhere in it: the range as it is
		Screen s; IODeviceMemory *d = s.video(); CHECK(d->_length == Screen::S * Screen::H * 4); d->release();
		kit::task = 1; d = s.video(); CHECK(d == s.ap); d->release();
		s.phase = 4096; d = s.video(); CHECK(d->_length == Screen::S * Screen::H * 4); d->release(); kit::task = kernel_task;
	}
	{
		Screen s(Screen::H, true); kit::task = 1; IODeviceMemory *d = s.video(); kit::task = kernel_task; CHECK(d == s.ap && d->_length == Screen::S * Screen::H); d->release();
	}
	for (int mapped = 0; mapped < 3; mapped++) {   // the kernel's console paints all the time (start with -v, shutdown): never into a missing page, and always on the card
		{
			Screen s(Screen::H, mapped == 2); IOMemoryMap *f = s.cursor, *anew = nullptr; f->touch(); kit::console = {}; kit::console.base = f->getAddress() + 64;
			auto onCard = [] { for (IOMemoryMap *m : IOMemoryMap::all) if (kit::console.base >= m->getAddress() && kit::console.base < m->getAddress() + m->getLength()) return m->obj->card && m->obj->pager.lock() == m->of->pager; return false; };
			s.table(false); s.run(1000); CHECK(!kit::console.moved);                 // no table: not touched
			for (int round = 0; round < 3; round++) {
				s.table(true); s.run(2000); CHECK(s.owner->shown && kit::console.moved && onCard() && kit::console.base % (1ull << 32) == 64); kit::paint();
				if (mapped == 1) { OSSafeReleaseNULL(anew); anew = s.ap->createMappingInTask(kernel_task, 0, 0); }     // the family maps it anew and gives the console that mapping
				kit::console.base = (mapped == 1 ? anew : f)->getAddress() + 64; kit::paint();
				if (round < 2) { s.run(1000); CHECK(onCard()); }                 // else the table goes, or the driver, right after
				if (round < 2) { s.table(false); s.run(3000); CHECK(!s.owner->shown); kit::paint(); }
				kit::console.base = (mapped == 1 ? anew : f)->getAddress() + 64; kit::paint();
			}
			s.c->stop(); kit::paint(); OSSafeReleaseNULL(anew);
		}
		for (IOMemoryMap *m : IOMemoryMap::all) if (kit::console.base >= m->getAddress() && kit::console.base < m->getAddress() + m->getLength()) { kit::paint(); kit::console = {}; m->release(); break; }
		CHECK(!kit::console.base); CHECK(!kit::live);              // the mapping it paints through stayed, and only that
	}
	kit::bootArg = 0; CHECK(!AnathemaFBColourScreen::make(nullptr, "test")); CHECK(!AnathemaFBColourScreen::make(nullptr, "test", true));     // ancolour=0
	kit::bootArg = -1; CHECK(!AnathemaFBColourScreen::make(nullptr, "test"));     // without it: only a chip with a table of its own, and that one never exchanges
	{ AnathemaFBColourScreen *s = AnathemaFBColourScreen::make(nullptr, "test", true); CHECK(s); s->stop(); s->release(); }
	kit::bootArg = 1;
	{   // that chip turns out to keep no table: still no exchange
		Screen s; s.c->hardware(chipLoad, nullptr); chip = {}; chip.ret = s.c->kNever; kit::bootArg = -1;
		s.table(true); s.run(5000); CHECK(!s.owner->shown && !kit::fault); s.draw(s.ws, 1, 1, 0x0f0f0f); s.run(100); CHECK(s.card(1, 1) == 0x0f0f0f); kit::bootArg = 1;
	}
	// a table before there is a picture, a fade that never stands still, more WindowServers than are remembered
	{ Screen s(Screen::H, false, false); s.table(true); s.run(1000); s.map(); s.draw(s.ws, 1, 1, 0x0f0f0f); s.run(1000); CHECK(s.card(1, 1) == 0xf0f0f0); }     // a table before the screen is on
	{ Screen s(Screen::H, false, false); s.table(true); s.run(1000); s.c->setAwake(true); s.run(1000); s.c->stop(); s.c->stop(); }
	{ Screen s; s.c->stop(); s.table(true); s.run(1000); s.map(); s.draw(s.ws, 1, 1, 0x0f0f0f); s.run(1000); CHECK(s.card(1, 1) == 0xf0f0f0); }
	{ Screen s; for (int i = 0; i < 40; i++) { s.table(true); s.run(50); CHECK(!s.owner->shown); } }
	{ Screen s; for (int i = 0; i < 40; i++) { s.table(true); s.run(700); s.open(s.ws, 1); s.table(false); s.run(700); } }
	CHECK(!kit::live);
	// xnu does not exchange, silently (1) or with an error (2), when it goes on and when it goes off
	for (int how = 1; how <= 2; how++) for (int when = 0; when < 2; when++) {
		{
			Screen s;
			s.draw(s.ws, 1, 1, 0x102030);
			if (when) { s.table(true); s.run(1000); }
			kit::refuse = how; s.table(!when); s.run(3000);
			CHECK(s.card(1, 1) == 0x102030);
			s.draw(s.ws, 2, 1, 0x445566); s.run(100); CHECK(s.card(2, 1) == 0x445566);   // never twice through the table, nothing lost
			kit::refuse = 0; if (when) { s.run(1000); CHECK(!s.owner->shown); s.draw(s.ws, 2, 2, 0x778899); CHECK(s.card(2, 2) == 0x778899); }
		}
		CHECK(!kit::live);
	}
	// no memory, at every place, once and from there on
	int n = 1;
	for (bool hit = true; hit; n++) for (int k = 0; k < 2; k++) {
		{
			kit::failAt = n; kit::keep = k;
			Screen s;
			if (s.c) { s.draw(s.ws, 1, 1, 0x102030); s.table(true); s.run(2000); CHECK(!s.ws || s.card(1, 1) == 0x102030 || s.card(1, 1) == 0xefdfcf); s.table(false); s.run(2000); CHECK(!s.ws || s.card(1, 1) == 0x102030); }
			hit = kit::failAt <= 0; kit::failAt = 0; kit::keep = false;
		}
		CHECK(!kit::live);
	}
	static IOMemoryDescriptor *stay[2];
	for (int how = 1; how <= 2; how++) {   // xnu refuses the way back while the driver goes: the card's pager stays, nothing of another's is destroyed
		Screen s; s.table(true); s.run(1000); stay[how - 1] = s.left();
		kit::refuse = how; s.c->stop(); s.ap->release(); s.ap = nullptr; kit::refuse = 0;
		for (IOMemoryMap *m : IOMemoryMap::all) m->inTable = false;
		s.draw(s.ws, 1, 1, 0x112233);
	}
	CHECK(stay[0]->refs == 1 && stay[1]->refs == 1);
	printf("colour_screen: ok, %d places without memory\n", n - 2);
}
