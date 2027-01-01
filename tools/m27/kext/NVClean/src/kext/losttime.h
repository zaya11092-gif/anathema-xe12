// losttime.h: an account, for each program, of the card's time that was lost to jobs the card had to break off.
//
// A job that does not let others onto the card is ended by the card's own limit (nvc_accel_time_limit). Each one costs everybody
// that limit, so a program that does it again and again gets a shorter one, for as long as its account is over kOver. The program is its
// code, as in strikes.h: all its processes together, whoever runs them, or it would start as many as it likes. Other programs of the same
// user keep the usual limit: they had jobs of 300 ms ended for what a neighbour did (12-29). Nobody is refused and no program is banned:
// a program that hangs once pays nothing. WindowServer has no account, and neither do faults of the card. Without NVC_RULE_OWN the account is
// the user's and the shorter limit everybody's, as before. Plain C++ without the kernel, under the caller's lock.
// SPDX-License-Identifier: MIT
#ifndef NVCLEAN_LOSTTIME_H
#define NVCLEAN_LOSTTIME_H
#include <stdint.h>
#include <string.h>

struct LostTime {
    static constexpr uint64_t kMs = 1000000ull, kOver = 3000 * kMs, kMost = 5000 * kMs, kWearsOff = 30;   // a second in 30 s
    static constexpr int kMany = 64;
    struct One { uint8_t id[20]; uint64_t lost, at; } one[kMany] = {};  // lost 0: a free place

    static uint64_t left(const One &x, uint64_t now)
    {
        const uint64_t off = now > x.at ? (now - x.at) / kWearsOff : 0;
        return x.lost > off ? x.lost - off : 0;
    }
    void add(const uint8_t (&id)[20], uint64_t ns, uint64_t now)
    {
        One *to = nullptr;
        for (One &x : one) if (x.lost && !memcmp(x.id, id, sizeof(x.id))) to = &x;
        if (!to) { to = &one[0]; for (One &x : one) if (left(x, now) < left(*to, now)) to = &x; to->lost = 0; }
        const uint64_t have = left(*to, now), sum = ns > kMost - have ? kMost : have + ns;
        memcpy(to->id, id, sizeof(to->id));
        to->lost = sum; to->at = now;
    }
    bool over(uint64_t now) const { for (const One &x : one) if (left(x, now) > kOver) return true; return false; }
    bool over(const uint8_t (&id)[20], uint64_t now) const
    {
        for (const One &x : one) if (left(x, now) > kOver && !memcmp(x.id, id, sizeof(x.id))) return true;
        return false;
    }
};
#endif
