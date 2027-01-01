/* The mute that a ThinkPad's keyboard controller keeps to itself. No kernel dependencies: test_mute.cpp.
 *
 * Bit 6 of the controller's byte 0x30 silences the loudspeaker whatever the sound driver does. That the byte is there and what the
 * bit means: OpenBSD sys/dev/acpi/acpithinkpad.c (THINKPAD_ECOFFSET_VOLUME, ISC) and FreeBSD sys/dev/acpi_support/acpi_ibm.c
 * (IBM_EC_VOLUME, BSD-2-Clause); the firmware of ThinkPads from about 2013 on calls it HMUT. On some of them (T14s Gen 3 AMD, E15)
 * the method for the mute key's event clears it when no hot-key driver has announced itself. That is what is done here, by the
 * clock: macOS mutes in the codec, so the latch has nothing to do, and one set by Windows or by the key can't be undone from macOS. */
#pragma once
#include "ec_query.h"

enum { MUTE_AT = 0x30, MUTE_BIT = 0x40 };
enum MuteLook { MUTE_NO_ANSWER, MUTE_ODD, MUTE_OFF, MUTE_ON, MUTE_LIFTED, MUTE_REFUSED };

/* Reads the byte twice: only the same answer twice, and not all ones, is one. */
static inline MuteLook mute_look(const EcPorts *p, uint8_t *value) {
    uint8_t a = 0, b = 0;
    if (!ec_access(p, MUTE_AT, &a, 0) || !ec_access(p, MUTE_AT, &b, 0)) return MUTE_NO_ANSWER;
    *value = a;
    if (a != b || a == 0xff) return MUTE_ODD;
    return a & MUTE_BIT ? MUTE_ON : MUTE_OFF;
}

/* Clears the bit if it is set, and nothing else in the byte; then looks whether it took. */
static inline MuteLook mute_lift(const EcPorts *p, uint8_t *value) {
    MuteLook now = mute_look(p, value);
    if (now != MUTE_ON) return now;
    uint8_t want = *value & (uint8_t)~MUTE_BIT;
    if (!ec_access(p, MUTE_AT, &want, 1)) return MUTE_NO_ANSWER;
    now = mute_look(p, value);
    return now == MUTE_OFF ? MUTE_LIFTED : now == MUTE_ON ? MUTE_REFUSED : now;
}

/* When to write. A controller that keeps the bit after three writes means it: left alone until the bit has been seen clear, or a
 * wake. One that sets it again and again gets MUTE_BURST writes, then one in two seconds: more than anybody presses a key. */
enum { MUTE_TRIES = 3, MUTE_BURST = 20, MUTE_EACH_MS = 2000 };
struct MuteLatch {
    int refused;
    uint32_t used;
    uint64_t last;
    bool may(uint64_t now) {
        if (refused >= MUTE_TRIES) return false;
        uint64_t back = (now - last) / MUTE_EACH_MS;
        used = back >= used ? 0 : used - (uint32_t)back;
        last = used ? last + back * MUTE_EACH_MS : now;
        return used < MUTE_BURST;
    }
    void result(MuteLook r) {
        if (r == MUTE_LIFTED || r == MUTE_REFUSED) used++;
        if (r == MUTE_REFUSED) refused++;
        if (r == MUTE_OFF || r == MUTE_LIFTED) refused = 0;
    }
    void woke() { refused = 0; }
};
