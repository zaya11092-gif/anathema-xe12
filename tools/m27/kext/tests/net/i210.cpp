// SPDX-License-Identifier: MIT
// AnathemaEM against an I210 made up here from Intel's datasheet (333016, 3.7), for what QEMU's models leave out: the chip
// resets its queues while bus mastering is off, and a queue set up in that time stays dead (4.3.1.1). Queue 0 is on after a
// reset (4.5.9, 4.5.10), may only be told about its ring while it is off (8.12.10), and only going from off to on starts it. A real chip may be
// kinder than that; the datasheet promises no more. i210.py builds and runs it, with the driver's register writes led to
// chipWrite(). No QEMU, no interrupts: the driver's one-second timer collects everything.
#include "fakekit.h"
#include <deque>
#include <stdarg.h>
#include <string>
#include <unistd.h>
#include <vector>

static int checks, bad; static bool verbose; static std::string what;
static void check(bool ok, const char *f, ...) {
	char b[300]; va_list a; va_start(a, f); vsnprintf(b, sizeof(b), f, a); va_end(a);
	checks++; if (!ok) bad++;
	if (!ok || verbose) printf("%s  %s: %s\n", ok ? "ok  " : "FAIL", what.c_str(), b);
}

// ---- time, log, memory
static uint64_t now = 1000000000ull; static std::vector<std::string> logged;
extern "C" {
static void settle(void);
void IOSleep(unsigned ms) { now += ms * 1000000ull; settle(); } void IODelay(unsigned us) { now += us * 1000ull; settle(); }
uint64_t mach_absolute_time(void) { return now; } void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
void IOLog(const char *f, ...) { char b[600]; va_list a; va_start(a, f); vsnprintf(b, sizeof(b), f, a); va_end(a); logged.push_back(b); if (verbose) printf("      [%7.3f] %s", now / 1e9, b); }
int fakeFail(void) { return 0; }
void *IOMalloc(size_t n) { return malloc(n); } void IOFree(void *p, size_t) { free(p); }
#if !__GLIBC_PREREQ(2, 38)
size_t strlcpy(char *d, const char *s, size_t n) { return snprintf(d, n, "%s", s); }
#endif
struct fake_mbuf { std::vector<uint8_t> d; };
size_t mbuf_pkthdr_len(mbuf_t m) { return m->d.size(); }
int mbuf_copydata(mbuf_t m, size_t o, size_t n, void *out) { if (o + n > m->d.size()) return 1; memcpy(out, &m->d[o], n); return 0; }
int mbuf_copyback(mbuf_t m, size_t o, size_t n, const void *in, int) { if (o + n > m->d.size()) m->d.resize(o + n); memcpy(&m->d[o], in, n); return 0; }
uint32_t fakeDemand(mbuf_t) { return 0; } void fakeResult(mbuf_t, uint32_t) {}
int PE_parse_boot_argn(const char *, void *, int) { return 0; }
}
void clock_get_uptime(uint64_t *t) { *t = now; }
void *kernel_task; bool idleSleep; static OSBoolean yes, no; OSBoolean *const kOSBooleanTrue = &yes, *const kOSBooleanFalse = &no;
static uint8_t ram[8 << 20]; static const uint64_t ramAt = 0x10000000; static uint64_t used;   // where the chip sees our memory
static uint8_t *at(uint64_t pa, size_t n) { return pa >= ramAt && pa + n <= ramAt + used ? ram + (pa - ramAt) : NULL; }
IOBufferMemoryDescriptor *IOBufferMemoryDescriptor::make(uint64_t n, uint64_t) { auto *m = new IOBufferMemoryDescriptor; m->pa = ramAt + used; m->va = ram + used; m->len = n; used += (n + 4095) & ~4095ull; if (used > sizeof(ram)) abort(); return m; }
void IOBufferMemoryDescriptor::free() { delete this; }

// ---- the chip
enum : unsigned { CTRL = 0, STATUS = 8, EECD = 0x10, EERD = 0x14, MDIC = 0x20, RCTL = 0x100, TCTL = 0x400, RDBAL = 0x2800, RDLEN = 0x2808, RDH = 0x2810, RDT = 0x2818, RXDCTL = 0x2828, TDBAL = 0x3800, TDLEN = 0x3808, TDH = 0x3810, TDT = 0x3818, TXDCTL = 0x3828, ICR = 0xc0, ICS = 0xc8, IMS = 0xd0, IMC = 0xd8, ENABLE = 1 << 25 };
static uint32_t regs[0x20000 / 4]; static uint16_t nvm[64], config[32];
static bool txLive, rxLive;          // went from off to on while the chip may transfer
static uint32_t wanted[2]; static uint64_t since[2]; static bool vanishes, never;   // what TXDCTL and RXDCTL say follows after 1 ms. The card goes while a queue is enabled; a queue never comes on
static bool deaf, forgetful, stale;  // a transmitter that is dead for good; ring lengths, ring addresses that don't stay
static std::vector<std::vector<uint8_t>> wire, up;
static uint32_t &reg(unsigned o) { return regs[o / 4]; }
static bool master() { return config[2] & 4; }
static uint64_t ring(unsigned bal) { return reg(bal) | (uint64_t)reg(bal + 4) << 32; }
static void chipReset() {
	static const unsigned gone[] = {CTRL, RCTL, TCTL, RDBAL, RDBAL + 4, RDLEN, RDH, RDT, RXDCTL, TDBAL, TDBAL + 4, TDLEN, TDH, TDT, TXDCTL, IMS}; for (unsigned o : gone) reg(o) = 0;
	reg(CTRL) = 0x41; reg(STATUS) = 0x280083; reg(EECD) = 0x80000 | 0x200 | 0x100; txLive = rxLive = false;   // flash there and read; 1000 full, link
	reg(TXDCTL) = reg(RXDCTL) = ENABLE; since[0] = since[1] = 0;
}
static void command(uint16_t v) {
	bool was = master(); config[2] = v;
	if (was && !master()) txLive = rxLive = false;
	if (!was && master()) check((reg(RDBAL) == 0 && !(reg(RCTL) & 2) && !(reg(TCTL) & 2)) || (at(ring(TDBAL), 4096) && at(ring(RDBAL), 8192)), "bus mastering on: the rings lie in our memory");
}
static bool moves() { return master() && !(reg(CTRL) & 4); }
static void transmit() {
	if (!txLive || deaf || !(reg(TCTL) & 2) || !moves()) return;
	for (uint32_t n = reg(TDLEN) / 16; reg(TDH) != reg(TDT); reg(TDH) = (reg(TDH) + 1) % n) {
		uint8_t *d = at(ring(TDBAL) + reg(TDH) * 16, 16); uint64_t buf; uint32_t cmd; if (!d) { check(false, "a transmit descriptor outside our memory"); return; }
		memcpy(&buf, d, 8); memcpy(&cmd, d + 8, 4); size_t len = cmd & 0xffff;
		if ((cmd >> 20 & 15) == 3) { uint8_t *f = at(buf, len); if (!f) check(false, "a frame outside our memory"); else wire.emplace_back(f, f + len); }
		if (cmd & 1u << 27) d[12] |= 1;
	}
}
static bool receive(const std::vector<uint8_t> &f) {
	if (!rxLive || !(reg(RCTL) & 2) || !moves() || reg(RDH) == reg(RDT)) return false;
	uint8_t *d = at(ring(RDBAL) + reg(RDH) * 16, 16); uint64_t buf; if (!d) { check(false, "a receive descriptor outside our memory"); return false; } memcpy(&buf, d, 8); memcpy(at(buf, f.size()), &f[0], f.size());
	d[8] = f.size(); d[9] = f.size() >> 8; d[13] = 0; d[12] = 3; reg(RDH) = (reg(RDH) + 1) % (reg(RDLEN) / 16); return true;
}
static void queue(int q, unsigned ctl, uint32_t v) {
	if (vanishes && master() && (v & ENABLE)) { memset(regs, 0xff, sizeof(regs)); return; }
	if (never) v &= ~ENABLE;
	reg(ctl) = (v & ~ENABLE) | (reg(ctl) & ENABLE); wanted[q] = v; since[q] = now;
}
static void settle(void) {
	for (int q = 0; q < 2; q++) if (since[q] && now >= since[q] + 1000000) {
		unsigned ctl = q ? RXDCTL : TXDCTL; bool &live = q ? rxLive : txLive, was = reg(ctl) & ENABLE; since[q] = 0; reg(ctl) = wanted[q];
		if (!was && (wanted[q] & ENABLE)) { live = master(); reg(q ? RDH : TDH) = reg(q ? RDT : TDT) = 0; }
		if (!(wanted[q] & ENABLE)) live = false;
	}
}
static bool off(unsigned ctl, const char *name) { bool is = !(reg(ctl) & ENABLE); if (!is) check(false, "%s written while its queue is on", name); return is; }
extern "C" void chipWrite(uintptr_t base, uint64_t off, uint32_t v) {
	if (base != (uintptr_t)regs || off >= sizeof(regs)) { check(false, "a write to %#llx", (unsigned long long)off); return; }
	if (reg(STATUS) == ~0u) return;   // gone
	switch (off) {
	case CTRL: if (v & 1u << 26) { chipReset(); return; } reg(CTRL) = v; reg(STATUS) = (reg(STATUS) & ~(1u << 19)) | (v & 4 ? 0 : 1u << 19); return;
	case STATUS: case ICS: case ICR: return;
	case IMS: reg(IMS) |= v; return;
	case IMC: reg(IMS) &= ~v; return;
	case EERD: reg(EERD) = v | 2 | (uint32_t)nvm[v >> 2 & 63] << 16; return;
	case MDIC: { static const uint16_t phy[32] = {0x1140, 0x796d, 0x0141, 0x0c00, 0x1e1, 0xcde1, 0, 0, 0, 0x200, 0x7c00, 0, 0, 0, 0, 0x3000, 0, 0xac00};
		reg(MDIC) = (v & 0x08000000 ? (v & ~0xffffu) | phy[v >> 16 & 31] : v) | 1u << 28; return; }
	case TXDCTL: queue(0, TXDCTL, v); return;
	case RXDCTL: queue(1, RXDCTL, v); return;
	case RDT: if (reg(RXDCTL) & ENABLE) reg(RDT) = v; else if (v && !never) check(false, "RDT moved before the queue is on"); return;
	case TDBAL: case TDBAL + 4: ::off(TXDCTL, "TDBA"); reg(off) = v; return;
	case RDBAL + 4: case RDLEN: ::off(RXDCTL, off == RDLEN ? "RDLEN" : "RDBA"); reg(off) = v; return;
	case TDLEN: ::off(TXDCTL, "TDLEN"); reg(TDLEN) = forgetful && master() ? 0 : v; return;
	case RDBAL: ::off(RXDCTL, "RDBA"); reg(RDBAL) = stale ? 0xdead0000 : v; return;
	case TDT: reg(TDT) = v; transmit(); return;
	case TCTL: reg(TCTL) = v; transmit(); return;
	default: reg(off) = v;
	}
}

// ---- IOKit's part
uint32_t IOPCIDevice::cfg(unsigned o, int s) { uint32_t v = 0; memcpy(&v, (uint8_t *)config + (o & 63), s); return v; }
void IOPCIDevice::cfgw(unsigned o, uint32_t v, int s) { if (o == 4) command(v); else memcpy((uint8_t *)config + (o & 63), &v, s); }
bool IOPCIDevice::setBusMasterEnable(bool on) { bool was = master(); command(on ? config[2] | 4 : config[2] & ~4); return was; }
bool IOPCIDevice::setMemoryEnable(bool on) { command(on ? config[2] | 2 : config[2] & ~2); return true; }
bool IOPCIDevice::setIOEnable(bool, bool) { return true; }
UInt32 IOPCIDevice::findPCICapability(UInt8, UInt8 *) { return 0; }
IOMemoryMap *IOPCIDevice::mapDeviceMemoryWithRegister(int, IOOptionBits) { auto *m = new IOMemoryMap; m->va = (uint64_t)regs; m->len = sizeof(regs); return m; }
IODeviceMemory *IOPCIDevice::getDeviceMemoryWithRegister(int) { return NULL; }
IOReturn IOTimerEventSource::setTimeoutMS(UInt32 ms) { due = now + ms * 1000000ull; return 0; }
void IOFilterInterruptEventSource::enable() { enabled = true; }
void macosRegistersInterrupt(IOService *p) { if (p) command(config[2] | 4); }   // as 27.3 does for a message interrupt
static std::deque<mbuf_t> waiting;
mbuf_t IOEthernetController::allocatePacket(UInt32 n) { auto *m = new fake_mbuf; m->d.resize(n); return m; }
void IOEthernetController::freePacket(mbuf_t m, IOOptionBits) { delete m; }
bool IOEthernetController::attachInterface(IONetworkInterface **i, bool) { auto *n = new IOEthernetInterface; *i = n; return configureInterface(n); }
UInt32 IONetworkInterface::inputPacket(mbuf_t m, UInt32, IOOptionBits, void *) { up.push_back(m->d); delete m; return 1; }
UInt32 IOOutputQueue::flush() { UInt32 n = waiting.size(); for (auto *m : waiting) delete m; waiting.clear(); return n; }
bool IOOutputQueue::service(IOOptionBits) { return true; }

static IOPCIDevice nub; static IOEthernetController *drv;
static void go(unsigned ms) {
	while (ms--) { now += 1000000; auto *wl = drv->getWorkLoop();
		for (auto *e : wl->src) { if (!e) continue;
			if (auto *t = dynamic_cast<IOTimerEventSource *>(e)) { if (t->due && t->due <= now) { t->due = 0; t->act(t->owner, t); } }
			else if (auto *k = dynamic_cast<IOInterruptEventSource *>(e)) if (k->pending) { k->pending = false; k->act(k->owner, k, 1); } } }
}
static std::vector<uint8_t> frame(unsigned n) { std::vector<uint8_t> f(60 + n); for (size_t i = 0; i < f.size(); i++) f[i] = i * 7 + n; f[0] = 0; f[12] = 0x88; f[13] = 0xb5; return f; }
static unsigned lines(const char *s) { unsigned n = 0; for (auto &l : logged) n += l.find(s) != std::string::npos; return n; }
static void send(unsigned n) { for (unsigned i = 0; i < n; i++) { auto *m = new fake_mbuf; m->d = frame(i); drv->outputPacket(m, NULL); } go(5); }
static void traffic(unsigned n) {
	wire.clear(); up.clear(); send(n); unsigned in = 0; for (unsigned i = 0; i < n; i++) in += receive(frame(i)); go(1100);
	bool same = wire.size() == n && up.size() == n; for (unsigned i = 0; same && i < n; i++) same = wire[i] == frame(i) && up[i] == frame(i);
	check(same, "%zu of %u frames sent, %zu received, TDH %u TDT %u", wire.size(), n, up.size(), reg(TDH), reg(TDT));
}

int main(int argc, char **argv) {
	verbose = argc > 1; config[0] = 0x8086; config[1] = 0x1533; config[2] = 2; config[4] = 3;
	uint16_t sum = 0; nvm[0] = 0x0002; nvm[1] = 0; nvm[2] = 0x0100; for (int i = 0; i < 63; i++) sum += nvm[i]; nvm[63] = 0xbaba - sum;
	chipReset(); drv = fakeDriver(); drv->init();
	what = "start"; bool ok = drv->start(&nub); check(ok && !master(), "started, bus mastering off"); if (!ok) return 1;
	what = "enable"; drv->enable(NULL); go(1100); check(drv->link & kIONetworkLinkActive, "link");
	traffic(9); go(30000); check(!lines("watchdog"), "the watchdog has nothing to say");
	what = "down and up"; drv->disable(NULL); check(!master(), "bus mastering off"); drv->enable(NULL); go(1100); traffic(40);
	what = "a queue never comes on"; drv->disable(NULL); never = true; uint64_t from = now; drv->enable(NULL); check(lines("does not come on") == 1 && now - from < 5000000000ull, "said once, in time (%u ms)", (unsigned)((now - from) / 1000000));
	never = false; drv->disable(NULL); drv->enable(NULL); go(1100); traffic(9);
	what = "dead transmitter"; deaf = true; for (int i = 0; i < 40; i++) { send(1); go(1000); }
	check(lines("watchdog:") >= 2, "the watchdog resets (%u)", lines("watchdog:")); check(lines("stall:") == 2, "the registers are in the log once (%u lines)", lines("stall:"));
	deaf = false; drv->disable(NULL); drv->enable(NULL); go(1100); traffic(9);
	// a card that no longer holds what it is told must not be left with bus mastering on
	what = "addresses don't stay"; stale = true; drv->disable(NULL); drv->enable(NULL); check(!master() && lines("does not start") == 1, "not started, bus mastering off"); stale = false; go(20000); traffic(9);
	what = "lengths don't stay"; go(70000); forgetful = true; drv->disable(NULL); drv->enable(NULL); check(!master() && lines("does not start") == 2, "not started, bus mastering off"); forgetful = false; go(20000); traffic(9);
	what = "gone while a queue is enabled"; go(70000); drv->disable(NULL); vanishes = true; from = now; drv->enable(NULL); check(!master() && lines("does not answer") + lines("does not start") == 3 && lines("does not come on") == 1, "not started, bus mastering off"); check(now - from < 5000000000ull, "ends in time (%u ms)", (unsigned)((now - from) / 1000000));
	vanishes = false; chipReset(); go(20000); traffic(9);
	what = "stop"; drv->disable(NULL); drv->stop(&nub); check(!master(), "bus mastering off");
	printf("%s  i210: %d checks, %d failed\n", bad ? "FAIL" : "ok", checks, bad); fflush(stdout); _exit(bad != 0);
}
