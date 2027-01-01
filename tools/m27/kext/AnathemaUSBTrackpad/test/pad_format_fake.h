/* TESTS ONLY. A format made up for them, so that the transport can be tested without the real one: it is like no pad's.
 * Report: 0x5a, count, button, time (big endian), then per finger id, x, y (big endian, two bytes each), then the sum of all bytes.
 * Switch: ask for the setting (0xc1/7), then set it to the answer with its bit 0 changed (0x41/8). */
#pragma once
#include "../pad_types.h"
static bool fakeNumbered = true, fakeTimed = true, fakeNoSwitch;     // fakeNoSwitch: it gives fingers by itself
static bool pad_takes(uint16_t vendor, uint16_t product, const PadInterface &i, PadAbout *a) {
    if (vendor != 0x1234 || product != 0x5678 || i.number != 1) return false;
    *a = {vendor, product, i.number, 6 + 10 * 6, 0, 10000, 0, 7000, 10500, 7300, fakeNumbered, fakeTimed};
    return true;
}
static PadStep pad_mode(const PadAbout &a, bool fingers, unsigned step, const uint8_t *answer, size_t n, PadRequest *r) {
    if (fakeNoSwitch) return kPadDone;
    if (step == 0) { r->type = 0xc1; r->request = 7; r->index = a.interface; r->length = 4; return kPadSend; }
    if (step == 1) {
        if (n != 4 || answer[3] != 0x77) return kPadBad;
        r->type = 0x41; r->request = 8; r->index = a.interface; r->length = 4;
        for (int i = 0; i < 4; i++) r->bytes[i] = answer[i];
        r->bytes[0] = (uint8_t)((answer[0] & ~1) | fingers);
        return kPadSend;
    }
    return kPadDone;
}
static bool pad_decode(const PadAbout &, const uint8_t *p, size_t n, PadFrame *f) {
    if (n < 6 || p[0] != 0x5a || p[1] > 10 || n != 6u + 6u * p[1]) return false;
    uint8_t sum = 0;
    for (size_t i = 0; i + 1 < n; i++) sum = (uint8_t)(sum + p[i]);
    if (sum != p[n - 1]) return false;
    *f = PadFrame{};
    f->count = p[1]; f->button = p[2] & 1; f->time = (uint16_t)(p[3] << 8 | p[4]);
    for (unsigned i = 0; i < f->count; i++) {
        const uint8_t *q = p + 5 + 6 * i;
        f->finger[i].id = (uint32_t)(q[0] << 8 | q[1]);
        f->finger[i].x = (int16_t)(q[2] << 8 | q[3]);
        f->finger[i].y = (int16_t)(q[4] << 8 | q[5]);
    }
    return true;
}
