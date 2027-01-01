// host test of colour_screen.cpp with real threads: the kernel's text console paints without a pause, holding a spin lock,
// WindowServer draws, and a colour table comes and goes. Without consoleAside() the console meets a missing page (macOS: page
// fault in vc_paint_char, panics without end, the PC never switches off). At the end nothing that was drawn is missing.
// What it does not cover: the family giving the console its mapping back in the very moment of an exchange.
#include "colour_kit.h"
#include "colour_screen.cpp"

#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); fflush(stdout); _exit(1); } } while (0)
static const uint32_t W = 96, H = 128, S = 128 * 4, kText = 96;       // the console paints the rows from kText on, WindowServer those above
static std::atomic<bool> quit{false};
static std::atomic<unsigned> painted{0}, turn{1}, drawn{0};
static uint32_t want[kText][W];

// as vc_paint_char: takes the lock, reads the address once, paints; now and then a slow one
static void console()
{
	for (uint32_t n = 1; !quit; n++) {
		kit::begun = kit::real();
		kit::spin = true;
		const uint64_t base = kit::console;
		if (n % 64 == 0) usleep(1000);
		for (uint32_t y = 0; y < 16; y++) for (uint32_t x = 0; x < 8; x++) ((volatile uint32_t *)(base + (kText + n / 12 % 2 * 16 + y) * S))[n % 12 * 8 + x] = n;
		kit::spin = false;
		kit::begun = 0;
		painted++;
		if (n % 16 == 0) usleep(20);
	}
}

// Every pixel once in each turn, so that a drawing that was lost stays visible. (0, 0) is left out: onCard() tries it.
static void server(IOMemoryMap *m)
{
	uint32_t seed = 1;
	for (unsigned t = 0; !quit;) {
		if (t == turn) { drawn = t; usleep(50); continue; }
		t = turn;
		for (uint32_t i = 1; i < kText * W && !quit; i++) {
			const uint32_t p = i * 5 % (kText * W), y = p / W, x = p % W;       // 5: a stranger to 96 x 96
			if (!p) continue;
			seed = seed * 1664525 + 1013904223;
			want[y][x] = seed >> 8;
			((volatile uint32_t *)(m->at + y * S))[x] = seed >> 8;
			if (i % 64 == 0) usleep(1);
		}
	}
}

int main(int argc, char **argv)
{
	const unsigned times = argc > 1 ? (unsigned)atoi(argv[1]) : 100;
	alarm(300);
	kit::faults();
	cardMem() = std::make_shared<kit::File>(S * H);
	auto *owner = new IOService;
	auto *c = AnathemaFBColourScreen::make(owner, "test");
	CHECK(c);
	IODeviceMemory *ap = c->aperture(IODeviceMemory::withRange(IOMemoryDescriptor::kCard, S * H), S * H, W, H, S);
	IOMemoryMap *family = ap->createMappingInTask(kernel_task, 0, 0);         // the kernel's own, for the console and the cursor
	kit::task = 1;
	IODeviceMemory *video = c->vram(IODeviceMemory::withRange(IOMemoryDescriptor::kCard, S * H));
	kit::task = kernel_task;
	IOMemoryMap *ws = video->createMappingInTask(1, 0, 0), *card = IODeviceMemory::withRange(IOMemoryDescriptor::kCard, S * H)->createMappingInTask(kernel_task, 0, kIOMapUnique);
	CHECK(family && ws && card && family != ws);
	auto opens = [&] { for (uint64_t i = 0; i < S * H; i += 4096) (void)*(volatile uint8_t *)(family->at + i); kit::console = family->getAddress(); };
	opens();
	std::thread a(console), b(server, ws);
	auto wait = [&](auto done) { const uint64_t t0 = kit::real(); while (!done()) { if (kit::real() - t0 > 30000000000ull * kit::kFaster) return false; usleep(50); } return true; };
	auto table = [&](bool invert) { uint16_t t[768]; for (int i = 0; i < 768; i++) t[i] = (uint16_t)(invert ? 65535 - i % 256 * 257 : i % 256 * 257); c->setTable(3, 256, 16, t); };
	auto same = [&](uint32_t with) {
		for (uint32_t y = 0; y < kText; y++) for (uint32_t x = y ? 0 : 1; x < W; x++)
			if (((((volatile uint32_t *)(card->at + y * S))[x] ^ want[y][x]) & 0xffffff) != with) return false;
		return true;
	};
	for (unsigned n = 0; n < times; n++) {
		for (int on = 1; on >= 0; on--) {
			turn++;
			table(on);
			CHECK(wait([&] { return owner->shown == (on == 1); }));
			CHECK(wait([&] { return drawn == turn; }));
			CHECK(wait([&] { return same(on ? 0xffffff : 0); }));      // all of it is on the card, through the table or plain
			// WindowServer opens the screen: the family gives the console its own mapping back, and the console paints there at once
			if (n % 3 == (unsigned)on) { const unsigned p = painted; kit::console = family->getAddress(); CHECK(wait([&] { return painted > p + 200; })); }
		}
	}
	quit = true;
	a.join(); b.join();
	c->stop();
	printf("colour_threads: ok, %u exchanges, %u characters painted meanwhile, the console sent aside %u times\n", times * 2, painted.load(), kit::moved.load());
	CHECK(painted > times * 200);
	fflush(stdout);
	_exit(0);                    // the console's mapping is left behind on purpose
}
