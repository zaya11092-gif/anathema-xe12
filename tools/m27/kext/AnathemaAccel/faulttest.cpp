// SPDX-License-Identifier: MIT
// Host test of what AnathemaAccel does when something below or above it fails:
//   clang++ -std=gnu++17 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread faulttest.cpp -o /path/faulttest && /path/faulttest
// run from this folder (it reads the Info.plists)
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include "copywindow.h"
#include "dpframe.h"

static std::string file(const char *path)
{
	std::string s;
	FILE *f = fopen(path, "r");
	assert(f);
	for (int c; (c = fgetc(f)) != EOF;)
		if (c != '\n' && c != '\t') s += (char)c;
	fclose(f);
	return s;
}

// xnu, IOCatalogue::terminateDrivers: only this key makes `kmutil unload` stop before the first service is terminated
static void unloadRefused()
{
	for (const char *p : {"Info.plist", "../AnathemaMetalNub/Info.plist"})
		assert(file(p).find("<key>OSBundleAllowUserTerminate</key><false/>") != std::string::npos);
}

static void failedInit()
{
	assert(!anaFamilyBool(0) && anaFamilyBool(1));
	assert(!anaFamilyBool(0xffffff8012345600));     // false, with an address left over in the register
}

// The family and the poll at the same time on one pipe; the family lets go of a frame's surface when it likes.
struct Surface {
	std::atomic<int> refs{1};
	int pixels = 7;
	void retain() { refs++; }
	void release() { if (!--refs) delete this; }
};
struct Env {
	std::mutex &m;
	std::atomic<int> &showing;
	bool may;
	int shown = 0;
	uint64_t submission = 0, arrival = 0;
	void lock() { m.lock(); }
	bool tryLock() { return m.try_lock(); }
	void unlock() { m.unlock(); }
	bool ready(Surface *s, uint64_t mark, uint64_t at)
	{
		submission = mark;
		arrival = at;
		return may && s->pixels == 7;
	}
	void show(Surface *s)
	{
		assert(!showing++);     // two at a time would release the mapping the other one copies into
		assert(s->pixels == 7);
		std::this_thread::yield();
		shown++;
		showing--;
	}
};
static void heldFrames()
{
	std::mutex m;
	std::atomic<int> showing{0};
	AnaHeld<Surface> h{};
	Env no{m, showing, false}, yes{m, showing, true};
	// held, and the family drops its transaction (mode change) before the poll comes
	Surface *s = new Surface;
	anaFrameComes(h, no, s, 7, 100);
	assert(!anaFrameTry(h, no) && !no.shown && no.submission == 7 && no.arrival == 100);
	// The same surface comes back with more work. The old submission and time must both be replaced.
	anaFrameComes(h, no, s, 9, 150);
	assert(s->refs == 2);
	s->release();
	assert(anaFrameTry(h, yes) && yes.shown == 1 && yes.submission == 9 && yes.arrival == 150);
	assert(anaFrameTry(h, yes) && yes.shown == 1);  // once
	// held, and the framebuffer goes: never shown
	s = new Surface;
	anaFrameComes(h, no, s, 7, 100);
	s->release();
	anaFrameDrop(h, no);
	assert(anaFrameTry(h, yes) && yes.shown == 1);
	// while one thread shows, the other must hear neither "shown" nor get at the frame
	s = new Surface;
	anaFrameComes(h, no, s, 7, 100);
	auto duringShow = [&] {
		std::lock_guard<std::mutex> lock(m);
		std::thread other([&] { assert(!anaFrameTry(h, yes)); });
		other.join();
	};
	duringShow();
	anaFrameDrop(h, no);
	duringShow();       // an immediate frame has no held surface while it is shown
	s->release();
	std::atomic<bool> end{false};
	std::thread poll([&] {
		Env e{m, showing, true};
		while (!end) anaFrameTry(h, e);
	});
	Env e{m, showing, true};
	for (int i = 0; i < 20000; i++) {
		Surface *f = new Surface;
		anaFrameComes(h, e, f, i % 4, i);
		if (i % 3) anaFrameTry(h, e);
		f->release();
		if (i % 16 == 0) anaFrameDrop(h, e);
	}
	end = true;
	poll.join();
	anaFrameDrop(h, e);
}

static void replacedFlip()
{
	AnaFlip flip{};
	assert(!flip.live());
	flip.sent(51, 100);
	flip.waiting();
	const uint64_t old = flip.ticket();
	assert(flip.live() == 51 && flip.since() == 100 && flip.didWait(old));
	// A reply to the old poll arrives after another frame was handed over.
	flip.sent(52, 100 + kAnaFlipMaxNs);
	assert(!flip.retire(old));
	assert(flip.live() == 52 && !flip.didWait(flip.ticket()));
	assert(!anaFlipOver(false, 101 + kAnaFlipMaxNs, flip.since()));
	// Another flip can even have the same provider number and timestamp.
	const uint64_t replaced = flip.ticket();
	flip.sent(52, 100 + kAnaFlipMaxNs);
	assert(!flip.retire(replaced) && flip.live() == 52);
	const uint64_t current = flip.ticket();
	// Only one of the two callers can retire it.
	std::atomic<int> finished{0};
	auto finish = [&] { if (flip.retire(current)) finished++; };
	std::thread poll(finish);
	finish();
	poll.join();
	assert(finished == 1 && !flip.live());
	flip.sent(0, 200 + kAnaFlipMaxNs);
	assert(!flip.live() && !flip.ticket());
}

static void frameNeverDone()
{
	const uint64_t at = 5000000000ull;
	assert(anaFlipOver(true, at, at) && !anaFlipOver(false, at, at) && !anaFlipOver(false, at - 1, at));
	uint64_t now = at;
	int polls = 0;
	while (!anaFlipOver(false, now, at) && polls < 100000) now += 500000, polls++;
	assert(polls == 2000);
}

static void sizes()
{
	// A 64-byte row can hold eight padded BGRX pixels or thirteen shorter pixels.
	assert(anaCopyFormat(0x42475258u, 8, 64) == kAnaCopyBGR8);  // BGRX
	assert(anaCopyFormat(0x42475241u, 8, 64) == kAnaCopyBGR8);  // BGRA
	assert(anaCopyFormat(0, 8, 64) == kAnaCopyBGR8);           // unnamed
	assert(anaCopyFormat(0x6c313072u, 8, 64) == kAnaCopyBGR10); // l10r
	assert(anaCopyFormat(0x77333072u, 8, 64) == kAnaCopyBGR10); // w30r
	assert(anaCopyFormat(0x52474241u, 13, 64) == kAnaCopySkip); // RGBA
	assert(anaCopyFormat(0x4c303136u, 13, 64) == kAnaCopySkip); // L016
	assert(anaCopyFormat(0, 17, 64) == kAnaCopySkip);
	assert(anaCopyFormat(0, 0x40000001, 4) == kAnaCopySkip);
	assert(anaCopyFormat(0, 0, 64) == kAnaCopySkip);
	assert(anaRowsInside(1080, 1920 * 4, 7680, 7680 * 1080) == 1080);
	// the mode is already 3840x2160, the memory still that of 1920x1080
	const uint64_t size = 7680 * 1080;
	const uint32_t rows = anaRowsInside(2160, 3840 * 4, 15360, size);
	assert(rows == 540 && (uint64_t)(rows - 1) * 15360 + 3840 * 4 <= size);
	assert(anaRowsInside(2160, 3840 * 4, 7680, size) == 0);         // rows longer than their distance
	assert(anaRowsInside(1, 4096, 4096, 4095) == 0 && anaRowsInside(5, 0, 0, 100) == 0);
	assert(anaSurfaceInside(0, 1920, 1080, 7680, size) && !anaSurfaceInside(4096, 1920, 1080, 7680, size));
	assert(!anaSurfaceInside(0, 1920, 1081, 7680, size) && !anaSurfaceInside(size + 1, 1, 1, 4, size));
	assert(!anaSurfaceInside(0, 0x40000001, 1, 4, size));   // width * 4 is 4 in 32 bits
	assert(!anaSurfaceInside(0, 0, 1, 4, size) && !anaSurfaceInside(0, 1, 0, 4, size));
	// A 6 x 5 screen with eight padding bytes per row. Sweep the mapping end through every byte.
	// A failed first mapping must leave even a partially visible previous picture alone.
	for (uint32_t mem = 0; mem <= 160; mem++) for (uint32_t px = 0; px <= 7; px++) for (uint32_t rows = 0; rows <= 6; rows++) {
		uint8_t b[200];
		memset(b, 7, sizeof b);
		anaBlackRest(b, 6, 5, 32, mem, px, rows);
		for (uint32_t i = 0; i < sizeof b; i++) {
			const uint32_t y = i / 32, x = i % 32;
			const bool screen = x < 24 && y < 5 && y * 32 + 24 <= mem, copied = x < px * 4 && y < rows;
			assert(b[i] == (px && rows && screen && !copied ? 0 : 7));
		}
	}
}

// A pipe that ends while its framebuffer, both timers and the family are busy: nothing reaches it afterwards.
struct Ending {
	bool events = true, vbl = true, poll = true, armed = true, frame = true, mapped = true;
	void busy()             // what may happen between two steps
	{
		if (events) armed = true;                       // an event: the family asks, the poll is started
		if (poll && armed && frame) assert(mapped);     // the poll copies the held frame
	}
	void eventsOff() { busy(); events = false; }
	void vblOff() { busy(); vbl = false; }
	void pollOff() { busy(); assert(!events); poll = false; }
	void frameOff() { busy(); assert(!poll); frame = false; }
	void unmap() { busy(); assert(!frame); mapped = false; busy(); }
};
static void pipeEnds()
{
	Ending e;
	anaPipeEnd(e);
	assert(!e.events && !e.vbl && !e.poll && !e.frame && !e.mapped);
}

static void acceleratorsComeAndGo()
{
	int one[20];
	int *list[8] = {};
	for (int &a : one) {
		assert(anaListAdd(list, &a) && anaListHas(list, &a));
		anaListRemove(list, &a);
		assert(!anaListHas(list, &a));          // never found again: its memory is another object's
	}
	for (int i = 0; i < 8; i++) assert(anaListAdd(list, &one[i]));
	assert(!anaListAdd(list, &one[8]));
	anaListRemove(list, &one[8]);                   // one that was never listed takes nobody out
	for (int i = 0; i < 8; i++) assert(anaListHas(list, &one[i]));
	assert(!anaListHas(list, (int *)nullptr));
}

static void noMemoryForStamps()
{
	int page = 0;
	assert(anaStampsReady(true, &page));
	assert(!anaStampsReady(true, nullptr) && !anaStampsReady(false, &page));
}

static void sixtyHz()
{
	assert(anaSixtyHzClass("IONDRVFramebuffer"));
	for (const char *other : {"AnathemaFB", "NVCleanFB", "IONDRVFramebufferX", "IONDRV", ""}) assert(!anaSixtyHzClass(other));
}

static void logs()
{
	int lines = 0;
	for (uint32_t n = 0; n < 1000000; n++) lines += anaLogNow(n);
	assert(lines == 64 + 13 && anaLogNow(0) && anaLogNow(63) && !anaLogNow(64) && anaLogNow(127));
}

int main()
{
	unloadRefused();
	failedInit();
	heldFrames();
	replacedFlip();
	frameNeverDone();
	sizes();
	pipeEnds();
	acceleratorsComeAndGo();
	noMemoryForStamps();
	sixtyHz();
	logs();
	puts("AnathemaAccel faults: ok");
}
