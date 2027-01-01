/* Copyright (c) 2026 Anathema contributors. SPDX-License-Identifier: MIT
 *
 * The built-in USB trackpad 05ac:0291 (MacBookAir7,2): what its reports mean. Own work, written only from the clean-room
 * description trackpad-cleanroom/spec/01-trackpad-05ac-0291.md, version 1; the numbers in brackets are its sections.
 * The interface and its rules are in pad_types.h. No kernel dependencies, no state.
 *
 * A report [4]: 36 bytes of header, 28 bytes for each finger, 2 bytes more. All numbers are little-endian. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "pad_types.h"

namespace padformat {
enum : size_t { kHeader = 36, kBlock = 28, kTail = 2, kEmpty = kHeader + kTail };
enum : size_t { kReportId = 0, kClock = 12, kBlockBytes = 20, kBlocks = 22, kButton = 23 };              // in the report
enum : size_t { kIdentity = 0, kState = 1, kX = 4, kY = 6, kTouchLong = 18, kTouchShort = 20 };          // in a block
enum : uint8_t { kMouseReport = 2, kGone = 0, kNear = 2, kLifted = 7 };     // 1 and kNear: before it lands (3)
// The longest report is 486 bytes. The read has to be a multiple of the 64-byte packets, or a longer transfer overflows [4.1].
enum : uint16_t { kRead = 512 };
// The pad's y grows away from the user; the sum of both ends minus y turns it round and keeps the range [5].
enum : int32_t { kMinX = -4620, kMaxX = 5140, kMinY = -150, kMaxY = 6600 };
enum : uint32_t { kWidth = 10500, kHeight = 7500 };

static_assert(kEmpty + (size_t)PadFrame::kMost * kBlock <= kRead && kRead % 64 == 0, "the longest report fits the read");

static inline uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline int32_t s16(const uint8_t *p) { int32_t v = u16(p); return v < 0x8000 ? v : v - 0x10000; }
static inline uint32_t u32(const uint8_t *p) { return u16(p) | (uint32_t)u16(p + 2) << 16; }
static inline int32_t clamp(int32_t v, int32_t low, int32_t high) { return v < low ? low : v > high ? high : v; }

// Touch sizes are half axes [5]. That their unit is that of the places is an assumption: the description names none.
static inline uint16_t axis(uint16_t half) {
    uint32_t v = 2u * half * kWidth / (uint32_t)(kMaxX - kMinX);
    return v > 0xffff ? 0xffff : (uint16_t)v;
}

// The pad goes on listing a finger for a few reports after it has left. Its touch is 0 then, but not always in state 7 [4.4].
static inline bool touches(const uint8_t *block) {
    return u16(block + kTouchLong) != 0 && block[kState] != kLifted && block[kState] != kGone;
}
}

static inline bool pad_takes(uint16_t vendor, uint16_t product, const PadInterface &i, PadAbout *about) {
    using namespace padformat;
    if (vendor != 0x05ac || product != 0x0291) return false;
    if (i.number != 2 || i.cls != 3 || i.subclass != 1 || i.protocol != 2) return false;                  // 1 is the keyboard [2]
    PadAbout a = {};
    a.vendor = vendor; a.product = product; a.interface = i.number; a.longest = kRead;
    a.minX = kMinX; a.maxX = kMaxX; a.minY = kMinY; a.maxY = kMaxY;
    a.width = kWidth; a.height = kHeight;
    a.numbered = true; a.timed = true;
    *about = a;
    return true;
}

// This pad always reports fingers, and answers the request that switches older ones with a STALL [3]: nothing to send.
static inline PadStep pad_mode(const PadAbout &, bool, unsigned, const uint8_t *, size_t, PadRequest *) { return kPadDone; }

static inline bool pad_decode(const PadAbout &, const uint8_t *report, size_t n, PadFrame *f) {
    using namespace padformat;
    if (n < kEmpty || (n - kEmpty) % kBlock) return false;
    const size_t blocks = (n - kEmpty) / kBlock;
    if (blocks > PadFrame::kMost || report[kReportId] != kMouseReport) return false;
    if (report[kBlocks] != blocks || u16(report + kBlockBytes) != blocks * kBlock) return false;

    PadFrame out = {};
    out.button = report[kButton] != 0;
    out.time = (uint16_t)(u32(report + kClock) * 10u);                                                    // ms to 100 us
    for (size_t b = 0; b < blocks; b++) {
        const uint8_t *p = report + kHeader + b * kBlock;
        if (!touches(p)) continue;
        // PadFrame.id has to name one finger: two that touch under one identity are no sensible report.
        for (unsigned k = 0; k < out.count; k++) if (out.finger[k].id == p[kIdentity]) return false;
        PadFrame::Finger &to = out.finger[out.count++];
        to.id = p[kIdentity];
        to.x = clamp(s16(p + kX), kMinX, kMaxX);
        to.y = clamp(kMinY + kMaxY - s16(p + kY), kMinY, kMaxY);
        // On a real pad (2026-12-29) 3 of 9 touches began so, with a touch of 26 to 88 where one that landed has 150 to 400, and one
        // of the three left again without ever landing.
        to.near = p[kState] <= kNear;
        // The "short" axis is often the larger one [4.3].
        const uint16_t l = axis(u16(p + kTouchLong)), s = axis(u16(p + kTouchShort));
        to.major = l > s ? l : s;
        to.minor = l > s ? s : l;
        // pressure stays 0 and palm false: this pad measures no pressure and marks no palms.
    }
    *f = out;
    return true;
}
