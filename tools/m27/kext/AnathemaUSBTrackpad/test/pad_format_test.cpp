/* Copyright (c) 2026 Anathema contributors. SPDX-License-Identifier: MIT
 *
 * Host test of pad_format.h: the ten examples of the clean-room description, every length, lying headers, extreme values, and
 * random reports. Every report lies in a heap block of exactly its length, so that the address sanitizer sees a read behind it.
 *   c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all pad_format_test.cpp -o t && ./t [reports] [seed] */
#ifndef PAD_FORMAT
#define PAD_FORMAT "../pad_format.h"
#endif
#include PAD_FORMAT
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <memory>
#include <vector>

typedef std::vector<uint8_t> Bytes;
static unsigned long checks, failures;
static bool check(bool ok, const char *what, int line) {
    checks++;
    if (!ok && failures++ < 20) printf("FAIL line %d: %s\n", line, what);
    return ok;
}
#define CHECK(x) check((x), #x, __LINE__)

static PadAbout about;
enum { kLongestTested = 600 };
static std::unique_ptr<uint8_t[]> exact[kLongestTested + 1];

// Decodes. A refused report must leave every byte of the frame as it was.
static bool decode(const Bytes &b, PadFrame *f) {
    uint8_t *p = exact[b.size()].get();
    if (!b.empty()) memcpy(p, b.data(), b.size());
    static PadFrame untouched;
    memset((void *)&untouched, 0xa5, sizeof untouched);
    memcpy((void *)f, &untouched, sizeof *f);
    bool ok = pad_decode(about, p, b.size(), f);
    if (!ok) CHECK(!memcmp(f, &untouched, sizeof *f));
    return ok;
}
static bool refused(const Bytes &b) { PadFrame f; return !decode(b, &f); }

struct Finger { unsigned id; int x, y; unsigned major, minor; };
static void expect(int line, const Bytes &b, bool button, unsigned time, const std::vector<Finger> &want) {
    PadFrame f;
    if (!check(decode(b, &f), "a good report is taken", line)) return;
    check(f.button == button, "button", line);
    check(f.time == time, "time", line);
    if (!check(f.count == want.size(), "count", line)) return;
    for (unsigned i = 0; i < f.count; i++) {
        const PadFrame::Finger &g = f.finger[i];
        check(g.id == want[i].id, "id", line);
        check(g.x == want[i].x, "x", line);
        check(g.y == want[i].y, "y", line);
        check(g.major == want[i].major, "major", line);
        check(g.minor == want[i].minor, "minor", line);
        check(g.pressure == 0 && !g.palm, "no pressure, no palm", line);
    }
}
#define EXPECT(...) expect(__LINE__, __VA_ARGS__)

// Builds reports. Fields the decoder must not care about get noise.
static uint64_t seed = 1;
static uint32_t rnd() { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 16); }
static void put16(Bytes &b, size_t at, unsigned v) { b[at] = (uint8_t)v; b[at + 1] = (uint8_t)(v >> 8); }
static Bytes header(unsigned blocks, unsigned button = 0, uint32_t clock = 0) {
    Bytes b(38 + 28 * blocks);
    for (uint8_t &c : b) c = (uint8_t)rnd();
    b[0] = 2;
    put16(b, 12, clock & 0xffff); put16(b, 14, clock >> 16);
    put16(b, 20, 28 * blocks); b[22] = (uint8_t)blocks; b[23] = (uint8_t)button;
    return b;
}
static void block(Bytes &b, unsigned i, unsigned id, unsigned state, int x, int y, unsigned l, unsigned s) {
    size_t at = 36 + 28 * i;
    b[at] = (uint8_t)id; b[at + 1] = (uint8_t)state;
    put16(b, at + 4, (unsigned)x); put16(b, at + 6, (unsigned)y); put16(b, at + 18, l); put16(b, at + 20, s);
}

static const Bytes example[10] = {
  { 0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x74,0x20,0x1c,0x03,0x10,0x27,0x00,0x00,
    0x00,0x01,0x07,0x97,0x1c,0x00,0x01,0x00,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x05,0x04,0x02,0x01,0x04,0x01,0x99,0x0c,0x00,0x00,0x00,0x00,
    0x84,0x03,0x52,0x03,0x00,0x40,0x96,0x00,0xc8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00 },
  { 0x02,0x00,0x02,0xfe,0x00,0x00,0x00,0x00,0x74,0x21,0x1c,0x03,0x18,0x27,0x00,0x00,
    0x00,0x01,0x07,0x97,0x1c,0x00,0x01,0x00,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x05,0x04,0x02,0x01,0x2c,0x01,0xb7,0x0c,0x90,0x01,0x2c,0x01,
    0x84,0x03,0x52,0x03,0x00,0x40,0x96,0x00,0xc8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00 },
  { 0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x74,0x22,0x1c,0x03,0x20,0x27,0x00,0x00,
    0x00,0x01,0x07,0x97,0x1c,0x00,0x01,0x00,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x05,0x07,0x02,0x01,0x2c,0x01,0xb7,0x0c,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00 },
  { 0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x74,0x80,0x1c,0x03,0x20,0x4e,0x00,0x00,
    0x00,0x01,0x07,0x97,0x38,0x00,0x02,0x00,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x03,0x04,0x02,0x01,0x18,0xfc,0xb8,0x0b,0x00,0x00,0x0c,0xfe,
    0x84,0x03,0x52,0x03,0x00,0x40,0x96,0x00,0xc8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x04,0x04,0x03,0x01,0x84,0x03,0x1c,0x0c,0x00,0x00,0x0c,0xfe,0x84,0x03,0x52,0x03,
    0x00,0x40,0x96,0x00,0xc8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00 },
  { 0x02,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x74,0x05,0x1c,0x03,0x30,0x75,0x00,0x00,
    0x00,0x01,0x07,0x97,0x1c,0x00,0x01,0x01,0x10,0x00,0x10,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x01,0x04,0x02,0x01,0x54,0xf2,0x90,0x01,0x00,0x00,0x00,0x00,
    0x84,0x03,0x52,0x03,0x00,0x40,0xe6,0x00,0x18,0x01,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00 },
  { 0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x74,0xfe,0x1c,0x03,0x40,0x9c,0x00,0x00,
    0x00,0x01,0x07,0x97,0x54,0x00,0x03,0x00,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x06,0x04,0x02,0x01,0x30,0xf8,0xac,0x0d,0x7c,0xfc,0x0a,0x00,
    0x84,0x03,0x52,0x03,0x00,0x40,0x96,0x00,0xc8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x07,0x04,0x03,0x01,0x00,0x00,0xd8,0x0e,0x7c,0xfc,0x00,0x00,0x84,0x03,0x52,0x03,
    0x00,0x40,0x96,0x00,0xc8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x08,0x03,0x04,0x01,
    0xd0,0x07,0x48,0x0d,0x90,0xfc,0xec,0xff,0xbc,0x02,0x58,0x02,0x00,0x40,0x28,0x00,
    0x3c,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00 },
  { 0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x74,0x10,0x1c,0x03,0x50,0xc3,0x00,0x00,
    0x00,0x01,0x07,0x97,0x1c,0x00,0x01,0x00,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x02,0x04,0x02,0x01,0x34,0xef,0xdc,0x05,0x00,0x00,0x00,0x00,
    0xfc,0x08,0xdc,0x05,0x00,0x50,0x84,0x03,0x78,0x05,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00 },
  { 0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x74,0xe4,0x1c,0x03,0x40,0x51,0x00,0x00,
    0x00,0x01,0x07,0x97,0x38,0x00,0x02,0x00,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x03,0x07,0x02,0x01,0x18,0xfc,0xd0,0x07,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x04,0x04,0x03,0x01,0x84,0x03,0x34,0x08,0x00,0x00,0xec,0xff,0x84,0x03,0x52,0x03,
    0x00,0x40,0x96,0x00,0xc8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00 },
  { 0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x74,0x33,0x1c,0x03,0x60,0xea,0x00,0x00,
    0x00,0x01,0x07,0x97,0x1c,0x00,0x01,0x00,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x09,0x04,0x02,0x01,0xf4,0xed,0x6a,0xff,0x00,0x00,0x00,0x00,
    0x84,0x03,0x52,0x03,0x00,0x40,0x96,0x00,0xc8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00 },
  { 0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x74,0x80,0x1c,0x03,0x20,0x4e,0x00,0x00,
    0x00,0x01,0x07,0x97,0x38,0x00,0x02,0x00,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x03,0x04,0x02,0x01,0x18,0xfc,0xb8,0x0b,0x00,0x00,0x0c,0xfe,
    0x84,0x03,0x52,0x03,0x00,0x40,0x96,0x00,0xc8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x04,0x04,0x03,0x01,0x84,0x03,0x1c,0x0c,0x00,0x00,0x0c,0xfe,0x84,0x03,0x52,0x03 },
};

static void device() {
    PadAbout a, before;
    memset((void *)&before, 0x5a, sizeof before); memcpy((void *)&a, &before, sizeof a);
    const PadInterface pad = {2, 3, 1, 2};
    CHECK(!pad_takes(0x05ac, 0x0290, pad, &a) && !pad_takes(0x05ac, 0x0292, pad, &a) && !pad_takes(0x05ad, 0x0291, pad, &a));
    CHECK(!pad_takes(0x05ac, 0x0291, {0, 3, 0, 0}, &a));    // management
    CHECK(!pad_takes(0x05ac, 0x0291, {1, 3, 1, 1}, &a));    // keyboard
    CHECK(!pad_takes(0x05ac, 0x0291, {1, 3, 1, 2}, &a) && !pad_takes(0x05ac, 0x0291, {2, 3, 1, 1}, &a));
    CHECK(!pad_takes(0x05ac, 0x0291, {2, 255, 1, 2}, &a) && !pad_takes(0x05ac, 0x0291, {2, 3, 0, 2}, &a));
    CHECK(!memcmp(&a, &before, sizeof a));
    CHECK(pad_takes(0x05ac, 0x0291, pad, &about));
    CHECK(about.vendor == 0x05ac && about.product == 0x0291 && about.interface == 2);
    CHECK(about.longest >= 512 && about.longest % 64 == 0);
    CHECK(about.minX == -4620 && about.maxX == 5140 && about.minY == -150 && about.maxY == 6600);
    CHECK(about.width == 10500 && about.height == 7500 && about.numbered && about.timed);

    PadRequest r, asked;
    memset(&asked, 0x5a, sizeof asked); memcpy(&r, &asked, sizeof r);
    for (unsigned step = 0; step < 3; step++)
        CHECK(pad_mode(about, true, step, nullptr, 0, &r) == kPadDone && pad_mode(about, false, step, nullptr, 0, &r) == kPadDone);
    CHECK(!memcmp(&r, &asked, sizeof r));
}

// Times: the clock in ms times 10, modulo 65536. Sizes: twice the touch, in 0.01 mm (10500 for 9760 units), the longer first.
static void examples() {
    EXPECT(example[0], false, 34464, {{5, 260, 3225, 430, 322}});
    EXPECT(example[1], false, 34544, {{5, 300, 3195, 430, 322}});
    EXPECT(example[2], false, 34624, {});
    EXPECT(example[3], false, 3392, {{3, -1000, 3450, 430, 322}, {4, 900, 3350, 430, 322}});
    EXPECT(example[4], true, 37856, {{1, -3500, 6050, 602, 494}});
    EXPECT(example[5], false, 6784, {{6, -2000, 2950, 430, 322}, {7, 0, 2650, 430, 322}, {8, 2000, 3050, 129, 86}});
    EXPECT(example[6], false, 41248, {{2, -4300, 4950, 3012, 1936}});
    EXPECT(example[7], false, 11392, {{4, 900, 4350, 430, 322}});
    EXPECT(example[8], false, 10176, {{9, -4620, 6600, 430, 322}});
    CHECK(example[9].size() == 80 && refused(example[9]));
}

static void lengths() {
    unsigned taken = 0;
    for (size_t n = 0; n <= kLongestTested; n++) {
        // The header tells the truth as far as a length can: only the length itself is wrong.
        unsigned blocks = n < 38 ? 0 : (unsigned)(n - 38) / 28;
        Bytes b = header(blocks);
        for (unsigned i = 0; i < blocks; i++) block(b, i, i + 1, 4, 0, 0, 100, 100);
        b.resize(n);
        bool fits = n >= 38 && (n - 38) % 28 == 0 && blocks <= 16;
        PadFrame f;
        bool ok = decode(b, &f);
        CHECK(ok == fits);
        if (ok) { taken++; CHECK(f.count == blocks); }
        // The same with the exact byte count in the header, for lengths that are no whole number of blocks.
        if (n >= 38 && !fits) { put16(b, 20, (unsigned)n - 38); CHECK(refused(b)); }
    }
    CHECK(taken == 17);
    // Examples cut off at every place.
    for (const Bytes &e : example) for (size_t n = 0; n < e.size(); n++) CHECK(refused(Bytes(e.begin(), e.begin() + (long)n)));
}

static void lies() {
    for (unsigned blocks = 0; blocks <= 17; blocks++) {
        Bytes good = header(blocks);
        for (unsigned i = 0; i < blocks; i++) block(good, i, i, 4, 0, 0, 100, 100);
        CHECK(refused(good) == (blocks > 16));
        for (unsigned v = 0; v < 256; v++) {
            Bytes b = good; b[22] = (uint8_t)v; if (v != blocks) CHECK(refused(b));
            b = good; b[0] = (uint8_t)v; if (v != 2) CHECK(refused(b));
        }
        for (unsigned v = 0; v < 65536; v += v < 600 ? 1 : 97) { Bytes b = good; put16(b, 20, v); if (v != 28 * blocks) CHECK(refused(b)); }
        Bytes b = good; put16(b, 20, 28 * blocks + 256); CHECK(refused(b));        // only the high byte lies
        b = good; b[22] = (uint8_t)(blocks + 1); put16(b, 20, 28 * (blocks + 1)); CHECK(refused(b));   // both agree on a wrong count
        if (blocks) { b = good; b[22] = (uint8_t)(blocks - 1); put16(b, 20, 28 * (blocks - 1)); CHECK(refused(b)); }
    }
}

static void values() {
    // No finger, with and without the button; byte 23 counts, whatever its value.
    EXPECT(header(0), false, 0, {});
    for (unsigned v = 1; v < 256; v++) EXPECT(header(0, v), true, 0, {});
    Bytes b = header(0); b[1] = 1; EXPECT(b, false, 0, {});
    // The clock, round its ends.
    EXPECT(header(0, 0, 6553), false, 65530, {});
    EXPECT(header(0, 0, 6554), false, 4, {});
    EXPECT(header(0, 0, 0xffffffff), false, 65526, {});
    EXPECT(header(0, 0, 0x00010000), false, 0, {});
    EXPECT(header(0, 0, 0x01000001), false, 10, {});
    // Sixteen fingers, in the order of the report, the last block whole.
    b = header(16, 1, 1);
    std::vector<Finger> want;
    for (unsigned i = 0; i < 16; i++) {
        block(b, i, 255 - i, 4, (int)i * 100 - 700, (int)i * 200, 976, 488);
        want.push_back({255 - i, (int)i * 100 - 700, 6450 - (int)i * 200, 2100, 1050});
    }
    EXPECT(b, true, 10, want);
    // Places: the ends, one beyond, and the ends of the number.
    struct { int x, y, outX, outY; } place[] = {
        {5140, 6600, 5140, -150}, {5141, 6601, 5140, -150}, {5139, 6599, 5139, -149}, {-4620, -150, -4620, 6600}, {-4621, -151, -4620, 6600},
        {-4619, -149, -4619, 6599}, {32767, 32767, 5140, -150}, {-32768, -32768, -4620, 6600}, {-1, -1, -1, 6451}, {0, 0, 0, 6450}, {256, 255, 256, 6195}};
    for (auto &p : place) { b = header(1); block(b, 0, 1, 4, p.x, p.y, 1, 1); EXPECT(b, false, 0, {{1, p.outX, p.outY, 2, 2}}); }
    // Sizes: longer first, one known only, too large for the frame.
    struct { unsigned l, s, major, minor; } size[] = {
        {488, 976, 2100, 1050}, {976, 488, 2100, 1050}, {1, 0, 2, 0}, {256, 1, 550, 2}, {30458, 30459, 65535, 65534}, {65535, 65535, 65535, 65535}};
    for (auto &z : size) { b = header(1); block(b, 0, 1, 4, 0, 0, z.l, z.s); EXPECT(b, false, 0, {{1, 0, 6450, z.major, z.minor}}); }
    // States: 0 and 7 have left, even with a touch; without a touch no state is a finger.
    for (unsigned state = 0; state < 256; state++) {
        b = header(1); block(b, 0, 1, state, 0, 0, 53, 53);
        PadFrame f;
        CHECK(decode(b, &f) && f.count == (state != 0 && state != 7) && (!f.count || f.finger[0].near == (state == 1 || state == 2)));
        block(b, 0, 1, state, 0, 0, 0, 53);
        CHECK(decode(b, &f) && f.count == 0);
    }
    // One identity twice: fine if one of the two has left, else no sensible report.
    b = header(2);
    block(b, 0, 5, 7, 0, 0, 0, 0); block(b, 1, 5, 3, 0, 0, 10, 10); EXPECT(b, false, 0, {{5, 0, 6450, 21, 21}});
    block(b, 0, 5, 4, 0, 0, 10, 10); CHECK(refused(b));
    block(b, 1, 5, 0, 0, 0, 0, 0); EXPECT(b, false, 0, {{5, 0, 6450, 21, 21}});
}

static bool sensible(const PadFrame &f) {
    if (f.count > PadFrame::kMost) return false;
    for (unsigned i = 0; i < f.count; i++) {
        const PadFrame::Finger &g = f.finger[i];
        if (g.x < about.minX || g.x > about.maxX || g.y < about.minY || g.y > about.maxY || g.major < g.minor || !g.major) return false;
        for (unsigned k = 0; k < i; k++) if (f.finger[k].id == g.id) return false;
    }
    return true;
}

static void random(unsigned long reports) {
    static const int edge[] = {0, 1, -1, 32767, -32768, 5140, 5141, -4620, -4621, 6600, 6601, -150, -151};
    unsigned long good = 0, bad = 0;
    for (unsigned long r = 0; r < reports && failures < 20; r++) {
        PadFrame f;
        if (r % 4 == 3) {                                       // noise of any length, some with a header that nearly fits
            Bytes b(rnd() % (kLongestTested + 1));
            for (uint8_t &c : b) c = (uint8_t)rnd();
            if (b.size() > 23 && rnd() % 2) { b[0] = 2; b[22] = (uint8_t)(rnd() % 18); put16(b, 20, b[22] * 28u); }
            if (decode(b, &f)) { good++; CHECK(sensible(f)); } else bad++;
            continue;
        }
        unsigned blocks = rnd() % 17, first = rnd(), button = rnd() % 3; uint32_t clock = rnd();
        Bytes b = header(blocks, button, clock);
        std::vector<Finger> want;
        for (unsigned i = 0; i < blocks; i++) {
            unsigned id = (first + i) & 0xff, state = rnd() % 9, l = rnd() % 4 ? rnd() % 2049 : 0, s = rnd() % 2049;
            int x = rnd() % 8 ? (int)(rnd() % 9761) - 4620 : edge[rnd() % 13], y = rnd() % 8 ? (int)(rnd() % 6751) - 150 : edge[rnd() % 13];
            block(b, i, id, state, x, y, l, s);
            if (!l || !state || state == 7) continue;
            unsigned a = l * 21000 / 9760, c = s * 21000 / 9760;
            int turned = 6450 - y;
            want.push_back({id, x < -4620 ? -4620 : x > 5140 ? 5140 : x, turned < -150 ? -150 : turned > 6600 ? 6600 : turned, a > c ? a : c, a > c ? c : a});
        }
        if (rnd() % 8 == 0) {                                   // one thing wrong: must be refused
            switch (rnd() % 4) {
                case 0: b[0] ^= (uint8_t)(1 + rnd() % 255); break;
                case 1: b[22] ^= (uint8_t)(1 + rnd() % 255); break;
                case 2: put16(b, 20, (28 * blocks) ^ (1 + rnd() % 65535)); break;
                case 3: b.resize(b.size() - 1 - rnd() % 27); break;
            }
            bad++; CHECK(refused(b));
            continue;
        }
        good++; EXPECT(b, button != 0, (uint16_t)(clock * 10u), want);
    }
    printf("random: %lu taken, %lu refused\n", good, bad);
}

int main(int argc, char **argv) {
    unsigned long reports = argc > 1 ? strtoul(argv[1], nullptr, 0) : 4000000;
    if (argc > 2) seed = strtoull(argv[2], nullptr, 0) | 1;
    for (size_t n = 0; n <= kLongestTested; n++) exact[n].reset(new uint8_t[n]);
    device(); examples(); lengths(); lies(); values(); random(reports);
    printf("%s: %lu checks, %lu failures\n", failures ? "FAILED" : "ok", checks, failures);
    return failures != 0;
}
