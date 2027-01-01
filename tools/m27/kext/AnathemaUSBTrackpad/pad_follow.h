/* Fingers that the pad doesn't number: each one is the nearest of the last frame, nearest pairs first; one that is nowhere near
 * any is new and gets the lowest free number. No kernel dependencies: test.cpp. */
#pragma once
#include "pad_types.h"

struct PadFollow {
    enum { kFar = 1200 };               // 12 mm between two reports (8 to 10 ms) is faster than a hand
    unsigned count;
    struct { uint32_t id; int32_t x, y; } last[PadFrame::kMost];

    void forget() { count = 0; }
    void take(const PadAbout &a, PadFrame *f) {
        const unsigned n = f->count < PadFrame::kMost ? f->count : (unsigned)PadFrame::kMost;
        const int64_t w = (int64_t)a.maxX - a.minX, h = (int64_t)a.maxY - a.minY;
        uint32_t used = 0, known = 0, taken = 0;
        while (w > 0 && h > 0) {
            int64_t best = (int64_t)kFar * kFar + 1;
            unsigned bi = 0, bk = 0;
            for (unsigned i = 0; i < n; i++)
                for (unsigned k = 0; k < count && !(known >> i & 1); k++) {
                    if (used >> k & 1) continue;
                    const int64_t dx = away((int64_t)f->finger[i].x - last[k].x, a.width, w);
                    const int64_t dy = away((int64_t)f->finger[i].y - last[k].y, a.height, h);
                    const int64_t d = dx * dx + dy * dy;
                    if (d < best) { best = d; bi = i; bk = k; }
                }
            if (best > (int64_t)kFar * kFar) break;
            f->finger[bi].id = last[bk].id;
            used |= 1u << bk;
            known |= 1u << bi;
            taken |= 1u << last[bk].id;
        }
        for (unsigned i = 0; i < n; i++) {
            if (known >> i & 1) continue;
            uint32_t id = 0;
            while (taken >> id & 1) id++;
            taken |= 1u << id;
            f->finger[i].id = id;
        }
        count = n;
        for (unsigned i = 0; i < n; i++) last[i] = {f->finger[i].id, f->finger[i].x, f->finger[i].y};
    }
private:
    // 0.01 mm, and nothing that could overflow when squared
    static int64_t away(int64_t d, uint32_t size, int64_t range) {
        const int64_t v = d * (int64_t)size / range;
        return v > 1000000 ? 1000000 : v < -1000000 ? -1000000 : v;
    }
};
