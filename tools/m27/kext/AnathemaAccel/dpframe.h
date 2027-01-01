// SPDX-License-Identifier: MIT
// The rules by which a display pipe shows its frames (AnathemaGA.cpp), apart from the kernel's calls. Header-only so the host
// test (faulttest.cpp) checks the code the kext runs.
#pragma once
#include <stdint.h>

// A bool the family returns in a register: only the low byte counts, the rest is whatever was there.
static inline bool anaFamilyBool(uintptr_t r) { return (r & 0xff) != 0; }

// A frame held back while the GPU still draws its surface. Two threads may want to show it: the family's and our poll's. The
// family drops the transaction it came with whenever it likes (a mode change, sleep, its watchdog), so what is held is the
// surface, with a reference, never the transaction; and one thread at a time shows anything on a pipe.
// A poll must see the surface, its last submission and its arrival time from the same frame, all under the lock.
//   Env: lock(), tryLock(), unlock(); show(surface); ready(surface, mark, at), whether it may be shown now
template <class Surface> struct AnaHeld {
	Surface *surface;
	uint64_t mark, at;
};
// a new frame: shown at once (mark zero), or held. One held before is not shown any more.
template <class Surface, class Env> static inline void anaFrameComes(AnaHeld<Surface> &h, Env &env, Surface *s, uint64_t mark, uint64_t at)
{
	env.lock();
	Surface *const old = h.surface;
	if (mark) {
		s->retain();
		h = {s, mark, at};
	} else {
		h = {};
		env.show(s);
	}
	env.unlock();
	if (old) old->release();
}
// true once nothing is held any more; false: ask again (it is not ready, or the other thread is showing it)
template <class Surface, class Env> static inline bool anaFrameTry(AnaHeld<Surface> &h, Env &env)
{
	// Even an empty slot may mean the other thread is still showing an immediate frame.
	if (!env.tryLock()) return false;
	Surface *const s = h.surface;
	const bool go = s && env.ready(s, h.mark, h.at);
	if (go) {
		env.show(s);
		h = {};
	}
	env.unlock();
	if (go) s->release();
	return go || !s;
}
// the pipe's framebuffer or the pipe itself goes: the held frame is not shown any more, and nobody is showing one afterwards
template <class Surface, class Env> static inline void anaFrameDrop(AnaHeld<Surface> &h, Env &env)
{
	env.lock();
	Surface *const s = h.surface;
	h = {};
	env.unlock();
	if (s) s->release();
}

// The framebuffer event, family and timer can observe or finish a flip from different threads.
// Publish a local number last. Even a reused framebuffer sequence with the same timestamp is a
// different flip. A delayed reply may retire only the flip it asked about. Wait counts are advisory.
struct AnaFlip {
	uint64_t issued, active, seq, at, waited;

	void sent(uint64_t id, uint64_t when)   // one writer under the show lock, or just the family
	{
		if (++issued == 0) ++issued;       // zero means no outstanding flip
		__atomic_store_n(&at, when, __ATOMIC_RELAXED);
		__atomic_store_n(&seq, id, __ATOMIC_RELAXED);
		__atomic_store_n(&active, id ? issued : 0, __ATOMIC_RELEASE);
	}
	uint64_t ticket() const { return __atomic_load_n(&active, __ATOMIC_ACQUIRE); }
	uint64_t sequence() const { return __atomic_load_n(&seq, __ATOMIC_RELAXED); }
	uint64_t live() const { return ticket() ? sequence() : 0; }
	uint64_t since() const { return __atomic_load_n(&at, __ATOMIC_RELAXED); }
	void waiting() { __atomic_store_n(&waited, ticket(), __ATOMIC_RELAXED); }
	bool didWait(uint64_t number) const { return __atomic_load_n(&waited, __ATOMIC_RELAXED) == number; }
	bool retire(uint64_t number)
	{
		return number && __atomic_compare_exchange_n(&active, &number, 0, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
	}
};

// A frame the framebuffer never says is shown: after this long it counts as shown, else our poll would ask 2000 times a second
// for ever. Our framebuffers give up by themselves before (500 ms). now may be a little older than at: another thread's clock.
static const uint64_t kAnaFlipMaxNs = 1000000000ull;
static inline bool anaFlipOver(bool done, uint64_t nowNs, uint64_t atNs)
{
	return done || (nowNs > atNs && nowNs - atNs >= kAnaFlipMaxNs);
}

// The end of a pipe: everything that could still call into it or write for it stops first, in an order in which nothing comes
// back (the framebuffer's event and the poll start each other), and only then its frame and its mapping go.
template <class Env> static inline void anaPipeEnd(Env &env)
{
	env.eventsOff();        // the framebuffer calls no more, and is not calling now
	env.vblOff();           // the accelerator's timer signals this pipe no more
	env.pollOff();          // our own timer is gone, and is not running now
	env.frameOff();         // no frame is held
	env.unmap();
}

// The list of accelerators, looked up without a lock: a slot holds one from its start until it is freed.
template <class T, unsigned N> static inline bool anaListAdd(T *(&list)[N], T *one)
{
	for (T *&slot : list)
		if (__sync_bool_compare_and_swap(&slot, (T *)nullptr, one)) return true;
	return false;
}
template <class T, unsigned N> static inline void anaListRemove(T *(&list)[N], T *one)
{
	for (T *&slot : list) __sync_bool_compare_and_swap(&slot, one, (T *)nullptr);
}
template <class T, unsigned N> static inline bool anaListHas(T *const (&list)[N], const T *one)
{
	for (T *const &slot : list)
		if (one && slot == one) return true;
	return false;
}

// The event machine may start only with its stamps' memory: without it the family would wait on stamps nobody can write.
static inline bool anaStampsReady(bool familyOk, const void *page) { return familyOk && page; }

// The 60 Hz answer's copied table is IONDRVFramebuffer's own. Another class has a table of another length and other functions
// in it, and there is one copy for all: it is never read for, or put on, an object of another class.
static inline bool anaSixtyHzClass(const char *name)
{
	const char *want = "IONDRVFramebuffer";
	while (*want && *name == *want) name++, want++;
	return *name == *want;
}

// Log lines a program or a changing surface can bring on as often as it likes: the first 64, then the 128th, 256th, ...
static inline bool anaLogNow(uint32_t n) { return n < 64 || !((n + 1) & n); }
