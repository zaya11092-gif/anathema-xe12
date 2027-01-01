// SPDX-License-Identifier: MIT
// The part of a frame the display pipe maps at a time (AnathemaGA.cpp, dp_show). Header-only so the host test (test.cpp)
// checks the code the kext runs.
#pragma once
#include <stdint.h>
#include <string.h>

// at: offset of the next row in the surface's memory (size bytes); line: bytes of a row that are copied; bpr: from one row
// to the next; left: rows still to copy. Returns how many rows the window covers, 0 when the next row does not lie inside
// the memory; *start (on a page) and *len: what to map, at most max bytes unless one row alone needs more.
static inline uint32_t anaCopyWindow(uint64_t at, uint64_t line, uint64_t bpr, uint32_t left, uint64_t size, uint64_t max,
                                     uint64_t *start, uint64_t *len)
{
	*start = at & ~4095ull;
	*len = 0;
	if (!left || !line || line > bpr || at > size || line > size - at) return 0;
	const uint64_t inMem = (size - at - line) / bpr + 1, head = at - *start;
	const uint64_t inMax = max > head + line ? (max - head - line) / bpr + 1 : 1;
	uint64_t n = left;
	if (n > inMem) n = inMem;
	if (n > inMax) n = inMax;
	*len = head + (n - 1) * bpr + line;
	return (uint32_t)n;
}

// CPU fallback after show() declines. Row padding prevents identifying the
// pixel format by dividing the stride by the width.
enum AnaCopyFormat { kAnaCopySkip, kAnaCopyBGR8, kAnaCopyBGR10 };
static inline AnaCopyFormat anaCopyFormat(uint32_t fmt, uint32_t w, uint32_t bpr)
{
	if (!w || (uint64_t)w * 4 > bpr) return kAnaCopySkip;
	if (!fmt || fmt == 0x42475241u || fmt == 0x42475258u) return kAnaCopyBGR8; // unnamed, BGRA, BGRX
	if (fmt == 0x6c313072u || fmt == 0x77333072u) return kAnaCopyBGR10;         // l10r, w30r
	return kAnaCopySkip;
}

// How many of a screen's rows (line bytes used, rowBytes from one to the next) lie in a mapping of size bytes. The framebuffer
// says the mode and the memory in two answers, and a mode change may come in between: what lies outside is never written.
static inline uint32_t anaRowsInside(uint32_t rows, uint64_t line, uint64_t rowBytes, uint64_t size)
{
	if (!line || line > rowBytes || size < line) return 0;
	const uint64_t n = (size - line) / rowBytes + 1;
	return n < rows ? (uint32_t)n : rows;
}
// whether a surface of h rows of w 32-bit pixels, bpr bytes apart, starting at off, lies in its memory of size bytes
static inline bool anaSurfaceInside(uint64_t off, uint32_t w, uint32_t h, uint32_t bpr, uint64_t size)
{
	const uint64_t line = (uint64_t)w * 4;
	return w && h && line <= bpr && off <= size && (uint64_t)bpr * (h - 1) + line <= size - off;
}

// A partial frame starts at the top left. Blacken only the uncovered pixels after the last source read.
// Leave row padding and any incomplete destination row alone. No rows copied means keep the old picture.
static inline void anaBlackRest(uint8_t *base, uint32_t width, uint32_t height, uint64_t rowBytes, uint64_t size, uint32_t px, uint32_t rows)
{
	if (!rows || !px || (px >= width && rows >= height)) return;
	const uint64_t line = (uint64_t)width * 4;
	const uint32_t all = anaRowsInside(height, line, rowBytes, size);
	const uint64_t copied = (uint64_t)px * 4;
	if (copied < line)
		for (uint32_t y = 0; y < rows && y < all; y++)
			memset(base + y * rowBytes + copied, 0, line - copied);
	for (uint32_t y = rows; y < all; y++)
		memset(base + y * rowBytes, 0, line);
}
