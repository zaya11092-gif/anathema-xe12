// test_mute.cpp: mute_latch.h against a made-up controller: what is written, when, and when nothing is
#include "mute_latch.h"
#include <stdio.h>
static int bad;
static void is(bool ok, const char *what) { if (!ok) { printf("FAILED: %s\n", what); bad++; } }
struct Model {
    uint8_t ram[256] = {}, status = 0, out = 0, command = 0, address = 0;
    int step = 0, writes = 0, strange = 0, reads = 0, dieAfterReads = -1;
    bool absent = false, stuck = false, silent = false, keeps = false, wobbles = false;
    uint8_t before = 0;     // the byte at the last write
};
static uint8_t in(void *c, uint16_t port) {
    Model &m = *(Model *)c;
    if (m.absent) return 0xff;
    if (port == 0x62) { m.status &= ~EC_OBF; return m.out; }
    return m.stuck ? EC_IBF : m.status;
}
static void out(void *c, uint16_t port, uint8_t v) {
    Model &m = *(Model *)c;
    if (m.absent || m.stuck) return;
    if (port == 0x66) { m.command = v; m.step = 1; return; }
    if (m.step == 1) {
        m.address = v; m.step = 2;
        if (m.command != EC_READ) return;
        m.step = 0;
        if (m.silent || (m.dieAfterReads >= 0 && m.reads >= m.dieAfterReads)) return;
        m.reads++; m.out = m.ram[v]; m.status |= EC_OBF;
        if (m.wobbles) m.ram[v] ^= 0x01;
    } else if (m.step == 2 && m.command == EC_WRITE) {
        m.step = 0; m.writes++; m.before = m.ram[m.address];
        if (m.address != 0x30 || v != (uint8_t)(m.before & ~0x40)) m.strange++;
        if (!m.keeps) m.ram[m.address] = v;
    }
}
static void delay(void *, unsigned) {}
static EcPorts to(Model &m) { return EcPorts{&m, in, out, delay, 0x62, 0x66}; }
int main() {
    uint8_t v;
    // every value of the byte: written only with the bit set, never for ff, only the bit changes
    for (int b = 0; b < 256; b++) {
        Model m; m.ram[0x30] = (uint8_t)b; EcPorts p = to(m);
        MuteLook seen = mute_look(&p, &v);
        is(m.writes == 0, "looking writes nothing");
        is(seen == (b == 0xff ? MUTE_ODD : b & 0x40 ? MUTE_ON : MUTE_OFF), "what the byte says");
        MuteLook r = mute_lift(&p, &v);
        bool should = b != 0xff && (b & 0x40);
        is(m.writes == should && !m.strange, "one write of the byte without the bit, or none");
        is(m.ram[0x30] == (should ? b & 0xbf : b), "the rest of the byte stays");
        is(r == (b == 0xff ? MUTE_ODD : should ? MUTE_LIFTED : MUTE_OFF), "what came of it");
    }
    // faults: no write
    for (int f = 0; f < 5; f++) {
        Model m; m.ram[0x30] = 0x45; EcPorts p = to(m);
        if (f == 0) m.absent = true;
        if (f == 1) m.stuck = true;
        if (f == 2) m.silent = true;
        if (f == 3) m.wobbles = true;
        if (f == 4) m.dieAfterReads = 1;
        is(mute_lift(&p, &v) == (f == 3 ? MUTE_ODD : MUTE_NO_ANSWER) && !m.writes, "a fault, and nothing is written");
    }
    {   // it dies after the write: said so, not called lifted
        Model m; m.ram[0x30] = 0x45; m.dieAfterReads = 2; EcPorts p = to(m);
        is(mute_lift(&p, &v) == MUTE_NO_ANSWER && m.writes == 1, "no answer after the write");
    }
    auto turn = [&](Model &m, MuteLatch &l, uint64_t now) {
        EcPorts p = to(m); MuteLook r = l.may(now) ? mute_lift(&p, &v) : mute_look(&p, &v); l.result(r); return r; };
    {   // it keeps the bit: three writes, then none until a wake or the bit was clear
        Model m; m.ram[0x30] = 0x40; m.keeps = true; MuteLatch l = {}; uint64_t t = 5000;
        for (int i = 0; i < 1000; i++) turn(m, l, t += 500);
        is(m.writes == 3, "a controller that keeps it: three writes");
        l.woke(); for (int i = 0; i < 1000; i++) turn(m, l, t += 500);
        is(m.writes == 6, "three more after a wake");
        m.ram[0x30] = 0; turn(m, l, t += 500); m.ram[0x30] = 0x40; m.keeps = false;
        is(turn(m, l, t += 500) == MUTE_LIFTED, "and again once it was clear");
    }
    {   // a key every 5 s for an hour: every one lifted
        Model m; MuteLatch l = {}; uint64_t t = 5000; int left = 0;
        for (int i = 0; i < 7200; i++) { if (i % 10 == 0) m.ram[0x30] |= 0x40; turn(m, l, t += 500); left += m.ram[0x30] >> 6; }
        is(!left && m.writes == 720, "a key every 5 s, each lifted at once");
    }
    {   // the bit comes back every time: the first 20, then one in two seconds
        Model m; MuteLatch l = {}; uint64_t t = 5000;
        for (int i = 0; i < 7200; i++) { m.ram[0x30] |= 0x40; turn(m, l, t += 500); }
        is(m.writes >= 1800 && m.writes <= 1830, "one that sets it for ever: one write in two seconds");
        Model n; MuteLatch k = {}; t = 5000; for (int i = 0; i < 20; i++) { n.ram[0x30] |= 0x40; turn(n, k, t += 100); }
        is(n.writes == 20, "a burst of twenty");
    }
    puts(bad ? "mute latch: FAILED" : "mute latch: ok");
    return bad != 0;
}
