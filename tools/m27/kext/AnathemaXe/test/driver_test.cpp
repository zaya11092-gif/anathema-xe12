// AnathemaXe on a made-up IOKit (../../shared/test_nomem.h) and a simulated Xe-LP: it takes a context from the execution list, runs its
// ring up to the tail, stores the sequence numbers and, a while later, saves the context into its pages, as the chip does. A write of
// the chip into memory that the driver gave back fails the test. SPDX-License-Identifier: MIT
#include "../../shared/test_nomem.h"
#include <signal.h>

// ---- the rest of the kernel
typedef int task_t, kern_return_t, uid_t_; typedef uint64_t AbsoluteTime, addr64_t, mach_vm_size_t; typedef uint32_t u_int; typedef int32_t SInt32;
typedef uint64_t IOByteCount;
enum { kernel_task = 0, programTask = 7, THREAD_UNINT = 0, kMicrosecondScale = 1000, kIOMemoryMapperNone = 0x800, kIOMapCopybackCache = 0x300, kIOMapWriteCombineCache = 0x400,
       kIOMemoryPhysicallyContiguous = 0x10, kIOPCIConfigVendorID = 0, kIOPCIConfigDeviceID = 2, kIOPCIConfigRevisionID = 8, kIOPCIConfigSubSystemVendorID = 0x2c, kIOPCIConfigSubSystemID = 0x2e,
       kIOReturnVMError = 50, kIOReturnNotReady, kIOReturnNotFound, kIOReturnNoSpace, kIOReturnNoResources, kIOReturnExclusiveAccess, kIOReturnBusy, kIOReturnTimeout, kIOReturnAborted,
       kIOReturnNotPrivileged, kIOReturnNotPermitted, kIOReturnOffline, kIOReturnNoDevice };
static const bool kOSBooleanFalse = false, kOSBooleanTrue = true;
static void *IOMallocZeroData(size_t n) { void *p = IOMallocData(n); if (p) memset(p, 0, n); return p; }
static void *IOMallocZero(size_t n) { return IOMallocZeroData(n); }
static void IOFree(void *p, size_t n) { IOFreeData(p, n); }
#define IONew(T, n) ((T *)IOMallocZeroData(sizeof(T) * (n)))
#define IODelete(p, T, n) IOFreeData(p, sizeof(T) * (n))
#define IONewData IONew
static bool OSCompareAndSwap(uint32_t a, uint32_t b, volatile UInt32 *v) { if (*v != a) return false; *v = b; return true; }
static bool OSCompareAndSwapPtr(void *a, void *b, void *volatile *v) { if (*v != a) return false; *v = b; return true; }
struct sysctl_oid { bool there; };
static int oids;
#define SYSCTL_INT(parent, nbr, name, access, ptr, val, descr) static sysctl_oid sysctl__debug_##name
static void sysctl_register_oid(sysctl_oid *o) { CHECK(!o->there, "a sysctl twice"); o->there = true; oids++; }
static void sysctl_unregister_oid(sysctl_oid *o) { CHECK(o->there, "a sysctl that is not there"); o->there = false; oids--; }
static int kauth_cred_get() { return 0; } static unsigned uid; static unsigned kauth_cred_getuid(int) { return uid; }
static task_t caller = programTask; static task_t current_task() { return caller; }
static std::map<std::string, uint32_t> args;
static bool bootArg(const char *n, void *v, int size) { if (!args.count(n)) return false; memcpy(v, &args[n], size); return true; }
#define PE_parse_boot_argn bootArg

// ---- memory: a program's own, and the driver's, which the chip reaches by its address on the bus
struct Area { size_t pages; bool own, once; };           // its own memory, or what a file or a driver stands behind; once: no page twice in it
static std::map<uint64_t, Area> program;                 // by its address; larger ones than that hold no bytes
static std::pair<uint64_t, uint64_t> stack;              // if set: the only place where a structure can be read
static int wired;
static int wiredMost;
struct Desc : OSObject {
    std::vector<uint8_t> b; uint64_t bus, at; size_t size; task_t of; bool twice;
    static Desc *withAddressRange(uint64_t a, size_t n, int, task_t t) {
        if (refused()) return nullptr;
        auto *d = new Desc; d->at = a; d->size = n; d->of = t; return d;
    }
    int prepare(int = 0) {
        if (of == kernel_task) return 0;
        if (refused()) return 1;
        if (stack.second && (at < stack.first || at + size > stack.second || at + size < at)) return 1;
        auto i = program.upper_bound(at); if (i == program.begin()) return 0;      // a structure in the test's own memory
        --i; if (at >= i->first + i->second.pages * 4096) return 0;
        if (at + size > i->first + i->second.pages * 4096) return 1;
        twice = !i->second.once; wired++; wiredMost = std::max(wiredMost, (int)(size / 4096)); return 0;
    }
    void complete(int = 0) { if (of != kernel_task && at < 1ull << 45 && program.count(at)) wired--; }
    size_t readBytes(size_t o, void *p, size_t n) { memcpy(p, (void *)(uintptr_t)(at + o), n); return n; }
    virtual uint64_t getPhysicalSegment(uint64_t o, uint64_t *n, int = 0) { if (n) *n = 4096; return (at & 0x7fffff0000ull) + (twice ? 0 : o) + 0x100000000ull; }
    size_t getLength() const { return size; }
};
struct Buffer : Desc {
    static Buffer *inTaskWithPhysicalMask(int, int, size_t n, uint64_t) {
        if (refused()) return nullptr;
        auto *d = new Buffer; d->b.resize(n); memset(d->b.data(), 0xa5, n); d->size = n; d->bus = dmaNext;
        for (size_t at = 0; at < n; at += 4096) (*dmaPages)[dmaNext + at] = d->b.data() + at;
        dmaNext += n + 4096; return d;
    }
    void *getBytesNoCopy() { return b.data(); }
    uint64_t getPhysicalSegment(uint64_t o, uint64_t *n, int = 0) override { *n = size - o; return bus + o; }
    void free() override { for (size_t at = 0; at < size; at += 4096) dmaPages->erase(bus + at); OSObject::free(); }
};
#define IOMemoryDescriptor Desc
#define IOBufferMemoryDescriptor Buffer
// ../../shared/user_memory.h asks xnu; here the test knows. The page numbers of a device are high ones
static bool anaIsRam(uint64_t p) { return p < 1ull << 38; }
static IOReturn anaUserMemory(task_t t, uint64_t a, uint64_t n, Desc **out) {
    *out = nullptr;
    if (current_task() != t) return kIOReturnNotPrivileged;
    auto i = program.find(a);
    if (i == program.end()) return kIOReturnBadArgument;
    if (!i->second.own) return kIOReturnNotPermitted;
    Desc *d = Desc::withAddressRange(a, n, 0, t);
    if (!d) return kIOReturnBadArgument;
    if (d->prepare()) { d->release(); return kIOReturnBadArgument; }
    *out = d; return 0;
}

// ---- the chip
static struct Chip {
    bool gone, stuck, noReset;                           // answers all ones; never ends a job; does not come back from a reset
    std::map<uint32_t, uint32_t> r;
    uint32_t lrc[2], id[2]; bool run[2], save[2]; uint64_t end[2]; uint32_t head[2];
    uint64_t took;                                       // ns for a job
    uint64_t saving = 100000; bool stamps = true;        // ns to save a context after it; the chip writes down when that is done
    unsigned writes, jobs, resets; std::set<uint32_t> ids; uint32_t lastId, lastInstance;
    uint8_t *page(uint32_t gg) {
        const uint32_t o = 0x800000 + (gg >> 12) * 8;
        const uint64_t e = r[o] | (uint64_t)r[o + 4] << 32;
        if (!(e & 1)) return nullptr;
        auto i = dmaPages->find(e & 0x7ffffff000ull); return i == dmaPages->end() ? nullptr : i->second;
    }
    uint32_t *slot(int e, uint32_t reg) {                // a register's value in the context image
        for (int p = 1; p < 3; p++) { uint32_t *s = (uint32_t *)page(lrc[e] + p * 4096); if (s) for (int i = 0; i < 1023; i++) if (s[i] == (e ? 0x2000 : 0x22000) + reg) return s + i + 1; }
        return nullptr;
    }
    void ring(int e) {                                   // the sequence numbers between head and tail
        const uint32_t ctx = lrc[e]; uint8_t *rp = page(ctx - 4096), *st = page(ctx);
        CHECK(rp && st, "the chip runs a ring in memory that was given back"); if (!rp || !st) return;
        const uint32_t *q = (uint32_t *)rp, *ts = slot(e, 0x30), *hs = slot(e, 0x34);
        CHECK(ts && hs, "no ring registers in the context"); if (!ts || !hs) return;
        const uint32_t tail = *ts / 4; uint32_t h = *hs / 4; if (tail < h) h = 0;
        for (; h < tail; h++) {
            if (q[h] == ((0x20u << 23) | (1u << 22) | 2) && q[h + 1] == ctx) { *(volatile uint32_t *)st = q[h + 3]; }
            if (e && q[h] == ((0x3u << 29) | (0x3u << 27) | (0x2u << 24) | 4) && q[h + 2] == ctx) { *(volatile uint32_t *)st = q[h + 4]; }
        }
        head[e] = tail * 4; jobs++;
    }
    void tick() {
        for (int e = 0; e < 2; e++) {
            if (run[e] && !stuck && !gone && clockNs >= end[e]) { ring(e); run[e] = false; save[e] = true; end[e] = clockNs + saving; }
            if (save[e] && clockNs >= end[e]) {
                save[e] = false;
                if (uint32_t *h = page(lrc[e]) ? slot(e, 0x34) : nullptr) *h = head[e]; else CHECK(false, "the chip saves a context into memory that was given back");
                if (uint32_t *st = (uint32_t *)page(lrc[e]); st && stamps) { st[22] = clockNs / 52; st[23] = clockNs / 52 >> 32; }   // "Context Save Finished Timestamp"
            }
        }
    }
    uint32_t rd(uint32_t o) {
        if (gone) return ~0u;
        if (o == 0x130044) return r[0xa188] >> 16 & r[0xa188] & 1; if (o == 0x0d84) return r[0xa278] >> 16 & r[0xa278] & 1;
        if (o == 0x941c) return noReset ? 6 : 0; if (o == 0x220d0 || o == 0x20d0) return 2;
        return r[o];
    }
    void wr(uint32_t o, uint32_t v) {
        writes++; if (gone) return;
        if (o == 0x941c) { resets++; if (!noReset) { const int e = v == 2; run[e] = save[e] = false; } }
        r[o] = v;
        for (int e = 0; e < 2; e++) if (o == (e ? 0x2550u : 0x22550u)) {
            const uint32_t b = e ? 0x2000 : 0x22000, hi = r[b + 0x514];
            CHECK(!run[e] && !save[e], "a context is loaded while another one runs or is saved");
            lrc[e] = r[b + 0x510] & ~4095u; lastId = hi >> 5 & 0x7ff; lastInstance = hi >> 16 & 0x3f; ids.insert(lastId);
            CHECK(lastId && !lastInstance && hi >> 29 == (e ? 0u : 3u), "context descriptor %08x: id %u, engine instance %u", hi, lastId, lastInstance);
            run[e] = true; end[e] = clockNs + took;
        }
    }
} *chip;
static uint32_t R(volatile uint8_t *, uint32_t o) { return chip->rd(o); }
static void W(volatile uint8_t *, uint32_t o, uint32_t v) { chip->wr(o, v); }
static void simDelay(unsigned us) { for (unsigned t = 0; t < us; t += 10) { IODelay(us - t < 10 ? us - t : 10); chip->tick(); } }
#define IODelay simDelay
#define IOSleep(ms) simDelay((ms) * 1000)
static void clock_interval_to_deadline(uint32_t n, uint32_t scale, uint64_t *t) { *t = clockNs + n * (uint64_t)scale; }
static std::function<void()> onSleep; static unsigned naps;       // what the others do while a caller sleeps
static void IOLockSleepDeadline(IOLock *l, void *, uint64_t until, int) {
    IOLockUnlock(l); if (clockNs < until) simDelay((until - clockNs) / 1000 + 1);
    if (onSleep) { auto f = onSleep; onSleep = nullptr; f(); }
    if (++naps > 100000) { printf("  waits for ever\n"); fflush(stdout); _exit(1); }
    IOLockLock(l);
}

// ---- IOKit's other classes
struct Map : IOMemoryMap { size_t getLength() override { return 0x1000000; } };
struct Pci : IOPCIDevice {
    Map *mapDeviceMemoryWithRegister(int, int = 0) override { return refused() ? nullptr : new Map; }
    uint16_t device = 0xa7ad; uint16_t configRead16(int o) override { return o ? device : 0x8086; } uint8_t configRead8(int) { return 4; }
    bool master = true; void setBusMasterEnable(bool on) { master = on; }
};
#define IOPCIDevice Pci
struct IOExternalMethodArguments { uint32_t version, selector; const uint64_t *scalarInput; uint32_t scalarInputCount; const void *structureInput; uint32_t structureInputSize; Desc *structureInputDescriptor;
    uint64_t *scalarOutput; uint32_t scalarOutputCount; void *structureOutput; uint32_t structureOutputSize; Desc *structureOutputDescriptor; };
struct IOExternalMethodDispatch;
struct IOUserClient : IOService {
    bool ended;
    virtual bool initWithTask(task_t, void *, UInt32) { return !refused(); }
    virtual IOReturn clientClose() { return 0; } virtual IOReturn clientDied() { return 0; }
    virtual IOReturn externalMethod(uint32_t, IOExternalMethodArguments *, IOExternalMethodDispatch *, OSObject *, void *) { return 0; }
    virtual IOReturn clientMemoryForType(UInt32, IOOptionBits *, Desc **) { return 0; }
    bool waits() { auto *p = (OSNumber *)getProperty("IOUserClientDefaultLocking"); return !p || p->v; }   // a close waits for a call that is out
    bool terminate(IOOptionBits = 0) override { if (inactive) return true; inactive = true; stop(under); under = nullptr; return true; }
};
#undef OSDeclareDefaultStructors
#define OSDeclareDefaultStructors(T)


#define copyMatchingService(m) getProvider() ? nullptr : nullptr
#define withCStringNoCopy withCString
#define callPlatformFunction(name, ...) callPlatformFunction(name->getCStringNoCopy(), __VA_ARGS__)
#define private public
#include "driver.inc"
#undef private

// ---- a program
struct Program {
    AnathemaXeUserClient *u; AnathemaXe *d; bool closed;
    explicit Program(AnathemaXe *dev) : u(nullptr), d(dev), closed(false) {
        if (refused()) return;
        u = new AnathemaXeUserClient;
        if (!u->initWithTask(programTask, nullptr, AGPU_CLIENT_TYPE)) { u->release(); u = nullptr; return; }
        u->under = dev;
        if (!u->start(dev)) { u->under = nullptr; u->release(); u = nullptr; }
    }
    IOReturn call(uint32_t sel, const void *in, size_t n, void *out = nullptr, size_t m = 0, const uint64_t *si = nullptr, unsigned sn = 0, uint64_t *so = nullptr, unsigned son = 0) {
        IOExternalMethodArguments a = {}; a.structureInput = in; a.structureInputSize = n; a.structureOutput = out; a.structureOutputSize = m; a.scalarInput = si; a.scalarInputCount = sn; a.scalarOutput = so; a.scalarOutputCount = son;
        return u->externalMethod(sel, &a, nullptr, nullptr, nullptr);
    }
    IOReturn vm() { agpu_vm_init v = {0x7fffc0000000ull, 0x40000000ull}; return call(AGPU_VM_INIT, &v, sizeof v); }
    uint32_t bo(uint64_t size, IOReturn *rc = nullptr) { agpu_bo_new n = {}; n.info.domain = AGPU_BO_DOMAIN_GART; n.info.size = size; const IOReturn r = call(AGPU_BO_NEW, &n, sizeof n, &n, sizeof n); if (rc) *rc = r; return r ? 0 : n.info.handle; }
    uint32_t import(uint64_t at, uint64_t size, IOReturn *rc = nullptr) { agpu_bo_from_user f = {at, size}; agpu_bo_info i = {}; const IOReturn r = call(AGPU_BO_FROM_USER, &f, sizeof f, &i, sizeof i); if (rc) *rc = r; return r ? 0 : i.handle; }
    IOReturn bind(uint32_t h, uint64_t va, uint64_t range, uint64_t off = 0) { agpu_vm_bind_op o = {}; o.op = h ? AGPU_VM_BIND_OP_MAP : AGPU_VM_BIND_OP_UNMAP; o.handle = h; o.addr = va; o.range = range; o.bo_offset = off; agpu_vm_bind b = {}; b.op_count = 1; b.op_ptr = (uintptr_t)&o; return call(AGPU_VM_BIND, &b, sizeof b); }
    IOReturn close(uint32_t h) { uint64_t a = h; return call(AGPU_BO_CLOSE, nullptr, 0, nullptr, 0, &a, 1); }
    int channel(bool render, IOReturn *rc = nullptr) { agpu_channel_alloc c = {}; c.tt_ctxdma_handle = render ? AGPU_ENGINE_RUNLIST_GR : AGPU_ENGINE_RUNLIST_CE; const IOReturn r = call(AGPU_CHANNEL_ALLOC, &c, sizeof c, &c, sizeof c); if (rc) *rc = r; return r ? -1 : c.channel; }
    IOReturn channelFree(uint64_t c) { return call(AGPU_CHANNEL_FREE, nullptr, 0, nullptr, 0, &c, 1); }
    uint32_t sync() { uint64_t v = 0, h = 0; return call(AGPU_SYNC_CREATE, nullptr, 0, nullptr, 0, &v, 1, &h, 1) ? 0 : h; }
    IOReturn exec(uint32_t c, uint32_t sync, uint64_t value, uint64_t va = 0x10000) {
        agpu_exec_push p = {va, 20, 0}; agpu_sync s = {AGPU_SYNC_TIMELINE, sync, value}; agpu_exec e = {}; e.channel = c; e.push_count = 1; e.sig_count = sync ? 1 : 0; e.push_ptr = (uintptr_t)&p; e.sig_ptr = (uintptr_t)&s;
        return call(AGPU_EXEC, &e, sizeof e);
    }
    IOReturn wait(uint32_t sync, uint64_t value, uint64_t ns) { struct { agpu_sync_wait w; agpu_sync_point p; } w = {{ns, AGPU_SYNC_WAIT_ALL, 1}, {sync, 0, value}}; uint64_t o; return call(AGPU_SYNC_WAIT, &w, sizeof w, nullptr, 0, nullptr, 0, &o, 1); }
    void end(bool calling = false) {                     // the program is gone. calling: while one of its threads is in a call
        CHECK(!calling || !u->waits(), "a program in a call that waits cannot be ended"); if (calling && u->waits()) { printf("FAILED\n"); fflush(stdout); _exit(1); }
        if (!closed) { closed = true; u->clientDied(); }
    }
    ~Program() { if (!u) return; end(); u->release(); }
};
static Pci *slot;
static AnathemaXe *load() {

    if (refused()) return nullptr;
    auto *d = new AnathemaXe; if (!d->init(nullptr)) { d->release(); return nullptr; }
    d->under = slot;
    if (!d->start(slot)) { d->under = nullptr; d->release(); return nullptr; }
    return d;
}
static void unload(AnathemaXe *d) { d->stop(slot); d->under = nullptr; d->release(); }
struct Fresh { Chip c = {}; Fresh() { chip = &c; c.took = 300000; onSleep = nullptr; naps = 0; clockNs += 10000000000ull; args = {{"anametal", 1}}; program.clear(); } ~Fresh() { for (auto &p : slot->properties) p.second->release(); slot->properties.clear(); } };
#define SECTION(name) printf("%s\n", name); fflush(stdout)

static void draw(AnathemaXe *d) {                        // what a program does, both engines
    Program p(d); if (!p.u) return;
    if (p.vm()) return;
    const uint32_t code = p.bo(4096), data = p.bo(12288), s = p.sync();
    if (code && data && !p.bind(code, 0x10000, 4096) && !p.bind(data, 0x20000, 12288)) {
        for (int e = 0; e < 2; e++) {
            const int c = p.channel(e); if (c < 0) continue;
            for (uint64_t j = 1; j <= 3; j++) if (s && !p.exec(c, s, e * 10 + j)) CHECK(!p.wait(s, e * 10 + j, 1000000000), "a job that ran is not seen");
            CHECK(!p.channelFree(c), "a channel with nothing to do is not freed");
        }
        p.close(data);
    }
}

int main(int argc, char **argv) {
    loud = argc > 1; std::map<uint64_t, uint8_t *> pages; dmaPages = &pages; dmaNext = 0x10000000; slot = new Pci;

    SECTION("nothing without the switch");
    { Fresh f; args.clear(); CHECK(!load() && !f.c.writes, "without anametal"); args = {{"anametal", 0}}; CHECK(!load() && !f.c.writes, "anametal=0"); }

    SECTION("jobs on both engines, memory refused in turn, loaded and unloaded each time");
    everyPlace("draw", [&](bool) { Fresh f; auto *d = load(); if (!d) return; draw(d); unload(d); CHECK(!oids, "%d sysctls left", oids); if (!place) CHECK(f.c.jobs == 6, "%u of 6 jobs", f.c.jobs); });
    CHECK(pages.empty(), "%zu pages left", pages.size());

    SECTION("a channel's pages live until its context is saved; ids of 5000 channels");
    place = 0;
    {
        const int before = bad; Fresh f; auto *d = load(); { Program p(d); p.vm(); const uint32_t code = p.bo(4096), s = p.sync(); p.bind(code, 0x10000, 4096);
        const int keep = p.channel(false); p.exec(keep, s, 1); const uint32_t kept = f.c.lastId;
        for (uint64_t i = 2; i <= 5000 && bad == before; i++) {
            const int c = p.channel(i & 1); CHECK(c >= 0, "channel %d", (int)i); if (c < 0) break;
            CHECK(!p.exec(c, s, i), "job %d", (int)i); CHECK(f.c.lastId != kept, "an id that is taken"); CHECK(!p.channelFree(c), "free %d", (int)i);
            simDelay(300);
        }
        CHECK(f.c.ids.size() == 2047, "%zu different ids", f.c.ids.size()); }
        unload(d);
    }
    SECTION("no context is loaded while the last one is saved: jobs of any length, one or several channels and programs");
    for (int stamps = 1; stamps >= 0; stamps--) for (unsigned save : {30, 100, 350}) for (unsigned us : {20, 300, 390, 600, 3000}) for (int mix = 0; mix < 4; mix++) {
        Fresh f; f.c.stamps = stamps; f.c.saving = save * 1000; f.c.took = us * 1000; const int before = bad; auto *d = load(); const unsigned first = f.c.jobs;
        {   Program p(d), q(d); Program *who[] = {&p, &p, mix == 2 ? &q : &p}; int c[3]; uint32_t s[3];
            for (Program *i : {&p, &q}) { i->vm(); i->bind(i->bo(4096), 0x10000, 4096); }
            for (int i = 0; i < 3; i++) { c[i] = who[i]->channel(mix != 3 || i != 1); s[i] = who[i]->sync(); }     // 3: both engines
            for (unsigned j = 1; j <= 24 && bad == before; j++) {
                const int i = mix ? j % 3 : 0; CHECK(!who[i]->exec(c[i], s[i], j), "job %u", j);
                if (j % 4 == 0) CHECK(!who[i]->wait(s[i], j, 1000000000), "job %u is not seen", j);
                if (j % 8 == 0) simDelay(1000);          // the program does something else
            }
            simDelay(5000);
        }
        CHECK(f.c.jobs - first == 24, "%u of 24 jobs ran", f.c.jobs - first);
        if (bad != before) printf("  jobs of %u us, saved in %u us, %s, mix %d\n", us, save, stamps ? "the chip says when" : "it does not say when", mix);
        unload(d);
    }
    SECTION("a program's own memory: what is taken, what is not, how much");
    {
        Fresh f; const int before = bad; auto *d = load(); { Program p(d); p.vm(); IOReturn rc;
        program[0x200000000] = {16, true, true}; program[0x210000000] = {16, false, true}; program[0x220000000] = {16, true, false}; program[0x230000000] = {1u << 19, true, false};
        const uint32_t own = p.import(0x200000000, 0x10000); CHECK(own && wired == 1, "its own memory"); CHECK(!p.bind(own, 0x40000, 0x10000), "bound"); CHECK(p.bind(own, 0x40000, 0x10000, 0x1000), "bound over the end");
        CHECK(!p.import(0x210000000, 0x10000, &rc) && rc == kIOReturnNotPermitted, "what is not its own is taken (%d)", rc);
        CHECK(!p.import(0x220000000, 0x10000) && wired == 1, "one page many times in one buffer");
        wiredMost = 0; CHECK(!p.import(0x230000000, 1ull << 31) && wiredMost <= 32768, "%d pages wired at once", wiredMost);
        CHECK(!p.import(0, 0x1000) && !p.import(0x200000800, 0x1000) && !p.import(0x200000000, 0x800) && !p.import(0x200000000, 0) && !p.import(~0xfffull, 0x2000), "odd addresses and sizes");
        caller = 8; CHECK(!p.import(0x200000000, 0x1000), "for another program"); caller = programTask;
        CHECK(!p.close(own) && wired == 1, "a bound buffer keeps its pages"); CHECK(!p.bind(0, 0x40000, 0x10000) && !wired, "and gives them back");
        Program *q[5]; unsigned n = 0; for (auto *&i : q) { i = new Program(d); i->vm(); for (int k = 0; k < 4096; k++) n += i->import(0x200000000, 0x1000) != 0; }
        CHECK(n == 16384 && wired == 16384, "%u buffers over one page", n); for (auto *i : q) delete i;
        CHECK(!wired, "%d still wired", wired); CHECK(p.import(0x200000000, 0x1000), "none after others went"); }
        CHECK(!wired, "%d still wired", wired); unload(d); if (bad == before) printf("ok\n");
    }

    SECTION("unloaded while a program has it open, and a job runs");
    {
        Fresh f; const int before = bad, o = objects, l = locks; auto *d = load(); auto *p = new Program(d); p->vm();
        const uint32_t code = p->bo(4096), s = p->sync(); p->bind(code, 0x10000, 4096); const int c = p->channel(1); CHECK(!p->exec(c, s, 1), "a job");
        p->u->terminate(); unload(d); const unsigned w = f.c.writes;     // IOKit ends the clients first
        CHECK(!oids, "%d sysctls left", oids); CHECK(p->bo(4096) == 0 && p->wait(s, 1, 1000) == kIOReturnNotReady, "a call after the driver went");
        p->closed = true; delete p; CHECK(f.c.writes == w, "registers written after the unload");
        CHECK(pages.empty(), "%zu pages left", pages.size()); CHECK(locks == l, "%d locks left", locks - l); if (bad == before) printf("ok\n");
    }

    SECTION("a program ended while it waits without an end");
    {
        Fresh f; const int before = bad; auto *d = load(); { Program p(d); p.vm(); const uint32_t s = p.sync();
        onSleep = [&] { p.end(true); }; const IOReturn rc = p.wait(s, 1, UINT64_MAX); CHECK(rc == kIOReturnAborted, "the wait returned %d", rc); }
        unload(d); CHECK(pages.empty(), "%zu pages left", pages.size()); if (bad == before) printf("ok\n");
    }

    SECTION("a job that never ends, the engine reset works: everything comes back, and the next program can draw");
    {
        Fresh f; const int before = bad; auto *d = load(); { Program p(d); p.vm(); const uint32_t code = p.bo(1 << 20), s = p.sync(); p.bind(code, 0x10000, 4096);
        const int c = p.channel(1); f.c.stuck = true; CHECK(!p.exec(c, s, 1), "a job"); }
        CHECK(f.c.resets == 1, "%u resets", f.c.resets); f.c.stuck = false; const unsigned j = f.c.jobs; draw(d); CHECK(f.c.jobs == j + 6, "%u jobs after it", f.c.jobs - j);
        unload(d); CHECK(pages.empty(), "%zu pages left", pages.size()); if (bad == before) printf("ok\n");
    }

    SECTION("the engine does not come back, or the whole chip is gone: its pages stay, nobody waits for it again");
    for (int gone = 0; gone < 2; gone++) {
        Fresh f; const int before = bad; auto *d = load(); { Program p(d), q(d); p.vm(); q.vm(); const uint32_t code = p.bo(1 << 20), s = p.sync(), s2 = q.sync(); p.bind(code, 0x10000, 4096); q.bind(q.bo(4096), 0x10000, 4096);
        const int c = p.channel(1), c2 = q.channel(1); f.c.stuck = f.c.noReset = true; CHECK(!p.exec(c, s, 1), "a job"); if (gone) f.c.gone = true;
        p.end(); CHECK(pages.size() >= 256, "the job can still reach its program's %d pages, and %zu are left", 256, pages.size());
        const uint64_t t = clockNs; CHECK(q.exec(c2, s2, 1), "a job for an engine that is lost"); CHECK(clockNs - t < 200000000, "the next program waits %llu ms", (clockNs - t) / 1000000);
        f.c.stuck = f.c.gone = f.c.noReset = false; simDelay(5000); }                                // the old job ends after all
        unload(d); pages.clear(); if (bad == before) printf("ok\n");
    }

    SECTION("a million odd calls");
    {
        Fresh f; const int before = bad; auto *d = load(); f.c.took = 1000; uint64_t x = 88172645463325252ull; auto rnd = [&] { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return x; };
        const uint64_t odd[] = {0, 1, 2, 3, 7, 8, 15, 16, 17, 255, 256, 257, 1023, 1024, 1025, 4095, 4096, 4097, 8192, 0x10000, 0x7fffffff, 0x80000000, 0xffffffff, 0x100000000, 1ull << 47, (1ull << 48) - 4096, 1ull << 48, 1ull << 63, ~0ull, ~0xfffull};
        const unsigned nOdd = sizeof odd / sizeof *odd; unsigned good = 0;
        for (int round = 0; round < 50; round++) { Program p(d); p.vm(); p.bind(p.bo(8192), 0x10000, 8192); p.channel(1); p.channel(0); p.sync();
            for (int i = 0; i < 20000; i++) {
                uint64_t in[16], ptrs[128], si[3], so[3]; uint8_t out[256];
                for (auto &v : ptrs) v = rnd() % 3 ? odd[rnd() % nOdd] : rnd() % 5;
                for (auto &v : in) v = rnd() % 4 == 0 ? (uintptr_t)ptrs : rnd() % 3 ? odd[rnd() % nOdd] : rnd() % 5 | (rnd() % 5) << 32;
                for (auto &v : si) v = rnd() % 2 ? odd[rnd() % nOdd] : rnd() % 5;
                stack = {(uintptr_t)ptrs, (uintptr_t)(ptrs + 128)}; const unsigned sel = rnd() % 32; if (sel == AGPU_SYNC_WAIT) in[0] = rnd() % 1000;
                const size_t n = rnd() % 5 ? rnd() % (sizeof in + 1) : 0, m = rnd() % 5 ? rnd() % (sizeof out + 1) : 0;
                std::vector<uint8_t> ib((uint8_t *)in, (uint8_t *)in + n), ob(m);        // of just that size, so that a byte too much is seen
                std::vector<uint64_t> sib(si, si + rnd() % 4), sob(rnd() % 4);
                good += !p.call(sel, n ? ib.data() : nullptr, n, m ? ob.data() : nullptr, m, sib.empty() ? nullptr : sib.data(), sib.size(), sob.empty() ? nullptr : sob.data(), sob.size());
            }
        }
        stack = {}; CHECK(logLines < 1000, "%u lines in the log", logLines.load()); unload(d); CHECK(good > 1000, "only %u calls did anything", good); CHECK(pages.empty(), "%zu pages left", pages.size()); if (bad == before) printf("ok, %u of them did something\n", good);
    }
    SECTION("the chips of the list start and tell a program what is fused; any other one is left alone");
    {   // a7a8 as reported from an i5-13420H: 3 dual subslices, 48 EUs (0x9134: a set bit is a pair of EUs that is off), 1400 MHz.
        // Which three of the subslices is not known, nor are the other chips' values: those are made up (46a8: the whole chip, 96 EUs, 1250 MHz, as Intel
        // lists an i7-1265U)
        const struct { uint16_t device; uint32_t dss, euOff, cap; unsigned eus, mhz; } cs[] = {{0xa7ad, 0x0f, 0, 0x00060d1a, 64, 1300}, {0xa7a8, 0x07, 0, 0x00060d1c, 48, 1400}, {0x9a40, 0x07, 0, 0x00060d1a, 48, 1300}, {0x9a49, 0x07, 0, 0x00060d1a, 48, 1300}, {0x9a78, 0x07, 0, 0x00060d1a, 48, 1300}, {0x46a6, 0x07, 0, 0x00060d1a, 48, 1300}, {0x46a8, 0x3f, 0, 0x00060d19, 96, 1250}, {0x4626, 0x07, 0, 0x00060d1a, 48, 1300}, {0x4628, 0x07, 0, 0x00060d1a, 48, 1300}};
        for (auto &c : cs) {
            Fresh f; slot->device = c.device; f.c.r[0x913c] = c.dss; f.c.r[0x9134] = c.euOff; f.c.r[0x145998] = c.cap; auto *d = load();
            CHECK(d, "%04x does not start", c.device); if (!d) continue;
            { Program p(d); auto get = [&](uint64_t k) { uint64_t v = ~0ull; CHECK(!p.call(AGPU_GETPARAM, nullptr, 0, nullptr, 0, &k, 1, &v, 1), "parameter %llx refused", (unsigned long long)k); return v; };
              const unsigned eus = __builtin_popcount(get(0x1000913c) & 0xff) * __builtin_popcount(~get(0x10009134) & 0xff) * 2;
              CHECK(get(AGPU_PARAM_PCI_DEVICE) == c.device && eus == c.eus, "%04x: device %llx, %u EUs", c.device, (unsigned long long)get(AGPU_PARAM_PCI_DEVICE), eus); }
            CHECK((f.c.r[0xa008] >> 23) * 50 / 3 == c.mhz, "%04x: asks for %u MHz", c.device, (f.c.r[0xa008] >> 23) * 50 / 3); draw(d); unload(d);
        }
        for (unsigned id = 0; id < 0x10000; id += id >= 0xa700 && id < 0xa7ff ? 1 : 0xff) if (id != 0xa7ad && id != 0xa7a8 && id != 0x9a40 && id != 0x9a49 && id != 0x9a78 && id != 0x46a6 && id != 0x46a8 && id != 0x4626 && id != 0x4628) {
            Fresh f; slot->device = id; auto *d = load(); CHECK(!d && !f.c.writes, "%04x is taken", id); if (d) unload(d); }
        slot->device = 0xa7ad;
    }
    CHECK(pages.empty(), "%zu pages left", pages.size());
    printf(bad ? "AnathemaXe: %d FAILED\n" : "AnathemaXe: ok\n", bad); return bad != 0;
}
