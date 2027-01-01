// hw_virtio.cpp, the driver's own code, against a virtio-gpu that goes away, falls silent or answers nonsense, and
// against memory that runs out (skill anathema-driver-port, references/faults.md, cases 1 to 8). hosttest/kit.h stands
// in for the kernel; its clock is the test's, so "2 seconds" cost nothing. V=1 prints the driver's log.
#include "hosttest/kit.h"
#include "hw_virtio.cpp"
#include "refresh_pace.h"
#include "../shared/tests/edid_build.h"
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
#include <functional>
#include <vector>

namespace kit {
uint64_t now = 1000000000; int failAt, allocs, live, bad, spin; bool keep; unsigned lines;
std::map<std::string, uint32_t> args; void (*idle)(); void (*freed)(void *, size_t);
void broke(const char *what) { printf("FAIL: the driver %s\n", what); bad++; }
bool may(const char *what)
{
	if (spin) { char b[80]; snprintf(b, sizeof b, "%s memory with a spin lock held", what); broke(b); }
	allocs++;
	if (failAt <= 0) return failAt == 0;
	if (--failAt) return true;
	if (keep) failAt = -1;
	return false;
}
}
#define CHECK(x, ...) do { if (!(x)) { printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #x); printf(__VA_ARGS__); puts(""); kit::bad++; } } while (0)

// ---- the device: one BAR of 16 KiB (common, device, isr, notify), nothing mapped after it
enum { BAR = 0x4000, DEVCFG = 0x1000, ISR = 0x2000, NOTIFY = 0x3000 };
static uint8_t *bar;
static volatile bool gone;             // every read is `nobody`, writes go nowhere
static uint8_t nobody = 0xff;          // (QEMU: a missing card ones, an address nothing is mapped at zeros)
static bool answers = true, blobs, refuseBlob;    // (refuseBlob: the output's own; a flip's, resource 77, is taken)
static uint32_t blobOnly;              // not 0: a blob is scanned out at this width only
static uint32_t maxWidth;              // not 0: the host has no memory for a wider 2D resource
static uint32_t refuseType;            // commands of this type are refused
static int refuseTimes;                // not 0: only so many of them
static uint32_t lateType;              // a command of this type is carried out only after `lateNs`, and what is queued behind it waits
static int lateTimes;                  // so many of them
static uint64_t lateNs, lateSince;
static int resources;                  // that the host keeps
static uint32_t served, scanouts = 1;
static EB monitor[2];                  // blocks 0: the device has no EDID
static bool shown[2] = {true, false};  // which outputs the host shows
static uint32_t loseType;              // commands of this type are never answered
static uint32_t odd;                   // not 0: the seed of random answers about the monitors
static int stray;                      // not 0: beside each answer one for a request nobody made (strayNumber)
static uint32_t rnd() { odd ^= odd << 13; odd ^= odd >> 17; odd ^= odd << 5; return odd; }

static void fault(int sig, siginfo_t *si, void *c)
{
	auto *u = (ucontext_t *)c;
	if (sig == SIGSEGV) {
		uint8_t *a = (uint8_t *)si->si_addr;
		if (!gone || a < bar || a >= bar + BAR) {
			const char m[] = "FAIL: page fault: the driver touched memory outside the card's registers\n";
			(void)!write(1, m, sizeof m - 1);
			_exit(1);
		}
		mprotect(bar, BAR, PROT_READ | PROT_WRITE);
		u->uc_mcontext.gregs[REG_EFL] |= 0x100;     // one instruction, then the trap below
	} else {
		memset(bar, nobody, BAR);
		mprotect(bar, BAR, PROT_READ);
		u->uc_mcontext.gregs[REG_EFL] &= ~0x100ll;
	}
}
static void vanish(uint8_t reads = 0xff) { nobody = reads; mprotect(bar, BAR, PROT_READ | PROT_WRITE); memset(bar, nobody, BAR); gone = true; mprotect(bar, BAR, PROT_READ); }
template <typename T> static void reg(uint32_t o, T v) { memcpy(bar + o, &v, sizeof v); }

static VGPU *dev;
static uint16_t seen;
static void answered(VGPU *g, uint32_t number)
{
	volatile uint16_t *ui = usedIdx(g);
	usedRing(g)[2 * (*ui % g->qsize)] = number;
	__sync_synchronize();
	*ui = (uint16_t)(*ui + 1);
}
static uint32_t strayNumber(VGPU *g, uint16_t head)
{
	switch (stray) {
	case 1: return g->qsize;                   // one too large
	case 2: return 0x10000u + head;            // right in its lower half only
	case 3: return 0x7fffffff;
	case 4: return ~0u;
	case 5: {                                  // of a descriptor no request has, nor gets soon
		uint16_t i = g->freeHead;
		for (int n = 1; n < g->numFree; n++) i = descs(g)[i].next;
		return i;
	}
	case 6: return descs(g)[head].next;        // inside a request, not its first one
	default: return head;                      // answered already: twice the same
	}
}
static uint32_t gen;
static volatile uint32_t &reg32(uint32_t at) { return *(volatile uint32_t *)(bar + at); }

// What the host keeps, as QEMU does: resources with their own copy of the picture (blobs: the guest's pages themselves), and which part
// of which one is on each screen. A resource that is released while it is on a screen leaves that screen empty.
struct Kept { uint32_t w, h; bool blob; uint8_t *back; std::vector<uint32_t> px; };
struct Screen { uint32_t id, w, h, stride; };
static std::map<uint32_t, Kept> kept;
static Screen screen[2];
static int emptied;                    // times a screen lost its picture that way
static void forget() { kept.clear(); screen[0] = screen[1] = Screen{}; }
static uint32_t carryOut(const Hdr *rq)
{
	const auto known = [](uint32_t id) { return kept.count(id) != 0; };
	switch (rq->type) {
	case RES_CREATE_2D: {
		auto *q = (const ReqCreate2D *)rq;
		if (!q->id || known(q->id)) return ERR_UNSPEC;
		kept[q->id] = Kept{q->width, q->height, false, nullptr, std::vector<uint32_t>((size_t)q->width * q->height)};
		break;
	}
	case RES_CREATE_BLOB: {
		auto *q = (const ReqCreateBlob *)rq;
		if (!q->id || known(q->id)) return ERR_UNSPEC;
		kept[q->id] = Kept{0, 0, true, (uint8_t *)q->addr, {}};
		break;
	}
	case RES_ATTACH: { auto *q = (const ReqAttach *)rq; if (!known(q->id)) return ERR_UNSPEC; kept[q->id].back = (uint8_t *)q->addr; break; }
	case RES_DETACH: { auto *q = (const ReqResource *)rq; if (!known(q->id)) return ERR_UNSPEC; kept[q->id].back = nullptr; break; }
	case RES_UNREF: {
		const uint32_t id = ((const ReqResource *)rq)->id;
		if (!known(id)) return ERR_UNSPEC;
		kept.erase(id);
		for (auto &s : screen) if (s.id == id) { s = Screen{}; emptied++; }
		break;
	}
	case SET_SCANOUT: {
		auto *q = (const ReqScanout *)rq;
		if (q->scanout > 1) return ERR_UNSPEC;
		if (!q->id) { screen[q->scanout] = Screen{}; break; }
		if (!known(q->id) || q->r.w > kept[q->id].w || q->r.h > kept[q->id].h) return ERR_UNSPEC;
		screen[q->scanout] = Screen{q->id, q->r.w, q->r.h, kept[q->id].w * 4};
		break;
	}
	case SET_SCANOUT_BLOB: {
		auto *q = (const ReqScanoutBlob *)rq;
		if (q->scanout > 1 || (q->id != 77 && !known(q->id))) return ERR_UNSPEC;
		screen[q->scanout] = Screen{q->id, q->r.w, q->r.h, q->strides[0]};
		break;
	}
	case XFER_TO_HOST_2D: {
		auto *q = (const ReqXfer *)rq;
		if (!known(q->id)) return ERR_UNSPEC;
		Kept &k = kept[q->id];
		if (!k.back || q->r.x + q->r.w > k.w || q->r.y + q->r.h > k.h) return ERR_UNSPEC;
		for (uint32_t y = 0; y < q->r.h; y++)
			memcpy(&k.px[(size_t)(q->r.y + y) * k.w + q->r.x], k.back + q->offset + (size_t)y * k.w * 4, (size_t)q->r.w * 4);
		break;
	}
	default: break;
	}
	return OK_NODATA;
}
static void serve()
{
	VGPU *g = dev;
	if (!g || !g->qva || gone || !answers || !(bar[C_STATUS] & ST_DRIVER_OK)) return;
	volatile uint16_t *a = avail(g);
	if (g->generation != gen) { gen = g->generation; seen = 0; forget(); }     // set up again
	while (seen != a[1]) {
		uint16_t head = a[2 + seen % g->qsize];
		Desc *t = descs(g), d = t[head];
		if (d.flags & D_INDIRECT) { t = (Desc *)d.addr; d = t[0]; }
		Hdr *rq = (Hdr *)d.addr;
		while (d.flags & D_NEXT) d = t[d.next];
		Hdr *rs = (Hdr *)d.addr;
		if (lateTimes && rq->type == lateType) {
			if (!lateSince) lateSince = kit::now;
			if (kit::now - lateSince < lateNs) return;
			lateSince = 0; lateTimes--;
		}
		seen++;
		if (loseType && rq->type == loseType) continue;
		rs->type = OK_NODATA;
		if (rq->type == GET_DISPLAY_INFO) {
			auto *i = (RespDisplayInfo *)rs;
			i->h.type = OK_DISPLAY_INFO;
			for (int k = 0; k < 2; k++) if (shown[k]) { i->pm[k].enabled = 1; i->pm[k].r.w = 1280; i->pm[k].r.h = 800; }
			if (odd) for (int k = 0; k < 16; k++) { i->pm[k].enabled = rnd() % 3 ? rnd() : 0; i->pm[k].r.w = rnd(); i->pm[k].r.h = rnd(); }
			if (reg32(DEVCFG + 4) & 1) { reg32(DEVCFG) = 0; reg32(DEVCFG + 4) = 0; }       // events_clear
		} else if (rq->type == GET_EDID) {
			const EB &m = monitor[((ReqEdid *)rq)->scanout & 1];
			if (!m.blocks) rs->type = ERR_UNSPEC;
			else { rs->type = OK_EDID; ((RespEdid *)rs)->size = 128u * m.blocks; memcpy(((RespEdid *)rs)->edid, m.b, 128u * m.blocks); }
			if (odd && m.blocks) {
				RespEdid *a = (RespEdid *)rs;
				const uint32_t how = rnd() % 6;
				if (how == 0) a->size = rnd();                                                    // a length beyond the answer
				if (how == 1) for (auto &x : a->edid) x = (uint8_t)rnd();                         // noise
				if (how == 2) a->edid[8 + rnd() % 10] ^= (uint8_t)(1 + rnd() % 255);               // wrong sum
				if (how == 3) { for (int k = 0; k < 6; k++) a->edid[8 + rnd() % 118] = (uint8_t)rnd(); ebSum(a->edid); }   // odd values, right sum
				if (how == 4) { a->edid[126] = 255; ebSum(a->edid); }                             // more blocks than there are
				if (how == 5) rs->type = rnd();
			}
		}
		else if (rq->type == SET_SCANOUT_BLOB && ((ReqScanoutBlob *)rq)->id != 77 && (refuseBlob || (blobOnly && ((ReqScanoutBlob *)rq)->r.w != blobOnly))) rs->type = ERR_UNSPEC;
		else if (rq->type == RES_CREATE_2D && maxWidth && ((ReqCreate2D *)rq)->width > maxWidth) rs->type = ERR_UNSPEC;
		else if (refuseType && rq->type == refuseType) { rs->type = ERR_UNSPEC; if (refuseTimes && !--refuseTimes) refuseType = 0; }
		if (rs->type == OK_NODATA) rs->type = carryOut(rq);
		resources = (int)kept.size();
		if (stray && stray < 7) answered(g, strayNumber(g, head));
		answered(g, head);
		if (stray >= 7) answered(g, strayNumber(g, head));
		served++;
	}
}
static bool watchFree;
static IOPCIDevice *thePci;
static void freed(void *p, size_t n)
{
	if (!watchFree || gone || !(bar[C_STATUS] & ST_DRIVER_OK) || !thePci->master) return;
	static int once;
	if (!once++) CHECK(false, "%zu bytes at %p given back while the device still works with its memory", n, p);
}

static void cap(IOPCIDevice &p, int at, int next, uint8_t type, uint32_t off, uint32_t len, uint32_t extra)
{
	uint8_t *c = p.cfg + at;
	c[0] = 9; c[1] = (uint8_t)next; c[2] = 20; c[3] = type; c[4] = 0;
	memcpy(c + 8, &off, 4); memcpy(c + 12, &len, 4); memcpy(c + 16, &extra, 4);
}
static IOPCIDevice pci;
static void powerUp()                   // the registers as after a power cut (S3)
{
	memset(bar, 0, BAR);
	reg<uint32_t>(C_DF, 3u | (blobs ? 8 : 0) | 1u << 28);     // (the same for both halves: VERSION_1, EDID, indirect)
	reg<uint16_t>(C_QSIZE, 256); reg<uint16_t>(C_QNOFF, 1);
	reg<uint32_t>(DEVCFG + 8, scanouts);
}
static void plug()                      // a fresh device
{
	if (!bar) {
		uint8_t *m = (uint8_t *)mmap(nullptr, 64 << 20, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
		bar = m + (32 << 20);
		struct sigaction sa = {};
		sa.sa_sigaction = fault; sa.sa_flags = SA_SIGINFO;
		sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGTRAP, &sa, nullptr);
	}
	mprotect(bar, BAR, PROT_READ | PROT_WRITE);
	gone = false; answers = true; refuseBlob = false; maxWidth = refuseType = blobOnly = 0; stray = 0; refuseTimes = lateTimes = 0; lateSince = 0; resources = emptied = 0; forget(); seen = 0; gen = 0; served = 0;
	powerUp();
	pci = IOPCIDevice{};
	pci.bar = bar; pci.barLen = BAR; pci.cfg[0x34] = 0x40;
	cap(pci, 0x40, 0x60, CAP_COMMON, 0, 0x38, 0);
	cap(pci, 0x60, 0x80, CAP_DEVICE, DEVCFG, 16, 0);
	cap(pci, 0x80, 0xa0, CAP_ISR, ISR, 1, 0);
	cap(pci, 0xa0, 0, CAP_NOTIFY, NOTIFY, 0x1000, 4);
	thePci = &pci; watchFree = false;
	kit::idle = serve; kit::freed = freed;
	kit::args["anvgpu3d"] = 0;
}
static bool begin(FBHW &h)
{
	h = FBHW{};
	h.kind = kFBVirtio; h.pci = &pci;
	// (the kernel's order: a probe that fails is undone at once, a start that fails only by free)
	dev = nullptr;
	bool ok = virtioProbe(&h);
	dev = (VGPU *)h.virt;
	return ok;
}
static void end(FBHW &h) { virtioStop(&h); virtioFree(&h); dev = nullptr; }
static double secs(uint64_t since) { return (double)(kit::now - since) / 1e9; }

// ---- the 3D side, not under test here
void vg3dDeviceUp(VGPU *) {}
static int fencesDone;
void vg3dComplete(VGPU *, VReq *) { fencesDone++; }
static int lost;
void vg3dDeviceLost(VGPU *) { lost++; }
void vgHoldMaps(VGPU *g, bool hold) { g->mapsHeld = hold; }
bool vgSurfaceBlob(VGPU *, const VPipeFrame &, VScanout *) { return false; }
void vgSurfaceBlobRefused(VGPU *, uint32_t) {}
bool vgPipeLookup(VGPU *, const VPipeFrame &f, VScanout *s) { s->res = 77; (void)f; return true; }
int vgTwinLookup(VGPU *, const VPipeFrame &, VScanout *) { return TWIN_NONE; }
void vgTwinRefused(VGPU *, uint32_t) {}
bool vgSurfaceBusy(VGPU *, uint32_t, uint64_t *) { return false; }
void vgSurfaceBlobsOffScreen(VGPU *) {}
void vgSurfaceBlobsFlipped(VGPU *, uint32_t, uint64_t) {}
static uint64_t flipsDone;
void vgSurfaceBlobsFlipDone(VGPU *, uint64_t) { flipsDone++; }
void vgSurfaceBlobCollect(VGPU *) {}

// dev is only known once virtioProbe is through; the device has to answer inside it
static bool beginServed(FBHW &h)
{
	static FBHW *cur;
	cur = &h;
	kit::idle = [] { dev = (VGPU *)cur->virt; serve(); };
	bool ok = begin(h);
	return ok;
}

static void works(bool b)
{
	blobs = b; plug();
	int live0 = kit::live;
	FBHW h;
	CHECK(beginServed(h) && virtioStart(&h), "start");
	((uint32_t *)headOf(&h)->fbva)[5] = 1;
	bool sent = false;
	CHECK(virtioRefresh(&h, &sent) && sent, "refresh");
	if (!b) {                               // (these checks are Jason-V-hub's, #65: refused once, right after the start)
		kit::pass(1000000);
		const uint32_t old = headOf(&h)->res, mode = h.curMode, stride = h.stride;
		refuseType = SET_SCANOUT; refuseTimes = 1;
		CHECK(!virtioSetMode(&h, 2) && !refuseType, "the host refused nothing");
		CHECK(headOf(&h)->res == old && h.curMode == mode && h.stride == stride, "lost the old mode");
		CHECK(((uint32_t *)headOf(&h)->fbva)[5] == 1, "a refused mode erased the picture");
		((uint32_t *)headOf(&h)->fbva)[5] = 2;
		sent = false;
		CHECK(virtioRefresh(&h, &sent) && sent, "the old mode is not drawn any more");
	}
	CHECK(h.modeCount > 2 && virtioSetMode(&h, 2) && h.curMode == 2, "mode set");
	CHECK(!((uint32_t *)headOf(&h)->fbva)[5], "the new mode shows the old picture");
	virtioSleep(&h);
	powerUp();
	CHECK(virtioWake(&h), "wake");
	kit::pass(1000000);
	uint32_t before = served;
	CHECK(virtioFlush(&h), "flush after wake");
	kit::pass(1000000);
	CHECK(served > before, "the device works again");
	end(h);
	CHECK(kit::live == live0, "%d allocations left", kit::live - live0);
}

// cases 3 and 5: nothing there after the wake
static void goneAfterWake()
{
	blobs = false; plug();
	FBHW h;
	CHECK(beginServed(h) && virtioStart(&h), "start");
	virtioSleep(&h);
	vanish();
	uint64_t t = kit::now;
	unsigned l = kit::lines;
	CHECK(!virtioWake(&h), "a device that is gone woke up");
	for (int i = 0; i < 600; i++) { ((uint32_t *)headOf(&h)->fbva)[i] = i; virtioRefresh(&h, nullptr); virtioCursorState(&h, i, i, true); }
	CHECK(!virtioSetMode(&h, 1), "mode set without a device");
	CHECK(secs(t) < 3, "%.1f s", secs(t));
	CHECK(kit::lines - l < 12, "%u log lines", kit::lines - l);
	end(h);
}

// case 6: the doorbell the device names is outside its registers
static void oddDoorbell()
{
	for (int q = 0; q < 2; q++) {
		blobs = false; plug();
		if (q) { uint32_t mul = 0x10000000; memcpy(pci.cfg + 0xa0 + 16, &mul, 4); }
		else reg<uint16_t>(C_QNOFF, 0xffff);
		FBHW h;
		CHECK(!beginServed(h), "a doorbell outside the BAR was taken");
		end(h);
	}
	plug();                                 // a register window that ends beyond the BAR
	uint32_t off = BAR - 8;
	memcpy(pci.cfg + 0x40 + 8, &off, 4);
	FBHW h;
	CHECK(!beginServed(h), "a window beyond the BAR was taken");
	end(h);
}

// case 6: the memory programs map (the host-visible region) lies outside its BAR, or not on whole pages
static void oddRegion()
{
	const uint64_t bar4 = 0x800000000ull;
	struct { uint64_t off, len; bool good; } t[] = {
		{0, 1u << 30, true}, {0x10000, 0x1000, true},
		{~0ull - 0xfff, 0x2000, false},         // the page before the BAR
		{0ull - (bar4 - 0x100000), 0x1000, false}, // the first MiB of memory
		{0x800, 0x1000, false}, {0, 0, false}, {1ull << 52, 0x1000, false}, {0, ~0ull, false}};
	for (auto &x : t) {
		blobs = false; plug();
		uint32_t w[] = {(uint32_t)bar4 | 0xc, (uint32_t)(bar4 >> 32)};
		memcpy(pci.cfg + 0x20, w, 8);
		pci.cfg[4] |= 2;                    // memory space on
		pci.cfg[0xa1] = 0xc0;               // after the last of plug()'s
		cap(pci, 0xc0, 0, CAP_SHM, (uint32_t)x.off, (uint32_t)x.len, (uint32_t)(x.off >> 32));
		uint32_t hi = (uint32_t)(x.len >> 32);
		memcpy(pci.cfg + 0xc0 + 20, &hi, 4);
		pci.cfg[0xc4] = 4; pci.cfg[0xc5] = SHM_HOST_VISIBLE;
		FBHW h;
		CHECK(beginServed(h), "start");
		uint64_t base = 0, len = 0;
		virtioHostVisible(&h, &base, &len);
		CHECK(x.good ? base == bar4 + x.off && len == x.len : !len, "region 0x%llx+0x%llx taken as 0x%llx+0x%llx",
		      (unsigned long long)x.off, (unsigned long long)x.len, (unsigned long long)base, (unsigned long long)len);
		end(h);
	}
}

// case 7: 3D work the host never finishes fills three quarters of the queue; the picture still goes out
static void unfinishedWork()
{
	blobs = false; plug();
	FBHW h;
	CHECK(beginServed(h) && virtioStart(&h), "start");
	answers = false;                        // (what is posted now stays on the queue)
	IOLockLock(dev->lock);
	vgReap(dev);
	uint16_t free0 = dev->numFree;
	uint32_t n = dev->qsize / 4 * 3, posted = 0;
	for (uint32_t i = 0; i < n; i++) {
		VReq *r = vgReqGet(dev);
		if (!r) break;
		*(Hdr *)r->va = vgHdr(0x0207);
		r->reqLen = r->respLen = sizeof(Hdr); r->kind = K_FENCE;
		if (!vgPost(dev, r)) { vgReqPut(dev, r); break; }
		posted++;
	}
	IOLockUnlock(dev->lock);
	CHECK(posted == n && free0 - dev->numFree == (int)n, "%u of %u submissions queued on %d descriptors", posted, n, free0 - dev->numFree);
	uint64_t t = kit::now;
	((uint32_t *)headOf(&h)->fbva)[5] ^= 1;
	bool sent = false;
	CHECK(virtioRefresh(&h, &sent) && sent && secs(t) < 1, "the picture waits %.0f s for 3D", secs(t));
	end(h);
}

// cases 1 and 8: a start that failed is undone by free alone; the device must be off before its memory goes
static void failedStart()
{
	blobs = false; plug();
	FBHW h;
	CHECK(beginServed(h) && virtioStart(&h), "start");
	watchFree = true;
	virtioFree(&h);
	dev = nullptr;
	CHECK(bar[C_STATUS] == 0, "the device was not reset");
}

// case 7: the host is quiet for a minute and then goes on
static void silent(bool b)
{
	blobs = b; plug();
	FBHW h;
	CHECK(beginServed(h) && virtioStart(&h), "start");
	kit::pass(20000000);
	answers = false;
	unsigned l = kit::lines;
	uint64_t worst = 0;
	for (int i = 0; i < 1800; i++) {
		uint64_t t = kit::now;
		((uint32_t *)headOf(&h)->fbva)[i % 1000] = i;
		virtioRefresh(&h, nullptr);
		if (kit::now - t > worst) worst = kit::now - t;
		kit::pass(33000000);
	}
	CHECK(worst < 2500000000ull, "a refresh took %.1f s", (double)worst / 1e9);
	CHECK(kit::lines - l < 10, "%u log lines in a minute", kit::lines - l);
	uint64_t t = kit::now;
	CHECK(!virtioSetMode(&h, 1), "mode set without an answer");
	CHECK(secs(t) < 3, "the mode set held the screen's lock for %.1f s", secs(t));
	t = kit::now;
	virtioSetMode(&h, 1);
	CHECK(secs(t) < 1, "the next one held it for %.1f s", secs(t));
	CHECK(!b || headOf(&h)->blobRes, "no answer was taken for a refusal of blobs");
	answers = true;
	for (int i = 0; i < 5; i++) { virtioRefresh(&h, nullptr); kit::pass(33000000); }
	CHECK(virtioSetMode(&h, 1), "the host is back, the mode set is not");
	uint32_t before = served;
	((uint32_t *)headOf(&h)->fbva)[3] ^= 1;
	virtioRefresh(&h, nullptr);
	kit::pass(33000000);
	CHECK(served > before, "the host is back, the picture is not");
	end(h);
}

// one command is never answered, everything else is: the picture goes on
static void lostOne()
{
	blobs = false; plug();
	FBHW h;
	CHECK(beginServed(h) && virtioStart(&h), "start");
	kit::pass(1000000);
	VGPU *g = (VGPU *)h.virt;
	Hdr rq = vgHdr(CTX_CREATE);
	loseType = CTX_CREATE;
	CHECK(!vgCommand(g, &rq, sizeof rq, sizeof rq, OK_NODATA, "lost"), "answered");
	uint32_t before = served;
	for (int i = 0; i < 60; i++) { ((uint32_t *)headOf(&h)->fbva)[i] ^= 1; virtioRefresh(&h, nullptr); kit::pass(16000000); }
	CHECK(served > before + 40, "%u commands in a second", served - before);
	loseType = 0;
	end(h);
}

// case 1: an output goes while the host has not yet answered its flip
static void flipOutlivesOutput()
{
	blobs = true; scanouts = 2; plug();
	FBHW h, h2 = {};
	kit::args["anapipeflip"] = 1;
	CHECK(beginServed(h) && virtioStart(&h) && virtioAttachHead(&h2, &h, 1) && virtioStart(&h2), "start");
	VPipeFrame f = {};
	f.w = headOf(&h2)->modeW; f.h = headOf(&h2)->modeH; f.stride = f.w * 4;
	CHECK(virtioPipeShow(&h2, &f) == kIOReturnSuccess, "first flip");   // (waited for)
	kit::pass(1000000);
	answers = false;
	CHECK(virtioPipeShow(&h2, &f) == kIOReturnSuccess, "second flip");
	virtioStop(&h2);
	virtioFree(&h2);
	answers = true;
	flipsDone = 0;
	kit::pass(1000000);
	virtioRefresh(&h, nullptr);
	((uint32_t *)headOf(&h)->fbva)[3] ^= 1;
	virtioRefresh(&h, nullptr);             // the late answer is read here
	CHECK(flipsDone == 1, "the flip's surface stays wired (%llu)", (unsigned long long)flipsDone);
	end(h);
	scanouts = 1; kit::args.erase("anapipeflip");
}

// a window of QEMU's: its size and rate as QEMU writes them (vendor RHT, one timing)
static void window(EB &e, int w, int h, int hz)
{
	const int hb = w * 35 / 100, vb = h * 35 / 1000;
	ebBase(&e, 0); e.b[8] = 0x49; e.b[9] = 0x14; e.b[10] = 0x34; e.b[11] = 0x12;
	ebBaseDtd(&e, (int)((int64_t)(w + hb) * (h + vb) * hz / 1000), w, w / 4, w * 3 / 100, hb, h, h * 5 / 1000, h * 5 / 1000, vb, 0x18);
	ebStd(&e, 0, 1280, 0, 60); ebStd(&e, 1, 1024, 1, 60); ebDone(&e);
}
static bool offers(const FBHW &h, uint32_t w, uint32_t hh, uint32_t hz)
{
	for (uint32_t i = 0; i < h.modeCount; i++) if (h.modes[i].srcW == w && h.modes[i].srcH == hh && (h.modes[i].refreshMilliHz() + 500) / 1000 == hz) return true;
	return false;
}

// the rates are the monitor's; 75 Hz from a QEMU whose window said nothing is nobody's and not offered
static void rates()
{
	const struct { int hz; bool other; uint32_t first; } t[] = {{75, false, 60}, {144, false, 144}, {60, false, 60}, {75, true, 75}, {30, false, 30}, {24, false, 24}};
	for (auto &x : t) {
		blobs = false; plug(); window(monitor[0], 1920, 1080, x.hz);
		if (x.other) { monitor[0].b[9] = 0x15; ebSum(monitor[0].b); }
		FBHW h;
		CHECK(beginServed(h) && virtioStart(&h), "start");
		CHECK(h.curMode < h.modeCount, "no active mode");
		if (h.curMode < h.modeCount) {
			const uint32_t rate = h.modes[h.curMode].refreshMilliHz();
			CHECK((rate + 500) / 1000 == x.first, "%d Hz, got %u mHz active", x.hz, rate);
			FBRefreshPace pace = {};
			pace.rate(rate);
			const uint32_t period = 1000 + pace.sleepUS(true, 1000);
			CHECK(rate && period == 1000000000u / rate, "%d Hz, %u mHz active, period %u us", x.hz, rate, period);
		}
		CHECK((h.modes[0].refreshMilliHz() + 500) / 1000 == x.first && h.native.preferred, "%d Hz said: %u mHz first", x.hz, h.modes[0].refreshMilliHz());
		{ AnMode m[1]; AnEdidInfo i; CHECK(edidValid(h.edid) && anEdidModes(h.edid, h.edidLen, m, 1, &i) == 1 && (anMilliHz(&m[0].t) + 500) / 1000 == x.first, "%d Hz: the EDID macOS reads says %u (valid %d)", x.hz, anMilliHz(&m[0].t), edidValid(h.edid)); }
		CHECK(offers(h, 1920, 1080, 60) && offers(h, 1920, 1080, (uint32_t)x.hz) == (x.first == (uint32_t)x.hz) && offers(h, 1280, 800, 60), "60 and %d", x.hz);
		for (uint32_t i = 0; i < h.modeCount; i++) for (uint32_t k = 0; k < i; k++)
			CHECK(h.modes[i].srcW != h.modes[k].srcW || h.modes[i].srcH != h.modes[k].srcH || h.modes[i].refreshMilliHz() != h.modes[k].refreshMilliHz(), "twice");
		end(h);
	}
	monitor[0].blocks = 0;
}

// a monitor pulled, put back, another one put in; the only screen never goes
static void monitors()
{
	blobs = false; scanouts = 2; shown[0] = true; shown[1] = false; plug();
	window(monitor[0], 1280, 800, 60); window(monitor[1], 1280, 800, 60);
	FBHW h, h2 = {};
	CHECK(beginServed(h) && virtioStart(&h) && virtioAttachHead(&h2, &h, 1) && virtioStart(&h2), "start");
	CHECK(!virtioNoMonitor(&h) && virtioNoMonitor(&h2), "at the start");
	const auto host = [&](bool a, bool b) { shown[0] = a; shown[1] = b; reg32(DEVCFG) = 1; kit::pass(300000000); };
	const auto look = [&](FBHW &x) { virtioPlugLook(&h); return virtioPlugLook(&x) ? virtioReplug(&x) : -1; };
	CHECK(look(h) == -1 && look(h2) == -1, "nothing happened");
	host(true, true);
	CHECK(look(h2) == kVPlugIn && !virtioNoMonitor(&h2) && look(h) == kVPlugSame, "put in");
	CHECK(reg32(DEVCFG) == 0 && look(h) == -1 && look(h2) == -1, "said once");
	CHECK(offers(h2, 1024, 768, 60) && virtioSetMode(&h2, 1), "a mode");
	const uint32_t w = headOf(&h2)->modeW;
	host(true, false);
	CHECK(look(h2) == kVPlugOut && virtioNoMonitor(&h2) && !virtioNoMonitor(&h), "pulled");
	host(true, true);
	CHECK(look(h2) == kVPlugIn && h2.modes[h2.curMode].srcW == w, "back, the mode is still the one that runs");
	// the window resized: not another monitor
	window(monitor[1], 1600, 900, 60); host(true, true);
	CHECK(look(h2) == kVPlugSame && !offers(h2, 1600, 900, 60), "resized");
	// another one in between two looks, larger than the first
	window(monitor[1], 2560, 1440, 100); monitor[1].b[11] = 0x77; ebSum(monitor[1].b); host(true, true);
	CHECK(look(h2) == kVPlugIn && h2.modes[0].srcW == 2560 && offers(h2, 2560, 1440, 100) && offers(h2, 2560, 1440, 60), "another one");
	CHECK(virtioSetMode(&h2, 0) && headOf(&h2)->modeW == 2560, "its first mode");
	// output 0 goes while the other one is there, and comes back when that one goes too
	host(false, true);
	CHECK(look(h) == kVPlugOut && virtioNoMonitor(&h), "the first one pulled");
	host(false, false);
	CHECK(look(h) == kVPlugIn && !virtioNoMonitor(&h), "the last screen stays");
	host(true, true); look(h); look(h2);
	// pulled while asleep
	virtioSleep(&h2); virtioSleep(&h); powerUp(); shown[1] = false;
	CHECK(virtioWake(&h) && virtioWake(&h2), "wake");
	kit::pass(300000000);
	CHECK(look(h2) == kVPlugOut, "pulled while asleep");
	// a host that says nothing to the question: later, and nobody waits for long
	shown[1] = true; reg32(DEVCFG) = 1; loseType = GET_DISPLAY_INFO; kit::pass(300000000); look(h2); loseType = 0;
	for (int i = 0; i < 40 && virtioNoMonitor(&h2); i++) { kit::pass(300000000); virtioRefresh(&h, nullptr); look(h2); }
	CHECK(!virtioNoMonitor(&h2), "asked again");
	virtioStop(&h2); virtioFree(&h2); end(h);
	scanouts = 1; shown[0] = true; shown[1] = false; monitor[0].blocks = monitor[1].blocks = 0;
}

// a mode the host refuses: the old picture stays, and nothing is left behind on the host however often it is tried
static void refusedMode(bool b)
{
	blobs = b; plug();
	FBHW h;
	CHECK(beginServed(h) && virtioStart(&h) && virtioSetMode(&h, 2), "start");
	VHead *v = headOf(&h);
	uint32_t *px = (uint32_t *)v->fbva;
	const uint32_t res = v->res, w = v->modeW, stride = h.stride;
	const int kept = resources;
	px[5] = 0x123456;
	const auto same = [&](const char *what) {
		kit::pass(100000000); virtioRefresh(&h, nullptr);
		CHECK(h.curMode == 2 && v->modeW == w && h.stride == stride, "%s: the mode", what);
		CHECK(px[5] == 0x123456, "%s: the picture is gone", what);
		CHECK(v->res == res && !!v->blobRes == b, "%s: the resource is another", what);
		CHECK(resources == kept, "%s: %d resources too many on the host", what, resources - kept);
	};
	refuseBlob = true; maxWidth = 1;
	for (int i = 0; i < 20; i++) CHECK(!virtioSetMode(&h, 1), "refused");
	same("no memory");
	maxWidth = 0; refuseType = RES_ATTACH;
	for (int i = 0; i < 20; i++) CHECK(!virtioSetMode(&h, 1), "refused");
	same("no backing");
	refuseType = SET_SCANOUT;
	for (int i = 0; i < 20; i++) CHECK(!virtioSetMode(&h, 1), "refused");
	same("no scanout");
	refuseType = 0;
	CHECK(virtioSetMode(&h, 1) && h.curMode == 1 && !px[5] && !v->blobRes && v->res != res, "taken again");
	CHECK(resources == kept, "the old resource stays");
	end(h);
	// another monitor without the running size, whose best mode the host refuses: one it takes, not a wrong name for the old one
	blobs = false; scanouts = 2; shown[0] = shown[1] = true; plug();
	window(monitor[0], 1280, 800, 60); window(monitor[1], 1720, 720, 60);
	FBHW h2 = {};
	CHECK(beginServed(h) && virtioStart(&h) && virtioAttachHead(&h2, &h, 1) && virtioStart(&h2), "two");
	window(monitor[1], 2560, 1440, 60); monitor[1].b[11] = 0x77; ebSum(monitor[1].b);
	maxWidth = 2000; reg32(DEVCFG) = 1; kit::pass(300000000);
	virtioPlugLook(&h);
	CHECK(virtioPlugLook(&h2) && virtioReplug(&h2) == kVPlugIn, "another monitor");
	CHECK(h2.modes[h2.curMode].srcW == headOf(&h2)->modeW && headOf(&h2)->modeW < 2000, "said %u, shown %u", h2.modes[h2.curMode].srcW, headOf(&h2)->modeW);
	virtioStop(&h2); virtioFree(&h2); end(h);
	scanouts = 1; shown[0] = true; shown[1] = false; monitor[0].blocks = monitor[1].blocks = 0;
}

// ---- what is on the host's screen, not what the driver thinks is there
static uint32_t dot(uint32_t x, uint32_t y, uint32_t seed) { return 1 + ((x * 7 + y * 131 + seed * 7919) & 0xffffff); }
static void draw(FBHW &h, uint32_t seed)
{
	VHead *v = headOf(&h);
	for (uint32_t y = 0; y < v->modeH; y++) for (uint32_t x = 0; x < v->modeW; x++) *(uint32_t *)(v->fbva + (size_t)y * v->stride + x * 4) = dot(x, y, seed);
}
static void looksRight(FBHW &h, uint32_t seed, const char *what)
{
	VHead *v = headOf(&h);
	const Screen s = screen[v->index];
	if (!s.id) { CHECK(false, "%s: output %u: the screen is EMPTY", what, v->index); return; }
	CHECK(s.id == v->res && s.w == v->modeW && s.h == v->modeH && s.stride == v->stride, "%s: output %u: the host shows %ux%u (row %u) of resource %u, the driver has %ux%u (row %u) of %u",
	      what, v->index, s.w, s.h, s.stride, s.id, v->modeW, v->modeH, v->stride, v->res);
	if (!kept.count(s.id)) return;
	uint32_t wrong = 0, black = 0;
	Kept &k = kept[s.id];
	for (uint32_t y = 0; y < s.h && y < v->modeH; y++) for (uint32_t x = 0; x < s.w && x < v->modeW; x++) {
		const uint32_t p = k.blob ? *(uint32_t *)(k.back + (size_t)y * s.stride + x * 4) : k.px[(size_t)y * k.w + x];
		wrong += p != dot(x, y, seed); black += !p;
	}
	CHECK(!wrong, "%s: output %u: %u pixels wrong, %u of them black", what, v->index, wrong, black);
}
static void run(std::initializer_list<FBHW *> all, int seconds)
{
	for (int i = 0; i < seconds * 10; i++) { for (FBHW *h : all) virtioRefresh(h, nullptr); kit::pass(100000000); }
}
static void bothUp(FBHW &h, FBHW &h2, bool b)
{
	blobs = b; scanouts = 2; shown[0] = shown[1] = true; plug();
	h2 = FBHW{};
	CHECK(beginServed(h) && virtioStart(&h) && virtioAttachHead(&h2, &h, 1) && virtioStart(&h2), "start");
	CHECK(virtioSetMode(&h, 2) && virtioSetMode(&h2, 2), "mode set");
}
static void bothDown(FBHW &h, FBHW &h2)
{
	virtioStop(&h2); virtioFree(&h2); end(h);
	scanouts = 1; shown[0] = true; shown[1] = false; blobs = false;
}

// a mode that is taken starts black, all of it, in our memory and on the host's screen from its first picture on; a wake keeps the picture
static void cleared(bool b)
{
	blobs = b; plug();
	FBHW h;
	CHECK(beginServed(h) && virtioStart(&h), "start");
	VHead *v = headOf(&h);
	const auto black = [&](const char *what) {
		kit::pass(100000000);                   // (no refresh: it would send what is wrong once more)
		const Screen s = screen[0];
		CHECK(s.id == v->res && s.w == v->modeW && s.h == v->modeH, "%s: %ux%u on the screen", what, s.w, s.h);
		uint32_t mem = 0, host = 0;
		for (size_t i = 0; i < (size_t)v->stride * v->modeH / 4; i++) mem += ((uint32_t *)v->fbva)[i] != 0;
		if (!b) for (uint32_t p : kept[s.id].px) host += p != 0;
		uint32_t sent = 0;                     // (the one thread here lets the host read only after the clearing: what the driver sent)
		for (size_t i = 0; v->shadow && i < (size_t)v->stride * v->modeH / 4; i++) sent += ((uint32_t *)v->shadow)[i] != 0;
		CHECK(!mem && !host && !sent, "%s: old pixels: %u in memory, %u on the host, %u sent", what, mem, host, sent);
	};
	black("start");
	for (uint32_t i : {2u, 0u, 1u, 0u}) {
		memset(v->fbva, 0x5a, v->fbLen); virtioRefresh(&h, nullptr);
		CHECK(virtioSetMode(&h, i), "mode %u", i);
		black(i ? "smaller" : "larger");
	}
	draw(h, 1); run({&h}, 1); looksRight(h, 1, "before the sleep");
	virtioSleep(&h); powerUp();
	CHECK(virtioWake(&h), "wake");
	run({&h}, 1); looksRight(h, 1, "after the wake");
	end(h);
	blobs = false;
}

// The host takes a mode change, but only after the driver has given up and gone back to the old one. The old picture has to come back:
// at the old size, on this screen and the one beside it, however many changes in a row went that way, and nothing stays on the host.
enum How { TWO_D, BLOB, FALLBACK };    // FALLBACK: a 3D device that has scanned the blob out so far refuses it at the new size
static void lateMode(How how, uint32_t step, int times, bool both, bool apart)
{
	char what[96];
	snprintf(what, sizeof what, "%s, step 0x%x late %d times%s%s", how == TWO_D ? "2D" : how == BLOB ? "blob" : "blob refused, then 2D", step, times, both ? " on both" : "", apart ? ", one after the other" : "");
	FBHW h, h2;
	bothUp(h, h2, how != TWO_D);
	draw(h, 1); draw(h2, 2); run({&h, &h2}, 1);
	looksRight(h, 1, "before"); looksRight(h2, 2, "before");
	const int had = resources;
	const uint32_t res = headOf(&h)->res;
	if (how == FALLBACK) blobOnly = headOf(&h)->modeW;
	emptied = 0; lateType = step; lateNs = 3000000000ull; lateTimes = times * (both ? 2 : 1);
	for (int i = 0; i < times; i++) for (FBHW *x : {&h, &h2}) {
		if (x == &h2 && !both) continue;
		if (apart) {                            // (else the host still has the last one to do)
			run({&h, &h2}, 8);
			CHECK(i + (x == &h2) == 0 || !lateTimes, "%s: the last one was never carried out", what);
			lateTimes = 1;                  // (the old scanout put back is of the same type: count anew)
		}
		const uint64_t t = kit::now;
		CHECK(!virtioSetMode(x, i & 1 ? 3 : 1), "%s: taken", what);
		CHECK(secs(t) < 3, "%s: it held the screen's lock for %.1f s", what, secs(t));
		CHECK(x->curMode == 2 && headOf(x)->res == (x == &h ? res : headOf(&h2)->res), "%s: the driver's mode", what);
	}
	run({&h, &h2}, 4 * times * 2 + 2);
	CHECK(!lateTimes || !apart, "%s: %d were never carried out", what, lateTimes);
	lateTimes = 0;                          // (not apart: the later ones got no further than their first step)
	looksRight(h, 1, what); looksRight(h2, 2, what);
	CHECK(!emptied, "%s: a screen was empty %d times", what, emptied);
	CHECK(resources == had, "%s: %d resources too many on the host", what, resources - had);
	draw(h, 3); draw(h2, 4); run({&h, &h2}, 1);
	looksRight(h, 3, "drawn again"); looksRight(h2, 4, "drawn again");
	for (FBHW *x : {&h, &h2}) CHECK(virtioSetMode(x, 1), "%s: the next change", what);
	draw(h, 5); draw(h2, 6); run({&h, &h2}, 1);
	looksRight(h, 5, "the next change"); looksRight(h2, 6, "the next change");
	CHECK(resources == had && !emptied, "%s: %d resources too many, empty %d times", what, resources - had, emptied);
	bothDown(h, h2);
}

// 3D: a program's or the display pipe's own buffer is on the screen (a flip). A mode change taken late must not leave the screen without
// it, and a flip taken late must not hide the desktop.
static void lateFlip(bool b)
{
	kit::args["anapipeflip"] = 1;
	FBHW h, h2;
	bothUp(h, h2, true);
	refuseBlob = !b;
	if (!b) CHECK(virtioSetMode(&h, 1) && virtioSetMode(&h, 2) && !headOf(&h)->blobRes, "2D from now on");
	draw(h, 1); draw(h2, 2); run({&h, &h2}, 1);
	const int had = resources;
	VPipeFrame f = {};
	f.w = headOf(&h)->modeW; f.h = headOf(&h)->modeH; f.stride = f.w * 4;
	CHECK(virtioPipeShow(&h, &f) == kIOReturnSuccess, "flip");
	kit::pass(1000000);
	CHECK(screen[0].id == 77, "the flip is not on the screen");
	emptied = 0; lateType = b ? SET_SCANOUT_BLOB : SET_SCANOUT; lateNs = 3000000000ull; lateTimes = 1;
	CHECK(!virtioSetMode(&h, 1), "taken");
	run({&h, &h2}, 6);
	CHECK(screen[0].id == 77 && screen[0].w == f.w && screen[0].h == f.h && !emptied, "blob %d: not the flip but %ux%u of resource %u, empty %d times", b, screen[0].w, screen[0].h, screen[0].id, emptied);
	virtioPipeRelease(&h);
	run({&h, &h2}, 1);
	looksRight(h, 1, "after the flip"); looksRight(h2, 2, "beside the flip");
	CHECK(resources == had, "%d resources too many on the host", resources - had);
	CHECK(virtioSetMode(&h, 1) && virtioSetMode(&h, 2), "a change and back");      // (each flip setting is new again after it)
	draw(h, 3);
	lateType = SET_SCANOUT_BLOB; lateTimes = 1;
	CHECK(virtioPipeShow(&h, &f) != kIOReturnSuccess, "a flip without an answer was taken for shown");
	run({&h, &h2}, 6);
	CHECK(!lateTimes, "the flip was never carried out");
	looksRight(h, 3, "after a flip taken late");
	bothDown(h, h2);
	kit::args.erase("anapipeflip");
}

// the queue has no room when the old picture has to be put back: it is done as soon as there is some
static void lateFull(bool b)
{
	FBHW h, h2;
	bothUp(h, h2, b);
	draw(h, 1); draw(h2, 2); run({&h, &h2}, 1);
	const int had = resources;
	loseType = CTX_CREATE;                  // (these are never answered and keep their descriptors)
	Hdr rq = vgHdr(CTX_CREATE);
	while (dev->numFree > 3) CHECK(submit(dev, &rq, sizeof rq), "%u free", dev->numFree);
	emptied = 0; lateType = b ? SET_SCANOUT_BLOB : SET_SCANOUT; lateNs = 3000000000ull; lateTimes = 1;
	CHECK(!virtioSetMode(&h, 1), "taken");
	const uint64_t t = kit::now;
	CHECK(!virtioSetMode(&h, 1) && secs(t) < 1, "the next one waited %.1f s", secs(t));
	run({&h, &h2}, 8);
	looksRight(h, 1, "queue full"); looksRight(h2, 2, "queue full");
	CHECK(resources == had && !emptied, "%d resources too many, empty %d times", resources - had, emptied);
	CHECK(virtioSetMode(&h, 1), "the next change");
	draw(h, 3); run({&h, &h2}, 2);
	looksRight(h, 3, "queue full, the next change");
	loseType = 0;
	bothDown(h, h2);
}

// the host never answers again: nobody waits for long, the picture in our memory stays, the log stays short
static void hostGone(bool b, bool away)
{
	FBHW h, h2;
	bothUp(h, h2, b);
	draw(h, 1); draw(h2, 2); run({&h, &h2}, 1);
	const uint32_t bytes = headOf(&h)->stride * headOf(&h)->modeH;
	std::vector<uint8_t> was(headOf(&h)->fbva, headOf(&h)->fbva + bytes);
	const unsigned l = kit::lines;
	if (away) vanish(); else answers = false;
	double worst = 0;
	for (int i = 0; i < 1000; i++) {
		const uint64_t t = kit::now;
		CHECK(!virtioSetMode(i & 1 ? &h2 : &h, 1), "taken");
		if (i && secs(t) > worst) worst = secs(t);
		virtioRefresh(&h, nullptr);
	}
	CHECK(worst < 3, "a change held the screen's lock for %.1f s", worst);
	CHECK(h.curMode == 2 && h2.curMode == 2 && !memcmp(headOf(&h)->fbva, was.data(), bytes), "the old mode or picture is gone");
	CHECK(kit::lines - l < 20, "%u log lines", kit::lines - l);
	bothDown(h, h2);
}

static void late()
{
	for (int apart = 0; apart < 2; apart++) for (int times = 1; times <= 3; times++) for (int both = 0; both < 2; both++) {
		alarm(60);                          // (each round its own time: all twelve together nearly filled main's on a loaded machine)
		for (uint32_t step : {RES_CREATE_2D, RES_ATTACH, SET_SCANOUT}) { lateMode(TWO_D, step, times, both, apart); lateMode(FALLBACK, step, times, both, apart); }
		lateMode(BLOB, SET_SCANOUT_BLOB, times, both, apart);
	}
}

// nothing goes to a device that sleeps or was stopped, and nobody waits for it
static void asleep()
{
	blobs = false; plug();
	FBHW h;
	CHECK(beginServed(h) && virtioStart(&h), "start");
	kit::pass(1000000);
	virtioSleep(&h);
	VGPU *g = (VGPU *)h.virt;
	uint16_t a = g->availIdx;
	uint64_t t = kit::now;
	Hdr rq = vgHdr(GET_DISPLAY_INFO);
	CHECK(!vgCommand(g, &rq, sizeof rq, sizeof rq, OK_NODATA, "test"), "answered");
	CHECK(g->availIdx == a && secs(t) < 0.1, "queued while asleep, %.1f s", secs(t));
	powerUp();
	CHECK(virtioWake(&h), "wake");
	lost = 0;
	virtioStop(&h);
	CHECK(lost == 1, "the surfaces' pages stay wired");
	t = kit::now;
	CHECK(!vgCommand(g, &rq, sizeof rq, sizeof rq, OK_NODATA, "test") && secs(t) < 0.1, "after stop: %.1f s", secs(t));
	CHECK(!virtioWake(&h), "a stopped device was set up again");
	virtioStop(&h);                         // twice
	virtioFree(&h);
	dev = nullptr;
}

// Sleep with a device that keeps its state (virtio_park.h): a 3D submission of a program that goes on meanwhile is neither
// refused nor lost, it goes out after the wake. If the state is lost after all, it fails, and doesn't wait for good.
static FBHW *sleeper;
static uint64_t wakeAt;
static int woke;
static bool submit(VGPU *g)
{
	IOLockLock(g->lock);
	VReq *r = vgReqGet(g);
	Hdr *s = (Hdr *)r->va;                  // (what is submitted does not matter here)
	*s = vgHdr(SUBMIT_3D, 1);
	r->reqLen = sizeof *s; r->respLen = sizeof(Hdr); r->kind = K_FENCE;
	bool ok = vgPost(g, r);
	if (!ok) vgReqPut(g, r);
	IOLockUnlock(g->lock);
	return ok;
}
static void keeps(bool keeps)
{
	blobs = false; plug();
	pci.cfg[0xa1] = 0xc0; pci.cfg[0xc0] = 1; pci.cfg[0xc4] = PARK_NO_SOFT_RESET;
	FBHW h;
	CHECK(beginServed(h) && virtioStart(&h), "start");
	VGPU *g = (VGPU *)h.virt;
	CHECK(g->pmcsr == 0xc4, "power register at 0x%x", g->pmcsr);
	kit::pass(1000000);
	// on its way to rest (another thread, while virtioSleep waits for a refresh): still sent
	g->asleep = g->parking = true;
	fencesDone = 0;
	CHECK(submit(g), "refused on the way to rest");
	kit::pass(1000000);
	g->asleep = g->parking = false;
	// (the test's device has one set of queue registers: the first queue's)
	g->cqOK = false;
	reg<uint64_t>(C_QDESC, g->qpa);
	lost = 0;
	virtioSleep(&h);
	CHECK(g->parked && (pci.cfg[0xc4] & 3) == PARK_D3HOT && fencesDone == 1, "not at rest, %d done", fencesDone);
	if (!keeps) powerUp();
	sleeper = &h; wakeAt = kit::now + 50000000; woke = 0;
	kit::idle = [] {
		if (!woke && kit::now >= wakeAt) { woke = 1; woke = virtioWake(sleeper) ? 2 : 3; }
		serve();
	};
	bool sent = submit(g);
	kit::pass(1000000);
	IOLockLock(g->lock); vgReap(g); IOLockUnlock(g->lock);
	CHECK(woke == 2 && !g->asleep && !g->parked && !g->mapsHeld, "woke %d", woke);
	CHECK(sent == keeps && fencesDone == (keeps ? 2 : 1), "keeps %d: sent %d, %d done", keeps, sent, fencesDone);
	CHECK(lost == !keeps, "state lost %d times", lost);
	bool pic = false;
	((uint32_t *)headOf(&h)->fbva)[5] ^= 1;
	CHECK(virtioRefresh(&h, &pic) && pic, "no picture after the wake");
	end(h);
}

// case 3: the device answers only some seconds after the wake (all ones or all zeros until then): the picture comes back by itself
static void lateAfterWake()
{
	for (int zeros = 0; zeros < 2; zeros++) {
		blobs = false; plug();
		FBHW h;
		CHECK(beginServed(h) && virtioStart(&h), "start");
		virtioSleep(&h);
		if (zeros) memset(bar, 0, BAR); else vanish();
		CHECK(!virtioWake(&h), "woke without a device");
		unsigned l = kit::lines;
		for (int i = 0; i < 180; i++) { virtioRefresh(&h, nullptr); kit::pass(16000000); }
		CHECK(((VGPU *)h.virt)->asleep, "back without a device");
		mprotect(bar, BAR, PROT_READ | PROT_WRITE); gone = false;
		powerUp();
		for (int i = 0; i < 90; i++) { virtioRefresh(&h, nullptr); kit::pass(16000000); }
		bool sent = false;
		((uint32_t *)headOf(&h)->fbva)[5] ^= 1;
		CHECK(!((VGPU *)h.virt)->asleep && virtioRefresh(&h, &sent) && sent, "zeros %d: no picture after the device came back", zeros);
		CHECK(kit::lines - l < 6, "%u log lines", kit::lines - l);
		// asleep again during the tries: none of them wakes the device
		virtioSleep(&h);
		memset(bar, 0, BAR);
		CHECK(!virtioWake(&h), "woke without a device");
		virtioSleep(&h);
		powerUp();
		for (int i = 0; i < 90; i++) { virtioRefresh(&h, nullptr); kit::pass(16000000); }
		CHECK(((VGPU *)h.virt)->asleep, "woken in the middle of a sleep");
		end(h);
	}
}

// The device loses its power while the machine runs and comes back empty after `away` seconds: no addresses, or with them. The picture
// comes back by itself, on every output, however long it took, and nobody waits for the device meanwhile.
static void lostAwake(int away, bool addresses, uint8_t unmapped = 0xff)
{
	blobs = false; scanouts = 2; plug();
	const uint32_t id = 0x10501af4, at = 0x81100004;
	memcpy(pci.cfg, &id, 4); memcpy(pci.cfg + 0x10, &at, 4); pci.cfg[4] = 6;
	FBHW h, h2 = FBHW{};
	CHECK(beginServed(h) && virtioStart(&h) && virtioAttachHead(&h2, &h, 1) && virtioStart(&h2), "start");
	auto look = [&](int n) { uint64_t worst = 0; for (int i = 0; i < n; i++) { uint64_t t = kit::now; ((uint32_t *)headOf(&h)->fbva)[5]++; ((uint32_t *)headOf(&h2)->fbva)[5]++; virtioRefresh(&h, nullptr); virtioRefresh(&h2, nullptr); if (kit::now - t > worst) worst = kit::now - t; kit::pass(16000000); } return (double)worst / 1e9; };
	look(100);
	const unsigned l = kit::lines;
	const int lost0 = lost;
	IOPCIDevice was = pci;
	vanish(); memset(pci.cfg, 0xff, sizeof pci.cfg);
	const double worst = look(away * 60);
	CHECK(worst < 2.5, "a refresh took %.1f s", worst);
	CHECK(dev->asleep, "still thought to be there");
	memcpy(pci.cfg, was.cfg, sizeof pci.cfg);
	if (addresses) { mprotect(bar, BAR, PROT_READ | PROT_WRITE); gone = false; powerUp(); }
	else { vanish(unmapped); memset(pci.cfg + 0x10, 0, 24); pci.cfg[4] = 0; }
	for (int i = 0; i < 600; i++) {
		look(1);
		uint32_t b; memcpy(&b, pci.cfg + 0x10, 4);
		if (gone && b == at && (pci.cfg[4] & 2)) { mprotect(bar, BAR, PROT_READ | PROT_WRITE); gone = false; powerUp(); }
	}
	for (FBHW *x : {&h, &h2}) {
		bool sent = false;
		((uint32_t *)headOf(x)->fbva)[5]++;
		CHECK(!dev->asleep && virtioRefresh(x, &sent) && sent && !headOf(x)->wakes, "away %d s, addresses %d, unmapped reads %02x, output %u: no picture after the device came back", away, addresses, unmapped, headOf(x)->index);
		kit::pass(16000000);
	}
	CHECK(pci.master, "bus mastering is off");
	CHECK(lost == lost0 + 1 || away > 1, "the programs' 3D contexts were not given up");
	CHECK(kit::lines - l < 16, "%u log lines", kit::lines - l);
	// lost and then asleep: only the wake brings it back
	vanish(); look(70);
	virtioSleep(&h); virtioSleep(&h2);
	mprotect(bar, BAR, PROT_READ | PROT_WRITE); gone = false; powerUp();
	look(400);
	CHECK(dev->asleep, "woken in the middle of a sleep");
	CHECK(virtioWake(&h) && virtioWake(&h2), "wake");
	virtioStop(&h2); virtioFree(&h2);
	end(h);
	scanouts = 1;
}

// case 8: every allocation fails once, then from there on all of them
static void noMemory()
{
	auto run = [](FBHW &h) {
		if (beginServed(h) && virtioStart(&h)) {
			virtioRefresh(&h, nullptr);
			virtioSetMode(&h, 1);
			virtioSleep(&h);
			powerUp();
			virtioWake(&h);
			((uint32_t *)headOf(&h)->fbva)[3] ^= 1;
			virtioRefresh(&h, nullptr);
		}
		end(h);
	};
	FBHW h;
	blobs = false; plug();
	kit::allocs = 0;
	run(h);
	int n = kit::allocs, live0 = kit::live;
	CHECK(n > 10, "%d allocations", n);
	for (int forever = 0; forever < 2; forever++)
		for (int i = 1; i <= n; i++) {
			plug();
			uint64_t t = kit::now;
			kit::failAt = i;
			kit::keep = forever;
			run(h);
			kit::failAt = 0;
			kit::keep = false;
			CHECK(secs(t) < 30, "allocation %d of %d: %.0f s", i, n, secs(t));
			CHECK(kit::live == live0, "allocation %d of %d: %d left over", i, n, kit::live - live0);
		}
	// none at all while it runs
	plug();
	CHECK(beginServed(h) && virtioStart(&h), "start");
	answers = false;
	kit::failAt = -1;
	uint64_t t = kit::now;
	for (int i = 0; i < 400; i++) { ((uint32_t *)headOf(&h)->fbva)[i] ^= 1; virtioRefresh(&h, nullptr); }
	CHECK(secs(t) < 10, "%.0f s without memory", secs(t));
	kit::failAt = 0;
	end(h);
}

// case 6 with two outputs: random answers about which monitors there are and what they are, over and over (a storm of plug events). What
// macOS is offered stays whole: modes that fit the memory, a running mode, one EDID and not halves of two; and a true answer ends it
static void oddMonitors()
{
	for (uint32_t seed = 1; seed <= 12 && !kit::bad; seed++) {
		blobs = seed & 1; scanouts = 2; shown[0] = shown[1] = true; plug();
		window(monitor[0], 1280, 800, 60); window(monitor[1], 1600, 900, 60);
		FBHW h, h2 = {};
		CHECK(beginServed(h) && virtioStart(&h) && virtioAttachHead(&h2, &h, 1) && virtioStart(&h2), "start %u", seed);
		odd = seed * 2654435761u;
		for (int i = 0; i < 80 && !kit::bad; i++) {
			reg32(DEVCFG) = 1; kit::pass(300000000);
			for (FBHW *x : {&h, &h2}) {
				if (virtioPlugLook(x)) virtioReplug(x);
				virtioRefresh(x, nullptr);
				const VHead *v = headOf(x);
				CHECK(x->modeCount && x->modeCount <= FB_MAX_MODES && x->curMode < x->modeCount, "seed %u.%d: mode %u of %u", seed, i, x->curMode, x->modeCount);
				for (uint32_t k = 0; k < x->modeCount; k++)
					CHECK(x->modes[k].srcW && x->modes[k].srcH && (uint64_t)virtioStride(x->modes[k].srcW) * x->modes[k].srcH <= v->fbLen, "seed %u.%d: mode %u is %ux%u", seed, i, k, x->modes[k].srcW, x->modes[k].srcH);
				CHECK(x->edidLen && edidValid(x->edid) && v->rawLen <= sizeof v->raw && !memcmp(x->edid + 8, v->raw + 8, 4), "seed %u.%d: output %u's EDID is of two monitors", seed, i, v->index);
			}
			CHECK(!(virtioNoMonitor(&h) && virtioNoMonitor(&h2)), "seed %u.%d: no screen left", seed, i);
		}
		odd = 0; reg32(DEVCFG) = 1; kit::pass(300000000);
		for (FBHW *x : {&h, &h2}) if (virtioPlugLook(x)) virtioReplug(x);
		CHECK(!virtioNoMonitor(&h) && !virtioNoMonitor(&h2) && h2.modes[0].srcW == 1600, "seed %u: a true answer, first mode %u", seed, h2.modes[0].srcW);
		virtioStop(&h2); virtioFree(&h2); end(h);
	}
	// a number of outputs nobody has
	for (uint32_t n : {0u, 17u, 0x80000000u, ~0u}) {
		scanouts = n; plug();
		FBHW h, x = {};
		if (!beginServed(h)) continue;
		CHECK(virtioStart(&h), "%u outputs: start", n);
		CHECK(!virtioAttachHead(&x, &h, 16) && !virtioAttachHead(&x, &h, ~0u), "%u outputs: one that can't be", n);
		end(h);
	}
	blobs = false; scanouts = 1; shown[0] = true; shown[1] = false; monitor[0].blocks = monitor[1].blocks = 0;
}

// case 6: answers for requests nobody made, by a number that can't be or an old one. They are passed over: every request is finished
// once, by its own answer, and no descriptor is given back twice
static void strayAnswers()
{
	for (int how = 1; how <= 7; how++) {
		blobs = how & 1; plug();
		FBHW h;
		CHECK(beginServed(h) && virtioStart(&h), "start");
		kit::pass(1000000);
		VGPU *g = (VGPU *)h.virt;
		IOLockLock(g->lock); vgReap(g); IOLockUnlock(g->lock);
		const uint16_t free0 = g->numFree;
		const unsigned l = kit::lines;
		const uint64_t t = kit::now;
		stray = how; fencesDone = 0;
		for (int i = 0; i < 300; i++) {         // (the ring goes round more than once)
			((uint32_t *)headOf(&h)->fbva)[i] ^= 1;
			bool sent = false;
			CHECK(virtioRefresh(&h, &sent) && sent && submit(g), "kind %d, round %d: not sent", how, i);
			kit::pass(1000000);
		}
		CHECK(virtioSetMode(&h, 1), "kind %d: no mode set", how);
		stray = 0;
		kit::pass(1000000);
		IOLockLock(g->lock); vgReap(g); IOLockUnlock(g->lock);
		CHECK(fencesDone == 300, "kind %d: %d of 300 submissions finished", how, fencesDone);
		uint32_t n = 0;
		bool have[QMAX] = {}, twice = false;
		for (uint16_t i = g->freeHead; n < g->numFree && i < QMAX; i = descs(g)[i].next, n++) { twice |= have[i]; have[i] = true; }
		CHECK(g->numFree == free0 && n == free0 && !twice, "kind %d: %u descriptors free, %u before, %u in the list, one twice: %d", how, g->numFree, free0, n, twice);
		CHECK(secs(t) < 3 && kit::lines - l < 6, "kind %d: %.1f s, %u log lines", how, secs(t), kit::lines - l);
		end(h);
	}
	blobs = false;
}

int main(int argc, char **argv)
{
	const char *only = argc > 1 ? argv[1] : "";
	struct { const char *n; std::function<void()> f; } t[] = {
		{"works", [] { works(false); works(true); }}, {"gone", goneAfterWake}, {"doorbell", oddDoorbell}, {"region", oddRegion}, {"unfinished", unfinishedWork},
		{"failedstart", failedStart}, {"silent", [] { silent(false); silent(true); }}, {"lostone", lostOne}, {"flip", flipOutlivesOutput},
		{"stray", strayAnswers},
		{"refused", [] { refusedMode(false); refusedMode(true); }}, {"cleared", [] { cleared(false); cleared(true); }}, {"late", late}, {"lateflip", [] { lateFlip(false); lateFlip(true); }}, {"latefull", [] { lateFull(false); lateFull(true); }},
		{"hostgone", [] { for (int b = 0; b < 2; b++) { hostGone(b, false); hostGone(b, true); } }}, {"rates", rates}, {"monitors", monitors}, {"oddmonitors", oddMonitors}, {"asleep", asleep}, {"keeps", [] { keeps(true); keeps(false); }}, {"latewake", lateAfterWake}, {"lostawake", [] { lostAwake(1, true); lostAwake(5, false); lostAwake(40, false); lostAwake(5, false, 0); }}, {"nomem", noMemory}};
	setvbuf(stdout, nullptr, _IOLBF, 0);
	for (auto &x : t) {
		if (*only && strcmp(only, x.n)) continue;
		int b = kit::bad;
		alarm(60);                          // (an endless loop: the clock above does not stop it)
		x.f();
		printf("%s: %s\n", x.n, kit::bad == b ? "ok" : "FAILED");
	}
	return kit::bad != 0;
}
