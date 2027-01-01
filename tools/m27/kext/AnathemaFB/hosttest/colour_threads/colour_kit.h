// The IOKit of hosttest/colour/colour_kit.h once more, for several threads at a time (colour_threads_test.cpp). Memory is real here:
// a VM object is a memfd, a mapping a range of addresses, its page table what is mapped there. A missing page is a real fault: who
// takes it waits until nothing blocks the object and gets the page; who holds a spin lock ends the test, as macOS would end.
#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

typedef int IOReturn; typedef uint32_t IOOptionBits, UInt32; typedef uint64_t IOByteCount, IOVirtualAddress, addr64_t, IOPhysicalAddress, IOPhysicalLength; typedef int task_t, vm_map_t, IODirection;
enum { kIOReturnSuccess = 0, kIOReturnError = 0x2bc, kIOReturnNoMemory = 0x2bd, kIOReturnBadArgument = 0x2c2, kIOReturnUnsupported = 0x2c7 };
enum { kernel_task = 0, kIODirectionNone = 0, kIODirectionInOut = 3, kIOMemoryTypePhysical64 = 0x50, kIOMemoryMapperNone = 0x800,
       kIOMemoryPageable = 0x400, kIOMemoryKernelUserShared = 0x10000, kIOMapAnywhere = 1, kIOMapUnique = 0x4000000, kIOMapWriteCombineCache = 0x400, page_size = 4096, PAGE_MASK = 4095 };
enum { kSecondScale = 1000000000, kMillisecondScale = 1000000, kPEBaseAddressChange = 8 };
#define OSDeclareDefaultStructors(c)
#define OSDefineMetaClassAndStructors(c, s)
#define OSTypeAlloc(T) (new T())
#define OSSafeReleaseNULL(p) do { if (p) { (p)->release(); (p) = nullptr; } } while (0)
#define IOMallocAligned(n, a) aligned_alloc(64, ((n) + 63) & ~63ul)
#define IOFreeAligned(p, n) ::free(p)
#define IOLog(...) (getenv("V") ? (void)printf(__VA_ARGS__) : (void)0)
#define OSSynchronizeIO() __sync_synchronize()

namespace kit {
[[noreturn]] inline void broke(const char *what) { char b[200]; const int n = snprintf(b, sizeof(b), "%s\n", what); if (write(1, b, (size_t)n) < 0) _exit(2); _exit(1); }
inline thread_local bool spin;                 // this thread holds a spin lock
inline thread_local int task;
static const uint64_t kFaster = 50;            // the driver's waits are long: its clock runs so much faster
inline std::atomic<uint64_t> begun{0};         // when the console began the character it paints, 0: none
inline uint64_t real() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return ((uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec) * kFaster; }
// Linux may take the processor from the console's thread, macOS cannot while it holds the lock: the clock then waits for it
inline uint64_t clock() { const uint64_t n = real(), b = begun; return b && n > b + 400000000 ? b + 400000000 : n; }
struct File { int fd; explicit File(uint64_t n) : fd(memfd_create("m", 0)) { if (fd < 0 || ftruncate(fd, (off_t)n)) broke("no memory for the test"); } ~File() { close(fd); } };
typedef std::shared_ptr<File> Mem;
struct Obj { Mem mem; bool card; std::shared_ptr<bool> pager; uint64_t size; bool blocked = false; };
typedef std::shared_ptr<Obj> ObjRef;
// guards all that is below; its holder touches no mapping (the fault handler takes it)
struct World { std::atomic_flag f = ATOMIC_FLAG_INIT; void lock() { while (f.test_and_set()) std::this_thread::yield(); } void unlock() { f.clear(); } };
inline World world;
typedef std::lock_guard<World> Held;
}
static inline uint64_t mach_absolute_time() { return kit::clock(); }
static inline void absolutetime_to_nanoseconds(uint64_t a, uint64_t *ns) { *ns = a; }
static inline void clock_interval_to_deadline(uint32_t n, uint32_t scale, uint64_t *at) { *at = kit::clock() + (uint64_t)n * scale; }
static inline void IOSleep(unsigned ms) { const uint64_t end = kit::clock() + ms * 1000000ull; while (kit::clock() < end) usleep(50); }
// a function of the kernel there: inlined, clang would leave out the memory access of an or with 0
__attribute__((noinline)) inline UInt32 OSBitOrAtomic(UInt32 v, volatile UInt32 *p) { __asm__ volatile("lock orl %1, %0" : "+m"(*p) : "r"(v) : "cc"); return *p; }
static inline bool PE_parse_boot_argn(const char *, void *to, int n) { const int one = 1; memcpy(to, &one, (size_t)n); return true; }
static inline task_t current_task() { return kit::task; }
struct IOLock { std::mutex m; };
static inline IOLock *IOLockAlloc() { return new IOLock; }
static inline void IOLockFree(IOLock *l) { delete l; }
static inline void IOLockLock(IOLock *l) { l->m.lock(); }
static inline void IOLockUnlock(IOLock *l) { l->m.unlock(); }

struct OSObject {
	std::atomic<int> refs{1};
	virtual ~OSObject() {}
	virtual bool init() { return true; } virtual void free() { delete this; }
	int getRetainCount() { return refs; }
	void retain() { refs++; } void release() { if (!--refs) free(); }
};
struct PE_Video { unsigned long v_baseAddr; };
namespace kit { inline std::atomic<uint64_t> console{0}; inline std::atomic<unsigned> moved{0}; }
struct IOPlatformExpert {
	IOReturn getConsoleInfo(PE_Video *v) { v->v_baseAddr = kit::console; return 0; }
	IOReturn setConsoleInfo(PE_Video *v, unsigned op) { if (op != kPEBaseAddressChange) kit::broke("changes more than the console's address"); kit::console = v->v_baseAddr; kit::moved++; return 0; }
};
struct IOService : OSObject {
	static IOPlatformExpert *getPlatform() { static IOPlatformExpert p; return &p; }
	std::atomic<bool> shown{false}; void setProperty(const char *, bool v) { shown = v; }
};

inline kit::Mem &cardMem() { static kit::Mem m; return m; }     // the card's memory, the test makes it
struct IOMemoryMap;
struct IOMemoryDescriptor : OSObject {
	IOOptionBits _flags = 0; IOByteCount _length = 0;
	kit::ObjRef obj; std::set<IOMemoryMap *> maps; bool phys = false;
	std::shared_ptr<bool> pager = std::make_shared<bool>(false);       // its flag stands: a fault on a card's memory sleeps on it
	static const addr64_t kCard = 0xc0000000;
	uint64_t getLength() { return _length; }
	virtual addr64_t getPhysicalSegment(IOByteCount, IOByteCount *n, IOOptionBits = 0) { if (n) *n = _length; return kCard; }
	virtual IOReturn prepare(IODirection = 0) { return 0; } virtual IOReturn complete(IODirection = 0) { return 0; }
	virtual IOReturn doMap(vm_map_t, IOVirtualAddress *, IOOptionBits, IOByteCount, IOByteCount) { return 0; }
	virtual IOReturn doUnmap(vm_map_t, IOVirtualAddress, IOByteCount) { return 0; }
	virtual inline IOMemoryMap *makeMapping(IOMemoryDescriptor *, task_t, IOVirtualAddress, IOOptionBits, IOByteCount, IOByteCount);
	IOMemoryMap *createMappingInTask(task_t t, IOVirtualAddress a, IOOptionBits o) { return makeMapping(this, t, a, o, 0, _length); }
	static inline IOMemoryDescriptor *withAddressRange(IOVirtualAddress at, uint64_t n, IOOptionBits, task_t);
	inline IOReturn redirect(void *safe, bool yes); inline IOReturn redirect(task_t safe, bool yes);
};
struct IOMemoryMap : OSObject {
	IOMemoryDescriptor *of; kit::ObjRef obj; task_t task; IOOptionBits how; uint8_t *at; uint64_t length; bool own;
	static inline std::set<IOMemoryMap *> all;
	IOMemoryMap(IOMemoryDescriptor *d, kit::ObjRef o, task_t t, IOOptionBits h, bool own = false) : of(d), obj(o), task(t), how(h), length(d->_length), own(own)
	{
		at = (uint8_t *)mmap(nullptr, length, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
		if (at == MAP_FAILED) kit::broke("no addresses for the test");
		kit::Held l(kit::world); all.insert(this); d->maps.insert(this);
	}
	void empty() { if (mmap(at, length, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == MAP_FAILED) kit::broke("mmap"); }
	void page(uint64_t n) { if (mmap(at + n * 4096, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, obj->mem->fd, (off_t)(n * 4096)) == MAP_FAILED) kit::broke("mmap"); }
	void free() override
	{
		{ kit::Held l(kit::world); all.erase(this); of->maps.erase(this); munmap(at, length); }
		if (!own) of->release();
		OSObject::free();
	}
	IOMemoryDescriptor *getMemoryDescriptor() { return of; }
	uint64_t getLength() { return length; } uint64_t getAddress() { return (uint64_t)at; } uint64_t getVirtualAddress() { return (uint64_t)at; }
	IOReturn redirect(IOMemoryDescriptor *to, IOOptionBits, uint64_t)
	{
		IOMemoryDescriptor *was = of;
		{
			kit::Held l(kit::world);
			// xnu's block; it empties the page tables for RAM only
			if (!to) { obj->blocked = true; if (!obj->card) for (IOMemoryMap *m : all) if (m->obj == obj) m->empty(); return 0; }
			if (!obj->blocked || to == of || to->_length != of->_length || to->phys) kit::broke("an exchange xnu does not do");
			to->retain();
			std::swap(of->obj, to->obj);
			kit::ObjRef o = of->obj;             // the objects swap what is in them; an entry for the card's memory stays in the page tables
			if (obj->size == o->size) { std::swap(obj->mem, o->mem); std::swap(obj->card, o->card); std::swap(obj->pager, o->pager); }
			for (IOMemoryMap *m : all) if (m->obj == o) m->empty();
			obj->blocked = false;
			of->maps.erase(this); of = to; of->maps.insert(this);
		}
		was->release();
		return 0;
	}
};
inline IOMemoryMap *IOMemoryDescriptor::makeMapping(IOMemoryDescriptor *, task_t t, IOVirtualAddress, IOOptionBits o, IOByteCount, IOByteCount)
{
	if ((o & kIOMapUnique) && phys) {              // an object of its own over the same memory
		auto *d = new IOMemoryDescriptor; d->_length = _length; d->phys = true;
		{ kit::Held l(kit::world); d->obj = std::make_shared<kit::Obj>(kit::Obj{cardMem(), true, d->pager, _length}); }
		return new IOMemoryMap(d, d->obj, t, o);
	}
	{
		kit::Held l(kit::world);
		for (IOMemoryMap *m : maps) if (m->task == t && !((m->how ^ o) & kIOMapWriteCombineCache)) { m->retain(); return m; }
	}
	retain();
	return new IOMemoryMap(this, obj, t, o);
}
inline IOMemoryDescriptor *IOMemoryDescriptor::withAddressRange(IOVirtualAddress at, uint64_t n, IOOptionBits, task_t)
{
	kit::Held l(kit::world);
	for (IOMemoryMap *m : IOMemoryMap::all) if (m->getAddress() == at) { auto *d = new IOMemoryDescriptor; d->_length = n; d->obj = m->obj; return d; }
	kit::broke("nothing is mapped at this address");
}
inline IOReturn IOMemoryDescriptor::redirect(void *, bool yes)
{
	if (!yes) kit::broke("faults the kernel's mappings in with xnu's memory lock held");
	{ kit::Held l(kit::world); *pager = true; for (IOMemoryMap *m : maps) m->empty(); }
	usleep(300);                                   // about as long as an exchange takes in macOS: whoever paints meets the missing page
	return 0;
}
inline IOReturn IOMemoryDescriptor::redirect(task_t safe, bool yes)        // the task's own mappings stay as they are
{
	kit::Held l(kit::world); *pager = yes;
	for (IOMemoryMap *m : maps) if (m->task != safe) m->empty();
	return 0;
}
struct IODeviceMemory : IOMemoryDescriptor {
	static IODeviceMemory *withRange(addr64_t at, uint64_t n)
	{
		if (at != kCard) kit::broke("no card at this address");
		auto *d = new IODeviceMemory; d->_length = n; d->phys = true; d->obj = std::make_shared<kit::Obj>(kit::Obj{cardMem(), true, d->pager, n}); return d;
	}
};
struct IOBufferMemoryDescriptor : IOMemoryDescriptor {
	IOMemoryMap *mapped = nullptr;
	static IOBufferMemoryDescriptor *inTaskWithOptions(task_t t, IOOptionBits, size_t n, size_t)
	{
		auto *b = new IOBufferMemoryDescriptor; b->_length = n; b->obj = std::make_shared<kit::Obj>(kit::Obj{std::make_shared<kit::File>(n), false, std::make_shared<bool>(false), n});
		b->mapped = new IOMemoryMap(b, b->obj, t, kIOMapUnique, true); return b;
	}
	void *getBytesNoCopy() { return mapped->at; }
	void free() override { mapped->release(); IOMemoryDescriptor::free(); }
};

namespace kit {
inline void fault(int, siginfo_t *i, void *)
{
	uint8_t *a = (uint8_t *)i->si_addr;
	if (spin) broke("the console paints where no page is: a page fault with a spin lock held, panics without end");
	for (const uint64_t t0 = real();;) {
		{
			Held l(world);
			IOMemoryMap *m = nullptr;
			for (IOMemoryMap *x : IOMemoryMap::all) if (a >= x->at && a < x->at + x->length) m = x;
			if (!m) broke("an address nothing is mapped at");
			if (!m->obj->blocked && !(m->obj->card && *m->obj->pager)) { m->page((uint64_t)(a - m->at) / 4096); return; }
		}
		if (real() - t0 > 20000000000ull * kFaster) broke("a page fault waits without end");
		std::this_thread::yield();
	}
}
inline void faults() { struct sigaction s = {}; s.sa_sigaction = fault; s.sa_flags = SA_SIGINFO; sigaction(SIGSEGV, &s, nullptr); sigaction(SIGBUS, &s, nullptr); }
}

struct IOTimerEventSource : OSObject {
	typedef void (*Fn)(OSObject *, IOTimerEventSource *);
	OSObject *me; Fn fn; std::atomic<uint64_t> at{0};
	static IOTimerEventSource *timerEventSource(OSObject *o, Fn f) { auto *t = new IOTimerEventSource; t->me = o; t->fn = f; return t; }
	void setTimeoutUS(uint32_t us) { at = kit::clock() + us * 1000ull; } void cancelTimeout() { at = 0; }
};
struct IOWorkLoop : OSObject {
	typedef IOReturn (*Act)(OSObject *, void *, void *, void *, void *);
	std::recursive_mutex gate; std::thread th; std::atomic<bool> end{false};
	static IOWorkLoop *workLoop() { return new IOWorkLoop; }
	IOReturn addEventSource(IOTimerEventSource *t)
	{
		th = std::thread([this, t] {
			while (!end) {
				{
					std::lock_guard<std::recursive_mutex> l(gate); uint64_t a = t->at;
					if (a && a <= kit::clock() && t->at.compare_exchange_strong(a, 0)) { t->fn(t->me, t); continue; }
				}
				usleep(20);
			}
		});
		return 0;
	}
	void removeEventSource(IOTimerEventSource *) { end = true; if (th.joinable()) th.join(); }
	IOReturn runAction(Act f, OSObject *o, void *a = nullptr, void *b = nullptr, void *c = nullptr, void *d = nullptr) { std::lock_guard<std::recursive_mutex> l(gate); return f(o, a, b, c, d); }
};
