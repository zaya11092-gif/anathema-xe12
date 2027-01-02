// The driver itself on a made-up IOKit with made-up registers: see test_driver.sh
#include "../shared/test_iokit.h"
typedef int32_t SInt32;
#define OSIncrementAtomic(p) (++*(p))
#define mp_rendezvous_no_intrs mp_rendezvous_no_intrs_
#define rdmsr_carefully rdmsr_carefully_
static void madeUpCpuid(uint32_t leaf, uint32_t r[4]);
static void madeUpWrite(uint32_t msr, uint64_t v);
static int epp = -1;                                    // boot-arg anxhwp, -1: not given
static bool bootArg(const char *name, void *to) { if (strcmp(name, "anxhwp") || epp < 0) return false; *(uint32_t *)to = (uint32_t)epp; return true; }
#undef PE_parse_boot_argn
#define PE_parse_boot_argn(name, to, size) bootArg(name, to)
#include "driver.inc"

static int bad, rounds, dead = -1, odd = -1;            // the processor whose registers fault, or say 0
static void ok(bool yes, const char *what) { printf("%-70s %s\n", what, yes ? "ok" : "FAILED"); bad += !yes; }
static int cpu;
extern "C" void mp_rendezvous_no_intrs_(void (*f)(void *), void *arg) { rounds++; for (cpu = 0; cpu < 4; cpu++) f(arg); }
static bool intel; static uint32_t leaf1 = 0x906a4, leaf6 = kLeaf6Hwp | kLeaf6Epp; static int faults, enabled, requests; static uint64_t request[4];
static void madeUpCpuid(uint32_t leaf, uint32_t r[4]) {
    r[0] = 0x80000008; r[1] = leaf ? 1u << 27 : 0x68747541;
    if (intel) { r[0] = leaf == 1 ? leaf1 : leaf == 6 ? leaf6 : 0x20; r[1] = leaf ? 0 : 0x756e6547; }
}
static void madeUpWrite(uint32_t msr, uint64_t v) {
    if (!intel) return;
    if (msr == kMsrHwpEnable && v == 1) enabled++;
    else if (msr == kMsrHwpRequest && enabled) { request[cpu] = v; requests++; }
    else faults++;                                      // a processor stops at this one
}
// as on the chip: before the enable bit is set the other registers fault; processors 2 and 3 are efficiency cores
extern "C" int rdmsr_carefully_(uint32_t msr, uint32_t *lo, uint32_t *hi) {
    *hi = 0;
    if (!intel) { *lo = cpu == odd ? 0 : 0xd04d1818; return cpu == dead; }
    if (cpu == dead || (msr != kMsrHwpEnable && !enabled)) { *lo = 0; return 1; }
    *lo = msr == kMsrHwpEnable ? enabled != 0 : msr == kMsrHwpRequest ? (uint32_t)request[cpu & 3] : cpu == odd ? 0 : cpu < 2 ? 0x010f1b3d : 0x01091224;
    return 0;
}
static AnathemaCPPC *make(IOService *on) {
    auto *d = new AnathemaCPPC; d->attach(on);
    if (d->start(on)) return d;
    d->detach(on); d->release(); return nullptr;
}
int main() {
    auto *on = new IOService; const int before = objects;
    for (int i = 0; i < 5; i++) {
        AnathemaCPPC *d = make(on);
        ok(d && d->pm, "it starts");
        for (int k = 0; k < 5; k++) { d->setPowerState(0, d); d->setPowerState(1, d); }
        ok(rounds == 7, "and sets the registers again at each wake"); rounds = 0;
        d->stop(on);
        ok(!d->pm, "unloaded: out of the power tree, no sleep calls it any more");
        d->detach(on); d->release();
    }
    dead = 2; ok(!make(on), "one processor without the registers: left alone"); dead = -1;
    odd = 3; ok(!make(on) && rounds == 2, "one that says 0: left alone too");
    odd = -1; intel = true; rounds = 0;
    for (int i = 0; i < 3; i++) {
        AnathemaCPPC *d = make(on);
        ok(d && d->pm && !faults, "Intel's 12th generation: it starts and writes no register that isn't there yet");
        ok(request[0] == 0x40003d01 && request[1] == request[0] && request[2] == 0x40002401 && request[3] == request[2], "each kind of core gets the request for its own limits");
        enabled = requests = 0; memset(request, 0, sizeof request);     // a sleep resets them
        if (d) { d->setPowerState(0, d); d->setPowerState(1, d); }
        ok(enabled && requests == 4 && request[3] == 0x40002401 && !faults, "after a sleep: on again, then the requests");
        if (d) { d->stop(on); d->detach(on); d->release(); }
        enabled = requests = 0;
    }
    epp = 0x80; if (AnathemaCPPC *d = make(on)) { ok(request[0] == 0x80003d01, "anxhwp=128 is the energy preference"); d->stop(on); d->detach(on); d->release(); } else ok(false, "anxhwp=128");
    enabled = requests = 0;
    for (int e : {0, 256}) { epp = e; ok(!make(on) && !enabled && !requests, "anxhwp=0 and nonsense: nothing is written"); }
    epp = -1;
    for (uint32_t l : {0x306c3u, 0x906eau, 0xa0655u}) { leaf1 = l; ok(!make(on) && !enabled, "a processor the kernel manages itself is left alone"); }
    leaf1 = 0x906a4; leaf6 = kLeaf6Hwp; ok(!make(on) && !enabled, "no energy preference field: left alone"); leaf6 |= kLeaf6Epp;
    dead = 2; ok(!make(on) && !requests, "one processor without the registers: no request is written"); dead = -1;
    enabled = 0; odd = 3; ok(!make(on) && !requests && !faults, "one that says 0: no request either"); odd = -1;
    ok(objects == before, "nothing left behind");
    printf("cppc driver: %s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}
