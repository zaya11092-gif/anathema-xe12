#include <algorithm>
/*
 * clientcheck.cpp: the whole GPU user client on the build machine: src/kext/gpuclient.cpp, gpusync.cpp, surffence.cpp and
 * src/nvos/accel.c as they are, over the model of RM and the GPU in rmmodel.h, driven by tools/agpu-smoke.c (the program that
 * runs on a card) and by the limits of the interface.
 *
 * Every call into the client runs on a stack of the kernel's size with nothing mapped below it, less what IOKit has used
 * by then; at each RM call 12 KiB must be left, which is what NVIDIA's driver gives RM on Linux (NV_STACK_SIZE in nv.h).
 * Its first use: VM_BIND kept 16 KiB of arrays on the stack and panicked the first guest that reached it on a card.
 *
 *   clientcheck [-v]       all of it. -v: the driver's log lines
 *   clientcheck -v N       only the short run in which RM refuses its N-th call
 *
 * SPDX-License-Identifier: MIT
 */
#include "kern.h"
#include <atomic>
#include <errno.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <vector>
#define private public          /* to say that the GPU is up */
#include "../../src/kext/kext.h"
#undef private
#ifndef GPUCLIENT
#define GPUCLIENT "../../src/kext/gpuclient.cpp"
#endif
#include "../../src/accel.h"
#include "../../src/kext/gpusync.h"
static bool deviceStuck, &stuck = deviceStuck;                // could not be stopped: may still use memory
static bool noBind;                     // no memory for the next binds of a sync object to work
static int keepPages(void) { return deviceStuck || nvc_accel_keep_pages(); }
static int deviceReady(void) { return !deviceStuck && nvc_accel_ready(); }
static bool bindSync(GSync *s, uint64_t point, GFenceCtx *c, uint64_t seq) { return !noBind && gsync_bind(s, point, c, seq); }
#define nvc_accel_keep_pages keepPages
#define nvc_accel_ready deviceReady
#define gsync_bind bindSync
#include GPUCLIENT
#undef nvc_accel_keep_pages
#undef nvc_accel_ready
#undef gsync_bind
#ifdef NVCLEAN_GPULIMIT_H
#define LIMITS 1
#else
#define LIMITS 0        /* a driver from before the limits: only the parts that need none */
#endif

uid_t test_uid;
bool test_console = true;
int test_tasks;
static int64_t clientArg = -1;      // nvc_gpuclient; -1: not in the boot line
static struct { const char *name; uint64_t value; } bootArgs[5];    // more boot args a part sets before its first connection
static task_t program = (task_t)2;  // who opens connections
IOReturn IOUserClient::clientHasPrivilege(task_t, const char *) { return test_console ? kIOReturnSuccess : kIOReturnNotPrivileged; }

extern "C" {
void clientcheck_rm_init(void);
int model_gpu(void), model_clean(void), model_memories(void), smoke_main(int argc, char **argv);
#define FAM4(gb20x, turing, ampere, ada) (model_turing == 3 ? ada : model_turing == 2 ? ampere : model_turing ? turing : gb20x)
#define FAM(gb20x, turing, ampere) FAM4(gb20x, turing, ampere, ampere)
extern "C" int model_off_runlist(void);
extern int model_limit_ms, model_report_ms, model_off_waits, model_sched_ms, model_no_run, model_given_up, model_turing, model_gb205, model_ops, model_fail_op, model_interrupts, model_hang, model_dumps, model_refuse, model_endless, model_interleaved;
extern "C" void model_fall_off(void);
extern "C" void model_call(void);
extern "C" int model_channels(int level), model_bound(void);
extern "C" void model_slow_all(int was, int ms);
extern "C" int model_start_short, model_pieces;
extern "C" int model_slow_ms, model_solid, model_next_any, model_late_error;
}

static const size_t kStack = STACK, kIOKit = 1536, kRm = 12288;      // IOKit's frames: measured in a panic's backtrace
static bool verbose;
static std::atomic<int> fails{0};
static std::atomic<size_t> least{kStack};
static thread_local const char *inCall = "no call";
static thread_local char *stackLow;
static void fail(const char *what, int line) { printf("clientcheck: FAILED %s (line %d, in %s)\n", what, line, inCall); fflush(stdout); fails++; }
#define CHECK(c) do { if (!(c)) fail(#c, __LINE__); } while (0)
#include "speed.h"

// ---- the kernel's stack --------------------------------------------------------------------------------------------------
struct Entry { void (*fn)(void *); void *arg; ucontext_t back, on; };
static thread_local Entry *entry;
static void trampoline() { Entry *e = entry; e->fn(e->arg); }
static void overflow(int, siginfo_t *si, void *)
{
    char m[160];
    char *a = (char *)si->si_addr;
    bool ours = stackLow && a < stackLow + kStack && a >= stackLow - 65536;
    int n = snprintf(m, sizeof m, "clientcheck: FAILED %s in %s\n", ours ? "kernel stack overflow" : "bad access", inCall);
    if (write(1, m, (size_t)n)) {}
    _exit(3);
}
static void onKernelStack(const char *what, void (*fn)(void *), void *arg)
{
    static thread_local char *low;
    if (!low) {
        stack_t alt = {};
        alt.ss_size = 65536; alt.ss_sp = malloc(alt.ss_size);
        sigaltstack(&alt, nullptr);
        low = (char *)mmap(nullptr, 65536 + kStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        mprotect(low, 65536, PROT_NONE);
        low += 65536;
    }
    Entry e = { fn, arg, {}, {} };
    const char *was = inCall;
    inCall = what; stackLow = low; entry = &e;
    getcontext(&e.on);
    e.on.uc_stack.ss_sp = low; e.on.uc_stack.ss_size = kStack - kIOKit; e.on.uc_link = &e.back;
    makecontext(&e.on, trampoline, 0);
    swapcontext(&e.back, &e.on);
    stackLow = nullptr; inCall = was;
}

// ---- the kernel ------------------------------------------------------------------------------------------------------------
static std::atomic<long> allocs{0}, buffers{0};      // buffers: IOBufferMemoryDescriptors alive
void *kern_alloc(size_t n)
{
    size_t *p = (size_t *)calloc(1, n + 16);
    p[0] = n; p[1] = 0x6b65726e;
    allocs++;
    return p + 2;
}
void kern_free(void *v, size_t n)
{
    size_t *p = (size_t *)v - 2;
    CHECK(v && p[1] == 0x6b65726e && p[0] == n);
    p[1] = 0;
    allocs--;
    free(p);
}
int copyin(user_addr_t from, void *to, size_t n) { if (from < 4096) return EFAULT; memcpy(to, (void *)from, n); return 0; }
extern "C" uint64_t model_ns(void);
extern "C" int model_fair;
static uint64_t now(void) { return model_ns(); }

struct IOLock { pthread_mutex_t m; pthread_cond_t c; uint64_t since; };
static thread_local int held;
// The longest any thread kept any lock, in its own processor time, so that a busy machine changes nothing
static std::atomic<bool> timeLocks{false};
static std::atomic<uint64_t> longestHold{0};
static uint64_t cpuNow(void) { timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static void taken(IOLock *l) { l->since = timeLocks ? cpuNow() : 0; }
static void leaving(IOLock *l)
{
    if (!timeLocks || !l->since) return;
    const uint64_t t = cpuNow() - l->since;
    for (uint64_t m = longestHold; t > m && !longestHold.compare_exchange_weak(m, t);) {}
}
IOLock *IOLockAlloc(void)
{
    IOLock *l = (IOLock *)calloc(1, sizeof *l);
    pthread_mutexattr_t a; pthread_condattr_t c;
    pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_ERRORCHECK); pthread_mutex_init(&l->m, &a);
    pthread_condattr_init(&c); pthread_condattr_setclock(&c, CLOCK_MONOTONIC); pthread_cond_init(&l->c, &c);
    return l;
}
void IOLockFree(IOLock *l) { CHECK(!pthread_mutex_destroy(&l->m)); free(l); }
void IOLockLock(IOLock *l) { if (pthread_mutex_lock(&l->m)) { fail("a lock taken twice", __LINE__); _exit(3); } held++; taken(l); }
void IOLockUnlock(IOLock *l) { leaving(l); CHECK(!pthread_mutex_unlock(&l->m)); held--; }
void IOLockWakeup(IOLock *l, void *, bool) { pthread_cond_broadcast(&l->c); }
int IOLockSleep(IOLock *l, void *, int) { CHECK(held == 1); leaving(l); pthread_cond_wait(&l->c, &l->m); taken(l); return THREAD_AWAKENED; }
static std::atomic<pthread_t> signalled{};       // this thread has a signal: a sleep that can be interrupted ends at once
int IOLockSleepDeadline(IOLock *l, void *, uint64_t d, int how)
{
    if (how == THREAD_ABORTSAFE && signalled.load() == pthread_self()) return THREAD_INTERRUPTED;
    CHECK(held == 1);
    leaving(l);
    int late;
    do {                        // with model_fair the time may have stood still meanwhile
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        const uint64_t at = now(), till = (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec + (d > at ? d - at : 0);
        t = { (time_t)(till / 1000000000ull), (long)(till % 1000000000ull) };
        late = pthread_cond_timedwait(&l->c, &l->m, &t);
    } while (late && now() < d);
    taken(l);
    return late ? THREAD_TIMED_OUT : THREAD_AWAKENED;
}
void IOSleep(unsigned ms) { usleep(ms * 20); }       // only bounded polls use it: 50 times as fast here
void clock_interval_to_deadline(uint32_t n, uint32_t scale, uint64_t *d) { *d = now() + (uint64_t)n * scale; }

IOMemoryDescriptor *IOMemoryDescriptor::withAddressRange(uint64_t phys, uint64_t n, IOOptionBits, task_t t)
{
    IOMemoryDescriptor *d = OSTypeAlloc(IOMemoryDescriptor);
    d->phys = phys; d->length = n;
    if (t) d->range = (uint8_t *)phys;
    allocs++;
    return d;
}
static IOMemoryMap *kernelMap;
// The kernel's side of a program's own memory: only what the program may write itself can be wired for writing, and what is
// wired stays when the program unmaps it. (mremap of size 0 makes a second view of shared memory.)
static std::atomic<long> wired{0}, kernelMaps{0};
static uint8_t *lastWired;
// Physical pages: the kernel's view's addresses, but with onePages set the next memory is so many pages, mapped again and again. xnu
// counts how often a page is wired in 16 bits, and a panic is what follows the last one.
static std::atomic<uint64_t> onePages{0};
static std::atomic<long> pageWires{0}, pageWiresPeak{0};
static int unowned;                     // wired without a reference on the memory: once the program unmaps it, the kernel's one thread for such memory waits
static bool byDriver;                      // the next memory is what a driver shows by its physical address
static void (*meanwhile)(void);         // what another thread of the program does between the check and prepare()
static bool region(uint64_t at, uint64_t *to, bool *writable, bool *file)
{
    char line[512], perm[8], path[256];
    uint64_t from = 0;
    bool found = false;
    FILE *f = fopen("/proc/self/maps", "r");
    while (!found && fgets(line, sizeof line, f)) {
        path[0] = 0;
        if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %255s", &from, to, perm, path) >= 3 && from <= at && at < *to) {
            found = true; *writable = perm[0] == 'r' && perm[1] == 'w'; *file = path[0] == '/' && strcmp(path, "/dev/zero");     // that is shared memory without a file
        }
    }
    fclose(f);
    return found;
}
static uint8_t *viewOf(uint8_t *p, uint64_t n)        // nullptr if not all of it is there
{
    bool w, f;
    for (uint64_t at = (uint64_t)p, to = 0; at < (uint64_t)p + n; at = to) if (!region(at, &to, &w, &f)) return nullptr;
    void *v = mremap(p, 0, n, MREMAP_MAYMOVE);
    return v == MAP_FAILED ? nullptr : (uint8_t *)v;
}
IOMemoryDescriptor *IOMemoryDescriptor::withAddressRanges(IOAddressRange *r, uint32_t n, IOOptionBits how, task_t t)
{
    CHECK(n == 1 && t);
    uint8_t *view = how & kIOMemoryPersistent ? viewOf((uint8_t *)r->address, r->length) : nullptr;
    if (how & kIOMemoryPersistent && !view) return nullptr;
    IOMemoryDescriptor *d = withAddressRange(r->address, r->length, how, t);
    d->held = view;
    return d;
}
bool IOMemoryDescriptor::wireUser(int how)
{
    uint64_t at = (uint64_t)(held ? held : range), end = at + length, to = 0;
    bool w = false, file;
    CHECK(how == kIODirectionInOut);
    if (void (*fn)(void) = meanwhile) { meanwhile = nullptr; fn(); }
    for (; at < end; at = to) if (!region(at, &to, &w, &file) || !w) return false;
    bytes = viewOf(held ? held : range, length);
    CHECK(bytes);
    if (!held) unowned++;
    if ((repeat = onePages)) {
        const long now = pageWires += (long)(length / 4096 / repeat);
        for (long was = pageWiresPeak; now > was && !pageWiresPeak.compare_exchange_weak(was, now); ) ;
        CHECK(now < 65536);         // panic: vm_page_wire: wire count overflow
        usleep(2000);
    }
    lastWired = bytes;
    wired += (long)length;
    return true;
}
void IOMemoryDescriptor::unwireUser() { if (repeat) pageWires -= (long)(length / 4096 / repeat); munmap(bytes, length); bytes = nullptr; wired -= (long)length; }
IOMemoryMap *IOMemoryDescriptor::createMappingInTask(task_t t, uint64_t, IOOptionBits how, uint64_t, uint64_t)
{
    CHECK(t == kernel_task && how == (kIOMapAnywhere | kIOMapReadOnly));
    uint8_t *view = viewOf(held ? held : range, length);
    if (!view) return nullptr;
    IOMemoryMap *m = OSTypeAlloc(IOMemoryMap);
    m->at = view; m->length = length; allocs++;
    kernelMaps++; kernelMap = m;
    return m;
}
void IOMemoryMap::free() { munmap(at, length); allocs--; kernelMaps--; kernelMap = nullptr; OSObject::free(); }
extern "C" { vm_map_t kernel_map = (vm_map_t)7; }
extern "C" kern_return_t mach_vm_region(vm_map_t map, mach_vm_address_t *at, mach_vm_size_t *size, vm_region_flavor_t, vm_region_info_t info, mach_msg_type_number_t *, mach_port_t *)
{
    auto *x = (vm_region_extended_info_data_t *)info;
    uint64_t to = 0; bool w, file = false;
    // the kernel's mapping it must be: what the program has at its addresses can change
    CHECK(map == kernel_map && kernelMap && *at >= kernelMap->getAddress() && *at < kernelMap->getAddress() + kernelMap->length);
    if (!region(*at, &to, &w, &file)) return 1;
    *size = to - *at; x->external_pager = file; x->share_mode = byDriver ? SM_EMPTY : SM_COW;
    return 0;
}
task_t current_task(void) { return program; }
IOMemoryDescriptor *IOMemoryDescriptor::forUser(const void *p, uint64_t n)
{
    IOMemoryDescriptor *d = withAddressRange(0, n, 0, TASK_NULL);
    d->bytes = (uint8_t *)p;
    return d;
}
void IOMemoryDescriptor::free() { CHECK(!prepared); if (held) munmap(held, length); allocs--; OSObject::free(); }
static bool plainPages;                 // for very many buffers, whose pages no program looks at: no file for each
IOBufferMemoryDescriptor *IOBufferMemoryDescriptor::inTaskWithPhysicalMask(task_t, IOOptionBits, uint64_t n, uint64_t)
{
    IOBufferMemoryDescriptor *d = OSTypeAlloc(IOBufferMemoryDescriptor);
    // pages of a memory file: a program's mapping of them is a view of its own, at an address of its own, which can go away
    // under it (as on the card), while the kernel's view stays
    if (plainPages) { d->length = n; d->bytes = (uint8_t *)calloc(1, n); allocs++; buffers++; return d; }
    d->length = n; d->fd = memfd_create("iobmd", MFD_CLOEXEC);
    CHECK(d->fd >= 0 && !ftruncate(d->fd, (off_t)n));
    d->bytes = (uint8_t *)mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, 0);
    CHECK(d->bytes != MAP_FAILED);
    memset(d->bytes, 0xa5, n);
    allocs++; buffers++;
    return d;
}
void IOBufferMemoryDescriptor::free() { if (fd < 0) ::free(bytes); else { munmap(bytes, length); close(fd); } buffers--; IOMemoryDescriptor::free(); }

NVCleanGPU *NVCleanGPU::create(IOPCIDevice *, const nvc_gpu_desc *) { return nullptr; }
void NVCleanGPU::free() {}
static NVCleanGPU gpu;

extern "C" {
void *mk_alloc(size_t n) { return kern_alloc(n); }
void mk_free(void *p, size_t n) { kern_free(p, n); }
uint64_t mk_now_ns(void) { return now(); }
// the display pipe is not part of this check
extern "C++" IOReturn scan_twin(const void *, uint32_t, uint32_t, nvc_accel_conn *, uint64_t, uint64_t, uint32_t, uint64_t *state) { *state = 0; return kIOReturnNotPrivileged; }
extern "C++" void scan_twin_gone(const void *) {}
static int busyAsked;
extern "C++" IOReturn scan_busy(const void *, uint32_t, uint64_t, bool) { busyAsked++; return kIOReturnNotPrivileged; }
static bool desktopCard;                // the card draws the desktop
static bool desktopTaken;               // ... and it was taken back
extern "C" int mk_desktop_offered(void) { return desktopCard && !desktopTaken; }
static uint32_t programAdd;             // another program behind the same task
static uint64_t processAdd;             // another process of the same program
extern "C++" void program_id(uint8_t id[20], uint64_t *process) { memset(id, 0, 20); const uint64_t v = (uint64_t)(uintptr_t)program * 1000 + programAdd; memcpy(id, &v, 8); *process = v * 1000 + processAdd; }
extern "C++" bool nvc_desktop_card(void) { return desktopCard; }
extern "C++" IOReturn nvc_metal_off(bool, bool *did) { *did = true; return kIOReturnSuccess; }
void mk_delay_us(uint64_t us) { usleep((useconds_t)us); }
void mk_sleep_ms(uint32_t ms) { usleep(ms * 1000); }
void mk_random(void *p, size_t n)       // never the same twice: the driver tries again until a token is new
{
    static std::atomic<uint64_t> x{1};
    uint64_t v[2] = { x++, 0x6e6f742072616e64ull };
    for (size_t i = 0; i < n; i++) ((uint8_t *)p)[i] = ((uint8_t *)v)[i % 16];
}
uint64_t mk_boot_arg(const char *name, uint64_t def)
{
    for (auto &a : bootArgs) if (a.name && !strcmp(a.name, name)) return a.value;
    if (!strcmp(name, "nvc_gpuclient")) return clientArg < 0 ? def : (uint64_t)clientArg;
    return strcmp(name, "nvc_clientlog") && strcmp(name, "nvc_worklog") ? def : 1;
}
uint64_t mk_memory_size(void) { return 32ull << 30; }
void mk_stack_mark(void) {}
uint32_t mk_stack_low(void) { return 1; }
// what the driver holds against a user: ms of the card's time, and how often one of his programs was told to take turns
static std::atomic<uint64_t> charged[2048];
static std::atomic<int> turns[2048], charges[2048];
static std::atomic<int> accelLines;
void mk_log(const char *fmt, ...)
{
    va_list ap;
    if (!strncmp(fmt, "accel: ", 7) || !strncmp(fmt, "stuck: ", 7)) accelLines++;
    if (strstr(fmt, "of user %u ke")) {
        va_start(ap, fmt); (void)va_arg(ap, const char *); (void)va_arg(ap, int);
        const uint32_t u = va_arg(ap, uint32_t) & 2047;
        if (strstr(fmt, "kept the card")) { charged[u] += va_arg(ap, unsigned long long); charges[u]++; } else turns[u]++;
        va_end(ap);
    }
    if (!verbose) return; va_start(ap, fmt); printf("  nvclean: "); vprintf(fmt, ap); puts(""); va_end(ap);
}
void mk_trace_error(const char *, ...) {}
void mk_trace_pin(const char *, ...) {}
struct Start { mk_thread_fn *fn; void *arg; };
static void *threadMain(void *p) { Start s = *(Start *)p; free(p); onKernelStack("a kernel thread", s.fn, s.arg); return nullptr; }
int mk_thread_start(mk_thread_fn *fn, void *arg)
{
    Start *s = (Start *)malloc(sizeof *s);
    pthread_t t;
    s->fn = fn; s->arg = arg;
    if (pthread_create(&t, nullptr, threadMain, s)) return -1;
    pthread_detach(t);
    return 0;
}

// ---- RM's side of the checks
static pthread_mutex_t rmLock = PTHREAD_MUTEX_INITIALIZER;
void model_enter(void)
{
    char here;
    if (stackLow) {
        size_t left = (size_t)(&here - stackLow);
        for (size_t l = least; left < l && !least.compare_exchange_weak(l, left);) {}
        if (left < kRm) { char m[80]; snprintf(m, sizeof m, "only %zu bytes of stack left for RM", left); fail(m, __LINE__); }
    }
    pthread_mutex_lock(&rmLock);
}
static std::atomic<bool> slowRm{false};         // RM takes a while, so that two threads' calls interleave
static thread_local useconds_t myRmTakes;        // this thread's calls into RM take so long, without RM's lock
static std::atomic<useconds_t> threadsRmTakes{0};       // the same for the driver's own threads
void model_leave(void) { pthread_mutex_unlock(&rmLock); if (threadsRmTakes && !strcmp(inCall, "a kernel thread")) usleep(threadsRmTakes); if (slowRm) usleep(10); if (myRmTakes) usleep(myRmTakes); }
void model_failed(const char *what, int line) { char m[200]; snprintf(m, sizeof m, "RM model: %s, rmmodel.h:%d", what, line); fail(m, __LINE__); }

// ---- IOKit as a program sees it
uint64_t mach_absolute_time(void) { return now(); }
void *IOServiceMatching(const char *n) { return (void *)n; }
unsigned IOServiceGetMatchingService(unsigned, void *n) { return strcmp((char *)n, "NVCleanGPU") ? 0 : 5; }
int IOObjectRelease(unsigned) { return 0; }
const void *CFStringCreateWithCString(const void *, const char *s, uint32_t) { return s; }
const void *IORegistryEntryCreateCFProperty(unsigned, const void *, const void *, uint32_t) { return "n"; }
unsigned char CFNumberGetValue(const void *, long, void *v) { *(int *)v = AGPU_ABI_MAJOR; return 1; }
void CFRelease(const void *) {}

static IOUserClient *clients[4096];      // never moves: two threads of the smoke test each have a connection
static std::atomic<unsigned> clientCount{0};
// The port of a connection: a call holds the client from the moment it is looked up. Once the client is gone the port is dead, and a call
// that comes only now gets that as its answer, as in macOS (a thread that was to be in its call long ago, on a busy computer)
static pthread_mutex_t portLock = PTHREAD_MUTEX_INITIALIZER;
enum { kPortDead = 0x10000003 };        // MACH_SEND_INVALID_DEST
static IOUserClient *portClient(unsigned c)
{
    pthread_mutex_lock(&portLock);
    IOUserClient *u = clients[c - 1];
    if (u) u->retain();
    pthread_mutex_unlock(&portLock);
    return u;
}
static void portGone(unsigned c, IOUserClient *u)       // the caller holds the client; nobody else does: no call will find it again
{
    pthread_mutex_lock(&portLock);
    if (u->getRetainCount() == 1) clients[c - 1] = nullptr;
    pthread_mutex_unlock(&portLock);
}
// IOKit's CPU mappings in the program (one task): one per descriptor, however often and by whichever connection it is mapped
// (IOMemoryDescriptor::makeMapping hands back the compatible one there is; kIOMapUnique is not among the options a program may
// pass), with a reference on the descriptor; each connection that mapped it holds it once (its mappings set). Copies a program
// makes (mach_vm_remap) keep the descriptor too. xnu iokit/Kernel/IOUserClient.cpp, IOMemoryDescriptor.cpp.
struct Map { IOMemoryDescriptor *md; void *at; std::vector<unsigned> by; };   // by: connections; 0: a copy
static std::vector<Map> maps;
static pthread_mutex_t mapsLock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
struct MapsLocked { MapsLocked() { pthread_mutex_lock(&mapsLock); } ~MapsLocked() { pthread_mutex_unlock(&mapsLock); } };
static void *view(IOMemoryDescriptor *md)
{
    void *p = mmap(nullptr, md->length, PROT_READ | PROT_WRITE, MAP_SHARED, md->fd, 0);
    CHECK(p != MAP_FAILED);
    return p;
}
static size_t mapOf(IOMemoryDescriptor *md) { for (size_t i = 0; i < maps.size(); i++) if (maps[i].md == md && maps[i].by[0]) return i; return SIZE_MAX; }
static bool holds(size_t i, unsigned c) { for (unsigned b : maps[i].by) if (b == c) return true; return false; }
// c lets go of mapping i; the last one unmaps it, and the program's address shows nothing any more
static void dropMap(size_t i, unsigned c)
{
    MapsLocked l;
    auto &by = maps[i].by;
    for (size_t k = 0; k < by.size(); k++) if (by[k] == c) { by.erase(by.begin() + (long)k); break; }
    if (!by.empty()) return;
    Map m = maps[i];
    maps.erase(maps.begin() + (long)i);
    munmap(m.at, m.md->length);
    m.md->release();
}
static void dropPort(unsigned c) { MapsLocked l; for (size_t i = maps.size(); i-- > 0;) if (holds(i, c)) dropMap(i, c); }
int IOServiceOpen(unsigned, unsigned, uint32_t type, unsigned *c)
{
    struct A { uint32_t type; IOUserClient *uc; IOReturn rc; } a = { type, nullptr, 0 };
    onKernelStack("IOServiceOpen", [](void *p) { A *a = (A *)p; a->rc = gpu.newUserClient(program, nullptr, a->type, nullptr, &a->uc); }, &a);
    if (a.rc) return a.rc;
    unsigned n = clientCount++;
    if (n == 4096) { fail("too many connections", __LINE__); _exit(3); }
    clients[n] = a.uc;
    *c = n + 1;
    return 0;
}
// A call from the program: the client stays for as long as it takes (the port's reference), and IOKit's lock, if the client has it
struct Ipc {
    IOUserClient *uc;
    bool locked;
    Ipc(IOUserClient *u, bool alone, bool always = false) : uc(u), locked(u->defaultLocking || always)
    {
        uc->retain();
        if (locked) alone ? pthread_rwlock_wrlock(&uc->ipc) : pthread_rwlock_rdlock(&uc->ipc);
    }
    ~Ipc() { if (locked) pthread_rwlock_unlock(&uc->ipc); uc->release(); }
};
static void closeOnly(unsigned c)
{
    IOUserClient *u = clients[c - 1];
    Ipc in(u, true, true);
    onKernelStack("IOServiceClose", [](void *p) { IOUserClient *u = (IOUserClient *)p; u->clientClose(); u->release(); }, u);
    portGone(c, u);
}
// the library's call also drops the port, and the mappings go with it
int IOServiceClose(unsigned c) { closeOnly(c); dropPort(c); return 0; }
int IOConnectCallMethod(unsigned c, uint32_t sel, const uint64_t *in, uint32_t nin, const void *si, size_t sil, uint64_t *out, uint32_t *nout,
                        void *so, size_t *sol)
{
    struct A { IOUserClient *uc; uint32_t sel; IOExternalMethodArguments a; IOReturn rc; } a = { portClient(c), sel, {}, 0 };
    SPEED(a.uc);                // the call came after the close: nothing wrong, but what the test wanted to see didn't happen
    if (!a.uc) return kPortDead;
    char name[32], inl[4096];
    snprintf(name, sizeof name, "selector 0x%x", sel);
    CHECK(!sol || *sol <= 4096);
    a.a.scalarInput = in; a.a.scalarInputCount = nin;
    a.a.scalarOutput = out; a.a.scalarOutputCount = nout ? *nout : 0;
    a.a.structureOutput = so; a.a.structureOutputSize = sol ? (uint32_t)*sol : 0;
    if (sil > 4096) a.a.structureInputDescriptor = IOMemoryDescriptor::forUser(si, sil);     // as IOKit passes it: not in the message
    else if (sil) { memcpy(inl, si, sil); a.a.structureInput = inl; a.a.structureInputSize = (uint32_t)sil; }
    {
        Ipc in(a.uc, false);
        onKernelStack(name, [](void *p) { A *a = (A *)p; a->rc = a->uc->externalMethod(a->sel, &a->a, nullptr, nullptr, nullptr); }, &a);
    }
    a.uc->release();
    if (a.a.structureInputDescriptor) a.a.structureInputDescriptor->release();
    if (sol) *sol = a.a.structureOutputSize;
    CHECK(!held);
    return a.rc;
}
struct MapCall { IOUserClient *uc; uint32_t type; IOOptionBits o; IOMemoryDescriptor *md; IOReturn rc; };
static MapCall memoryFor(unsigned c, uint32_t type)
{
    MapCall a = { clients[c - 1], type, 0, nullptr, 0 };
    Ipc in(a.uc, true);
    onKernelStack("clientMemoryForType", [](void *p) { MapCall *a = (MapCall *)p; a->rc = a->uc->clientMemoryForType(a->type, &a->o, &a->md); }, &a);
    return a;
}
int IOConnectMapMemory64(unsigned c, uint32_t type, unsigned, uint64_t *at, uint64_t *size, uint32_t)
{
    MapCall a = memoryFor(c, type);
    if (a.rc) return a.rc;
    CHECK(a.md->fd >= 0 && !a.md->phys);        // pages of its own, never a range of the card's
    MapsLocked l;
    size_t i = mapOf(a.md);
    if (i == SIZE_MAX) { maps.push_back({ a.md, view(a.md), { c } }); i = maps.size() - 1; }      // keeps the reference
    else { if (!holds(i, c)) maps[i].by.push_back(c); a.md->release(); }
    *at = (uint64_t)maps[i].at; *size = a.md->length;
    return 0;
}
// IOKit asks the client for the memory again and takes a mapping of it in the task, at whatever address
// (kIOMapAnywhere | kIOMapReference: IOMemoryMap::copyCompatible does not compare it); the connection lets go of it
int IOConnectUnmapMemory64(unsigned c, uint32_t type, unsigned, uint64_t)
{
    MapCall a = memoryFor(c, type);
    if (a.rc) return a.rc;
    MapsLocked l;
    size_t i = mapOf(a.md);
    a.md->release();
    if (i == SIZE_MAX) return kIOReturnBadArgument;
    if (holds(i, c)) dropMap(i, c);
    return 0;
}
// a copy of a mapping: IOKit has no mapping object for it, but it shares the memory object, which it keeps alive
int mach_vm_remap(unsigned, uint64_t *to, uint64_t, uint64_t, int, unsigned, uint64_t from, int, int *, int *, unsigned)
{
    MapsLocked l;
    for (size_t i = 0; i < maps.size(); i++) if ((uint64_t)maps[i].at == from) {
        IOMemoryDescriptor *md = maps[i].md;
        md->retain();
        maps.push_back({ md, view(md), { 0 } });
        *to = (uint64_t)maps.back().at;
        return 0;
    }
    return 1;
}
int mach_vm_deallocate(unsigned, uint64_t at, uint64_t)
{
    MapsLocked l;
    for (size_t i = 0; i < maps.size(); i++) if (!maps[i].by[0] && (uint64_t)maps[i].at == at) { dropMap(i, 0); return 0; }
    return 1;
}
// what agpu-smoke prints, one step a line
static int smokeSteps;
int smoke_printf(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (verbose) fputs(line, stdout);
    if (!strncmp(line, "ok ", 3)) smokeSteps++;
    // this one measures the machine: here it counts if the interrupts came (checked after the run)
    else if (!strncmp(line, "FAIL", 4) ? !strstr(line, "completion event") : !strncmp(line, "skip", 4)) { printf("%s", line); fail("a smoke test step", __LINE__); }
    return 0;
}
}

// ---- beyond the smoke test: the limits, and closing with everything in use ------------------------------------------------
static unsigned C;
static uint32_t call(uint32_t sel, const uint64_t *in, uint32_t nin, const void *si, size_t sil, uint64_t *out = nullptr, uint32_t nout = 0,
                     void *so = nullptr, size_t sol = 0)
{
    return (uint32_t)IOConnectCallMethod(C, sel, in, nin, si, sil, out, out ? &nout : nullptr, so, so ? &sol : nullptr);
}
static uint32_t lastMap;       // the map handle of the last boNew
static uint32_t boNew(uint32_t domain, uint64_t size, uint32_t **cpu)
{
    agpu_bo_new n = {};
    uint64_t at = 0, len = 0;
    n.info.domain = domain | AGPU_BO_DOMAIN_MAPPABLE; n.info.size = size;
    *cpu = nullptr;
    if (domain == AGPU_BO_DOMAIN_VRAM) n.info.domain = domain;     // the CPU cannot map it
    if (call(AGPU_BO_NEW, nullptr, 0, &n, sizeof n, nullptr, 0, &n, sizeof n)) return 0;
    lastMap = (uint32_t)n.info.map_handle;
    if (n.info.map_handle && !IOConnectMapMemory64(C, (uint32_t)n.info.map_handle, 1, &at, &len, 1)) *cpu = (uint32_t *)at;
    return n.info.handle;
}
static uint32_t bindOps(const agpu_vm_bind_op *op, uint32_t n, const agpu_sync *w = nullptr, uint32_t nw = 0, const agpu_sync *s = nullptr, uint32_t ns = 0)
{
    agpu_vm_bind b = {};
    b.op_count = n; b.op_ptr = (uint64_t)op; b.wait_count = nw; b.wait_ptr = (uint64_t)w; b.sig_count = ns; b.sig_ptr = (uint64_t)s;
    if (nw || ns) b.flags = AGPU_VM_BIND_RUN_ASYNC;
    return call(AGPU_VM_BIND, nullptr, 0, &b, sizeof b);
}
static uint32_t bindAt(uint32_t h, uint64_t va, uint64_t size);
static uint32_t unbindAt(uint64_t va, uint64_t size);
static uint32_t execN(uint32_t ch, const agpu_exec_push *p, uint32_t n, const agpu_sync *w, uint32_t nw, const agpu_sync *s, uint32_t ns)
{
    agpu_exec e = {};
    e.channel = ch; e.push_count = n; e.push_ptr = (uint64_t)p; e.wait_count = nw; e.wait_ptr = (uint64_t)w; e.sig_count = ns; e.sig_ptr = (uint64_t)s;
    return call(AGPU_EXEC, nullptr, 0, &e, sizeof e);
}
static uint32_t waitPoints(const agpu_sync_point *p, uint32_t n, uint64_t ns)
{
    std::vector<uint8_t> b(sizeof(agpu_sync_wait) + n * sizeof *p);
    agpu_sync_wait w = {};
    uint64_t hit = 0;
    w.timeout_ns = ns; w.flags = AGPU_SYNC_WAIT_ALL; w.count = n;
    memcpy(b.data(), &w, sizeof w); memcpy(b.data() + sizeof w, p, n * sizeof *p);
    return call(AGPU_SYNC_WAIT, nullptr, 0, b.data(), b.size(), &hit, 1);
}
static std::atomic<bool> waits_{false};           // on a busy PC the thread may take longer than any fixed pause to get to its call
static void *waitForever(void *rc) { waits_ = true; agpu_sync_point p = { 1, 0, ~0ull }; *(uint32_t *)rc = waitPoints(&p, 1, ~0ull); return nullptr; }
static uint32_t chanNew(int32_t *ch)
{
    agpu_channel_alloc a = {};
    a.tt_ctxdma_handle = AGPU_ENGINE_RUNLIST_GR;
    a.subchan[0] = { 0, FAM4(0xce97u, 0xc597u, 0xc797u, 0xc997u) }; a.subchan[1] = { 1, FAM4(0xcec0u, 0xc5c0u, 0xc7c0u, 0xc9c0u) };
    a.subchan[2] = { 4, FAM(0xcab5u, 0xc5b5u, 0xc7b5u) };
    a.nr_subchan = 3;
    uint32_t rc = call(AGPU_CHANNEL_ALLOC, nullptr, 0, &a, sizeof a, nullptr, 0, &a, sizeof a);
    *ch = a.channel;
    return rc;
}
static std::atomic<bool> channelsDone{false};
static void *channels(void *)          // come and go while another thread binds
{
    for (int i = 0; i < 40; i++) {
        int32_t ch;
        CHECK(!chanNew(&ch));
        uint64_t h = (uint64_t)ch;
        CHECK(!call(AGPU_CHANNEL_FREE, &h, 1, nullptr, 0));
    }
    channelsDone = true;
    return nullptr;
}
enum { MAXS = 256, PUSHES = 512, VA = 0x10000000, MAPS = 0x50000000 };
#define OK(c) do { if (strict) CHECK(c); } while (0)

// strict: every step must succeed. Otherwise RM refuses one call somewhere: anything may fail, nothing may break or stay
static void limits(bool strict, bool hang)
{
    std::vector<agpu_sync> w(MAXS + 1), s(MAXS + 1);
    std::vector<agpu_sync_point> pt(MAXS + 1);
    std::vector<uint32_t> hs(MAXS);
    std::vector<uint64_t> v(MAXS);
    const uint32_t nops = strict ? 4096 : 8, nsync = strict ? MAXS : 4, rings = strict ? 3000 : 4;
    uint32_t *sys = nullptr, *vid = nullptr, hSys, hVid, rc, waiter = 0;
    pthread_t th;
    bool waiting = false;
    if (IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &C)) { OK(!"open"); return; }
    agpu_vm_init vi = { 1ull << 39, 1ull << 39 };
    rc = call(AGPU_VM_INIT, nullptr, 0, &vi, sizeof vi);
    OK(!rc);
    hSys = boNew(AGPU_BO_DOMAIN_GART, 1 << 20, &sys);
    hVid = boNew(AGPU_BO_DOMAIN_VRAM, 1 << 20, &vid);
    OK(hSys && hVid && sys && !vid);

    for (uint32_t i = 0; i < nsync; i++) {
        uint64_t zero = 0, h = 0;
        OK(!call(AGPU_SYNC_CREATE, &zero, 1, nullptr, 0, &h, 1));
        hs[i] = (uint32_t)h;
        pt[i] = { hs[i], 0, 1 };
        w[i] = { AGPU_SYNC_TIMELINE, hs[i], 1 };
        s[i] = { AGPU_SYNC_TIMELINE, hs[i], 2 };
    }
    OK(!call(AGPU_SYNC_SIGNAL, nullptr, 0, pt.data(), nsync * sizeof pt[0]));
    OK(!call(AGPU_SYNC_QUERY, nullptr, 0, hs.data(), nsync * 4, nullptr, 0, v.data(), nsync * 8) && v[0] == 1 && v[nsync - 1] == 1);
    OK(!waitPoints(pt.data(), nsync, 0));
    if (strict) {
        pt[MAXS] = pt[0]; w[MAXS] = w[0]; s[MAXS] = s[0];
        CHECK(waitPoints(pt.data(), MAXS + 1, 0) == (uint32_t)kIOReturnBadArgument);
        std::vector<agpu_surface_write_fence> f(MAXS);
        for (uint32_t i = 0; i < MAXS; i++) { memset(&f[i], 0, sizeof f[i]); f[i].surface_id = i + 1; f[i].sync = w[i]; }
        CHECK(!call(AGPU_SURFACE_WRITE_FENCE, nullptr, 0, f.data(), MAXS * sizeof f[0]));
    }

    // sizes and addresses that don't fit RM's page sizes of 64 KiB and 2 MiB (the model checks RM's choice of the page size)
    if (strict) {
        const uint64_t at = 0x7200000000ull, K4 = 4096, K64 = 65536, M2 = 2 << 20;
        uint32_t *none, big = boNew(AGPU_BO_DOMAIN_VRAM, M2, &none), wide = boNew(AGPU_BO_DOMAIN_GART, M2, &none), map = AGPU_VM_BIND_OP_MAP, unmap = AGPU_VM_BIND_OP_UNMAP, sparse = AGPU_VM_BIND_SPARSE;
        agpu_vm_bind_op in[] = { { map, 0, big, 0, at, 0, M2 }, { map, 0, big, 0, at + M2, 0, K64 }, { map, 0, big, 0, at + M2 + K64, K64, K64 }, { map, 0, big, 0, at + 2 * M2, K64, M2 / 2 },
                                 { map, 0, big, 0, at + 3 * M2, K4, K64 }, { map, 0, big, 0, at + 4 * M2 - K4, 0, K4 }, { map, 0, hSys, 0, at + 4 * M2, 0, K4 }, { map, 0, hSys, 0, at + 4 * M2 + K4, K4, K64 },
                                 { map, sparse, 0, 0, at + 5 * M2 + K4, 0, M2 }, { map, 0, big, 0, at + 5 * M2 + K64, 0, K64 }, { map, 0, hSys, 0, at + 5 * M2 + K4, 0, K4 },
                                 { map, sparse, 0, 0, at + 7 * M2, 0, M2 }, { map, 0, big, 0, at + 7 * M2 + K4, K4, K4 }, { map, 0, big, 0, at + 7 * M2 + K64, K64, K64 },
                                 { map, 0, wide, 0, at + 9 * M2 + K64, 0, M2 }, { map, 0, big, 0, at + 11 * M2 + K64, 0, M2 }, { map, 0, big, 0, at + 12 * M2 + K64, 0, K64 },
                                 { map, sparse, 0, 0, at + 13 * M2 + K64, 0, M2 }, { map, 0, big, 0, at + 13 * M2 + 2 * K64, K64, K64 } };
        const uint32_t n = sizeof in / sizeof in[0];
        OK(big && wide);
        for (uint32_t i = 0; i < n; i++) CHECK(!bindOps(&in[i], 1));
        for (uint32_t i = n; i-- > 0;) { in[i].op = unmap; in[i].handle = 0; in[i].bo_offset = 0; CHECK(!bindOps(&in[i], 1)); }

        // 8 GiB in one UNMAP, as Mesa ends a reserved range: no size is too large, whatever is mapped in it, and what lies outside stays
        const uint64_t G8 = 8ull << 30, far = 0x7400000000ull;
        const uint32_t many = 1200;
        agpu_vm_bind_op all = { unmap, 0, 0, 0, far, 0, G8 }, res = { map, sparse, 0, 0, far, 0, G8 }, end = { unmap, sparse, 0, 0, far, 0, G8 };
        CHECK(!bindOps(&all, 1));                                       // nothing was ever mapped there
        CHECK(!bindOps(&res, 1) && !bindOps(&all, 1) && !bindOps(&end, 1));     // reserved, never mapped
        CHECK(!bindOps(&res, 1) && !bindOps(&end, 1));                  // the same, ended at once
        for (int order = 0; order < 2; order++) {                       // partly mapped, first to last and last to first; two reach over the ends
            CHECK(!bindOps(&res, 1));
            for (uint32_t i = 0; i < many; i++) {
                agpu_vm_bind_op o = { map, 0, big, 0, far + (uint64_t)(order ? many - 1 - i : i) * 3 * M2, 0, K64 };
                CHECK(!bindOps(&o, 1));
            }
            const uint64_t t = now();
            CHECK(!bindOps(&end, 1));
            printf("clientcheck: 8 GiB with %u mappings ended in %llu us\n", many, (unsigned long long)(now() - t) / 1000);
            CHECK(!bindOps(&res, 1) && !bindOps(&end, 1));              // all of it is free again
        }
        agpu_vm_bind_op over[] = { { map, 0, big, 0, far - K64, 0, 2 * K64 }, { map, 0, big, 0, far + G8 - K64, 0, 2 * K64 }, all };
        CHECK(!bindOps(over, 3));
        CHECK(!bindAt(big, far, K64) && !bindAt(big, far + G8 - K64, K64));                             // inside: free
        CHECK(bindAt(big, far - K64, K64) && bindAt(big, far + G8, K64));                               // outside: still there
        CHECK(!unbindAt(far - K64, G8 + 2 * K64));
        // the end of the 64 bits: refused, not wrapped round
        CHECK(unbindAt(far, ~0ull - K4 + 1) == (uint32_t)kIOReturnBadArgument);
        for (const uint64_t h : { big, wide }) CHECK(!call(AGPU_BO_CLOSE, &h, 1, nullptr, 0));
    }

    // as many bindings as one call takes, waiting for and signalling as many syncs: pages of the buffer come and go
    std::vector<agpu_vm_bind_op> op(nops + 1);
    for (uint32_t i = 0; i <= nops; i++)
        op[i] = { (uint32_t)(i & 1 ? AGPU_VM_BIND_OP_UNMAP : AGPU_VM_BIND_OP_MAP), 0, i & 1 ? 0 : hVid, 0, MAPS + (uint64_t)(i / 2) * 4096, 0, 4096 };
    OK(!bindOps(op.data(), nops, w.data(), nsync, s.data(), nsync));
    OK(!call(AGPU_SYNC_QUERY, nullptr, 0, hs.data(), nsync * 4, nullptr, 0, v.data(), nsync * 8) && v[0] == 2 && v[nsync - 1] == 2);
    if (strict) {
        CHECK(bindOps(op.data(), nops + 1) == (uint32_t)kIOReturnBadArgument);
        CHECK(bindOps(op.data(), 2, w.data(), MAXS + 1) == (uint32_t)kIOReturnBadArgument);
        CHECK(bindOps(op.data(), 2, w.data(), 1, s.data(), MAXS + 1) == (uint32_t)kIOReturnBadArgument);
        s[1].handle = 9999;     // a bad signal after good waits: refused, nothing kept
        CHECK(bindOps(op.data(), 2, w.data(), MAXS, s.data(), 2) == (uint32_t)kIOReturnBadArgument);
        s[1].handle = hs[1];
    }
    // the middle page of a binding goes: both sides still reach the buffer
    agpu_vm_bind_op keep[] = { { AGPU_VM_BIND_OP_MAP, 0, hSys, 0, VA, 0, 1 << 20 }, { AGPU_VM_BIND_OP_MAP, 0, hVid, 0, MAPS, 0, 3 * 4096 },
                               { AGPU_VM_BIND_OP_UNMAP, 0, 0, 0, MAPS + 4096, 0, 4096 } };
    OK(!bindOps(keep, 3));

    // a channel: as many pushes, waits and signals as one EXEC takes
    if (strict) {
        // one page a call: a call holds the connection's lock from its first operation to its last
        slowRm = true;
        CHECK(!pthread_create(&th, nullptr, channels, nullptr));
        for (uint32_t i = 0; !channelsDone && !fails; i++) {
            uint64_t va = 2ull * MAPS + (uint64_t)(i % 8) * 8192;
            agpu_vm_bind_op o = { (uint32_t)(i & 8 ? AGPU_VM_BIND_OP_UNMAP : AGPU_VM_BIND_OP_MAP), 0, i & 8 ? 0 : hVid, 0, va, 0, 4096 };
            CHECK(!bindOps(&o, 1));
            usleep(10);
        }
        pthread_join(th, nullptr);
        slowRm = false;
    }
    int32_t ch;
    rc = chanNew(&ch);
    OK(!rc);
    if (!rc && sys) {
        const uint32_t npush = strict ? PUSHES : 3;
        std::vector<agpu_exec_push> p(npush + 1);
        for (uint32_t i = 0; i <= npush; i++) {     // push i writes i + 1 to its own word, the last two to what is left of MAPS
            uint64_t to = i == npush - 1 ? MAPS + 8192 : i == npush - 2 ? MAPS : VA + 0x80000 + i * 4;
            uint32_t d[6] = { 1u << 29 | 5u << 16 | 0x5c >> 2, (uint32_t)to, 0, i + 1, 0, 1 | 1u << 20 };
            memcpy(sys + i * 8, d, sizeof d);
            p[i] = {}; p[i].va = VA + i * 32; p[i].va_len = 24;
        }
        for (uint32_t i = 0; i < nsync; i++) { w[i].timeline_value = 2; s[i].timeline_value = 3; pt[i].value = 3; }
        model_hang = hang;
        rc = execN((uint32_t)ch, p.data(), npush, w.data(), nsync, s.data(), nsync);
        OK(!rc);
        if (!rc) rc = waitPoints(pt.data(), nsync, hang ? 1000000000 : 5000000000ull);
        if (hang) CHECK(rc == (uint32_t)kIOReturnTimeout && model_dumps == 1);     // what is known of the stuck channel is in the log
        else OK(!rc && sys[0x20000] == 1 && sys[0x20000 + npush - 3] == npush - 2);
        if (strict && !hang) {
            // what the last two wrote is in video memory, on either side of the hole: the copy engine brings it back
            agpu_exec_push back[2];
            for (uint32_t k = 0; k < 2; k++) {
                uint32_t d[11] = { 1u << 29 | 8u << 16 | 4u << 13 | 0x400 >> 2, 0, MAPS + k * 8192, 0, VA + 0xc0000 + k * 8192, 4096, 4096, 4096, 1,
                                   1u << 29 | 1u << 16 | 4u << 13 | 0x300 >> 2, 2 | 1u << 2 | 1u << 7 | 1u << 8 };
                memcpy(sys + 0x24000 + k * 16, d, sizeof d);
                back[k] = { VA + 0x90000 + k * 64, sizeof d, 0 };
            }
            agpu_sync one = { AGPU_SYNC_TIMELINE, hs[1], 4 };
            agpu_sync_point done = { hs[1], 0, 4 };
            CHECK(!execN((uint32_t)ch, back, 2, nullptr, 0, &one, 1) && !waitPoints(&done, 1, 5000000000ull));
            CHECK(sys[0x30000] == npush - 1 && sys[0x30000 + 2048] == npush);
            CHECK(execN((uint32_t)ch, p.data(), PUSHES + 1, nullptr, 0, nullptr, 0) == (uint32_t)kIOReturnBadArgument);
            CHECK(execN((uint32_t)ch, p.data(), 1, w.data(), MAXS + 1, nullptr, 0) == (uint32_t)kIOReturnBadArgument);
        }
        // around the ring and the kernel's push slots several times, not waiting in between
        for (uint32_t i = 0; !hang && i < rings; i++) {
            agpu_sync one = { AGPU_SYNC_TIMELINE, hs[0], 4 + i };
            rc = execN((uint32_t)ch, p.data(), 1, nullptr, 0, &one, 1);
            OK(!rc);
            if (rc) break;
        }
        agpu_sync_point end = { hs[0], 0, 3 + rings };
        if (!hang && !rc) OK(!waitPoints(&end, 1, 5000000000ull));
    }
    // a buffer closed while bound goes with its last binding
    uint64_t h = hVid;
    if (hVid) OK(!call(AGPU_BO_CLOSE, &h, 1, nullptr, 0));
    agpu_vm_bind_op rest = { AGPU_VM_BIND_OP_UNMAP, 0, 0, 0, MAPS, 0, 4096 };
    OK(!bindOps(&rest, 1));
    // close with a channel, bindings and buffers alive and another thread asleep in a call
    if (strict) { waiting = !pthread_create(&th, nullptr, waitForever, &waiter); while (waiting && !waits_) usleep(1000); usleep(50000); }
    CHECK(!IOServiceClose(C));
    if (waiting) { pthread_join(th, nullptr); CHECK(waiter == (uint32_t)kPortDead || waiter == (uint32_t)kIOReturnNotAttached); }
    CHECK(model_dumps == hang);         // once, and never for a channel that works
    model_hang = 0;
}

static bool within(bool (*ok)(void)) { for (int i = 0; i < 2000 * patience(); i++) { if (i == 2000) speedOnlyWarns("within two seconds", __LINE__); if (ok()) return true; usleep(1000); } return false; }
static bool nothingTaken(void)
{
#if LIMITS
    for (int k = 0; k < GL_KINDS; k++) if (glimit_used((GLimit)k)) return false;
#endif
    return !test_tasks;
}
static bool clean(void) { model_enter(); bool c = model_clean(); model_leave(); return c && !allocs && nothingTaken(); }
// What the CPU can map (no AGPU_FEATURE_VRAM_MAP): system memory, which stays the program's own for as long as it maps it,
// after BO_CLOSE, after the last binding and after the connection is closed. Video memory never, however it is asked for.
static void mappings(int)
{
    agpu_vm_init vi = { 1ull << 39, 1ull << 39 };
    unsigned first, second;
    uint32_t *a, *b, hA, hB, mA, words = (1 << 20) / 4;
    uint64_t h, at = 0, len = 0, v = 1, p = AGPU_PARAM_VRAM_BAR_SIZE;
    CHECK(!IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &first)); CHECK(!IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &second));
    C = second; CHECK(!call(AGPU_VM_INIT, nullptr, 0, &vi, sizeof vi));
    C = first; CHECK(!call(AGPU_VM_INIT, nullptr, 0, &vi, sizeof vi));

    // the card says so in every place a program may look
    agpu_device_info di;
    CHECK(!call(AGPU_GETPARAM, &p, 1, nullptr, 0, &v, 1) && v == 0);
    p = AGPU_PARAM_FEATURES; CHECK(!call(AGPU_GETPARAM, &p, 1, nullptr, 0, &v, 1) && !(v & AGPU_FEATURE_VRAM_MAP) && v & AGPU_FEATURE_EXEC);
    CHECK(!call(AGPU_DEVICE_INFO, nullptr, 0, nullptr, 0, nullptr, 0, &di, sizeof di) && di.vram_bar_size == 0 && di.vram_size);
    // asked for outright: refused. With system memory allowed: that. Not asked for: video memory with no number to map it by
    agpu_bo_new n = {}; agpu_bo_info i = {};
    int before = model_memories();
    n.info.size = 1 << 20; n.info.domain = AGPU_BO_DOMAIN_VRAM | AGPU_BO_DOMAIN_MAPPABLE;
    CHECK(call(AGPU_BO_NEW, nullptr, 0, &n, sizeof n, nullptr, 0, &n, sizeof n) == (uint32_t)kIOReturnUnsupported && model_memories() == before);
    n.info.domain |= AGPU_BO_DOMAIN_GART;
    CHECK(!call(AGPU_BO_NEW, nullptr, 0, &n, sizeof n, nullptr, 0, &n, sizeof n) && (n.info.domain & 6) == AGPU_BO_DOMAIN_GART && n.info.map_handle);
    CHECK(!IOConnectMapMemory64(first, (uint32_t)n.info.map_handle, 1, &at, &len, 1) && len == 1 << 20);
    h = n.info.handle; CHECK(!IOConnectUnmapMemory64(first, (uint32_t)n.info.map_handle, 1, at) && !call(AGPU_BO_CLOSE, &h, 1, nullptr, 0));
    for (uint32_t d : { (uint32_t)AGPU_BO_DOMAIN_VRAM, AGPU_BO_DOMAIN_VRAM | AGPU_BO_DOMAIN_GART }) {
        n = {}; n.info.size = 1 << 20; n.info.domain = d; n.info.map_handle = 77;
        CHECK(!call(AGPU_BO_NEW, nullptr, 0, &n, sizeof n, nullptr, 0, &n, sizeof n) && (n.info.domain & 6) == AGPU_BO_DOMAIN_VRAM && !n.info.map_handle);
        h = n.info.handle;
        CHECK(!call(AGPU_BO_INFO, &h, 1, nullptr, 0, nullptr, 0, &i, sizeof i) && i.size == 1 << 20 && !i.map_handle);
        CHECK(IOConnectMapMemory64(first, (uint32_t)h, 1, &at, &len, 1));        // no number maps it
        CHECK(!call(AGPU_BO_CLOSE, &h, 1, nullptr, 0));
        CHECK(IOConnectMapMemory64(first, (uint32_t)h, 1, &at, &len, 1) == (int)kIOReturnNotFound);
    }
    CHECK(IOConnectMapMemory64(first, 0, 1, &at, &len, 1) && model_memories() == before);

    // another program that fills new buffers of its own: none may show through a mapping of an old one
    auto others = [&](uint32_t *old, uint32_t value) {
        C = second;
        for (uint32_t k = 0; k < 6; k++) {
            uint32_t *q, hN = boNew(AGPU_BO_DOMAIN_GART, 1 << 20, &q), mN = lastMap;
            CHECK(hN && q && q != old);
            if (q) for (uint32_t k = 0; k < words; k += 1024) { CHECK(!q[k]); q[k] = 0xbad; }
            h = hN; CHECK(!IOConnectUnmapMemory64(C, mN, 1, (uint64_t)q) && !call(AGPU_BO_CLOSE, &h, 1, nullptr, 0));
        }
        C = first;
        CHECK(old[0] == value && old[words - 1024] == value);
    };
    auto fill = [&](uint32_t *q, uint32_t value) { for (uint32_t k = 0; k < words; k += 1024) q[k] = value; };
    hA = boNew(AGPU_BO_DOMAIN_GART, 1 << 20, &a); mA = lastMap; hB = boNew(AGPU_BO_DOMAIN_GART, 1 << 20, &b);
    CHECK(a && b); if (!a || !b) return;
    fill(a, 1); fill(b, 2);
    h = hA; CHECK(!call(AGPU_BO_CLOSE, &h, 1, nullptr, 0));
    others(a, 1);
    CHECK(IOConnectMapMemory64(C, mA, 1, &at, &len, 1) == (int)kIOReturnNotFound);      // no handle, no new mapping
    agpu_vm_bind_op on = { AGPU_VM_BIND_OP_MAP, 0, hB, 0, VA, 0, 1 << 20 }, off = { AGPU_VM_BIND_OP_UNMAP, 0, 0, 0, VA, 0, 1 << 20 };
    h = hB; CHECK(!bindOps(&on, 1) && !call(AGPU_BO_CLOSE, &h, 1, nullptr, 0) && !bindOps(&off, 1) && model_memories() == before);
    others(b, 2); others(a, 1);
    closeOnly(first);
    others(a, 1); others(b, 2);
    dropPort(first);
    CHECK(!IOServiceClose(second));
}

// two programs ask for the classes at once: each gets all of them
static void *classes(void *c)
{
    uint64_t all = 0x7f;
    for (int i = 0; i < 300 && !fails; i++) {
        uint32_t k[16] = {};
        size_t l = sizeof k;
        CHECK(!IOConnectCallMethod((unsigned)(uintptr_t)c, AGPU_CLASS_LIST, &all, 1, nullptr, 0, nullptr, nullptr, k, &l) && l == 5 * 4 && k[0] && k[4]);
    }
    return nullptr;
}
static void twoAsk(int)
{
    unsigned c[4];
    pthread_t t[4];
    for (auto &x : c) CHECK(!IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &x));
    slowRm = true;
    for (int i = 0; i < 4; i++) CHECK(!pthread_create(&t[i], nullptr, classes, (void *)(uintptr_t)c[i]));
    for (auto &x : t) pthread_join(x, nullptr);
    slowRm = false;
    for (auto &x : c) CHECK(!IOServiceClose(x));
}

static void *gpuThread(void *) { for (;;) if (!model_gpu()) usleep(20); }
static void start(void)
{
    pthread_t t;
    clientcheck_rm_init();
#if LIMITS
    CHECK(gpuclient_init());
#endif
    gpu.up = true;
    pthread_create(&t, nullptr, gpuThread, nullptr);
}
static void longChain(int);
static int inChild(void (*fn)(int), int arg)
{
    fflush(stdout);
    pid_t p = fork();
    if (!p) {
        alarm(120 * patience());
#if defined(__GLIBC__) && defined(M_MXFAST)
        // Keep the cost of freeing transfers in the batches that free them.
        // Otherwise glibc can consolidate the whole chain in a single free at close.
        if (fn == longChain) mallopt(M_MXFAST, 0);
#endif
        start(); fn(arg); CHECK(within(clean)); fflush(stdout); _exit(fails ? 1 : 0);
    }
    return (int)p;
}
static int result(int pid) { int st = 0; waitpid(pid, &st, 0); return st; }

// The first connections of all come from several programs at the same moment: the completion event is made once (inChild's clean counts it)
static void firstOpens(int)
{
    enum { N = 6 };
    static pthread_barrier_t all;
    static unsigned c[N];
    pthread_t t[N];
    pthread_barrier_init(&all, nullptr, N);
    for (auto &x : c) CHECK(!pthread_create(&t[&x - c], nullptr, [](void *p) -> void * {
        myRmTakes = 2000;
        pthread_barrier_wait(&all);
        CHECK(!IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, (unsigned *)p));
        return nullptr;
    }, &x));
    for (auto &x : t) pthread_join(x, nullptr);
    for (auto &x : c) CHECK(!IOServiceClose(x));
}
// ---- found by reading: each of these broke the driver before 22 December 2026 --------------------------------------------
static unsigned openVm(void)
{
    agpu_vm_init vi = { 1ull << 39, 1ull << 39 };
    unsigned c = 0;
    const int rc = IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &c);
    if (rc) {       // 0xe00002e2: kept out because its jobs had to be ended, also when only the computer was too slow for them
        printf("clientcheck: the open is refused with 0x%x\n", rc);
        CHECK(!"no connection"); fflush(stdout); _exit(1);
    }
    C = c;
    CHECK(!call(AGPU_VM_INIT, nullptr, 0, &vi, sizeof vi));
    return c;
}
static uint32_t syncNew(uint32_t *h) { uint64_t zero = 0, o = 0; uint32_t rc = call(AGPU_SYNC_CREATE, &zero, 1, nullptr, 0, &o, 1); *h = (uint32_t)o; return rc; }
static uint32_t syncEnd(uint64_t h) { return call(AGPU_SYNC_DESTROY, &h, 1, nullptr, 0); }
static uint32_t transfer(uint32_t from, uint32_t to) { agpu_sync_transfer t = { from, to, 1, 1, 0, 0 }; return call(AGPU_SYNC_TRANSFER, nullptr, 0, &t, sizeof t); }
static uint64_t syncValue(uint32_t h) { uint64_t v = ~0ull; call(AGPU_SYNC_QUERY, nullptr, 0, &h, 4, nullptr, 0, &v, 8); return v; }
static uint32_t boEnd(uint64_t h) { return call(AGPU_BO_CLOSE, &h, 1, nullptr, 0); }
static uint32_t chanEnd(uint64_t h) { return call(AGPU_CHANNEL_FREE, &h, 1, nullptr, 0); }
static uint32_t bindAt(uint32_t h, uint64_t va, uint64_t size) { agpu_vm_bind_op o = { AGPU_VM_BIND_OP_MAP, 0, h, 0, va, 0, size }; return bindOps(&o, 1); }
static uint32_t unbindAt(uint64_t va, uint64_t size) { agpu_vm_bind_op o = { AGPU_VM_BIND_OP_UNMAP, 0, 0, 0, va, 0, size }; return bindOps(&o, 1); }

// a chain of transfers as long as a program likes: signalled at its head, and dropped unsignalled
static void chains(int)
{
    enum { LEN = 5000 };
    static uint32_t h[LEN];
    openVm();
    for (int pass = 0; pass < 2; pass++) {
        for (auto &x : h) CHECK(!syncNew(&x));
        for (int i = 0; i + 1 < LEN; i++) CHECK(!transfer(h[i], h[i + 1]));
        if (!pass) {
            agpu_sync_point p = { h[0], 0, 1 };
            CHECK(!call(AGPU_SYNC_SIGNAL, nullptr, 0, &p, sizeof p));
            CHECK(within([] { return syncValue(h[LEN - 1]) == 1; }));       // the first 512 at once, the rest on the module's thread
        }
        for (int i = LEN; i-- > 0;) CHECK(!syncEnd(h[i]));      // the head last: it alone keeps the others
    }
    CHECK(!IOServiceClose(C));
}
static uint64_t msNow(void) { return now() / 1000000; }
static void ruleArg(void) { model_off_waits = model_turing != 1; if (const char *r = getenv("RULES")) bootArgs[3] = { "nvc_rules", strtoull(r, nullptr, 0) }; }
// one empty job on ch of connection c, and how long until it's finished; ~0: not within ms
static uint64_t turn(unsigned c, int32_t ch, uint32_t sync, uint64_t point, uint64_t ms)
{
    const uint64_t t0 = msNow();
    agpu_sync s = { AGPU_SYNC_TIMELINE, sync, point };
    agpu_sync_point p = { sync, 0, point };
    C = c;
    if (execN((uint32_t)ch, nullptr, 0, nullptr, 0, &s, 1) || waitPoints(&p, 1, ms * patience() * 1000000ull)) return ~0ull;
    const uint64_t t = msNow() - t0;
    return t >= ms && speedOnlyWarns("a job done in time", __LINE__) ? ms - 1 : t;        // late, but it came
}
struct Party { unsigned c; int32_t ch; uint32_t sync; uint64_t n; };
static Party party(uid_t uid, task_t t)
{
    Party p = {};
    test_uid = uid; program = t;
    p.c = openVm();
    CHECK(!chanNew(&p.ch) && !syncNew(&p.sync));
    return p;
}
static uint64_t turn(Party &p, uint64_t ms) { return turn(p.c, p.ch, p.sync, ++p.n, ms); }
// ---- what one program must not take from the others: the locks that everybody needs ------------------------------------------
// One thread keeps its connection's lock in a long VM_BIND, another asks for a twin meanwhile: who can still open and close?
static unsigned twinA, twinB;
static void *slowUnbind(void *)
{
    agpu_vm_bind_op o[64] = {};
    for (uint32_t i = 0; i < 64; i++) { o[i].op = AGPU_VM_BIND_OP_UNMAP; o[i].addr = 0x60000000 + i * 4096ull; o[i].range = 4096; }
    agpu_vm_bind b = {};
    b.op_count = 64; b.op_ptr = (uint64_t)(uintptr_t)o;
    myRmTakes = 10000;
    CHECK(!IOConnectCallMethod(twinA, AGPU_VM_BIND, nullptr, 0, &b, sizeof b, nullptr, nullptr, nullptr, nullptr));
    return nullptr;
}
static std::atomic<bool> asksTwin{false};       // as in waitForever: a call must be on the way before its connection is closed
static void *askTwin(void *)
{
    agpu_surface_twin t = {};
    t.surface_id = 1; t.op = AGPU_TWIN_SET; t.va = 0x70000000; t.size = 4096;
    uint64_t state = 0;
    uint32_t n = 1;
    asksTwin = true;
    IOConnectCallMethod(twinB, AGPU_SURFACE_TWIN, nullptr, 0, &t, sizeof t, &state, &n, nullptr, nullptr);
    return nullptr;
}
static void twinBlocks(int)
{
    pthread_t u, t;
    uint32_t *none;
    program = (task_t)2;
    twinB = openVm(); twinA = openVm();
    uint32_t h = boNew(AGPU_BO_DOMAIN_VRAM, 1 << 20, &none);
    for (uint32_t i = 0; i < 64; i++) CHECK(h && !bindAt(h, 0x60000000 + i * 4096ull, 4096));
    CHECK(!pthread_create(&u, nullptr, slowUnbind, nullptr));
    usleep(50000);
    CHECK(!pthread_create(&t, nullptr, askTwin, nullptr));
    while (!asksTwin) usleep(1000);
    usleep(50000);
    program = (task_t)3;
    unsigned c = 0;
    const uint64_t t0 = msNow();
    CHECK(!IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &c) && !IOServiceClose(c));
    const uint64_t took = msNow() - t0;
    if (took > 250) { printf("  another program's open and close: %llu ms\n", (unsigned long long)took); SPEED(took <= 250); }
    CHECK(!IOServiceClose(twinB));          // its own twin call is on the way: the close waits for that, and only for that
    pthread_join(t, nullptr); pthread_join(u, nullptr);
    CHECK(!IOServiceClose(twinA));
}
static bool heldTooLong(const char *what)
{
    const double ms = (double)longestHold.exchange(0) / 1e6;
    if (ms > 8) printf("  %s: a lock was held for %.1f ms of processor time\n", what, ms);
    return ms > 8;         // under 3 on a quiet machine, 19 to 56 without the steps
}
// the busy marks (1.4) reach the display pipe, which alone says who may set them; the next number is unknown
static void busyMarks(int)
{
    program = (task_t)2;
    const unsigned c = openVm();
    agpu_surface_twin t = {};
    uint64_t state = 0;
    uint32_t n = 1;
    t.surface_id = 1; t.va = 7;
    const int before = busyAsked;
    for (t.op = AGPU_TWIN_BUSY; t.op <= AGPU_TWIN_IDLE; t.op++)
        CHECK(IOConnectCallMethod(c, AGPU_SURFACE_TWIN, nullptr, 0, &t, sizeof t, &state, &n, nullptr, nullptr) == kIOReturnNotPrivileged);
    CHECK(busyAsked == before + 2);
    CHECK(IOConnectCallMethod(c, AGPU_SURFACE_TWIN, nullptr, 0, &t, sizeof t, &state, &n, nullptr, nullptr) == kIOReturnBadArgument);
    CHECK(busyAsked == before + 2 && !IOServiceClose(c));
}
// a chain of 6,000 objects with 64 transfers from each to the next: one signal, then the end of the program
static void longChain(int)
{
    enum { LEN = 6000 };
    static uint32_t h[LEN];
    openVm();
    for (auto &x : h) CHECK(!syncNew(&x));
    for (int i = 0; i + 1 < LEN; i++) for (uint64_t k = 1; k <= 64; k++) { agpu_sync_transfer t = { h[i], h[i + 1], 1, k, 0, 0 }; CHECK(!call(AGPU_SYNC_TRANSFER, nullptr, 0, &t, sizeof t)); }
    for (int i = 0; i + 1 < LEN; i += 500) for (uint64_t k = 1; k < 2; k++) CHECK(syncValue(h[i]) == 0);
    timeLocks = true;
    agpu_sync_point p = { h[0], 0, 1 };
    CHECK(!call(AGPU_SYNC_SIGNAL, nullptr, 0, &p, sizeof p));
    CHECK(within([] { return syncValue(h[LEN - 1]) >= 1; }));
    CHECK(!heldTooLong("one signal"));
    CHECK(!IOServiceClose(C));
    CHECK(within(nothingTaken) && !heldTooLong("the end of the program"));
}
// buffers closed but still mapped, very many of them, while somebody else works
static void leftMapped(int)
{
    static std::vector<IOMemoryDescriptor *> md;
    plainPages = true;
    test_uid = 501; program = (task_t)2;
    unsigned a = openVm();
    for (int i = 0; i < 300000; i++) {
        agpu_bo_new n = {};
        n.info.domain = AGPU_BO_DOMAIN_GART | AGPU_BO_DOMAIN_MAPPABLE; n.info.size = 4096;
        CHECK(!call(AGPU_BO_NEW, nullptr, 0, &n, sizeof n, nullptr, 0, &n, sizeof n));
        MapCall m = memoryFor(a, (uint32_t)n.info.map_handle);
        CHECK(!m.rc && m.md && !boEnd(n.info.handle));
        md.push_back(m.md);
    }
    Party ws = party(88, (task_t)8);
    timeLocks = true;
    for (int i = 0; i < 100; i++) { CHECK(turn(ws, 1000) < 1000); usleep(2000); }
    CHECK(!heldTooLong("buffers closed but mapped"));
    for (auto *m : md) m->release();
    CHECK(!IOServiceClose(ws.c) && !IOServiceClose(a));
    for (int i = 0; i < 20 && buffers; i++) within([] { return !buffers; });
}
// objects that a ring of transfers keeps alive after their handles and the connection are gone
static void rings(int)
{
    uint32_t a = 0, b = 0, c = 0;
    openVm();
    CHECK(!syncNew(&a) && !syncNew(&b) && !syncNew(&c));
    transfer(a, a); transfer(a, b); transfer(b, c); transfer(c, a);
    CHECK(!IOServiceClose(C));
}
// pages out of the middle of a binding when the table of bindings is full: every piece has to be known
static void splits(int)
{
    const uint64_t at = 0x60000000, K4 = 4096;
    uint32_t *none, a, b;
    openVm();
    a = boNew(AGPU_BO_DOMAIN_VRAM, 1 << 20, &none); b = boNew(AGPU_BO_DOMAIN_VRAM, 1 << 20, &none);
    CHECK(a && b && !bindAt(b, at, 1 << 20));
    for (uint32_t i = 0; i < 253; i++) CHECK(!bindAt(a, at + 0x1000000 + i * K4, K4));
    for (uint32_t i = 0; i < 8; i++) CHECK(!unbindAt(at + (2 * i + 1) * K4, K4));
    CHECK(!boEnd(b) && !unbindAt(at, 1 << 20));       // the model: freed under a GPU mapping
    CHECK(!IOServiceClose(C));
}
// a hole in a binding, and the card's driver refuses to map what is left on one side: success only if both sides are still there
static void lostPieces(int)
{
    const uint64_t at = 0x60000000, K4 = 4096, half = 512 << 10;
    uint32_t *none, a, b, lost = 0, kept = 0;
    openVm();
    a = boNew(AGPU_BO_DOMAIN_VRAM, 1 << 20, &none); b = boNew(AGPU_BO_DOMAIN_VRAM, 1 << 20, &none);
    CHECK(a && b);
    const uint64_t vid = glimit_used(GL_VIDEO), sys = glimit_used(GL_SYSTEM);
    for (int n = 0; n < 12; n++) {
        CHECK(!bindAt(b, at, 1 << 20));
        model_fail_op = n ? model_ops + n : 0;
        const uint32_t rc = unbindAt(at + half, K4);
        model_fail_op = 0;
        const bool left = bindAt(a, at, K4) == (uint32_t)kIOReturnExclusiveAccess, right = bindAt(a, at + half + K4, K4) == (uint32_t)kIOReturnExclusiveAccess;
        CHECK(left || right);
        CHECK(!rc == (left && right));
        if (left && right) kept++; else lost++;
        CHECK(!unbindAt(at, 1 << 20));
        CHECK(glimit_used(GL_VIDEO) == vid && glimit_used(GL_SYSTEM) == sys);
    }
    CHECK(lost && kept);
    CHECK(!boEnd(a) && !boEnd(b) && !IOServiceClose(C));
}
// buffers mapped by one thread while another closes the connection
static std::atomic<bool> stopMaps;
static uint32_t closeMaps[32];
static void *mapAll(void *c)
{
    for (uint32_t i = 0; !stopMaps; i++) { MapCall a = memoryFor((unsigned)(uintptr_t)c, closeMaps[i % 32]); if (!a.rc) a.md->release(); }
    return nullptr;
}
static void mapAndClose(int)
{
    for (int k = 0; k < 150; k++) {
        pthread_t th[4];
        unsigned c = openVm();
        for (int i = 0; i < 32; i++) {
            agpu_bo_new n = {};
            n.info.domain = AGPU_BO_DOMAIN_GART | AGPU_BO_DOMAIN_MAPPABLE; n.info.size = 4096;
            CHECK(!call(AGPU_BO_NEW, nullptr, 0, &n, sizeof n, nullptr, 0, &n, sizeof n));
            closeMaps[i] = (uint32_t)n.info.map_handle;
        }
        clients[c - 1]->retain();       // as IOKit does for a call
        stopMaps = false;
        for (auto &t : th) CHECK(!pthread_create(&t, nullptr, mapAll, (void *)(uintptr_t)c));
        usleep(200);
        CHECK(!IOServiceClose(c));
        stopMaps = true;
        for (auto &t : th) pthread_join(t, nullptr);
        clients[c - 1]->release();
    }
}
// A buffer closed while mapped and a new one under its handle, mapped too; then the old one's unmap, late: IOKit takes a mapping
// of whatever memory the client answers for that number, at any address. It must not be the new buffer's.
static void lateUnmap(int)
{
    uint32_t *a, *b;
    uint64_t h;
    openVm();
    uint32_t hA = boNew(AGPU_BO_DOMAIN_GART, 1 << 16, &a), mA = lastMap;
    CHECK(hA && a);
    h = hA; CHECK(!call(AGPU_BO_CLOSE, &h, 1, nullptr, 0));
    uint32_t hB = boNew(AGPU_BO_DOMAIN_GART, 1 << 16, &b), mB = lastMap;
    CHECK(hB == hA && b && b != a && mB && mB != mA);
    b[0] = 1;
    CHECK(IOConnectUnmapMemory64(C, mA, 1, (uint64_t)(uintptr_t)a) == (int)kIOReturnNotFound);
    b[1] = 2;                   // SIGSEGV if that unmap took this mapping
    CHECK(b[0] == 1 && a[0] == 0);
    CHECK(!IOConnectUnmapMemory64(C, mB, 1, (uint64_t)(uintptr_t)b));
    h = hB; CHECK(!call(AGPU_BO_CLOSE, &h, 1, nullptr, 0));
    // the memory IOKit is making a mapping of when the buffer is closed: it stays until IOKit lets go, then it goes
    const long before = buffers;
    agpu_bo_new n = {};
    n.info.domain = AGPU_BO_DOMAIN_GART | AGPU_BO_DOMAIN_MAPPABLE; n.info.size = 1 << 16;
    CHECK(!call(AGPU_BO_NEW, nullptr, 0, &n, sizeof n, nullptr, 0, &n, sizeof n));
    MapCall m = memoryFor(C, (uint32_t)n.info.map_handle);
    CHECK(!m.rc && m.md);
    h = n.info.handle; CHECK(!call(AGPU_BO_CLOSE, &h, 1, nullptr, 0));
    usleep(150000);             // the completion thread looks at closed buffers every 50 ms
    CHECK(buffers == before + 1);
    if (m.md) { memset(m.md->bytes, 7, 4096); m.md->release(); }
    for (int k = 0; k < 40 && buffers != before; k++) usleep(10000);
    CHECK(buffers == before);
    CHECK(!IOServiceClose(C));
}
// EXEC asleep in a wait while another thread frees the channel
static int32_t raceCh;
static std::atomic<bool> asksExec{false};       // its call must be on the way before the channel goes, else it finds the next one under the same handle
static void *execWaits(void *rc) { asksExec = true; agpu_sync w = { AGPU_SYNC_TIMELINE, 1, 1 }; *(uint32_t *)rc = execN((uint32_t)raceCh, nullptr, 0, &w, 1, nullptr, 0); return nullptr; }
static void execAndFree(int)
{
    asksExec = false;
    uint32_t h = 0, rc = 0;
    int32_t next = 0;
    pthread_t th;
    openVm();
    CHECK(!chanNew(&raceCh) && !syncNew(&h) && h == 1);
    CHECK(!pthread_create(&th, nullptr, execWaits, &rc));
    while (!asksExec) usleep(1000);
    usleep(50000 * patience());
    CHECK(!chanEnd((uint64_t)raceCh));
    CHECK(chanEnd((uint64_t)raceCh) == (uint32_t)kIOReturnNotFound);
    CHECK(!chanNew(&next) && next == raceCh);       // the handle is free for another one, which EXEC must not touch
    agpu_sync_point pt = { h, 0, 1 };
    CHECK(!call(AGPU_SYNC_SIGNAL, nullptr, 0, &pt, sizeof pt));
    pthread_join(th, nullptr);
    CHECK(rc == (uint32_t)kIOReturnNoDevice);
    CHECK(!chanEnd((uint64_t)next) && !IOServiceClose(C));
}
static uint32_t refusedWith;
static uint64_t newBo(uint32_t domain, uint64_t size);
static bool settles(uint64_t want, GLimit k);
// EXEC that names another program's object which nobody will ever signal: held for a second, not for ever
static void foreignWait(int)
{
    uint32_t h = 0;
    uint64_t in = 0, o = 0;
    int32_t ch = 0;
    agpu_token tok = {};
    program = (task_t)3; unsigned other = openVm();
    CHECK(!syncNew(&h)); in = h;
    CHECK(!call(AGPU_SYNC_EXPORT, &in, 1, nullptr, 0, nullptr, 0, &tok, sizeof tok));
    program = (task_t)2; unsigned mine = openVm();
    CHECK(!call(AGPU_SYNC_IMPORT, nullptr, 0, &tok, sizeof tok, &o, 1) && !chanNew(&ch));
    agpu_sync w = { AGPU_SYNC_TIMELINE, (uint32_t)o, 7 };
    const uint64_t t0 = now();
    CHECK(!execN((uint32_t)ch, nullptr, 0, &w, 1, nullptr, 0));
    const uint64_t ms = (now() - t0) / 1000000;
    CHECK(ms >= 990 && ms < 3000);
    CHECK(!chanEnd((uint64_t)ch) && !IOServiceClose(mine)); C = other; CHECK(!IOServiceClose(other));
}
// no memory to remember what a job's end has to signal: it is signalled all the same
static void noMemoryToBind(int)
{
    uint32_t h = 0;
    int32_t ch = 0;
    openVm();
    CHECK(!syncNew(&h) && !chanNew(&ch));
    agpu_sync s = { AGPU_SYNC_TIMELINE, h, 3 };
    noBind = true;
    CHECK(!execN((uint32_t)ch, nullptr, 0, nullptr, 0, &s, 1));
    noBind = false;
    agpu_sync_point p = { h, 0, 3 };
    CHECK(!waitPoints(&p, 1, 2000000000ull));
    CHECK(!chanEnd((uint64_t)ch) && !IOServiceClose(C));
}
// the card is gone: whoever waits for its work gets an answer, also where RM hasn't noticed; before, nothing ever ended these waits
static void *execMany(void *rc) { while (!(*(uint32_t *)rc = execN((uint32_t)raceCh, nullptr, 0, nullptr, 0, nullptr, 0))); return nullptr; }
static bool endsIn(pthread_t th, int s) { timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += s; return !pthread_timedjoin_np(th, nullptr, &t); }
static void cardIsGone(int rmKnows)
{
    uint32_t h = 0, rc = 0;
    pthread_t th;
    openVm();
    CHECK(!syncNew(&h) && !chanNew(&raceCh));
    if (rmKnows) { model_given_up = 1; model_hang = 1; } else model_fall_off();
    agpu_sync s = { AGPU_SYNC_TIMELINE, h, 1 };
    CHECK(!execN((uint32_t)raceCh, nullptr, 0, nullptr, 0, &s, 1));
    CHECK(!pthread_create(&th, nullptr, execMany, &rc));        // until the ring is full, and then it waits for room
    agpu_sync_point p = { h, 0, 1 };
    CHECK(waitPoints(&p, 1, 1000000000ull) == (uint32_t)kIOReturnTimeout);         // a lost read or two are nothing
    CHECK(!waitPoints(&p, 1, 9000000000ull));
    if (!endsIn(th, 9)) { CHECK(!"EXEC still waits for room"); fflush(stdout); _exit(1); }
    CHECK(rc == (uint32_t)kIOReturnNoDevice);
    CHECK(!chanEnd((uint64_t)raceCh) && !IOServiceClose(C));
}
// EXEC waits for room behind work that doesn't end: a signal alone changes nothing, but a program that is killed gets out
static void killedInExec(int)
{
    uint32_t rc = 0;
    pthread_t th;
    openVm();
    CHECK(!chanNew(&raceCh));
    model_hang = 1;
    CHECK(!pthread_create(&th, nullptr, execMany, &rc));
    usleep(700000);
    CHECK(!rc);                                 // the ring is full by now
    signalled = th;
    usleep(300000);
    CHECK(!rc);
    if (!endsIn(th, 4)) { CHECK(!"EXEC can't be ended"); fflush(stdout); _exit(1); }
    CHECK(rc == (uint32_t)kIOReturnAborted);
    signalled = 0;
    model_hang = 0;
    CHECK(!chanEnd((uint64_t)raceCh) && !IOServiceClose(C));
}
// points to signal behind work that doesn't end are kernel memory: a channel has a limit for them
static std::atomic<bool> enough{false};
static void *execSignals(void *rc)
{
    static agpu_sync s[256];
    for (int i = 0; i < 256; i++) s[i] = { AGPU_SYNC_TIMELINE, 1, 1 };
    while (!enough && !(*(uint32_t *)rc = execN((uint32_t)raceCh, nullptr, 0, nullptr, 0, s, 256))) ;
    return nullptr;
}
static void manySignals(int)
{
    uint32_t h = 0, rc = 0;
    pthread_t th;
    openVm();
    CHECK(!syncNew(&h) && h == 1 && !chanNew(&raceCh));
    const long before = allocs;
    model_hang = 1;
    CHECK(!pthread_create(&th, nullptr, execSignals, &rc));
    usleep(1000000);
    if (allocs - before > 5000) { CHECK(!"a channel's signals fill the kernel's memory"); printf("clientcheck: %ld allocations\n", (long)allocs - before); }
    CHECK(!chanEnd((uint64_t)raceCh));
    if (!endsIn(th, 9)) { CHECK(!"EXEC doesn't end with its channel"); fflush(stdout); _exit(1); }
    CHECK(rc == (uint32_t)kIOReturnNoDevice);
    model_hang = 0; rc = 0;
    CHECK(!chanNew(&raceCh));                   // work that does end: nobody is held up for good
    CHECK(!pthread_create(&th, nullptr, execSignals, &rc));
    usleep(300000);
    CHECK(!rc);
    enough = true;
    if (!endsIn(th, 9)) { CHECK(!"EXEC doesn't go on"); fflush(stdout); _exit(1); }
    CHECK(!rc && !chanEnd((uint64_t)raceCh) && !IOServiceClose(C));
}
// a program that makes channels, or has them killed, in a loop doesn't fill the log
static void logFlood(int)
{
    int32_t ch;
    openVm();
    accelLines = 0;
    const uint64_t t0 = now();
    for (int i = 0; i < 1500; i++) if (chanNew(&ch) || chanEnd((uint64_t)ch)) { CHECK(!"channels come and go"); break; }
    const int most = 602 + (int)((now() - t0) / 1000000000ull);
    if (accelLines > most) { CHECK(!"the log is flooded"); printf("clientcheck: %d lines, at most %d wanted\n", (int)accelLines, most); }
    CHECK(accelLines > 0 && !IOServiceClose(C));
}
// a device that couldn't be stopped keeps the memory it may still use: it stays in the account, and there is no more of it
static void stuckDevice(int)
{
    openVm();
    const uint64_t before = glimit_used(GL_SYSTEM), h = newBo(AGPU_BO_DOMAIN_GART, 1 << 20), k = newBo(AGPU_BO_DOMAIN_GART, 1 << 20);
    CHECK(h && k && !boEnd(k) && settles(glimit_used(GL_SYSTEM), GL_SYSTEM));
    const uint64_t with = glimit_used(GL_SYSTEM);
    deviceStuck = true;
    CHECK(with >= before + (1 << 20) && !boEnd(h) && glimit_used(GL_SYSTEM) + 8192 >= with);
    for (int i = 0; i < 100; i++) CHECK(!newBo(AGPU_BO_DOMAIN_GART, 1 << 20) && refusedWith == (uint32_t)kIOReturnNotReady);
    CHECK(glimit_used(GL_SYSTEM) + 8192 >= with);
    // The program ends: its memory stays, its task must not. launchd ends a login session when loginwindow's task is freed, and the next login waits for that
    CHECK(!IOServiceClose(C));
    CHECK(glimit_used(GL_SYSTEM) >= 1 << 20);
    CHECK(!test_tasks);
    fflush(stdout);
    _exit(fails ? 1 : 0);                                   // what is kept is kept: nothing to look for afterwards
}
// a wait of a second that times out with work still out reports every channel (nvc_clientlog): while they are being freed
static void *waitOut(void *h) { agpu_sync_point p = { (uint32_t)(uintptr_t)h, 0, 9 }; CHECK(waitPoints(&p, 1, 1000000000ull) == (uint32_t)kIOReturnTimeout); return nullptr; }
static void dumpAndFree(int)
{
    uint32_t h = 0;
    int32_t ch[6];
    pthread_t th[4];
    openVm();
    CHECK(!syncNew(&h));
    model_hang = 1; slowRm = true;
    for (auto &c : ch) CHECK(!chanNew(&c) && !execN((uint32_t)c, nullptr, 0, nullptr, 0, nullptr, 0));
    for (auto &t : th) { CHECK(!pthread_create(&t, nullptr, waitOut, (void *)(uintptr_t)h)); usleep(1500); }
    usleep(780000);         // a free takes 100 ms and more here: the first ones start before the waits end, the others after
    for (auto &c : ch) CHECK(!chanEnd((uint64_t)c));
    for (auto &t : th) pthread_join(t, nullptr);
    CHECK(model_dumps == 6);        // each channel once, whoever came first
    model_hang = 0; slowRm = false;
    CHECK(!IOServiceClose(C));
}

// ---- whose turn it is, and what is left for WindowServer (accel.c, losttime.h). RULES=MASK takes rules out: then the part must fail ---
static void levels(int)
{
    ruleArg();
    Party ws = party(88, (task_t)8), a = party(501, (task_t)2), b = party(0, (task_t)3);
    CHECK(model_interleaved == 1 && model_channels(2) == 1 && model_channels(0) == 2);
    for (Party *p : { &ws, &a, &b }) { CHECK(turn(*p, 1000) < 1000); CHECK(!IOServiceClose(p->c)); }
}
static void onCard(void) { for (int i = 0; i < 2000 * patience() && __atomic_load_n(&model_endless, __ATOMIC_ACQUIRE); i++) usleep(1000); }       // the endless job has begun
static void endlessDraw(int)
{
    ruleArg();
    Party ws = party(88, (task_t)8), good = party(501, (task_t)3);
    uint64_t each[5];
    for (int i = 0; i < 5; i++) {
        processAdd = (uint32_t)i;                               // five processes: one alone would be out after the third
        Party bad = party(501, (task_t)2);
        model_endless = 1;
        C = bad.c;
        CHECK(!execN((uint32_t)bad.ch, nullptr, 0, nullptr, 0, nullptr, 0));
        onCard();                                               // or WindowServer's job would be the endless one
        // in numbers, not by name: the limit is a decision (2 s, 2026-12-29), and the card has to have been told it
        if (!i) CHECK(nvc_accel_limit_ms() == 2000 && model_limit_ms >= 1990 && model_limit_ms <= 2000);
        each[i] = turn(ws, 6000);
        CHECK(each[i] < NVC_LIMIT_MS + 300);                    // LIMIT
        if (!i) CHECK(each[0] >= 1700);
        CHECK(turn(good, 1000) < 1000);                         // only the culprit is lost
        C = bad.c;
        CHECK(within([] { return execN(1, nullptr, 0, nullptr, 0, nullptr, 0) == (uint32_t)kIOReturnNoDevice; }));
        CHECK(!IOServiceClose(bad.c));
        usleep(20000);
    }
    SPEED(each[0] >= 900); SPEED(each[4] < 400);                  // ACCOUNT: the fourth is over three seconds
    CHECK(turn(ws, 1000) < 1000 && !IOServiceClose(ws.c) && !IOServiceClose(good.c));
}
// The third job that had to be ended is a process's last one: no connection, and no work through what it has left. Another process of
// the program gets the card, until the program has had nine. The user's other programs and WindowServer go on all the time.
static void endOne(Party &ws)
{
    Party bad = party(501, (task_t)2);
    model_endless = 1;
    C = bad.c;
    CHECK(!execN((uint32_t)bad.ch, nullptr, 0, nullptr, 0, nullptr, 0));
    onCard();
    CHECK(turn(ws, 6000) < NVC_LIMIT_MS + 300);
    CHECK(!IOServiceClose(bad.c));
    usleep(20000);
}
static int opens(uid_t uid, task_t t)
{
    unsigned c = 0;
    test_uid = uid; program = t;
    const int rc = IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &c);
    if (!rc) CHECK(!IOServiceClose(c));
    return rc;
}
static void strikesOut(int)
{
    ruleArg();
    Party ws = party(88, (task_t)8), good = party(501, (task_t)3), spare = party(501, (task_t)2);       // spare: the first bad process's, idle until then
    for (int i = 0; i < 3; i++) { CHECK(!opens(501, (task_t)2)); endOne(ws); }                          // twice is not three times
    CHECK(opens(501, (task_t)2) == (int)kIOReturnNotPermitted);
    test_uid = 501; C = spare.c;
    CHECK(execN((uint32_t)spare.ch, nullptr, 0, nullptr, 0, nullptr, 0) == (uint32_t)kIOReturnNoDevice);
    for (processAdd = 1; processAdd < 4; processAdd++) {                                                // two jobs each: seven, eight and nine in the third and fourth
        CHECK(!opens(501, (task_t)2));
        endOne(ws); endOne(ws);
    }
    processAdd = 9;
    CHECK(opens(501, (task_t)2) == (int)kIOReturnNotPermitted && opens(0, (task_t)2) == (int)kIOReturnNotPermitted);     // nor for another user
    CHECK(!opens(501, (task_t)3) && turn(good, 1000) < 1000 && turn(ws, 1000) < 1000);
    CHECK(!opens(88, (task_t)2));
    test_uid = 501;
    CHECK(!IOServiceClose(ws.c) && !IOServiceClose(good.c) && !IOServiceClose(spare.c));
}
// The same for a process that ends while its job is still on the card, before the card's own limit can end it: nine in a row are enough.
// And one that ends in good order, its job done, pays nothing.
static void quits(int)
{
    ruleArg();
    bootArgs[0] = { "nvc_joblimit", 1500 };     // the second a program gets to end in is over first
    Party ws = party(88, (task_t)8);
    for (int i = 0; i < 12; i++) { Party p = party(501, (task_t)3); C = p.c; CHECK(!execN((uint32_t)p.ch, nullptr, 0, nullptr, 0, nullptr, 0) && !IOServiceClose(p.c)); }
    CHECK(!opens(501, (task_t)3));
    for (int i = 0; i < 9; i++) {
        processAdd = 20 + i;
        Party bad = party(501, (task_t)2);
        model_endless = 1;
        C = bad.c;
        CHECK(!execN((uint32_t)bad.ch, nullptr, 0, nullptr, 0, nullptr, 0));
        onCard();
        C = ws.c;
        CHECK(!execN((uint32_t)ws.ch, nullptr, 0, nullptr, 0, nullptr, 0));
        CHECK(!IOServiceClose(bad.c));
        CHECK(turn(ws, 6000) < 6000);           // done, or the next endless job could be this one
    }
    processAdd = 40;
    CHECK(opens(501, (task_t)2) == (int)kIOReturnNotPermitted);
    CHECK(!opens(501, (task_t)3));
    CHECK(turn(ws, 6000) < 6000 && !IOServiceClose(ws.c));
}
// A program ends while another of its threads frees a channel whose job is still on the card: that wait has the same second
static void endsInFree(int)
{
    ruleArg();
    bootArgs[0] = { "nvc_joblimit", 20000 };    // the card doesn't end the job meanwhile
    Party p = party(501, (task_t)2);
    model_endless = 1;
    C = p.c;
    CHECK(!execN((uint32_t)p.ch, nullptr, 0, nullptr, 0, nullptr, 0));
    onCard();
    pthread_t th;
    CHECK(!pthread_create(&th, nullptr, [](void *a) -> void * { C = ((Party *)a)->c; chanEnd(((Party *)a)->ch); return nullptr; }, &p));
    usleep(200000);
    const uint64_t t0 = msNow();
    CHECK(!IOServiceClose(p.c));
    const uint64_t t = msNow() - t0;
    if (t >= 2000) printf("closing took %llu ms\n", (unsigned long long)t);
    SPEED(t < 2000);
    pthread_join(th, nullptr);
}
// A program that starts such a job and ends at once, before the card's own limit can end the job, pays all the same: after a few of them
// the limit is the short one. One that ends with its job done pays nothing.
static void quitsShort(int)
{
    ruleArg();
    bootArgs[0] = { "nvc_joblimit", 1500 };     // the second a program gets to end in is over first
    Party ws = party(88, (task_t)8);
    for (int i = 0; i < 12; i++) { Party p = party(501, (task_t)3); C = p.c; CHECK(!execN((uint32_t)p.ch, nullptr, 0, nullptr, 0, nullptr, 0) && !IOServiceClose(p.c)); }
    for (int i = 0; i < 7; i++) {
        processAdd = 60 + i;                    // each time another process: one alone is out after its third
        if (i == 0 || i == 6) {                 // how long the card lets such a job be: the usual limit, then the short one
            Party bad = party(501, (task_t)2);
            model_endless = 1; C = bad.c;
            CHECK(!execN((uint32_t)bad.ch, nullptr, 0, nullptr, 0, nullptr, 0));
            onCard();
            const uint64_t t = turn(ws, 6000);
            CHECK(t != ~0ull); SPEED(i || t > 1200); SPEED(t < (i ? 500 : 2000));
            CHECK(!IOServiceClose(bad.c));
            continue;
        }
        Party bad = party(501, (task_t)2);
        model_endless = 1; C = bad.c;
        CHECK(!execN((uint32_t)bad.ch, nullptr, 0, nullptr, 0, nullptr, 0));
        onCard();
        C = ws.c;
        CHECK(!execN((uint32_t)ws.ch, nullptr, 0, nullptr, 0, nullptr, 0));
        CHECK(!IOServiceClose(bad.c));
        CHECK(turn(ws, 6000) < 6000);           // done, or the next endless job could be this one
    }
    CHECK(!IOServiceClose(ws.c));
}
static void reserve(int)
{
    bootArgs[0] = { "nvc_lim_chan_all", 8 };
    ruleArg();
    test_uid = 501; program = (task_t)2;
    unsigned c = openVm();
    int32_t ch[9];
    int n = 0;
    while (n < 9 && !chanNew(&ch[n])) n++;
    Party ws = party(88, (task_t)8);                            // RESERVE: there is one left for it
    CHECK(n == 7 && turn(ws, 1000) < 1000);
    CHECK(!IOServiceClose(ws.c) && !IOServiceClose(c));
}
static void closing(int)
{
    ruleArg();
    test_uid = 501;
    openVm();
    int32_t ch[3];
    model_hang = 1;
    for (auto &c : ch) CHECK(!chanNew(&c) && !execN((uint32_t)c, nullptr, 0, nullptr, 0, nullptr, 0));
    const uint64_t t0 = msNow();
    CHECK(!IOServiceClose(C));
    SPEED(msNow() - t0 < 1500);                                 // CLOSE
    model_hang = 0;
}
// PREEMPT: a channel whose job keeps the card gets buffers, and from then on the others go on beside it. ws and good never get any
static void queueJobs(Party &p, int jobs)
{
    C = p.c;
    agpu_sync s = { AGPU_SYNC_TIMELINE, p.sync, 0 };
    for (int i = 0; i < jobs; i++) { s.timeline_value = ++p.n; CHECK(!execN((uint32_t)p.ch, nullptr, 0, nullptr, 0, &s, 1)); }
}
static Party slowParty(int ms, int jobs, bool first = true)
{
    model_slow_ms = ms;
    Party p = party(501, (task_t)2);
    model_slow_ms = 0;
    if (first) CHECK(turn(p, 5000) != ~0ull);
    queueJobs(p, jobs);
    return p;
}
static bool finished(Party &p, uint64_t ms) { agpu_sync_point q = { p.sync, 0, p.n }; C = p.c; return !waitPoints(&q, 1, ms * 1000000ull); }
static bool bound(int n, int ms) { while (ms-- > 0 && model_bound() != n) usleep(1000); return model_bound() == n; }
// Turing doesn't show whether a channel is off the card: none gets buffers there, and the time limit has to do
static bool shown(void) { return model_turing != 1; }
static uint64_t worstTurn(Party &p, int n) { uint64_t w = 0; while (n--) { const uint64_t t = turn(p, 6000); if (t > w) w = t; usleep(5000); } return w; }
#define quickTurns(p, n, limit) do { const uint64_t worst = worstTurn(p, n); CHECK(worst != ~0ull); SPEED(worst < (uint64_t)(limit)); } while (0)
// What fb.cpp learns of WindowServer's work (nvc_server_jobs): "nobody looked yet", "none is out" and a job's age; another program's job is none of it
static AccelJobs jobs(void) { return accelJobsUnpack(nvc_server_jobs()); }
static void serverWork(int)
{
    ruleArg();
    CHECK(!jobs().known);
    Party other = slowParty(150, 4, false);
    CHECK(within([] { return jobs().known; }));
    usleep(100000);
    CHECK(!jobs().out && !jobs().submitted && finished(other, 5000));
    model_slow_ms = 400;
    Party ws = party(88, (task_t)8);
    model_slow_ms = 0;
    agpu_sync s = { AGPU_SYNC_TIMELINE, ws.sync, ++ws.n };
    const uint64_t t0 = msNow();
    CHECK(!execN((uint32_t)ws.ch, nullptr, 0, nullptr, 0, &s, 1));
    CHECK(within([] { return jobs().out && jobs().ageMs >= 200; }));
    const AccelJobs j = jobs();
    CHECK(j.ageMs <= msNow() - t0 && j.submitted > j.finished);
    CHECK(finished(ws, 5000) && within([] { return !jobs().out; }) && jobs().known && jobs().submitted == jobs().finished && jobs().submitted);
    CHECK(!IOServiceClose(ws.c) && !IOServiceClose(other.c));
}
// WindowServer's job is out for long behind four other programs', but the card goes on finishing theirs: it doesn't stand still. No rules, so
// that nobody makes room for it. In this model a job is only seen to end at its channel's next turn, so the first round of all five shows nothing
static void serverBehind(int)
{
    bootArgs[3] = { "nvc_rules", 0 }; model_solid = 1;
    Party bad[4];
    for (int i = 0; i < 4; i++) { test_pid = 2 + i; bad[i] = slowParty(150, 6, false); }
    test_pid = 1; model_slow_ms = 150;
    Party ws = party(88, (task_t)8);
    model_slow_ms = 0;
    agpu_sync s = { AGPU_SYNC_TIMELINE, ws.sync, ++ws.n };
    const uint64_t t0 = msNow();
    CHECK(!execN((uint32_t)ws.ch, nullptr, 0, nullptr, 0, &s, 1));
    agpu_sync_point first = { bad[0].sync, 0, 1 };
    C = bad[0].c;
    CHECK(!waitPoints(&first, 1, 5000000000ull));
    uint32_t most = 0;
    uint64_t out = 0;
    for (usleep(20000); jobs().out; usleep(2000)) { const uint32_t age = jobs().ageMs; out = msNow() - t0; if (age > most) most = age; }
    printf("clientcheck: WindowServer's job was out for %llu ms behind four others, the card stood still for %u ms at most\n", (unsigned long long)out, most);
    CHECK(out >= 900 && most >= 50); SPEED(most < 450);
    CHECK(finished(ws, 5000) && !IOServiceClose(ws.c));
    for (Party &p : bad) CHECK(!IOServiceClose(p.c));
}
static void longJob(int)
{
    ruleArg(); bootArgs[0] = { "nvc_interrupt", 1 }; bootArgs[4] = { "nvc_early", 0 };
    Party ws = party(88, (task_t)8), good = party(501, (task_t)3);
    const uint64_t before = glimit_used(GL_VIDEO);
    Party bad = slowParty(150, 12);
    if (!shown()) { CHECK(worstTurn(ws, 5) < 1000 && !model_bound() && finished(bad, 10000)); for (Party *p : { &ws, &good, &bad }) CHECK(!IOServiceClose(p->c)); return; }
    CHECK(bound(1, 3000));
    CHECK(glimit_used(GL_VIDEO) + glimit_used(GL_SYSTEM) >= 22u << 20 && before < 1u << 20);     // charged
    quickTurns(ws, 20, 100); quickTurns(good, 20, 100); CHECK(model_bound() == 1);
    CHECK(finished(bad, 10000));                                // nothing of it was lost while it was off the card
    CHECK(!IOServiceClose(bad.c) && glimit_used(GL_VIDEO) == before);
    CHECK(!IOServiceClose(ws.c) && !IOServiceClose(good.c));
}
// Without nvc_interrupt a job is interrupted only on the family where a card has shown it. Ada has Ampere's channel class and must not get it by that
static void longJobAsIs(int)
{
    ruleArg();
    Party ws = party(88, (task_t)8), bad = slowParty(150, 8);
    if (model_turing == 2) CHECK(bound(1, 3000) && worstTurn(ws, 10) < 100);
    else CHECK(!bound(1, 700) && worstTurn(ws, 5) < 1000);
    CHECK(finished(bad, 10000));
    CHECK(!IOServiceClose(bad.c) && !IOServiceClose(ws.c));
}
static void chipName(int)
{
    Party p = party(501, (task_t)1);
    agpu_device_info di = {};
    C = p.c;
    CHECK(!call(AGPU_DEVICE_INFO, nullptr, 0, nullptr, 0, nullptr, 0, &di, sizeof di));
    CHECK(!strcmp(di.chip, FAM4(model_gb205 ? "GB205" : "GB206", "TU116", "GA107", "AD102")));
    if (model_gb205) {
        CHECK(di.vendor_id == 0x10de && di.device_id == 0x2f04 && di.chipset == 0x1b5);
        uint64_t param = AGPU_PARAM_CHIPSET_ID, value = 0;
        CHECK(!call(AGPU_GETPARAM, &param, 1, nullptr, 0, &value, 1) && value == di.chipset);
    }
    CHECK(!IOServiceClose(p.c));
}
// no video memory left: system memory. No memory at all: never the mode alone (the model refuses that), the program goes on as before
static void longJobPoor(int none)
{
    if (!shown()) return;
    ruleArg(); bootArgs[0] = { "nvc_interrupt", 1 }; bootArgs[4] = { "nvc_early", 0 }; bootArgs[1] = { "nvc_lim_vram_all", 8 };
    if (none) bootArgs[2] = { "nvc_lim_sys", 8 };
    Party ws = party(88, (task_t)8), bad = slowParty(150, 8);
    if (none) CHECK(!bound(1, 700)); else CHECK(bound(1, 3000) && glimit_used(GL_SYSTEM) >= 22u << 20);
    quickTurns(ws, 5, none ? 1000 : 100);
    CHECK(finished(bad, 10000));
    CHECK(!IOServiceClose(bad.c) && !IOServiceClose(ws.c) && !glimit_used(GL_VIDEO) && !glimit_used(GL_SYSTEM));
}
// the channel ends at every moment of it: before, while it waits for the job, and with the buffers in use
static void longJobEnds(int)
{
    ruleArg(); bootArgs[0] = { "nvc_interrupt", 1 }; bootArgs[4] = { "nvc_early", 0 };
    if (!shown()) return;
    int had = 0;
    for (int i = 0; i < 30; i++) {
        Party bad = slowParty(20, 5, false);
        usleep((useconds_t)i * 3000);
        had += model_bound();
        C = bad.c;
        if (i & 1) CHECK(!chanEnd((uint64_t)bad.ch));
        CHECK(!IOServiceClose(bad.c) && !model_bound() && !glimit_used(GL_VIDEO) && !glimit_used(GL_SYSTEM));
    }
    SPEED(had > 3 && had < 30);
    // the job is done long before the driver's thread is: only the wait for that thread keeps the channel
    threadsRmTakes = 5000;
    for (int i = 0; i < 20; i++) {
        Party bad = slowParty(20, 1, false);
        usleep((useconds_t)(12000 + i * 2000));
        CHECK(!IOServiceClose(bad.c) && !model_bound() && !glimit_used(GL_VIDEO) && !glimit_used(GL_SYSTEM));
    }
    threadsRmTakes = 0;
}
// buffers from the start: the others go on beside a program's very first job. A program gets them for a quarter of nvc_early, all together
// for the whole; a channel beyond that gets them late, as before
static void longJobFirst(int)
{
    ruleArg(); bootArgs[0] = { "nvc_interrupt", 1 }; bootArgs[4] = { "nvc_early", 200 };
    if (!shown()) return;
    Party ws = party(88, (task_t)8), bad = slowParty(900, 1, false);
    CHECK(model_bound() == 1);
    usleep(20000);
    CHECK(worstTurn(ws, 10) < 100 && finished(bad, 10000));
    int32_t more[4];
    C = bad.c;
    for (int32_t &ch : more) CHECK(!chanNew(&ch));
    CHECK(model_bound() == 2);                                  // 22 MiB each: a quarter of 200 is two
    CHECK(!chanEnd((uint64_t)more[0]) && model_bound() == 1 && !chanNew(&more[0]) && model_bound() == 2);      // room again
    Party p[7];
    for (int i = 0; i < 7; i++) { programAdd = (uint32_t)i + 1; p[i] = party(501, (task_t)(uintptr_t)(20 + i)); C = p[i].c; CHECK(!chanNew(&more[1])); }
    CHECK(model_bound() == 9);                                  // nine of them are all of it
    programAdd = 0;
    for (Party &q : p) CHECK(!IOServiceClose(q.c));
    CHECK(!IOServiceClose(bad.c) && !IOServiceClose(ws.c) && !model_bound() && !glimit_used(GL_VIDEO) && !glimit_used(GL_SYSTEM));
}
// little video memory: no buffers from the start, not from system memory either, and a program opens as without them; they come late, as before
static void longJobFull(int)
{
    ruleArg(); bootArgs[0] = { "nvc_interrupt", 1 }; bootArgs[4] = { "nvc_early", 100 }; bootArgs[1] = { "nvc_lim_vram_all", 200 };
    if (!shown()) return;
    uint32_t *none;
    Party ws = party(88, (task_t)8), hog = party(501, (task_t)3), one = party(501, (task_t)4);
    CHECK(model_bound() == 2);
    C = hog.c;
    CHECK(boNew(AGPU_BO_DOMAIN_VRAM, 50 << 20, &none));             // about 105 left: less than 22 and 100
    const uint64_t video = glimit_used(GL_VIDEO), system = glimit_used(GL_SYSTEM);
    // Measure the cost of opening the channel before its first job can trigger a late allocation.
    Party late = slowParty(150, 0, false);
    CHECK(glimit_used(GL_VIDEO) - video < 2u << 20 && glimit_used(GL_SYSTEM) - system < 22u << 20);
    queueJobs(late, 12);
    CHECK(bound(3, 3000) && finished(late, 10000));
    for (Party *p : { &ws, &hog, &one, &late }) CHECK(!IOServiceClose(p->c));
    CHECK(!model_bound() && !glimit_used(GL_VIDEO) && !glimit_used(GL_SYSTEM));
}
// thirty programs at once, one of them with long jobs: only that one gets buffers, though all have to wait for it
static void longJobMany(int)
{
    ruleArg(); bootArgs[0] = { "nvc_interrupt", 1 }; bootArgs[4] = { "nvc_early", 0 };
    Party ws = party(88, (task_t)99), p[29];
    for (int i = 0; i < 29; i++) p[i] = party(501, (task_t)(uintptr_t)(10 + i));
    Party bad = slowParty(150, 20);
    for (int r = 0; r < 10; r++) for (auto &q : p) {
        agpu_sync s = { AGPU_SYNC_TIMELINE, q.sync, ++q.n };
        C = q.c; CHECK(!execN((uint32_t)q.ch, nullptr, 0, nullptr, 0, &s, 1));
    }
    if (shown()) { CHECK(bound(1, 3000)); quickTurns(ws, 20, 100); }
    for (auto &q : p) CHECK(finished(q, 5000));
    CHECK(model_bound() == shown() && finished(bad, 10000));
    for (auto &q : p) CHECK(!IOServiceClose(q.c));
    CHECK(!IOServiceClose(bad.c) && !IOServiceClose(ws.c));
}
// SHARE: jobs that can't be interrupted, one after the other. WindowServer draws all the time: how many pictures does it get in ms, beside n such programs?
static int pictures(Party &ws, int ms) { const uint64_t t0 = msNow(); int n = 0; while (msNow() - t0 < (uint64_t)ms) { CHECK(turn(ws, 6000) != ~0ull); n++; usleep(16000); } return n; }
static void solidJobs(int n)
{
    ruleArg(); model_solid = 1;
    Party ws = party(88, (task_t)99), bad[3];
    const int alone = pictures(ws, 1000);
    for (int i = 0; i < n; i++) bad[i] = slowParty(200, 60, false);
    usleep(100000);
    const int beside = pictures(ws, 4000) / 4;
    printf("clientcheck: %d pictures a second alone, %d beside %d program(s) with jobs of 200 ms\n", alone, beside, n);
    CHECK(beside); SPEED(beside >= 20);
    // WindowServer has nothing to do: they get the whole card
    C = bad[0].c;
    CHECK(!chanEnd((uint64_t)bad[0].ch));                       // off or on: its end takes no longer than its wait
    for (int i = 0; i < n; i++) CHECK(!IOServiceClose(bad[i].c));
    const int after = pictures(ws, 1000);
    SPEED(after * 5 >= alone * 4);
    CHECK(!IOServiceClose(ws.c));
}
// a program that goes on with jobs of 300 ms: after three of them the next ones come ten times their length apart, not three times.
// Shorter ones don't get there: LongTurns alone, without waiting for it
// How long a picture of WindowServer takes beside n programs with jobs of ms, which come back as other programs when they are ended.
// For measuring: BESIDE="n ms [limit]" PART=beside; SECONDS_=s
struct Beside { uint64_t median, worst, still; int back, made; };
static Beside besideLong(int n, int ms, int secs)
{
    enum { MOST = 16 };
    static uint64_t w[20000];
    Party ws = party(88, (task_t)99), bad[MOST];
    int pids = 2, back = 0, k = 0;
    uint64_t still = 0;
    CHECK(n <= MOST);
    for (int i = 0; i < n; i++) { test_pid = pids++; programAdd = (uint32_t)pids; bad[i] = slowParty(ms, 30, false); }
    usleep(100000);
    const uint64_t t0 = msNow();
    while (msNow() - t0 < (uint64_t)secs * 1000 && k < 20000) {
        test_pid = 1; w[k] = turn(ws, 60000);
        CHECK(w[k] != ~0ull);
        if (w[k] > 100) still += w[k];
        k++;
        usleep(16000);
        for (int i = 0; i < n && back < 400; i++) {
            // with its ring full a program waits in the driver, and this one thread would draw no pictures meanwhile
            agpu_sync_point old = { bad[i].sync, 0, bad[i].n - 40 }; C = bad[i].c;
            if (bad[i].n > 40 && waitPoints(&old, 1, 0) == kIOReturnTimeout) continue;
            agpu_sync s = { AGPU_SYNC_TIMELINE, bad[i].sync, bad[i].n + 1 };
            if (!execN((uint32_t)bad[i].ch, nullptr, 0, nullptr, 0, &s, 1)) { bad[i].n++; continue; }
            IOServiceClose(bad[i].c); test_pid = pids++; programAdd = (uint32_t)pids; back++;
            bad[i] = slowParty(ms, 2, false);
        }
    }
    const uint64_t all = msNow() - t0;
    std::sort(w, w + k);
    const Beside r = { w[k / 2], w[k - 1], still * 100 / all, back, k };
    printf("clientcheck: beside %d program(s) with jobs of %d ms: %d pictures in %llu s, median %llu ms, worst %llu ms, stood still %llu%% of the time, came back %d times\n",
           n, ms, k, (unsigned long long)(all / 1000), (unsigned long long)r.median, (unsigned long long)r.worst, (unsigned long long)r.still, back);
    for (int i = 0; i < n; i++) IOServiceClose(bad[i].c);
    IOServiceClose(ws.c);
    return r;
}
static void beside(int)
{
    int n = 4, ms = 900, limit = 0;
    if (const char *b = getenv("BESIDE")) sscanf(b, "%d %d %d", &n, &ms, &limit);
    ruleArg(); model_solid = 1;
    if (limit) bootArgs[0] = { "nvc_joblimit", (uint64_t)limit };
    besideLong(n, ms, getenv("SECONDS_") ? atoi(getenv("SECONDS_")) : 40);
}
// Programs that begin with a short job and are let off for it: a few of them, then all take turns
static void solidTrick(int n)
{
    const bool one = n < 0;             // one program with so many channels. One long job more than it pays for: whose the first was isn't known
    if (one) n = -n;
    ruleArg(); model_solid = 1;
    Party ws = party(88, (task_t)99), bad[16];
    for (int i = 0; i < n; i++) { test_pid = one ? 2 : 2 + i; programAdd = one ? 2 : (uint32_t)i + 2; model_slow_ms = 1; bad[i] = party(501, (task_t)2); model_slow_ms = 0; CHECK(turn(bad[i], 2000) != ~0ull); }
    model_slow_all(1, 600);
    for (int i = 0; i < n; i++) for (int k = 0; k < 30; k++) { agpu_sync s = { AGPU_SYNC_TIMELINE, bad[i].sync, ++bad[i].n }; C = bad[i].c; CHECK(!execN((uint32_t)bad[i].ch, nullptr, 0, nullptr, 0, &s, 1)); }
    usleep(50000);
    uint64_t worst = 0, still = 0, late = 0; const uint64_t t0 = msNow();
    test_pid = 1;
    while (msNow() - t0 < 25000) { const uint64_t t = turn(ws, 20000); if (t > worst) worst = t; if (t > 100) { still += t; if (msNow() - t0 > 8000) late += t; } usleep(16000); }
    printf("clientcheck: %d %s with a short job first, then of 600 ms: worst %llu ms, stood still %llu ms of the first 8 s, then %llu%%\n", n, one ? "channels of one program" : "programs", (unsigned long long)worst, (unsigned long long)(still - late), (unsigned long long)(late / 170));
    SPEED(worst < 1200); SPEED(still - late < (one ? 3300 : 5400)); SPEED(late / 170 < 45);
    for (int i = 0; i < n; i++) CHECK(!IOServiceClose(bad[i].c));
    CHECK(!IOServiceClose(ws.c));
}
// The first jobs of n programs, all there at once: WindowServer waits for one of them, not for one after the other
static void solidNew(int n)
{
    ruleArg(); model_solid = 1; model_start_short = 1;         // else the channel's setup is a long piece of its own ("jobs of many long pieces")
    const Beside r = besideLong(n, 600, 12);
    CHECK(r.made > 1); SPEED(r.worst < 1000); SPEED(r.still < 50);
}
// Ended at the limit and back as another program each time: the pause comes after these too
static void solidBack(int)
{
    ruleArg(); model_solid = 1;
    bootArgs[0] = { "nvc_joblimit", 500 };
    const Beside r = besideLong(4, 5000, 15);
    CHECK(r.back > 1); SPEED(r.worst < 900); SPEED(r.still < 50);
}
// An ordinary program opened while another's long jobs come: it waits for its first job, and is then drawn like one that was there before
static void solidGuest(int ms)
{
    ruleArg(); model_solid = 1;
    if (!ms) ms = 600;
    Party ws = party(88, (task_t)99), old = party(502, (task_t)3);
    CHECK(turn(old, 1000) < 1000);
    test_pid = 2; programAdd = 2;
    Party bad = slowParty(ms, 60, false);
    test_pid = 1; pictures(ws, 3000);
    test_pid = 3; programAdd = 3;
    Party guest = party(503, (task_t)4);
    Party *two[] = { &old, &guest };
    uint64_t next[2] = {}, sent = msNow(), first = 0;
    int jobs[2] = {};
    for (Party *p : two) { agpu_sync s = { AGPU_SYNC_TIMELINE, p->sync, ++p->n }; C = p->c; CHECK(!execN((uint32_t)p->ch, nullptr, 0, nullptr, 0, &s, 1)); }
    while (msNow() - sent < 20000) {
        test_pid = 1; CHECK(turn(ws, 6000) != ~0ull); usleep(16000);
        for (int i = 0; i < 2; i++) {
            if (msNow() < next[i] || !finished(*two[i], 0)) continue;
            if (i && !first) first = msNow() - sent;
            if (!i || first) jobs[i]++;
            agpu_sync s = { AGPU_SYNC_TIMELINE, two[i]->sync, ++two[i]->n }; C = two[i]->c;
            CHECK(!execN((uint32_t)two[i]->ch, nullptr, 0, nullptr, 0, &s, 1));
            next[i] = msNow() + 16;
        }
    }
    printf("clientcheck: beside jobs of %d ms: a program from before did %d jobs in 20 s; one opened meanwhile waited %llu ms, then did %d\n", ms, jobs[0], (unsigned long long)first, jobs[1]);
    CHECK(first && jobs[0] && jobs[1]); SPEED(first < (ms < 1000 ? 9000 : 12500)); SPEED(jobs[1] * 1000ull / (20001 - first) * 2 > jobs[0] * 1000ull / 20000);
    for (Party *p : { &ws, &old, &guest, &bad }) CHECK(!IOServiceClose(p->c));
}
// Eight ordinary programs opened at once meanwhile: each is let off as soon as its first job is done, not after half a second
static void solidGuests(int)
{
    enum { N = 8 };
    ruleArg(); model_solid = 1;
    Party ws = party(88, (task_t)99), guest[N];
    test_pid = 2; programAdd = 2;
    Party bad = slowParty(600, 60, false);
    test_pid = 1;
    while (turn(ws, 6000) < 300) usleep(5000);                  // its pause begins
    for (int i = 0; i < N; i++) { test_pid = 3 + i; programAdd = (uint32_t)i + 3; guest[i] = party(503, (task_t)4); }
    const uint64_t t0 = msNow();
    for (Party &p : guest) { agpu_sync s = { AGPU_SYNC_TIMELINE, p.sync, ++p.n }; C = p.c; CHECK(!execN((uint32_t)p.ch, nullptr, 0, nullptr, 0, &s, 1)); }
    test_pid = 1;
    int done = 0; uint64_t all = 0;
    while (!all && msNow() - t0 < 20000) {
        CHECK(turn(ws, 6000) != ~0ull); usleep(5000);
        for (done = 0; done < N && finished(guest[done], 0); done++) ;
        if (done == N) all = msNow() - t0;
    }
    printf("clientcheck: eight programs opened beside jobs of 600 ms: all had their first job done after %llu ms\n", (unsigned long long)all);
    CHECK(all); SPEED(all < 3500);
    CHECK(!IOServiceClose(bad.c) && !IOServiceClose(ws.c));
    for (Party &p : guest) CHECK(!IOServiceClose(p.c));
}
// Where the card doesn't show whose job it has, the one whose turn it is is taken for it. Not one that only waits its first turns out: a program
// let off before may have come with the long one. The harmless one pays nothing, now or when it ends
static void solidBlame(int)
{
    ruleArg(); model_solid = 1; model_fair = 1;
    Party ws = party(88, (task_t)99);
    test_pid = 2; programAdd = 2;
    Party bad = slowParty(600, 60, false);
    test_pid = 3; programAdd = 3; model_slow_ms = 5;
    Party calm = party(503, (task_t)3);
    test_pid = 4; programAdd = 4; model_slow_ms = 1;
    Party late = party(504, (task_t)4);
    model_slow_ms = 0;
    auto send = [](Party &p) { agpu_sync s = { AGPU_SYNC_TIMELINE, p.sync, ++p.n }; C = p.c; CHECK(!execN((uint32_t)p.ch, nullptr, 0, nullptr, 0, &s, 1)); };
    CHECK(turn(late, 5000) != ~0ull);
    model_slow_all(1, 400);
    bool slow = false;
    uint64_t lost = 0, next = 0, draw = 0;
    int sent = 0;
    const uint64_t t0 = msNow();
    while (msNow() - t0 < 20000) {
        if (msNow() > draw && finished(ws, 0)) { send(ws); draw = msNow() + 16; }
        if (msNow() > next && finished(calm, 0)) { send(calm); next = msNow() + 40; }
        IOLockLock(pollLock);
        const uint64_t now = mk_now_ns();
        bool turnIs = onTurn && onTurn->uid == 503;
        for (Chan *c = liveChans; c; c = c->nextLive) if (c->uid == 503 && (slowPrograms.has(c->program.id, now) || c->owes)) slow = true;
        for (const LostTime::One &u : lostTime.one) { uint64_t id; memcpy(&id, u.id, 8); if (id == (ownLimit() ? 3003 : 503) && u.lost > lost) lost = u.lost; }
        IOLockUnlock(pollLock);
        if (turnIs && finished(late, 0)) { send(late); sent++; }
        usleep(1000);
    }
    printf("clientcheck: a harmless program beside two with long jobs, one of them %d times in its turn: %s, %llu ms on its account\n", sent, slow ? "TAKEN FOR ONE OF THEM" : "not blamed", (unsigned long long)(lost / 1000000));
    CHECK(!slow && !lost && !charged[503] && !turns[503]);
    for (Party *p : { &ws, &bad, &calm, &late }) CHECK(!IOServiceClose(p->c));
}
// Whose long job it was, where the card doesn't show it, when a harmless job is on the card's list right beside each long one. how: 0 in front of it, from
// another channel of the same program; 1 in front, another program's; 2 the same, but only once that program is let off again; 3 another program's, right
// behind it; 4 two programs of one user take turns with the long job; 5 no harmless job at all, to compare; 6 one long job, once, a harmless one in front; 7 only WindowServer
// itself has a long job, once. calm: so many other programs draw as well,
// 2 ms every 16. Nobody harmless pays, whoever has the long jobs is known soon, and WindowServer has the card most of the time
static void solidHide(int arg)
{
    const int how = arg % 10, calms = arg / 10;
    ruleArg(); model_solid = 1; model_fair = 1; model_start_short = 1;
    auto send = [](Party &p) { agpu_sync s = { AGPU_SYNC_TIMELINE, p.sync, ++p.n }; C = p.c; CHECK(!execN((uint32_t)p.ch, nullptr, 0, nullptr, 0, &s, 1)); };
    auto make = [](int pid, uint32_t prog, uint32_t uid, int ms) { test_pid = pid; programAdd = prog; model_slow_ms = ms; Party p = party(uid, (task_t)(uintptr_t)pid); model_slow_ms = 0; return p; };
    test_pid = 1; programAdd = 0;
    Party ws = party(88, (task_t)99), calm[4] = {};
    // the lengths of the two are changed below: no two channels here have the same one otherwise
    Party front = make(3, how ? 3 : 4, how == 4 ? 504 : 503, 5), slow = make(4, 4, 504, 400);
    for (int i = 0; i < calms; i++) calm[i] = make(5 + i, 5 + i, 505 + i, 2);
    CHECK(turn(front, 5000) != ~0ull && turn(slow, 5000) != ~0ull);
    for (int i = 0; i < calms; i++) CHECK(turn(calm[i], 5000) != ~0ull);
    auto chan = [](int pid, bool (*what)(Chan *)) { bool r = false; IOLockLock(pollLock); for (Chan *c = liveChans; c; c = c->nextLive) if (c->pid == pid && what(c)) r = true; IOLockUnlock(pollLock); return r; };
    auto known = [](Chan *c) { return slowPrograms.has(c->program.id, mk_now_ns()) || c->owes; };
    auto inside = [](Chan *c) { return !!nvc_accel_chan_inside(c->nv); };
    auto both = [&](Party &a, int pid, Party &b) { send(a); for (const uint64_t t = msNow(); !chan(pid, inside) && !finished(a, 0) && msNow() - t < 20; ) usleep(100); send(b); };
    uint64_t draw = 0, again = 0, next[4] = {}, sent[4] = {}, most[4] = {}, sentWs = 0, mostWs = 0;
    int jobs = 0, found = -1, pics = 0, own = 0, did[4] = {};
    bool blamed = false, swapped = false;
    const uint64_t t0 = msNow();
    while (msNow() - t0 < 20000) {
        if (finished(ws, 0)) {
            if (sentWs) { pics++; if (msNow() - sentWs > mostWs) mostWs = msNow() - sentWs; sentWs = 0; }
            if (msNow() > draw) {
                if (how == 7 && own < 2 && msNow() - t0 > 2000) { if (!own++) model_slow_all(0, 399); else model_slow_all(399, 0); }
                sentWs = msNow(); send(ws); draw = msNow() + 16;
            }
        }
        for (int i = 0; i < calms; i++) {
            if (!finished(calm[i], 0)) continue;
            if (sent[i]) { did[i]++; if (msNow() - sent[i] > most[i]) most[i] = msNow() - sent[i]; sent[i] = 0; }
            if (msNow() > next[i]) { sent[i] = msNow(); send(calm[i]); next[i] = msNow() + 16; }
            if (chan(5 + i, known)) blamed = true;
        }
        const bool idle = finished(front, 0) && finished(slow, 0);
        if (idle && how == 6 && jobs == 1) { if (msNow() > again) { send(front); again = msNow() + 16; } }      // goes on drawing
        else if (idle && how == 7) { if (msNow() > again) { send(front); again = msNow() + 16; } }
        else if (idle) {
            if (how == 2 && chan(3, [](Chan *c) { return c->blocks; })) { send(front); continue; }
            if (how == 4 && jobs) { model_slow_all(400, 401); model_slow_all(5, 400); model_slow_all(401, 5); swapped = !swapped; }
            if (how == 5) send(slow);
            else if (how == 3) both(slow, 4, front);
            else if (swapped) both(slow, 4, front);         // the harmless one is in front, whichever that is
            else both(front, 3, slow);
            jobs++;
        }
        if (found < 0 && (chan(4, known) || (how == 4 && chan(3, known)))) found = jobs;
        if (how && how != 4 && how != 5 && chan(3, known)) blamed = true;
        usleep(300);
    }
    IOLockLock(pollLock);
    for (const LostTime::One &u : lostTime.one) { uint64_t id; memcpy(&id, u.id, 8); if (u.lost && ((id == 3003 && how && how != 4 && how != 5) || (id >= 3005 && id < 3009))) blamed = true; }
    IOLockUnlock(pollLock);
    for (int u : { 503, 505, 506, 507, 508 }) if (charged[u] || (turns[u] && (u != 503 || how))) blamed = true;
    printf("clientcheck: whose long job, way %d, %d others: found at %d of %d long jobs, harmless ones %s, %d pictures, longest wait %llu ms", how, calms, found, jobs,
           blamed ? "BLAMED" : "not blamed", pics, (unsigned long long)mostWs);
    for (int i = 0; i < calms; i++) printf("%s %d (%llu ms)", i ? "," : "; the others' jobs:", did[i], (unsigned long long)most[i]);
    puts("");
    if (how) CHECK(!blamed);
    CHECK(jobs <= 9 && pics >= 800);
    for (Party *p : { &ws, &front, &slow }) CHECK(!IOServiceClose(p->c));
    for (int i = 0; i < calms; i++) CHECK(!IOServiceClose(calm[i].c));
}
// A program with long jobs that hides, on a card that can't be interrupted and doesn't show whose job it has. WindowServer draws all the time, a
// harmless program (503) every 16 ms. way: 0 a job of 1500 ms, its program closes at once and comes back; 1 the same with 400 ms; 4 sixteen channels
// opened before, a short job in front of each long one; 5 thirty-two channels, each another program's; 9 a harmless program with jobs of 30 ms beside a
// long one behind another's. 10, 11: as 0 and 1, but it comes back as another program each time
static void solidAway(int arg)
{
    const int way = arg % 10;
    const bool other = arg > 9;
    ruleArg(); model_solid = 1; model_fair = 1; model_start_short = 1;
    auto send = [](Party &p) { agpu_sync s = { AGPU_SYNC_TIMELINE, p.sync, ++p.n }; C = p.c; return execN((uint32_t)p.ch, nullptr, 0, nullptr, 0, &s, 1); };
    auto make = [](int pid, uint32_t prog, uint32_t uid, int ms) { test_pid = pid; programAdd = prog; model_slow_ms = ms; Party p = party(uid, (task_t)(uintptr_t)pid); model_slow_ms = 0; return p; };
    auto has = [](uint32_t uid, bool (*what)(Chan *)) { bool r = false; IOLockLock(pollLock); for (Chan *c = liveChans; c; c = c->nextLive) if (c->uid == uid && what(c)) r = true; IOLockUnlock(pollLock); return r; };
    auto known = [](Chan *c) { return slowPrograms.has(c->program.id, mk_now_ns()) || c->owes; };
    auto inside = [](Chan *c) { return !!nvc_accel_chan_inside(c->nv); };
    struct Closer { std::atomic<int> busy{0}; unsigned c = 0; uint64_t next = 0; pthread_t th{}; bool ran = false; } k;
    test_pid = 1; programAdd = 0;
    Party ws = party(88, (task_t)99), calm = make(3, 3, 503, way == 9 ? 30 : 5), many[32] = {}, front = {}, slow = {};
    CHECK(turn(calm, 5000) != ~0ull);
    const int chans4 = way == 4 ? 16 : way == 5 ? 32 : 0; const bool back = way <= 1;
    for (int i = 0; i < chans4; i++) { many[i] = make(way == 4 ? 4 : 40 + i, way == 4 ? 4 : 40 + i, way == 4 ? 600 : 600 + i, i & 1 ? 400 : 5); CHECK(turn(many[i], 5000) != ~0ull); }
    if (way == 9) { front = make(5, 5, 505, 6); slow = make(4, 4, 600, 400); CHECK(turn(front, 5000) != ~0ull && turn(slow, 5000) != ~0ull); }
    int pics = 0, did = 0, jobs = 0, found = -1, pid = 100, refused = 0, blameAt = -1, at = 0;
    const char *reason = nullptr;
    uint64_t draw = 0, next = 0, sentWs = 0, mostWs = 0, sent = 0, most = 0;
    bool shutOut = false;
    int shutAt = -1;
    const uint64_t t0 = msNow();
    while (msNow() - t0 < 20000) {
        const uint64_t now = msNow();
        if (finished(ws, 0)) {
            if (sentWs) { pics++; if (now - sentWs > mostWs) mostWs = now - sentWs; sentWs = 0; }
            if (now > draw) {
                sentWs = now; send(ws); draw = now + 16;
            }
        }
        if (finished(calm, 0)) {
            if (sent) { did++; if (now - sent > most) most = now - sent; sent = 0; }
            if (now > next) { sent = now; send(calm); next = now + (way == 9 ? 0 : 16); }
        }
        if (back && !k.busy && now >= k.next && !shutOut) {
            if (k.ran) { pthread_join(k.th, nullptr); k.ran = false; }
            k.next = now + 25;
            unsigned got = 0;
            test_uid = 600; test_pid = pid++; program = (task_t)4; programAdd = other ? (uint32_t)pid : 4;
            if (IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &got)) { shutOut = true; shutAt = jobs; }     // for good, as it should be
            else {
                model_slow_ms = way ? 400 : 1500; CHECK(!IOServiceClose(got)); Party b = party(600, (task_t)4); model_slow_ms = 0;
                if (send(b)) { refused++; IOServiceClose(b.c); }
                else {
                    jobs++; k.c = b.c; k.busy = 1; k.ran = true;
                    CHECK(!pthread_create(&k.th, nullptr, [](void *a) -> void * { Closer *q = (Closer *)a; IOServiceClose(q->c); q->busy = 0; return nullptr; }, &k));
                }
            }
        }
        if (chans4) {
            Party &a = many[at], &b = many[at + 1];
            bool idle = true;
            for (int i = 0; i < chans4; i++) idle = idle && finished(many[i], 0);
            if (idle) { send(a); usleep(1500); send(b); jobs++; at = (at + 2) % chans4; }
        }
        if (way == 9 && finished(front, 0) && finished(slow, 0)) {
            send(front);
            for (const uint64_t t = msNow(); !has(505, inside) && !finished(front, 0) && msNow() - t < 20; ) usleep(100);
            send(slow); jobs++;
        }
        bool guilty = false;
        for (int u = 600; u < 632; u++) guilty = guilty || has((uint32_t)u, known);
        if (back) { uint8_t id[20] = {}; const uint64_t v = 4004; memcpy(id, &v, 8); IOLockLock(pollLock); guilty = slowPrograms.has(id, mk_now_ns()) || lostTime.over(id, mk_now_ns()); IOLockUnlock(pollLock); }
        if (found < 0 && guilty) found = jobs;
        if (blameAt < 0) {
            // Keep the first positive check in the original order. More than one may hold.
            if (has(503, known)) reason = "slow program or time owed";
            else if (charged[503]) reason = "time charged";
            else if (turns[503]) reason = "turns announced";
            if (reason) blameAt = (int)(now - t0);
        }
        usleep(300);
    }
    printf("clientcheck: a program with long jobs hides, way %d: found at %d of %d long jobs, WindowServer %d pictures, longest wait %llu ms; harmless %d jobs, longest %llu ms, %s (at %d ms); refused %d, shut out at %d\n", arg, found, jobs, pics,
           (unsigned long long)mostWs, did, (unsigned long long)most, blameAt >= 0 ? "BLAMED" : "not blamed", blameAt, refused, shutAt);
    if (k.ran) pthread_join(k.th, nullptr);
    if (reason) printf("clientcheck: way %d, first check that flagged the harmless program at %d ms: %s\n", arg, blameAt, reason);
    CHECK(blameAt < 0 && did && pics); SPEED(pics > 600); SPEED(mostWs < 1300);
    CHECK(!IOServiceClose(ws.c) && !IOServiceClose(calm.c));
    for (int i = 0; i < chans4; i++) CHECK(!IOServiceClose(many[i].c));
    if (front.c) CHECK(!IOServiceClose(front.c) && !IOServiceClose(slow.c));
}
// RM doesn't put one channel back on the runlist: all others come back all the same
static void solidRefused(int)
{
    ruleArg(); model_solid = 1;
    Party ws = party(88, (task_t)99);
    test_pid = 3; programAdd = 3; model_slow_ms = 5;
    Party calm = party(503, (task_t)3);
    test_pid = 4; programAdd = 4; model_slow_ms = 7;
    Party ill = party(504, (task_t)4);          // the newer one is looked at first
    model_slow_ms = 0;
    CHECK(turn(calm, 5000) != ~0ull && turn(ill, 5000) != ~0ull);
    model_no_run = 7;
    test_pid = 2; programAdd = 2;
    Party bad = slowParty(600, 3, false);
    auto send = [](Party &p) { agpu_sync s = { AGPU_SYNC_TIMELINE, p.sync, ++p.n }; C = p.c; CHECK(!execN((uint32_t)p.ch, nullptr, 0, nullptr, 0, &s, 1)); };
    usleep(20000);
    send(ill); send(calm);
    const uint64_t t0 = msNow();
    uint64_t back = 0;
    while (msNow() - t0 < 12000 && !back) { test_pid = 1; CHECK(turn(ws, 6000) != ~0ull); usleep(5000); if (finished(calm, 0)) back = msNow() - t0; }
    if (back) printf("clientcheck: one channel can't be put back: the program behind it is back after %llu ms\n", (unsigned long long)back);
    else puts("clientcheck: one channel can't be put back: the program behind it is GONE too");
    CHECK(back);
    // and that one too once RM does it again, though nothing else happens any more
    CHECK(!IOServiceClose(bad.c));
    usleep(300000);
    model_no_run = 0;
    CHECK(finished(ill, 12000));
    for (Party *p : { &ws, &calm, &ill }) CHECK(!IOServiceClose(p->c));
}
// A program that lets go of its channel with the job on the card: that one job counts once for how often such jobs come, not twice
static void solidOnce(int)
{
    ruleArg(); model_solid = 1;
    Party ws = party(88, (task_t)99);
    test_pid = 2; programAdd = 2;
    Party bad = slowParty(600, 1, false);
    usleep(50000);
    { agpu_sync s = { AGPU_SYNC_TIMELINE, ws.sync, ++ws.n }; C = ws.c; CHECK(!execN((uint32_t)ws.ch, nullptr, 0, nullptr, 0, &s, 1)); }
    usleep(250000);
    C = bad.c; CHECK(!chanEnd((uint64_t)bad.ch));
    CHECK(finished(ws, 6000));
    usleep(50000);
    IOLockLock(pollLock);
    const uint64_t first = longTurns.at[0], second = longTurns.at[1];
    IOLockUnlock(pollLock);
    printf("clientcheck: a job whose channel is let go meanwhile: counted %d times\n", !!first + !!second);
    CHECK(!second && (first || !shown()));       // Turing doesn't show whose the first one is
    CHECK(!IOServiceClose(bad.c) && !IOServiceClose(ws.c));
}
// One program, many processes, each with an endless job queued: once it is out, those still waiting for their turn never start. Those whose
// waits end so are told, and nobody else loses anything
static void outQueued(int)
{
    ruleArg(); model_solid = 1; bootArgs[0] = { "nvc_joblimit", 1000 };
    if (!shown()) return;
    Party ws = party(88, (task_t)99), good, bad[16];
    test_pid = 2; good = party(503, (task_t)5);
    for (int i = 0; i < 16; i++) { test_pid = 3 + i; processAdd = 60 + i; bad[i] = slowParty(60000, 2, false); }
    test_pid = 1; processAdd = 0;
    uint64_t lost = 0; const uint64_t t0 = msNow();
    while (msNow() - t0 < 30000) { const uint64_t w = turn(ws, 20000); CHECK(w != ~0ull); if (w > 100) lost += w; usleep(16000); }
    int told = 0; for (Party &b : bad) told += finished(b, 100);
    printf("clientcheck: sixteen processes of one program with endless jobs: %d ended by the card, %d of 16 told, WindowServer waited %llu ms in all\n", (int)charges[501], told, (unsigned long long)lost);
    CHECK(charges[501] >= 9 && charges[501] <= 10);       // one may have been let on already
    CHECK(told == 16);
    CHECK(turn(good, 2000) < 2000);
    for (Party &b : bad) CHECK(!IOServiceClose(b.c));
    CHECK(!IOServiceClose(good.c) && !IOServiceClose(ws.c));
}
// The switch that takes the job at work off the runlist holds RM until that job ends. While it did so before the others were off, the next
// endless job started, and the next, and whoever wanted RM (a look at the monitors: many calls) waited for all of them
static std::atomic<bool> lookEnds{false};
static std::atomic<uint64_t> lookWorst{0};
static void *lookThread(void *)
{
    while (!lookEnds) {
        const uint64_t t0 = msNow();
        for (int i = 0; i < 20; i++) { model_call(); usleep(2000); }
        if (msNow() - t0 > lookWorst) lookWorst = msNow() - t0;
        usleep(100000);
    }
    return nullptr;
}
// late: they have no buffers for being interrupted from the start (one program gets them for five channels on an RTX 3070), so they are to get them
// once such a job is at work. That took them off the runlist with the job at work: the same again, past the turns
static void offLast(int late)
{
    ruleArg(); model_solid = 1; bootArgs[0] = { "nvc_joblimit", 1000 };
    if (late) { bootArgs[1] = { "nvc_interrupt", 1 }; bootArgs[4] = { "nvc_early", 0 }; }
    if (!shown()) return;
    Party ws = party(88, (task_t)99), bad[8];
    for (int i = 0; i < 8; i++) { test_pid = 2 + i; programAdd = (uint32_t)i + 2; bad[i] = slowParty(60000, 2, false); }
    test_pid = 1; programAdd = 0;
    pthread_t look; CHECK(!pthread_create(&look, nullptr, lookThread, nullptr));
    uint64_t worst = 0; const uint64_t t0 = msNow();
    while (msNow() - t0 < 20000) { const uint64_t w = turn(ws, 20000); CHECK(w != ~0ull); if (w > worst) worst = w; usleep(16000); }
    lookEnds = true; pthread_join(look, nullptr);
    printf("clientcheck: eight programs with endless jobs%s: WindowServer's worst wait %llu ms, the longest look at the monitors %llu ms\n", late ? ", no buffers" : "", (unsigned long long)worst, (unsigned long long)lookWorst.load());
    SPEED(worst < 1500); SPEED(lookWorst < 1500);       // one job at the limit, not two
    for (Party &b : bad) CHECK(!IOServiceClose(b.c));
    CHECK(!IOServiceClose(ws.c));
}
// An honest long job waits for those that were there before it, never for ever new ones: at most one turn of each, and the pause after it
// (a channel is made with a job of its own: that one is short)
static void newcomers(int)
{
    ruleArg(); model_solid = 1; model_start_short = 1;
    if (!shown()) return;
    Party ws = party(88, (task_t)99), come[24];
    test_pid = 2; programAdd = 2; Party bad = slowParty(600, 3, false);
    test_pid = 1; pictures(ws, 900);
    CHECK(troubleOn(mk_now_ns()));
    test_pid = 3; programAdd = 3; Party old = slowParty(1, 1, false); model_slow_all(1, 600);
    const uint64_t t0 = msNow(); uint64_t done = 0; int n = 0;
    while (msNow() - t0 < 40000 && !done) {
        if (n < 24 && msNow() - t0 > (uint64_t)n * 400) { test_pid = 4 + n; programAdd = (uint32_t)n + 4; come[n++] = slowParty(1, 1, false); model_slow_all(1, 600); }
        test_pid = 1; CHECK(turn(ws, 20000) != ~0ull); usleep(16000);
        if (finished(old, 0)) done = msNow() - t0;
    }
    printf("clientcheck: a long job with one before it and a new one every 400 ms behind it: done after %llu ms, %d had come\n", (unsigned long long)done, n);
    CHECK(done); SPEED(done < 9000);        // the pause that runs, the one before it and its pause, its own job
    for (int i = 0; i < n; i++) CHECK(!IOServiceClose(come[i].c));
    CHECK(!IOServiceClose(bad.c) && !IOServiceClose(old.c) && !IOServiceClose(ws.c));
}
// Three programs whose next long job comes as soon as the last one is told: each in its turn, WindowServer has the pauses. (The other tests
// queue their jobs in a row; on the real card one program ran 68 like these one after the other, the two others waited 41 s)
// late: the word that a job is done comes so many ms after its end, as on a PC with much to do. And each program needs 700 ms of its own before its
// next job, more than a turn waits for one. Whoever hears of its job only in its next turn has missed that one, too: it waits for two rounds
static void oneByOne(int late)
{
    ruleArg(); model_solid = 1; model_start_short = 1;
    if (!shown()) return;
    Party ws = party(88, (task_t)99), p[3];
    int done[3] = {};
    for (int i = 0; i < 3; i++) { test_pid = 2 + i; programAdd = (uint32_t)i + 2; p[i] = slowParty(1, 0); }     // its start job is over and stays short
    model_slow_all(1, 600); model_report_ms = late;
    uint64_t since[3] = {}, due[3] = {}, longest = 0;
    auto next = [](Party &q) { agpu_sync s = { AGPU_SYNC_TIMELINE, q.sync, ++q.n }; C = q.c; CHECK(!execN((uint32_t)q.ch, nullptr, 0, nullptr, 0, &s, 1)); };
    for (int i = 0; i < 3; i++) { test_pid = 2 + i; next(p[i]); since[i] = msNow(); }
    test_pid = 1; next(ws);
    const uint64_t t0 = msNow(); uint64_t from = t0, lost = 0;
    while (msNow() - t0 < (late ? 45000 : 30000)) {
        for (int i = 0; i < 3; i++) {
            if (since[i] && finished(p[i], 0)) { done[i]++; longest = std::max(longest, msNow() - since[i]); since[i] = 0; due[i] = msNow() + (late ? 700 : 0); }
            if (!since[i] && msNow() >= due[i]) { test_pid = 2 + i; next(p[i]); since[i] = msNow(); }
        }
        test_pid = 1;
        if (finished(ws, 0)) { const uint64_t ms = msNow() - from; if (ms > 100) lost += ms; usleep(5000); from = msNow(); next(ws); }
        usleep(1000);
    }
    for (uint64_t s : since) if (s) longest = std::max(longest, msNow() - s);     // whoever still waits
    const int most = std::max(done[0], std::max(done[1], done[2])), least = std::min(done[0], std::min(done[1], done[2]));
    printf("clientcheck: three programs with one job of 600 ms after the other: %d, %d and %d done, WindowServer waited %llu ms in all; told %d ms late, longest wait for a job %llu ms\n", done[0], done[1], done[2], (unsigned long long)lost, late, (unsigned long long)longest);
    // a round of the turns is made to take at most 12 s (longturns.h), before it there may be the jobs of the start and the pause after them all. Late words lengthen
    // each job, but may not cost a round
    SPEED(longest < 16000 + (uint64_t)late);
    CHECK(least && most - least <= 2); CHECK(lost < (late ? 22000 : 15000));
    for (Party &b : p) CHECK(!IOServiceClose(b.c));
    CHECK(!IOServiceClose(ws.c));
}
// Who pays for lost time. One program comes back as eight processes, each with an endless job; beside each, another program of the same user has a
// draw of 300 ms, that can't be interrupted, a new process each time. Only the first one's limit gets shorter. how: the usual limit in ms
// how < 0: the desktop stands still. The card's limit runs only while somebody wants the card, and who stands at a shut gate doesn't
static void whoPays(int how)
{
    const bool still = how < 0;
    if (still) how = -how;
    ruleArg(); model_solid = 1; model_start_short = 1; bootArgs[0] = { "nvc_joblimit", (uint64_t)how };
    Party ws = party(88, (task_t)99);
    int gone = 0;
    uint64_t worst = 0, wait = 0;
    const uint64_t begin = msNow();
    for (int i = 0; i < 8; i++) {
        processAdd = i; programAdd = 0; test_pid = 20 + i;
        Party bad = party(501, (task_t)2);
        model_endless = 1; C = bad.c;
        const uint64_t t0 = msNow();
        CHECK(!execN((uint32_t)bad.ch, nullptr, 0, nullptr, 0, nullptr, 0));
        while (__atomic_load_n(&model_endless, __ATOMIC_ACQUIRE) && msNow() - t0 < 30000) usleep(1000);
        CHECK(!model_endless);
        processAdd = i; programAdd = 7; test_pid = 40 + i;
        Party good = slowParty(300, 1, false);
        const uint64_t t1 = msNow();
        Chan *g = nullptr;
        IOLockLock(pollLock); for (Chan *c = liveChans; c; c = c->nextLive) if (c->pid == 40 + i) g = c; IOLockUnlock(pollLock);
        CHECK(g);
        test_pid = 1;
        while (!finished(good, 0) && !nvc_accel_chan_error(g->nv) && msNow() - t1 < 30000) { const uint64_t t = still ? 0 : turn(ws, 20000); CHECK(t != ~0ull); if (t > worst) worst = t; usleep(2000); }
        if (nvc_accel_chan_error(g->nv) || !finished(good, 0)) gone++;
        if (msNow() - t1 > wait) wait = msNow() - t1;
        CHECK(!IOServiceClose(good.c) && !IOServiceClose(bad.c));
    }
    printf("clientcheck: %slimit %d ms, 8 endless jobs of one program: %d of 8 draws of 300 ms of another one were ended, the longest took %llu ms; the desktop's longest wait %llu ms, %llu ms lost, %llu ms in all\n", still ? "still desktop, " : "", how, gone,
           (unsigned long long)wait, (unsigned long long)worst, (unsigned long long)charged[501], (unsigned long long)(msNow() - begin));
    CHECK(!gone);
    if (still) CHECK(wait < (uint64_t)how * 4 + 5000);                      // nobody asks for the card: the usual limit, and nobody waits for good
    else CHECK(charged[501] <= (uint64_t)how * (3000 / how + 1) + 8 * 250); // the culprit's limit did get shorter
    CHECK(!IOServiceClose(ws.c));
}
// A program whose turn comes while another's long job is just starting, one the driver didn't know yet, has had no turn: it is the next one,
// not the last. (On the real card the first picture of a program waited 24 s like that)
static void passedOver(int)
{
    ruleArg(); model_solid = 1; model_start_short = 1;
    if (!shown()) return;
    Party ws = party(88, (task_t)99), p[2];
    auto next = [](Party &q) { agpu_sync s = { AGPU_SYNC_TIMELINE, q.sync, ++q.n }; C = q.c; CHECK(!execN((uint32_t)q.ch, nullptr, 0, nullptr, 0, &s, 1)); };
    auto chan = [](int pid) { Chan *c = liveChans; while (c && c->pid != pid) c = c->nextLive; return c; };
    // Three runs of one program: they are told apart by the process. Two are there before the first long job, the third comes after it
    programAdd = 5;
    test_pid = 5; Party stranger = slowParty(1, 0);
    test_pid = 2; p[0] = slowParty(1, 0);
    model_slow_all(1, 600);
    auto draw = [&](auto until) { const uint64_t t = msNow(); while (!until() && msNow() - t < 40000) { test_pid = 1; CHECK(turn(ws, 20000) != ~0ull); usleep(2000); } CHECK(until()); };
    test_pid = 2; next(p[0]);
    draw([&] { return finished(p[0], 0); });
    test_pid = 2; next(p[0]);
    test_pid = 3; p[1] = slowParty(600, 1, false); model_slow_all(1, 600);
    IOLockLock(pollLock);
    Chan *a = chan(2), *b = chan(3); CHECK(a && b && a->blocks && b->blocks);
    const uint64_t till = offUntil;
    IOLockUnlock(pollLock);
    CHECK(till > mk_now_ns() + 20 * kMsec);
    test_pid = 1; next(ws);
    while (mk_now_ns() + 4 * kMsec < till) { if (finished(ws, 0)) next(ws); usleep(500); }
    test_pid = 5; next(stranger);
    int first = -1;             // whose turn it was meanwhile
    while (!finished(stranger, 0)) { IOLockLock(pollLock); if (onTurn && (onTurn == a || onTurn == b)) first = onTurn == b; IOLockUnlock(pollLock); if (finished(ws, 0)) { test_pid = 1; next(ws); } usleep(1000); }
    CHECK(!finished(p[0], 0) && !finished(p[1], 0));
    const uint64_t t0 = msNow(); test_pid = 1;
    draw([&] { return finished(p[0], 0) || finished(p[1], 0); });
    const bool had = first >= 0, right = had && finished(p[first], 0) && !finished(p[!first], 0);
    printf("clientcheck: a turn that a stranger's long job took: %s, the next turn after %llu ms went to %s\n", had ? "taken" : "NOT TAKEN, says nothing", (unsigned long long)(msNow() - t0), right ? "the one passed over" : "another");
    CHECK(had); CHECK(right);
    draw([&] { return finished(p[0], 0) && finished(p[1], 0); });
    for (Party &b : p) CHECK(!IOServiceClose(b.c));
    CHECK(!IOServiceClose(stranger.c) && !IOServiceClose(ws.c));
}
// The case on the real card: n honest programs that draw long pictures one at a time, each with some work of its own in between, the desktop, and
// a harmless program with a small job every 16 ms. The driver knows such programs already. Nobody is passed over: a round is one turn of each
static void drawers(int n)
{
    ruleArg(); model_solid = 1; model_start_short = 1;
    if (!shown()) return;
    enum { MOST = 4, MS = 700 };
    Party ws = party(88, (task_t)99), user, p[MOST];
    test_pid = 90; programAdd = 90; { Party before = slowParty(MS, 3, false); test_pid = 1; pictures(ws, 6000); CHECK(!IOServiceClose(before.c)); }
    test_pid = 80; programAdd = 80; user = slowParty(2, 0);
    auto next = [](Party &q) { agpu_sync s = { AGPU_SYNC_TIMELINE, q.sync, ++q.n }; C = q.c; CHECK(!execN((uint32_t)q.ch, nullptr, 0, nullptr, 0, &s, 1)); };
    uint64_t since[MOST] = {}, due[MOST] = {}, longest = 0, wsDue = 0, userDue = 0, userFrom = 0, userWorst = 0;
    bool out = false, userOut = false;
    int done[MOST] = {};
    for (int i = 0; i < n; i++) { test_pid = 2 + i; programAdd = 90; p[i] = slowParty(1, 0); }
    model_slow_all(1, MS);
    const uint64_t t0 = msNow();
    while (msNow() - t0 < 60000) {
        const uint64_t t = msNow();
        for (int i = 0; i < n; i++) {
            test_pid = 2 + i;
            if (since[i] && finished(p[i], 0)) { done[i]++; longest = std::max(longest, t - since[i]); since[i] = 0; due[i] = t + 300 + 200 * (uint64_t)i; }
            if (!since[i] && t >= due[i]) { next(p[i]); since[i] = t; }
        }
        test_pid = 80;
        if (userOut && finished(user, 0)) { userOut = false; userWorst = std::max(userWorst, t - userFrom); userDue = t + 16; }
        if (!userOut && t >= userDue) { next(user); userOut = true; userFrom = t; }
        test_pid = 1;
        if (out && finished(ws, 0)) { out = false; wsDue = t + 16; }
        if (!out && t >= wsDue) { next(ws); out = true; }
        usleep(1000);
    }
    for (int i = 0; i < n; i++) if (since[i]) longest = std::max(longest, msNow() - since[i]);
    printf("clientcheck: %d programs with pictures of %d ms, one at a time, and a harmless one: %d %d %d %d done in 60 s, longest wait for one %llu ms, for the harmless one's %llu ms\n",
           n, MS, done[0], done[1], done[2], done[3], (unsigned long long)longest, (unsigned long long)userWorst);
    SPEED(longest < 15000);         // a round of 12 s, the one at work when it came, its own
    for (int i = 0; i < n; i++) CHECK(!IOServiceClose(p[i].c));
    CHECK(!IOServiceClose(user.c) && !IOServiceClose(ws.c));
}
// One job of eight long pieces with WindowServer's in between: a piece has no more right to the card than a job, the pause comes after one, and once after two
static void manyPieces(int gap)
{
    ruleArg(); model_solid = 1; model_start_short = 1;
    if (!shown()) return;
    Party ws = party(88, (task_t)99);
    test_pid = 2; programAdd = 2; model_pieces = 8;
    Party bad = slowParty(400, 1, false);
    test_pid = 1;
    int row = 0, most = 0, all = 0; uint64_t last = 0;
    for (const uint64_t t0 = msNow(); msNow() - t0 < 20000;) {
        const uint64_t from = msNow(); CHECK(turn(ws, 20000) != ~0ull);
        if (msNow() - from > 200) { row = last && from - last < 200 ? row + 1 : 1; last = msNow(); all++; if (row > most) most = row; }
        usleep((useconds_t)gap);
    }
    printf("clientcheck: a job of eight long pieces, a picture every %d us: WindowServer waited for %d in 20 s, for at most %d without a pause\n", gap, all, most);
    CHECK(all && most <= 2);
    CHECK(!IOServiceClose(bad.c) && !IOServiceClose(ws.c));
}
// Channels that come in such a time get their buffers from chanAlloc, which takes them off the runlist and puts them on again; the turns do the
// same. Whatever the order: what the driver believes is what the card has
static void solidEarly(int)
{
    ruleArg(); bootArgs[0] = { "nvc_interrupt", 1 }; bootArgs[4] = { "nvc_early", 2000 };
    if (!shown()) return;
    model_solid = 1;
    Party ws = party(88, (task_t)99), one[12];
    test_pid = 2; programAdd = 2;
    Party bad = slowParty(600, 2, false);
    test_pid = 1;
    pictures(ws, 800);
    CHECK(troubleOn(mk_now_ns()));
    model_sched_ms = 7;                 // a real card takes its time as well
    int wrong = 0;
    for (int i = 0; i < 12; i++) {
        test_pid = 3 + i; programAdd = (uint32_t)i + 3;
        one[i] = party(503, (task_t)4);
        usleep(40000);
        IOLockLock(pollLock);
        int off = 0, busy = 0;
        for (Chan *c = liveChans; c; c = c->nextLive) { off += c->cut; busy += c->sharing || c->yielding; }
        if (!busy && off != model_off_runlist()) wrong++;
        IOLockUnlock(pollLock);
    }
    int early = 0; IOLockLock(pollLock); for (Chan *c = liveChans; c; c = c->nextLive) early += c->early != 0; IOLockUnlock(pollLock);
    printf("clientcheck: %d had their buffers from the start\n", early);
    CHECK(early > 6);
    printf("clientcheck: twelve channels made meanwhile: %d times the driver was wrong about the runlist\n", wrong);
    model_sched_ms = 0;
    CHECK(!wrong);
    for (Party &p : one) CHECK(!IOServiceClose(p.c));
    CHECK(!IOServiceClose(bad.c) && !IOServiceClose(ws.c));
}
// Trouble comes to an end: ten seconds after the last long job a new program waits for nobody's turn
static void solidOver(int)
{
    ruleArg(); model_solid = 1;
    Party ws = party(88, (task_t)99);
    test_pid = 2; programAdd = 2;
    Party bad = slowParty(600, 2, false);
    test_pid = 1; pictures(ws, 6000);
    CHECK(finished(bad, 20000));
    CHECK(troubleOn(mk_now_ns()) == (nvc_accel_rule(NVC_RULE_NEW) != 0));
    IOLockLock(pollLock); const uint64_t last = troubleLast; IOLockUnlock(pollLock);
    pictures(ws, 11000);
    test_pid = 5; programAdd = 5;
    Party fresh = party(505, (task_t)5);
    IOLockLock(pollLock);
    for (Chan *c = liveChans; c; c = c->nextLive) if (c->uid == 505) CHECK(!c->blocks);
    CHECK(troubleLast == last && !troubleOn(mk_now_ns()));
    IOLockUnlock(pollLock);
    for (Party *p : { &ws, &bad, &fresh }) CHECK(!IOServiceClose(p->c));
}
// One ordinary program with many jobs of ms beside WindowServer's pictures: how many it gets done. HEAVY="ms [solid]", for measuring
static void heavy(int)
{
    int ms = 12, solid = 0;
    if (const char *h = getenv("HEAVY")) sscanf(h, "%d %d", &ms, &solid);
    ruleArg(); model_solid = solid;
    Party ws = party(88, (task_t)99), p = slowParty(ms, 0, false);
    int jobs = 0, made = 0;
    uint64_t worst = 0;
    const uint64_t t0 = msNow();
    while (msNow() - t0 < 20000) {
        for (; jobs < 1000000 && p.n < (uint64_t)jobs + 40; ) { agpu_sync s = { AGPU_SYNC_TIMELINE, p.sync, ++p.n }; C = p.c; CHECK(!execN((uint32_t)p.ch, nullptr, 0, nullptr, 0, &s, 1)); }
        const uint64_t t = turn(ws, 20000);
        CHECK(t != ~0ull); made++;
        if (t > worst) worst = t;
        usleep(16000);
        for (;;) { agpu_sync_point q = { p.sync, 0, (uint64_t)jobs + 1 }; C = p.c; if (waitPoints(&q, 1, 0)) break; jobs++; }
    }
    printf("clientcheck: one program with jobs of %d ms: %d in %llu ms; %d pictures, worst %llu ms\n", ms, jobs, (unsigned long long)(msNow() - t0), made, (unsigned long long)worst);
    CHECK(!IOServiceClose(p.c) && !IOServiceClose(ws.c));
}
// four programs with jobs of 400 ms: ten times the job as a pause would give each a turn every 17.6 s
static void solidFair(int)
{
    bootArgs[3] = { "nvc_rules", 0xf7 }; model_solid = 1;       // without the account: four first jobs at once are over 3 s in it, and the limit of 200 ms would end them all
    enum { N = 4 };
    Party ws = party(88, (task_t)99), bad[N];
    for (int i = 0; i < N; i++) { test_pid = 2 + i; bad[i] = slowParty(400, 60, false); }
    test_pid = 1;
    const uint64_t t0 = msNow(); uint64_t next[N], at[N], most[N] = {}, all = 0;
    for (int i = 0; i < N; i++) { next[i] = 1; at[i] = t0; }
    while (msNow() - t0 < 60000) {
        turn(ws, 6000); usleep(16000);
        for (int i = 0; i < N; i++) {
            agpu_sync_point q = { bad[i].sync, 0, next[i] };
            C = bad[i].c;
            const uint64_t n = msNow();
            if (next[i] > 1 && n - at[i] > most[i]) most[i] = n - at[i];     // from its first one on: in this model a job whose channel is taken off meanwhile is only seen to end at a later turn
            if (!waitPoints(&q, 1, 0)) { next[i]++; all++; at[i] = n; }
        }
    }
    printf("clientcheck: four programs with jobs of 400 ms: %llu done in 60 s, the longest waits for a turn", (unsigned long long)all);
    for (int i = 0; i < N; i++) printf(" %llu", (unsigned long long)most[i]);
    puts(" ms");
    CHECK(all && all < 40); SPEED(all > 8);         // none was ended (then all its later points would come at once), and they did pause
    for (int i = 0; i < N; i++) { CHECK(most[i] && !IOServiceClose(bad[i].c)); SPEED(most[i] < 16500); }      // where the card doesn't show whose job it is the first one waits 15.6 s once: the others are found out before its next turn
    CHECK(!IOServiceClose(ws.c));
}
static void solidOften(int)
{
    LongTurns l; const uint64_t s = 1000000000ull, ms = s / 1000;
    for (uint64_t t = 100; t < 130; t++) CHECK(l.times(240 * ms, t * s) == 3);
    CHECK(l.times(300 * ms, 200 * s) == 3 && l.times(300 * ms, 203 * s) == 3 && l.times(300 * ms, 211 * s) == 3);     // three in eleven seconds
    CHECK(l.times(300 * ms, 212 * s) == 10 && l.times(300 * ms, 241 * s) == 10 && l.times(200 * ms, 270 * s) == 10 && l.times(200 * ms, 272 * s) == 3);     // half a minute after 241
    CHECK(l.times(300 * ms, 273 * s) == 3 && l.times(300 * ms, 274 * s) == 3 && l.times(300 * ms, 275 * s) == 10);     // and from the start again
    // several take turns: nobody waits longer than kTurn for it, but the pause is never under three times the job
    CHECK(l.pause(700 * ms, 276 * s, 1) == 7000 * ms && l.pause(700 * ms, 277 * s, 2) == 5300 * ms && l.pause(700 * ms, 278 * s, 3) == 3300 * ms);
    CHECK(l.pause(700 * ms, 279 * s, 10) == 2100 * ms && l.pause(200 * ms, 280 * s, 3) == 2000 * ms && l.pause(700 * ms, 400 * s, 1) == 2100 * ms);
    ruleArg(); model_solid = 1;
    Party ws = party(88, (task_t)99), bad = slowParty(300, 40, false);
    pictures(ws, 6000);
    int still = 0;
    for (const uint64_t t0 = msNow(); msNow() - t0 < 7000; usleep(16000)) if (turn(ws, 6000) >= 150) still++;
    printf("clientcheck: beside jobs of 300 ms, from the 6th second on: stands still %d times in 7 s\n", still);
    CHECK(still >= 1); SPEED(still <= 3);
    still = 0;                                                  // and with a picture every 300 ms, as for one who types
    for (const uint64_t t0 = msNow(); msNow() - t0 < 7000; usleep(300000)) if (turn(ws, 6000) >= 150) still++;
    printf("clientcheck: the same with a picture every 300 ms: stands still %d times in 7 s\n", still);
    SPEED(still <= 6);
    CHECK(!IOServiceClose(bad.c) && !IOServiceClose(ws.c));
}
// nothing is lost, and with WindowServer idle nobody is held back; an honest program beside them never is
static void solidDone(int)
{
    ruleArg(); model_solid = 1;
    Party ws = party(88, (task_t)99), good = party(501, (task_t)3), bad = slowParty(200, 8, false);
    usleep(50000); pictures(ws, 1500);
    const uint64_t t0 = msNow();
    CHECK(finished(bad, 5000));
    SPEED(msNow() - t0 < 2200);
    CHECK(turn(good, 1000) < 1000);
    for (Party *p : { &ws, &good, &bad }) CHECK(!IOServiceClose(p->c));
}
// the channel, or the program, ends at every moment of it
static void solidEnds(int)
{
    ruleArg(); model_solid = 1;
    Party ws = party(88, (task_t)99);
    for (int i = 0; i < 24; i++) {
        Party bad = slowParty(60, 6, false);
        pictures(ws, 10 + i * 12);
        C = bad.c;
        if (i & 1) CHECK(!chanEnd((uint64_t)bad.ch));
        CHECK(!IOServiceClose(bad.c));
    }
    CHECK(turn(ws, 1000) < 1000 && !IOServiceClose(ws.c));
}
// The driver has to look three times, 5 ms apart, within the second the end takes. This one keeps the same time: where it didn't get
// that far either, the computer was too busy (nice 19 beside a load of 40: 1 run in 90), and that nobody paid says nothing about the driver
static std::atomic<int> ticks;
static void *tick(void *) { for (;;) { usleep(5000); ticks++; } return nullptr; }
// A program that only waits, with a small job of its own, pays for nobody and gets nothing it didn't ask for: beside one whose draw never
// ends, whichever of the two ends first, and beside one with long jobs. The card shows the waiting one as the next, so it claims the engine too
static void waits(int how)
{
    ruleArg(); model_next_any = 1;
    if (how == 2) { bootArgs[0] = { "nvc_interrupt", 1 }; bootArgs[4] = { "nvc_early", 0 }; }
    else bootArgs[0] = { "nvc_joblimit", 1500 };
    Party ws = party(88, (task_t)99), bad = {}, good = party(502, (task_t)3);
    if (how == 2) {
        bad = slowParty(150, 10, false);
        for (int i = 0; i < 100; i++) { agpu_sync s = { AGPU_SYNC_TIMELINE, good.sync, ++good.n }; C = good.c; CHECK(!execN((uint32_t)good.ch, nullptr, 0, nullptr, 0, &s, 1)); }
        CHECK(!shown() || bound(1, 3000));
        CHECK(finished(good, 5000) && model_bound() == shown() && finished(bad, 10000));
        CHECK(!IOServiceClose(bad.c));
        if (shown()) CHECK(!model_bound());                     // it was bad that had them
    } else {
        bad = party(501, (task_t)2);
        model_endless = 1; C = bad.c;
        CHECK(!execN((uint32_t)bad.ch, nullptr, 0, nullptr, 0, nullptr, 0));
        onCard();
        for (Party *p : { &good, &ws }) { C = p->c; CHECK(!execN((uint32_t)p->ch, nullptr, 0, nullptr, 0, nullptr, 0)); }
        usleep(20000);
        pthread_t t; CHECK(!pthread_create(&t, nullptr, tick, nullptr));
        if (how) CHECK(!IOServiceClose(good.c));                // its job still waits after the second it gets
        else CHECK(!IOServiceClose(bad.c));
        CHECK(turn(ws, 6000) < 6000);
        if (!how) CHECK(turn(good, 1000) < 1000);
        if (how) CHECK(!IOServiceClose(bad.c));
    }
    CHECK(!charged[502] && !turns[502]);
    if (getenv("PART")) printf("clientcheck: charged: the culprit %llu ms\n", (unsigned long long)charged[501]);
    // the one that did it pays, where the card shows it or its limit ended it
    if (!how && shown() && !charged[501] && !turns[501] && ticks < 20) puts("clientcheck: the computer was too busy to tell whether the culprit pays");
    else if (how == 1 || (!how && shown())) CHECK(charged[501] >= 900 && charged[501] <= 2100);
    if (how != 1) CHECK(!IOServiceClose(good.c));
    CHECK(!IOServiceClose(ws.c));
}
// One job, one charge: the card ends a job, WindowServer's runs, and only then the ended one's error can be read. arg 1: its program closes
// meanwhile. A job after one that is paid for costs again, on the same channel too: arg 2, a channel that has paid for a long job before.
static void oneCharge(int how)
{
    ruleArg(); model_late_error = 20; model_solid = 1;
    Party ws = party(88, (task_t)8), bad = how == 2 ? slowParty(150, 1, false) : party(501, (task_t)2);
    if (how == 2) {
        usleep(20000);
        CHECK(turn(ws, 6000) < NVC_LIMIT_MS + 300 && finished(bad, 1000));
        usleep(20000);
        CHECK(!charges[501]);                                   // it came to its end: no offence
    }
    const int before = charges[501];
    model_endless = 1;
    C = bad.c;
    CHECK(!execN((uint32_t)bad.ch, nullptr, 0, nullptr, 0, nullptr, 0));
    onCard();
    CHECK(!model_endless && turn(ws, 6000) < NVC_LIMIT_MS + 300);
    if (how != 1) usleep(100000);
    CHECK(!IOServiceClose(bad.c));
    usleep(50000);
    if (getenv("PART")) printf("clientcheck: one job, %d charges, %llu ms in all\n", charges[501] - before, (unsigned long long)charged[501]);
    CHECK(charges[501] == before + 1);
    CHECK(turn(ws, 1000) < 1000 && !IOServiceClose(ws.c));
}
// Long jobs that come to their end are no offence: twelve processes of one program, one job of 400 ms each, WindowServer drawing all the time (as
// a test run on a slow card, 12-28). None is charged, the program stays in, and the limit stays what it was: a job of 700 ms gets to its end.
// And what a new channel used to get out of it, a first job without a turn, it doesn't get: each finds itself among those that take turns.
static void longNoOffence(int)
{
    ruleArg(); model_solid = 1;
    Party ws = party(88, (task_t)8);
    for (int i = 0; i < 12; i++) {
        processAdd = 100 + i;
        const int before = turns[501];
        Party p = slowParty(400, 1, false);
        usleep(30000);
        CHECK(turn(ws, 6000) != ~0ull && finished(p, 15000));
        if (i > 1 && shown()) CHECK(turns[501] == before);      // "takes turns from now on" is said to who didn't yet
        CHECK(!IOServiceClose(p.c));
        usleep(50000);
    }
    CHECK(!charges[501] && !charged[501]);
    processAdd = 200;
    Party p = slowParty(700, 1, false);
    usleep(30000);
    CHECK(turn(ws, 6000) != ~0ull && finished(p, 15000) && !charges[501]);
    CHECK(!IOServiceClose(p.c) && !IOServiceClose(ws.c));
    SlowPrograms s; uint8_t id[20] = {}; const uint64_t sec = LongTurns::kSec;
    CHECK(!s.has(id, sec) && s.add(id, sec) && s.has(id, 1800 * sec) && !s.add(id, 1800 * sec) && s.has(id, 3599 * sec) && !s.has(id, 3601 * sec));
    for (int i = 1; i <= 64; i++) { id[0] = (uint8_t)i; CHECK(s.add(id, (4000 + (uint64_t)i) * sec)); }
    id[0] = 0; CHECK(!s.has(id, 4070 * sec));                   // the oldest went
    for (int i = 1; i <= 64; i++) { id[0] = (uint8_t)i; CHECK(s.has(id, 4070 * sec)); }
}
// losttime.h by itself: what wears off, the most it holds, and that a full table forgets who lost least
static void account(int)
{
    const uint64_t s = 1000000000ull;
    struct Id { uint8_t b[20]; };
    static Id ids[700];
    auto id = [](uint32_t n) -> const uint8_t (&)[20] { memcpy(ids[n].b, &n, 4); return ids[n].b; };
    LostTime t;
    uint64_t now = 100 * s;
    for (int i = 0; i < 3; i++) t.add(id(501), s, now);
    CHECK(!t.over(now));
    t.add(id(501), s, now); CHECK(t.over(now) && t.over(now + 29 * s) && !t.over(now + 31 * s));
    for (int i = 0; i < 99; i++) t.add(id(501), s, now);
    CHECK(t.over(now + 59 * s) && !t.over(now + 61 * s));
    for (uint32_t u = 0; u < 40; u++) t.add(id(600 + u), s, now);
    CHECK(t.over(now + 59 * s));
    LostTime two;
    for (uint32_t u = 0; u < 2; u++) for (int i = 0; i < 2; i++) two.add(id(u), s, now);
    CHECK(!two.over(now));                                      // each pays for its own
    CHECK(t.over(id(501), now) && !t.over(id(600), now) && !t.over(id(3), now));
}

#if LIMITS
// One job still queued after a hold. Did this channel finish, or did WindowServer get in between?
static void heldJobEnds(int)
{
    IOLockLock(pollLock);
    for (bool finished : {false, true}) {
        Chan c{};
        c.busyFrom = kMsec; c.submitted = 3; c.jobDone = 2;
        c.heldAt = kMsec; c.heldJob = 1;           // an older hold must not count for this job
        holdFrom = 100 * kMsec; holder = &c; holdSure = true;
        holderFrom = 140 * kMsec; cardAt = 150 * kMsec;    // only ten ms attributed to c
        c.jobSince = finished ? cardAt : holdFrom;
        holdOver(cardAt, finished ? &c : nullptr);
        const uint64_t at = heldTill + 20 * kMsec;
        CHECK(!samePiecesLocked(&c, at - 1));
        CHECK(samePiecesLocked(&c, at) == !finished);
        ++c.jobDone;
        CHECK(!samePiecesLocked(&c, at));
    }
    IOLockUnlock(pollLock);
}

// ---- the limits from the boot line: in MiB for memory, counts for the rest; past one, kIOReturnNoResources
static void limitArgs(int)
{
    bootArgs[0] = { "nvc_lim_chan", 2 }; bootArgs[1] = { "nvc_lim_chan_all", 3 }; bootArgs[2] = { "nvc_lim_sys", 64 }; bootArgs[3] = { "nvc_lim_vram_all", 100 };
    agpu_vm_init vi = { 1ull << 39, 1ull << 39 };
    unsigned a = 0;
    int32_t ch[3] = {};
    uint64_t p, all;
    CHECK(!IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &a)); C = a;
    glimit_get(GL_CHANNELS, &p, &all); CHECK(p == 2 && all == 3);
    glimit_get(GL_SYSTEM, &p, &all); CHECK(p == 64ull << 20 && all == 16ull << 30);
    glimit_get(GL_VIDEO, &p, &all); CHECK(p == 12ull << 30 && all == 100ull << 20);
    CHECK(!call(AGPU_VM_INIT, nullptr, 0, &vi, sizeof vi));
    CHECK(!chanNew(&ch[0]) && !chanNew(&ch[1]) && chanNew(&ch[2]) == (uint32_t)kIOReturnNoResources);
    CHECK(!IOServiceClose(a));
}

// ---- a program's own memory (AnathemaHSW): USERMEM=1 -------------------------------------------------------------------------
#ifdef AGPU_USER_MEMORY
static bool device;                     // the next pages are a device's
bool agpu_is_ram(uint64_t) { return !device; }
static uint32_t import(const void *p, uint64_t size, agpu_bo_info *i)
{
    agpu_bo_from_user u = { (uint64_t)p, size };
    memset(i, 0, sizeof *i);
    size_t l = sizeof *i;
    return call(AGPU_BO_FROM_USER, nullptr, 0, &u, sizeof u, nullptr, 0, i, l);
}
static uint8_t *pages(uint64_t size, int prot = PROT_READ | PROT_WRITE) { void *p = mmap(nullptr, size, prot, MAP_SHARED | MAP_ANONYMOUS, -1, 0); CHECK(p != MAP_FAILED); return (uint8_t *)p; }
static void userMemory(int)
{
    const uint64_t at = 0x60000000, size = 1 << 20;
    agpu_bo_info i;
    bootArgs[0] = { "nvc_lim_sys", 8 };         // MiB
    openVm();
    const long none = allocs;
    uint8_t *p = pages(2 * size), *ro = pages(size, PROT_READ);
    CHECK(!munmap(p + size, size));             // nothing after it
    CHECK(import(p + 1, 4096, &i) == (uint32_t)kIOReturnBadArgument);
    CHECK(import(p, 4095, &i) == (uint32_t)kIOReturnBadArgument);
    CHECK(import(p, 0, &i) == (uint32_t)kIOReturnBadArgument);
    CHECK(import(p, AGPU_USER_MEMORY + 4096, &i) == (uint32_t)kIOReturnBadArgument);
    CHECK(import((void *)~4095ull, 8192, &i) == (uint32_t)kIOReturnBadArgument);
    CHECK(import(ro, size, &i) == (uint32_t)kIOReturnNotPermitted);             // what it may only read
    CHECK(import(p, size + 4096, &i) == (uint32_t)kIOReturnNotPermitted);       // past its end
    device = true; CHECK(import(p, size, &i) == (uint32_t)kIOReturnBadArgument); device = false;
    program = (task_t)3; CHECK(import(p, size, &i) == (uint32_t)kIOReturnNotPrivileged); program = (task_t)2;   // a connection that was handed on
    CHECK(!wired && allocs == none);

    // a file's pages, which it may write: changed code would keep its signature, and the file couldn't be deleted
    char name[] = "/tmp/clientcheck.XXXXXX";
    static int file; file = mkstemp(name); unlink(name);
    CHECK(file >= 0 && !ftruncate(file, (off_t)size));
    void *mapped = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
    CHECK(mapped != MAP_FAILED && import(mapped, size, &i) == (uint32_t)kIOReturnNotPermitted);
    byDriver = true; CHECK(import(p, size, &i) == (uint32_t)kIOReturnNotPermitted); byDriver = false;     // what a driver shows by its physical address
    // the program puts the file there after the check: what was checked is what the GPU gets
    static uint8_t *swapped; swapped = pages(size);
    meanwhile = [] { CHECK(mmap(swapped, 1 << 20, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, file, 0) == swapped); };
    CHECK(!import(swapped, size, &i) && !meanwhile);
    lastWired[5] = 0x77;
    CHECK(swapped[5] == 0 && !boEnd(i.handle));
    munmap(swapped, size); munmap(mapped, size); close(file);
    CHECK(!wired && !kernelMaps);

    // the pages are held for as long as the GPU can reach them, whatever becomes of the program's mapping and handle
    memset(p, 0x5a, size);
    CHECK(!import(p, size, &i) && i.handle && !i.map_handle && i.size == size && i.domain == (AGPU_BO_DOMAIN_GART | AGPU_BO_DOMAIN_USER));
    uint32_t h = i.handle;
    CHECK(wired == (long)size && !bindAt(h, at, size));
    CHECK(bindAt(h, at + size, size + 4096) == (uint32_t)kIOReturnBadArgument);     // more than there is
    CHECK(!munmap(p, size) && !boEnd(h) && wired == (long)size);
    CHECK(!unbindAt(at, size / 2) && wired == (long)size);
    CHECK(!unbindAt(at + size / 2, size / 2) && !wired);

    // counted in full, so that wiring has a limit
    p = pages(size);
    uint32_t hs[16], n = 0, rc = 0;
    while (n < 16 && !(rc = import(p, size, &i))) hs[n++] = i.handle;
    CHECK(n >= 6 && n < 8 && rc == (uint32_t)kIOReturnNoResources && wired == (long)(n * size));
    CHECK(!boEnd(hs[--n]) && !import(p, size, &i));
    hs[n++] = i.handle;
    while (n > 2) CHECK(!boEnd(hs[--n]));

    // and everything goes with the connection, also what is bound and what was closed while bound
    CHECK(!bindAt(hs[0], at, size) && !bindAt(hs[1], at + size, size) && !boEnd(hs[1]) && wired == 2 * (long)size);
    CHECK(!IOServiceClose(C));
    CHECK(within([] { return !wired; }));
    CHECK(!unowned);
}
// One page mapped at many addresses, and many buffers over one page: the kernel stands 65535 wirings of a page
static void userMemoryWires(int)
{
    agpu_bo_info i;
    bootArgs[0] = { "nvc_lim_import", 32 };
    openVm();
    const uint64_t most = AGPU_USER_MEMORY;
    static uint8_t *p; p = pages(most);
    const long none = allocs;
    onePages = 1;
    CHECK(import(p, 8192, &i) == (uint32_t)kIOReturnBadArgument && import(p, most, &i) == (uint32_t)kIOReturnBadArgument);
    onePages = most / 4096 - 1;     // only the last is there twice
    CHECK(import(p, most, &i) == (uint32_t)kIOReturnBadArgument);
    CHECK(!wired && !pageWires && allocs == none && !glimit_used(GL_IMPORTS));
    // from many threads: only one such memory is wired at a time
    onePages = 1; pageWiresPeak = 0;
    pthread_t t[8];
    for (auto &x : t) CHECK(!pthread_create(&x, nullptr, [](void *) -> void * { agpu_bo_info j; for (int k = 0; k < 4; k++) CHECK(import(p, AGPU_USER_MEMORY, &j) == (uint32_t)kIOReturnBadArgument); return nullptr; }, nullptr));
    for (auto &x : t) pthread_join(x, nullptr);
    CHECK(pageWiresPeak == (long)(most / 4096) && !pageWires && !wired);
    // a buffer over one and the same page: as many as the limit says, whatever is closed while the GPU can still reach it
    uint32_t hs[40], n = 0, rc = 0;
    while (n < 40 && !(rc = import(p, 4096, &i))) hs[n++] = i.handle;
    CHECK(n == 32 && rc == (uint32_t)kIOReturnNoResources && pageWires == 32);
    CHECK(!bindAt(hs[31], 0x60000000, 4096) && !boEnd(hs[31]) && import(p, 4096, &i) == (uint32_t)kIOReturnNoResources);
    CHECK(!unbindAt(0x60000000, 4096) && !import(p, 4096, &i) && import(p, 4096, &i) == (uint32_t)kIOReturnNoResources);
    CHECK(!IOServiceClose(C));
    CHECK(within([] { return !wired && !pageWires && !glimit_used(GL_IMPORTS); }));
    onePages = 0;
}
// Before VM_INIT there is no account of page tables and no space to bind it in
static void userMemoryEarly(int)
{
    agpu_bo_info i;
    unsigned c = 0;
    CHECK(!IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &c)); C = c;
    uint8_t *p = pages(4096);
    CHECK(import(p, 4096, &i) == (uint32_t)kIOReturnNotReady && !wired);
    CHECK(!IOServiceClose(C));
}
// The GPU no longer answers: what it had stays wired and counted, and nothing more is wired, by import or by BO_NEW
static void stuckGpu(int)
{
    const uint64_t size = 1 << 20;
    agpu_bo_info i;
    uint32_t *cpu;
    bootArgs[0] = { "nvc_lim_sys", 8 };
    openVm();
    uint8_t *p = pages(size);
    const uint64_t before = glimit_used(GL_SYSTEM);
    CHECK(!import(p, size, &i));
    const uint32_t h = i.handle, b = boNew(AGPU_BO_DOMAIN_GART, size, &cpu);
    CHECK(b);
    const long bufs = buffers;
    stuck = true;
    uint32_t n = 0;
    while (n < 64 && !import(p, size, &i)) { n++; CHECK(!boEnd(i.handle)); }
    while (n < 64 && boNew(AGPU_BO_DOMAIN_GART, size, &cpu)) n++;
    CHECK(!n && import(p, size, &i) == (uint32_t)kIOReturnNoDevice);
    CHECK(!boEnd(h) && !boEnd(b));
    CHECK(wired == (long)size && buffers == bufs && glimit_used(GL_SYSTEM) >= before + 2 * size);
    // it never comes back: nothing here is given back when the connection goes, so this part ends without the check that all is
    fflush(stdout); _exit(fails ? 1 : 0);
}
#endif

// ---- who may open it --------------------------------------------------------------------------------------------------------
static void access(int)
{
    // the console user's programs by default (AnathemaMetal opens it in apps), but not when the desktop was taken back from the card;
    // nvc_gpuclient=0: root and WindowServer only, 1: the console user's in any case
    const int64_t U = -1;
    const struct { uid_t uid; bool console; int64_t arg; bool may; bool desk; bool taken; } t[] = {
        { 0, false, U, true }, { 88, false, U, true }, { 0, true, 0, true }, { 88, false, 0, true },
        { 501, true, U, true }, { 501, false, U, false }, { 89, true, U, true },
        { 501, true, 0, false }, { 501, false, 1, false }, { 501, true, 1, true }, { 501, true, 2, true },
        { 501, true, U, true, true }, { 501, true, 0, false, true }, { 88, false, U, true, true },
        { 501, true, U, false, true, true }, { 88, false, U, true, true, true }, { 0, true, U, true, true, true }, { 501, true, 1, true, true, true } };
    for (auto &x : t) {
        unsigned c = 0;
        test_uid = x.uid; test_console = x.console; clientArg = x.arg; desktopCard = x.desk; desktopTaken = x.taken;
        int rc = IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &c);
        CHECK(rc == (x.may ? 0 : (int)kIOReturnNotPrivileged));
        if (rc) CHECK(nothingTaken()); else CHECK(!IOServiceClose(c));
    }
    test_uid = 0; test_console = true; clientArg = -1; desktopCard = desktopTaken = false;
    // the limits a 32 GiB machine and the model's 16 GiB card get
    const uint64_t G = 1ull << 30, want[GL_KINDS][2] = { { 8 * G, 16 * G }, { 12 * G, 14 * G }, { 16, 256 }, { 32, 256 }, { 4096, 16384 }, { 4096, 16384 } };
    for (int k = 0; k < GL_KINDS; k++) { uint64_t p, all; glimit_get((GLimit)k, &p, &all); CHECK(p == want[k][0] && all == want[k][1]); }
}

// ---- the limits ---------------------------------------------------------------------------------------------------------------
// Two programs, the first with two connections. make and end one object on connection C; cost: what it takes of the kind.
struct Thing { const char *name; GLimit kind; uint64_t (*make)(void); void (*end)(uint64_t h); int program, total; };
static uint64_t newBo(uint32_t domain, uint64_t size)
{
    agpu_bo_new n = {};
    n.info.domain = domain; n.info.size = size;
    refusedWith = call(AGPU_BO_NEW, nullptr, 0, &n, sizeof n, nullptr, 0, &n, sizeof n);
    return refusedWith ? 0 : n.info.handle;
}
static void endBo(uint64_t h) { CHECK(!boEnd(h)); }
static bool settles(uint64_t want, GLimit k)
{ for (int i = 0; i < 2000; i++) { if (glimit_used(k) == want) return true; usleep(1000); } return false; }
static uint64_t bindVa;
static uint32_t bindBo[8];              // by connection
static void quota(const Thing &t)
{
    const uint64_t huge = 1ull << 50;
    unsigned c[3];
    std::vector<std::pair<unsigned, uint64_t>> mine, other;
    for (int k = 0; k < GL_KINDS; k++) glimit_set((GLimit)k, huge, huge);
    for (int i = 0; i < 3; i++) { program = (task_t)(uintptr_t)(i < 2 ? 2 : 3); c[i] = openVm(); }
    // the first of each kind also makes the tables: not counted here
    for (int i = 0; i < 3; i++) { C = c[i]; uint32_t *none; bindBo[C] = boNew(AGPU_BO_DOMAIN_VRAM, 4096, &none); CHECK(bindBo[C]); uint64_t h = t.make(); CHECK(h); t.end(h); }
    settles(glimit_used(t.kind), t.kind);
    uint64_t base = glimit_used(t.kind), one, p2;
    C = c[2]; uint64_t h = t.make(); one = glimit_used(t.kind) - base; t.end(h); CHECK(one && settles(base, t.kind));
    C = c[2]; CHECK(!IOServiceClose(C)); settles(glimit_used(t.kind), t.kind);
    p2 = base - glimit_used(t.kind);        // what the second program has without any
    program = (task_t)3; c[2] = openVm(); { uint32_t *none; bindBo[C] = boNew(AGPU_BO_DOMAIN_VRAM, 4096, &none); h = t.make(); t.end(h); } CHECK(settles(base, t.kind));
    glimit_set(t.kind, base - p2 + (uint64_t)t.program * one, base + (uint64_t)t.total * one);
    auto add = [&](int i, std::vector<std::pair<unsigned, uint64_t>> &v) { C = c[i]; uint64_t h = t.make(); if (h) v.push_back({ C, h }); return h != 0; };
    auto drop = [&](std::vector<std::pair<unsigned, uint64_t>> &v) { C = v.back().first; t.end(v.back().second); v.pop_back(); };
    auto refused = [&](int i, std::vector<std::pair<unsigned, uint64_t>> &v) {      // before RM is asked, and with nothing kept
        int ops = model_ops; uint64_t was = glimit_used(t.kind), sys = glimit_used(GL_SYSTEM), vid = glimit_used(GL_VIDEO);
        bool made = add(i, v);
        return !made && refusedWith == (uint32_t)kIOReturnNoResources && model_ops == ops && glimit_used(t.kind) == was && glimit_used(GL_SYSTEM) == sys && glimit_used(GL_VIDEO) == vid;
    };
    // the first program up to its limit, over both of its connections
    for (int i = 0; i < t.program; i++) CHECK(add(i & 1, mine));
    CHECK(refused(0, mine) && refused(1, mine));
    // the other one is not held up by that, only by the total
    for (int i = t.program; i < t.total; i++) CHECK(add(2, other));
    CHECK(refused(2, other) && refused(0, mine));
    // one given back by the first goes to the second, and then the first has to wait although it is below its own limit
    drop(mine); CHECK(settles(base + (uint64_t)(t.total - 1) * one, t.kind) && add(2, other) && refused(1, mine));
    // a program that goes gives everything back
    other.clear(); C = c[2]; CHECK(!IOServiceClose(C));
    CHECK(settles(base - p2 + (uint64_t)(t.program - 1) * one, t.kind));
    CHECK(add(0, mine) && refused(0, mine));
    while (!mine.empty()) drop(mine);
    CHECK(settles(base - p2, t.kind));
    CHECK(!IOServiceClose(c[0]) && !IOServiceClose(c[1]));
    if (fails) printf("clientcheck: that was the limit on %s\n", t.name);
}
static const Thing things[] = {
    { "system memory", GL_SYSTEM, [] { return newBo(AGPU_BO_DOMAIN_GART, 300000); }, endBo, 5, 8 },
    { "video memory", GL_VIDEO, [] { return newBo(AGPU_BO_DOMAIN_VRAM, 4096); }, endBo, 5, 8 },
    { "large video memory", GL_VIDEO, [] { return newBo(AGPU_BO_DOMAIN_VRAM, (3 << 20) + 4096); }, endBo, 3, 5 },
    { "channels", GL_CHANNELS, [] { int32_t ch = 0; refusedWith = chanNew(&ch); return refusedWith ? 0 : (uint64_t)ch; }, [](uint64_t h) { CHECK(!chanEnd(h)); }, 3, 5 },
    { "channels' system memory", GL_SYSTEM, [] { int32_t ch = 0; refusedWith = chanNew(&ch); return refusedWith ? 0 : (uint64_t)ch; }, [](uint64_t h) { CHECK(!chanEnd(h)); }, 3, 5 },
    { "sync objects", GL_SYSTEM, [] { uint32_t h = 0; refusedWith = syncNew(&h); return (uint64_t)h; }, [](uint64_t h) { CHECK(!syncEnd(h)); }, 20, 30 },
    { "page tables", GL_VIDEO, [] { uint64_t va = bindVa += 4 << 20; refusedWith = bindAt(bindBo[C], va, 4096); return refusedWith ? 0 : va; }, [](uint64_t va) { CHECK(!unbindAt(va, 4096)); }, 20, 30 },
    { "sparse ranges", GL_VIDEO, [] { uint64_t va = bindVa += 16 << 20; agpu_vm_bind_op o = { AGPU_VM_BIND_OP_MAP, AGPU_VM_BIND_SPARSE, 0, 0, va, 0, 8 << 20 }; refusedWith = bindOps(&o, 1); return refusedWith ? 0 : va; },
      [](uint64_t va) { agpu_vm_bind_op o = { AGPU_VM_BIND_OP_UNMAP, AGPU_VM_BIND_SPARSE, 0, 0, va, 0, 8 << 20 }; CHECK(!bindOps(&o, 1)); }, 6, 9 },
};
static void quotas(int i) { bindVa = 0x100000000ull; quota(things[i]); program = (task_t)2; }
// connections, and what is left of the limits' edges
static void edges(int)
{
    const uint64_t huge = 1ull << 50, K4 = 4096, M = 1 << 20;
    unsigned c[8], n = 0, x;
    uint32_t *cpu, h = 0;
    CHECK(!IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &c[0]));
    glimit_set(GL_CLIENTS, 3, 5);
    for (n = 1; n < 3; n++) CHECK(!IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &c[n]));
    int ops = model_ops;
    CHECK(IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &x) == (int)kIOReturnNoResources && model_ops == ops);
    program = (task_t)3;
    for (; n < 5; n++) CHECK(!IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &c[n]));
    CHECK(IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &x) == (int)kIOReturnNoResources);
    CHECK(!IOServiceClose(c[0]) && !IOServiceOpen(5, 1, AGPU_CLIENT_TYPE, &c[0]));
    while (n-- > 0) CHECK(!IOServiceClose(c[n]));
    program = (task_t)2;
    CHECK(within(nothingTaken));

    // "allocate, map, close" does not get round the limit on system memory: the pages are still the program's
    openVm();
    CHECK((h = boNew(AGPU_BO_DOMAIN_GART, M, &cpu)) && cpu && !IOConnectUnmapMemory64(C, lastMap, 1, (uint64_t)cpu) && !boEnd(h));
    uint64_t base = glimit_used(GL_SYSTEM);
    glimit_set(GL_SYSTEM, base + 4 * (M + K4), huge);
    for (int i = 0; i < 4; i++) CHECK((h = boNew(AGPU_BO_DOMAIN_GART, M, &cpu)) && cpu && !boEnd(h));
    usleep(150000);
    CHECK(!newBo(AGPU_BO_DOMAIN_GART, M) && refusedWith == (uint32_t)kIOReturnNoResources && glimit_used(GL_SYSTEM) == base + 4 * (M + K4));
    closeOnly(C);           // nor does closing the connection and opening another, while the mappings are there
    unsigned old = C;
    openVm();
    CHECK(!newBo(AGPU_BO_DOMAIN_GART, M) && refusedWith == (uint32_t)kIOReturnNoResources);
    dropPort(old);
    CHECK(settles(glimit_used(GL_SYSTEM), GL_SYSTEM) && within([] { uint64_t h = newBo(AGPU_BO_DOMAIN_GART, M); return h && !boEnd(h); }));

    // video memory full: a buffer that may be in system memory goes there, one that may not is refused
    glimit_set(GL_SYSTEM, huge, huge);
    glimit_set(GL_VIDEO, glimit_used(GL_VIDEO) + 65536, huge);
    CHECK((h = (uint32_t)newBo(AGPU_BO_DOMAIN_VRAM, K4)) && !newBo(AGPU_BO_DOMAIN_VRAM, K4));
    agpu_bo_new b = {};
    b.info.domain = AGPU_BO_DOMAIN_VRAM | AGPU_BO_DOMAIN_GART; b.info.size = K4;
    CHECK(!call(AGPU_BO_NEW, nullptr, 0, &b, sizeof b, nullptr, 0, &b, sizeof b) && (b.info.domain & 6) == AGPU_BO_DOMAIN_GART);
    glimit_set(GL_VIDEO, huge, huge);

    // a hole that would need more than is left: refused, and the binding is as it was
    CHECK(!bindAt(h, VA, K4) && !unbindAt(VA, K4));
    h = (uint32_t)newBo(AGPU_BO_DOMAIN_VRAM, M);
    CHECK(h && !bindAt(h, VA, M));
    // the connection closed above may still be giving back its last memory
    for (int i = 0; i < 100; i++) { if (base != glimit_used(GL_SYSTEM)) { base = glimit_used(GL_SYSTEM); i = 0; } usleep(1000); }
    glimit_set(GL_SYSTEM, base, huge);
    CHECK(unbindAt(VA + K4, K4) == (uint32_t)kIOReturnNoResources && glimit_used(GL_SYSTEM) == base);
    CHECK(bindAt(h, VA + K4, K4) == (uint32_t)kIOReturnExclusiveAccess);
    CHECK(!unbindAt(VA, K4) && !unbindAt(VA + K4, M));          // from the end there is no second piece
    glimit_set(GL_SYSTEM, huge, huge);

    // transfers: 64 from one object, none that leads back, none behind more than 1024 objects
    uint32_t s[70], from = 0;
    CHECK(!syncNew(&from));
    for (auto &y : s) CHECK(!syncNew(&y));
    for (int i = 0; i < 64; i++) CHECK(!transfer(from, s[i]));
    CHECK(transfer(from, s[64]) == (uint32_t)kIOReturnNoResources);
    CHECK(transfer(s[3], s[3]) == (uint32_t)kIOReturnNoResources && transfer(s[3], from) == (uint32_t)kIOReturnNoResources);
    CHECK(!transfer(s[3], s[65]) && transfer(s[65], from) == (uint32_t)kIOReturnNoResources && !transfer(s[4], s[65]));
    agpu_sync_point p = { from, 0, 1 };
    CHECK(!call(AGPU_SYNC_SIGNAL, nullptr, 0, &p, sizeof p) && syncValue(s[63]) == 1 && syncValue(s[65]) == 1 && !syncValue(s[64]));
    uint32_t tail = 0, next = 0;
    int len = 0;
    CHECK(!syncNew(&tail));
    for (; len < 3000 && !syncNew(&next) && !transfer(next, tail); len++) tail = next;
    CHECK(len == 1024);
    CHECK(!IOServiceClose(C));
}
#endif

// RM makes clients, memory and debuggers from a class number too: a channel takes the card's engine classes and nothing else
static void classesOnly(int)
{
    uint32_t list[8] = {}, mask = 0x7f;
    uint64_t in = mask;
    C = openVm();
    CHECK(!call(AGPU_CLASS_LIST, &in, 1, nullptr, 0, nullptr, 0, list, sizeof list) && list[0]);
    const uint32_t not_[] = { 0, 1, 0x3e, 0x3f, 0x40, 0x41, 0x71, 0x80, 0x83de, 0x2080, list[0] + 1, list[0] | 0x10000, 0xffffffff };
    const long before = allocs;
    for (int slot = 0; slot < 2; slot++) for (uint32_t bad : not_) {
        agpu_channel_alloc a = {};
        a.tt_ctxdma_handle = AGPU_ENGINE_RUNLIST_GR; a.nr_subchan = (uint32_t)slot + 1;
        a.subchan[0] = { 0, list[0] }; a.subchan[slot] = { (uint32_t)slot, bad };
        CHECK(call(AGPU_CHANNEL_ALLOC, nullptr, 0, &a, sizeof a, nullptr, 0, &a, sizeof a) == kIOReturnBadArgument && allocs == before);
    }
    for (uint32_t good : list) if (good) {
        agpu_channel_alloc a = {};
        a.tt_ctxdma_handle = AGPU_ENGINE_RUNLIST_GR; a.nr_subchan = 1; a.subchan[0] = { 0, good };
        CHECK(!call(AGPU_CHANNEL_ALLOC, nullptr, 0, &a, sizeof a, nullptr, 0, &a, sizeof a));
    }
    CHECK(!IOServiceClose(C));
}

int main(int argc, char **argv)
{
    struct sigaction sa = {};
    sa.sa_sigaction = overflow; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGBUS, &sa, nullptr);
    verbose = argc > 1 && !strcmp(argv[1], "-v");
    const char *family = getenv("FAMILY");         // turing: a family whose channels have run only here
    model_gb205 = family && !strcmp(family, "gb205");
    model_turing = !family ? 0 : !strcmp(family, "turing") ? 1 : !strcmp(family, "ampere") ? 2 : !strcmp(family, "ada") ? 3 : 0;

    if (argc > 2) return result(inChild([](int op) { model_fail_op = op; limits(false, false); }, atoi(argv[2]))) ? 1 : 0;

    // each part in a process of its own, side by side: what it prints is whole lines
    int *shared = (int *)mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0), bad = 0, n = 0;
    static int *sh;
    sh = shared;
    // the smoke test alone, for one engine, with or without the card refusing a method: SMOKE="args" REFUSE=method
    if (const char *args = getenv("SMOKE")) {
        static char line[256], *av[16] = { (char *)"agpu-smoke" };
        static int ac = 1;
        snprintf(line, sizeof line, "%s", args);
        for (char *w = strtok(line, " "); w && ac < 16; w = strtok(nullptr, " ")) av[ac++] = w;
        model_refuse = getenv("REFUSE") ? (int)strtol(getenv("REFUSE"), nullptr, 0) : 0;
        return result(inChild([](int) { smoke_main(ac, av); }, 0)) ? 1 : 0;
    }
    static const struct { const char *name; void (*fn)(int); int arg; } parts[] = {
        { "engine classes only", classesOnly, 0 }, { "chains of transfers", chains, 0 }, { "rings of transfers", rings, 0 }, { "a twin beside a long bind", twinBlocks, 0 }, { "busy marks", busyMarks, 0 }, { "a signal through a long chain", longChain, 0 }, { "very many buffers left mapped", leftMapped, 0 }, { "holes in bindings", splits, 0 }, { "a piece lost beside a hole", lostPieces, 0 }, { "mapping while closing", mapAndClose, 0 }, { "a late unmap", lateUnmap, 0 },
        { "no memory to bind", noMemoryToBind, 0 },
        { "the card falls off the bus", cardIsGone, 0 }, { "RM gives the card up", cardIsGone, 1 }, { "killed in EXEC", killedInExec, 0 }, { "many signals", manySignals, 0 }, { "log flood", logFlood, 0 },
#if LIMITS
        { "a device that can't be stopped", stuckDevice, 0 },
#endif
        { "EXEC on a freed channel", execAndFree, 0 }, { "a report on freed channels", dumpAndFree, 0 },
        { "whose turn", levels, 0 }, { "a draw that never ends", endlessDraw, 0 }, { "a program that is out", strikesOut, 0 }, { "one job, one charge", oneCharge, 0 }, { "long jobs are no offence", longNoOffence, 0 }, { "one job, one charge, and it closes", oneCharge, 1 }, { "one job, one charge, after a paid one", oneCharge, 2 }, { "a program that ends with its job on the card", quits, 0 }, { "a program that does so again and again gets the short limit", quitsShort, 0 }, { "what is left for WindowServer", reserve, 0 }, { "a program that ends", closing, 0 }, { "what is known of WindowServer's work", serverWork, 0 }, { "WindowServer behind other programs", serverBehind, 0 }, { "a long job", longJob, 0 }, { "a long job without the boot argument", longJobAsIs, 0 }, { "the chip's name", chipName, 0 }, { "a long job without video memory", longJobPoor, 0 }, { "a long job without memory", longJobPoor, 1 },
        { "endless jobs queued by a program that is out", outQueued, 0 }, { "endless jobs and a look at the monitors", offLast, 0 }, { "endless jobs without buffers", offLast, 1 }, { "a turn that was passed over", passedOver, 0 }, { "who pays at 1 s", whoPays, 1000 }, { "who pays at 2 s", whoPays, 2000 }, { "who pays beside a still desktop at 1 s", whoPays, -1000 }, { "who pays beside a still desktop at 2 s", whoPays, -2000 }, { "a long job and ever new ones", newcomers, 0 }, { "long jobs one by one", oneByOne, 0 }, { "long jobs told 100 ms late", oneByOne, 100 }, { "long jobs told 500 ms late", oneByOne, 500 }, { "three programs that draw long pictures", drawers, 3 }, { "four programs that draw long pictures", drawers, 4 }, { "jobs of many long pieces", manyPieces, 5000 }, { "jobs of many long pieces beside a fast desktop", manyPieces, 500 }, { "jobs of many long pieces beside a slow desktop", manyPieces, 16000 },
        { "a long job's channel ends", longJobEnds, 0 }, { "a program's first long job", longJobFirst, 0 }, { "a long job with little video memory", longJobFull, 0 }, { "a long job beside thirty programs", longJobMany, 0 }, { "jobs that can't be interrupted", solidJobs, 1 }, { "four such programs each get their turn", solidFair, 0 }, { "four such programs come at once", solidNew, 4 }, { "sixteen such programs come at once", solidNew, 16 }, { "such programs come back as others", solidBack, 0 }, { "such programs with a short job first", solidTrick, 12 }, { "another program is opened beside such a one", solidGuest, 0 }, { "eight programs are opened beside such a one", solidGuests, 0 }, { "a harmless program and whose long job it is", solidBlame, 0 }, { "a harmless job in front of each long one", solidHide, 0 }, { "another program's harmless job in front of each long one", solidHide, 1 }, { "another program's harmless job in front, once it is let off", solidHide, 2 }, { "another program's harmless job behind each long one", solidHide, 3 }, { "two programs of one user take turns with the long job", solidHide, 4 }, { "long jobs and nothing else", solidHide, 5 }, { "another program's harmless job in front of each long one, beside others", solidHide, 21 }, { "another program's harmless job in front, once it is let off, beside others", solidHide, 22 }, { "another program's harmless job behind each long one, beside others", solidHide, 23 }, { "two programs of one user take turns with the long job, beside others", solidHide, 24 }, { "long jobs and nothing else, beside others", solidHide, 25 }, { "one long job and never again, beside others", solidHide, 26 }, { "one long job of WindowServer's own, beside others", solidHide, 27 }, { "a program closes behind its long job and comes back", solidAway, 1 }, { "a program closes behind its long job and comes back as another", solidAway, 11 }, { "a program closes behind a job over the limit and comes back", solidAway, 10 }, { "many channels opened before, short jobs in front", solidAway, 4 }, { "many programs opened before, short jobs in front", solidAway, 5 }, { "long jobs beside a program with middling ones", solidAway, 9 }, { "a channel that does not come back on the runlist", solidRefused, 0 }, { "the trouble is over", solidOver, 0 }, { "one long job counts once", solidOnce, 0 }, { "one program with many channels and a short job first in each", solidTrick, -6 }, { "buffers from the start while others have the card", solidEarly, 0 }, { "a program is opened beside jobs near the limit", solidGuest, 1800 }, { "such jobs again and again", solidOften, 0 }, { "three programs with such jobs", solidJobs, 3 }, { "such jobs are all done", solidDone, 0 }, { "such a channel ends", solidEnds, 0 }, 
        { "several first programs at once", firstOpens, 0 }, { "one that ends while it frees a channel", endsInFree, 0 }, { "one that waits while the culprit ends", waits, 0 }, { "one that waits and ends", waits, 1 }, { "one that waits beside long jobs", waits, 2 }, { "the account of lost time", account, 0 },
#if LIMITS
        { "whose job ended a hold", heldJobEnds, 0 },
        { "who may open", access, 0 }, { "the limits from the boot line", limitArgs, 0 }, { "the limits' edges", edges, 0 },
        { "limit 0", quotas, 0 }, { "limit 1", quotas, 1 }, { "limit 2", quotas, 2 }, { "limit 3", quotas, 3 }, { "limit 4", quotas, 4 }, { "limit 5", quotas, 5 },
        { "limit 6", quotas, 6 }, { "limit 7", quotas, 7 },
#ifdef AGPU_USER_MEMORY
        { "a program's own memory", userMemory, 0 }, { "how often its page is wired", userMemoryWires, 0 }, { "its memory before VM_INIT", userMemoryEarly, 0 }, { "a GPU that is stuck", stuckGpu, 0 },
#endif
#endif
    };
    int part[sizeof(parts) / sizeof(parts[0])], np = 0;
    if (const char *only = getenv("PART")) {        // one of them alone
        if (!strcmp(only, "limits")) return result(inChild([](int) { limits(true, false); }, 0)) ? 1 : 0;
        if (!strcmp(only, "beside")) return result(inChild(beside, 0)) ? 1 : 0;
        if (!strcmp(only, "heavy")) return result(inChild(heavy, 0)) ? 1 : 0;
        for (auto &p : parts) if (!strcmp(p.name, only)) return result(inChild(p.fn, p.arg)) ? 1 : 0;
        return 2;
    }
    int smoke = inChild([](int) {
        char a0[] = "agpu-smoke", a1[] = "--fault", a2[] = "--engines", a3[] = "--race", a4[] = "--limits", a5[] = "--speed", *av[] = { a0, a1, a2, a3, a4, a5, nullptr };
        smoke_main(6, av);
        CHECK(model_interrupts > 200);
        sh[1] = smokeSteps; sh[2] = (int)least.load();
    }, 0);
    int lim = inChild([](int) { limits(true, false); sh[3] = (int)least.load(); }, 0);
    int hang = inChild([](int) { limits(true, true); }, 0);
    int maps_ = inChild(mappings, 0);
    int ask = inChild(twoAsk, 0);
    for (auto &p : parts) part[np++] = inChild(p.fn, p.arg);
    int probe = inChild([](int) { limits(false, false); sh[0] = model_ops; }, 0);
    if (result(smoke)) { printf("clientcheck: the smoke test part failed\n"); bad++; }
    if (result(lim)) { printf("clientcheck: the limits part failed\n"); bad++; }
    if (result(hang)) { printf("clientcheck: the hung GPU part failed\n"); bad++; }
    if (result(maps_)) { printf("clientcheck: the mappings part failed\n"); bad++; }
    if (result(ask)) { printf("clientcheck: the class list part failed\n"); bad++; }
    for (int k = 0; k < np; k++) {
        bool failed = result(part[k]);
        // these two measure how long a lock is held: on a busy machine now and then too long, so alone, twice more. What is too long by its nature is so each time
        for (int again = 0; failed && again < 2 && (parts[k].fn == longChain || parts[k].fn == leftMapped); again++) {
            printf("clientcheck: once more, alone: %s\n", parts[k].name);
            failed = result(inChild(parts[k].fn, parts[k].arg));
        }
        if (failed) { printf("clientcheck: failed: %s\n", parts[k].name); bad++; }
    }
    if (result(probe)) { printf("clientcheck: the short run failed\n"); bad++; }
    // RM refuses its first call, its second, ...: nothing may break or be left over
    if (!bad) for (n = 1; n <= shared[0]; n += 8) {
        int pid[8];
        for (int k = 0; k < 8; k++) pid[k] = inChild([](int op) { model_fail_op = op; limits(false, false); }, n + k);
        for (int k = 0; k < 8; k++) if (result(pid[k])) { printf("clientcheck: failed with RM call %d refused\n", n + k); bad++; }
    }
    if (bad) return 1;
    printf("clientcheck: ok (%s, %d smoke test steps, %d refused RM calls, at least %d bytes of stack left for RM)\n", FAM4(model_gb205 ? "GB205" : "GB206", "Turing", "Ampere", "Ada"), shared[1], shared[0],
           shared[2] < shared[3] ? shared[2] : shared[3]);
    return 0;
}
