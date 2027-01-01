// Host test of hw_gen12.cpp itself: its registers and page table are plain memory, the display engine takes a new surface at once.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#pragma GCC diagnostic ignored "-Wunused-function"

#define CHECK(c) do { if (!(c)) { printf("gen12_test.cpp:%d: %s\n", __LINE__, #c); exit(1); } } while (0)

typedef int IOReturn, IOInterruptState, task_t;
typedef uint8_t UInt8;
typedef uint32_t IOOptionBits;
typedef uint64_t IOPhysicalAddress, IOByteCount;
typedef struct Thread *thread_t;
enum { kIOReturnSuccess, kIOReturnUnsupported, kIOReturnNotAligned, kIOReturnNoSpace, kIOReturnNoResources, kIOReturnVMError, kIOReturnNoMemory, kIOReturnIOError,
       kIOPCIConfigBaseAddress0 = 0x10, kIOPCIConfigBaseAddress2 = 0x18, kIOMemoryMapperNone = 0, kMillisecondScale = 1000000 };
static void IOLog(const char *, ...) {}
static void IODelay(unsigned) {}
static void IOSleep(unsigned) {}
#define bzero(p, n) memset((void *)(p), 0, n)
#define OSSafeReleaseNULL(x) do { if (x) (x)->release(); (x) = nullptr; } while (0)
static uint64_t mach_absolute_time() { return 0; }
static void clock_interval_to_deadline(uint32_t n, uint32_t scale, uint64_t *t) { *t = (uint64_t)n * scale; }
static bool PE_parse_boot_argn(const char *, void *, int) { return false; }
static int alive;
struct OSObject { int refs = 1; OSObject() { alive++; } void retain() { refs++; } void release() { if (!--refs) delete this; } virtual ~OSObject() { alive--; } };
struct IOMemoryMap : OSObject { std::vector<uint8_t> b; uint64_t getVirtualAddress() { return (uint64_t)b.data(); } };
struct IOMemoryDescriptor : OSObject {
	uint64_t pa, n; int wired = 0;
	IOMemoryDescriptor(uint64_t at, uint64_t size) : pa(at), n(size) {}
	~IOMemoryDescriptor() { CHECK(!wired); }
	IOReturn prepare() { wired++; return 0; }
	void complete() { wired--; }
	uint64_t getLength() { return n; }
	IOMemoryMap *map() { auto *m = new IOMemoryMap; m->b.resize(n + 64); return m; }
	IOPhysicalAddress getPhysicalSegment(uint64_t o, IOByteCount *, int) { return pa + o; }
};
struct IOBufferMemoryDescriptor;
struct IOLock;
struct IODeviceMemory : OSObject { uint64_t getPhysicalAddress() { return 0xd0000000; } uint64_t getLength() { return 256u << 20; } };
struct IOPCIDevice { IODeviceMemory ap; IODeviceMemory *getDeviceMemoryWithRegister(int) { return &ap; } };
#include "hw_gen12.cpp"

static std::vector<uint32_t> regs((16 << 20) / 4);
static uint32_t &reg(uint32_t o) { return regs[o / 4]; }
void fbClearSurface(FBHW *, uint64_t) {}
bool edidValid(const uint8_t *) { return false; }
bool fbMapBar(FBHW *, uint32_t, IOMemoryMap **, volatile uint8_t **va, IOPhysicalAddress *, uint64_t *len) { *va = (uint8_t *)regs.data(); *len = regs.size() * 4; return true; }
uint32_t edidModes(const uint8_t *, uint32_t, FBMode *, uint32_t, FBMode *) { return 0; }
void addStdModes(FBHW *h, const FBMode &n, bool, uint32_t, uint32_t, uint64_t) { FBMode m = n; m.srcW = 1280; m.srcH = 720; m.scaled = 1; h->modes[h->modeCount++] = m; }

static const uint32_t kSurf = 0x700000, kEntries = (8 << 20) + (0x40000000 >> 12) * 8;
static void start(FBHW *h, IOPCIDevice *pci)
{
	regs.assign(regs.size(), 0);
	bzero(h, sizeof *h);
	h->pci = pci; h->deviceID = 0xa7ad; h->flags = kANFBScaled;
	reg(0x60400) = 1u << 31 | 1u << 27; reg(0x70008) = 1u << 31; reg(0x70180) = 1u << 31 | 4u << 24;
	reg(0x60000) = 2199u << 16 | 1919; reg(0x60008) = 2051u << 16 | 2007; reg(0x6000c) = 1124u << 16 | 1079; reg(0x60014) = 1088u << 16 | 1083;
	reg(0x6001c) = 1919u << 16 | 1079; reg(0x70188) = 7680 / 64; reg(0x7019c) = kSurf;
	CHECK(gen12Probe(h) && gen12Start(h) && h->modeCount == 2);
}
static uint32_t bound() { uint32_t n = 0; for (uint32_t i = 0; i < 8 * 4096; i++) n += reg(kEntries + i * 8) & 1; return n; }

int main()
{
	static FBHW h;
	IOPCIDevice pci;
	uint64_t seq = 0;
	const int before = alive;
	const uint64_t bytes = 7680 * 1080;
	{   // a program's picture is on the screen, then another resolution: the firmware's surface comes back, at the new stride
		start(&h, &pci);
		auto *md = new IOMemoryDescriptor(0x100000000ull, bytes);
		CHECK(!gen12Flip(&h, md, nullptr, 0, 1920, 1080, 7680, &seq) && reg(0x7019c) == 0x40000000 && bound() == bytes / 4096 + 8);
		CHECK(gen12SetMode(&h, 1));
		CHECK((reg(0x7019c) & ~0xfffu) == kSurf && reg(0x70188) == 1280 * 4 / 64 && h.stride == 1280 * 4);
		gen12FlipRelease(&h);
		CHECK(reg(0x7019c) == kSurf && reg(0x70188) == 1280 * 4 / 64 && !bound() && !md->wired);
		md->release();
	}
	{   // memory that an entry's 39 bits do not reach: refused, and no other memory is shown in its place
		start(&h, &pci);
		auto *md = new IOMemoryDescriptor((1ull << 39) - 4096, bytes);
		CHECK(gen12Flip(&h, md, nullptr, 0, 1920, 1080, 7680, &seq) && reg(0x7019c) == kSurf && !bound() && !md->wired);
		md->release();
	}
	{   // nine surfaces in turn: eight places, the one on the screen stays; and pictures that do not fit
		start(&h, &pci);
		std::vector<IOMemoryDescriptor *> all;
		for (int i = 0; i < 9; i++) {
			all.push_back(new IOMemoryDescriptor(0x100000000ull + i * 0x1000000ull, bytes));
			CHECK(!gen12Flip(&h, all[i], nullptr, 0, 1920, 1080, 7680, &seq));
			reg(0x701ac) = reg(0x7019c);
			CHECK(gen12FlipDone(&h, seq));
		}
		CHECK(!all[0]->wired && all[7]->wired && all[8]->wired);
		CHECK(gen12Flip(&h, all[0], nullptr, 4096, 1920, 1080, 7680, &seq) && gen12Flip(&h, all[0], nullptr, 0, 1280, 1080, 7680, &seq) &&
		      gen12Flip(&h, all[0], nullptr, 0, 1920, 1080, 7681, &seq));
		gen12FlipRelease(&h);
		CHECK(!bound() && reg(0x7019c) == kSurf);
		for (auto *m : all) m->release();
	}
	CHECK(alive == before);
	printf("gen12: ok\n");
}
