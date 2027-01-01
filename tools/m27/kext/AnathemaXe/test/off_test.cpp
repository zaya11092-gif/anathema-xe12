// What AnathemaFB, AnathemaAGDC and AnathemaGA decide on Intel graphics chips, for every setting of the boot arguments that have a say, compared
// with what they decided before AnathemaXe came (off_test.sh cuts the code out of the kexts). SPDX-License-Identifier: MIT
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <string>
typedef int32_t SInt32; typedef uint32_t UInt32;
#define IOLog(...) ((void)0)
#define FB_LOG(...) ((void)0)
#define OSDynamicCast(T, o) dynamic_cast<T *>(o)
enum { kIOPCIConfigVendorID = 0, kIOPCIConfigDeviceID = 2 };

static std::map<std::string, uint32_t> args;
static bool PE_parse_boot_argn(const char *n, void *v, size_t size) { if (!args.count(n)) return false; memcpy(v, &args[n], size < 4 ? size : 4); return true; }

struct OSObject { int refs = 1; virtual ~OSObject() {} void retain() { refs++; } void release() { if (!--refs) delete this; } };
struct OSString : OSObject { std::string s; static OSString *withCString(const char *c) { auto *o = new OSString; o->s = c; return o; } };
struct OSDictionary : OSObject {
	std::map<std::string, OSObject *> d;
	static OSDictionary *withCapacity(unsigned) { return new OSDictionary; }
	bool setObject(const char *k, OSObject *o) { o->retain(); d[k] = o; return true; }
	~OSDictionary() { for (auto &e : d) e.second->release(); }
};
struct OSOrderedSet : OSObject { unsigned n = 0; unsigned getCount() const { return n; } };
static bool driverThere;
struct IOCatalogue {
	OSOrderedSet *findDrivers(OSDictionary *m, SInt32 *g) {
		auto *id = m->d.count("CFBundleIdentifier") ? dynamic_cast<OSString *>(m->d["CFBundleIdentifier"]) : nullptr;
		auto *s = new OSOrderedSet; *g = 1; s->n = driverThere && m->d.size() == 1 && id && id->s == XE_BUNDLE; return s;
	}
} theCatalogue, *gIOCatalogue = &theCatalogue;

struct IOService : OSObject {
	bool marked = false, metal = false;
	const char *getName() { return "GFX0"; }
	const void *getProperty(const char *k) { return marked && !strcmp(k, "AnathemaIntelGPU") ? this : nullptr; }
	void setProperty(const char *, bool v) { metal = v; }
};
struct IOPCIDevice : IOService {
	uint16_t device = 0;
	uint32_t configRead32(int) { return (uint32_t)device << 16 | 0x8086; }
	uint16_t configRead16(int r) { return r == kIOPCIConfigVendorID ? 0x8086 : device; }
	void setMemoryEnable(bool) {}
};

#if __has_include("shared/xe_driver.h")
#include "shared/xe_driver.h"
#elif __has_include("shared/xe_chips.h")
#include "shared/xe_chips.h"
#endif
#include "AnathemaFB/probe_policy.h"
#include "AnathemaAccel/metal_policy.h"

// ---- AnathemaFB
#include "kinds.inc"
enum { kANFBEnable = 1, kANFBModes = 32 };
struct FBHW { FBKind kind; IOPCIDevice *pci; uint32_t flags; uint16_t deviceID; };
#define FB_PROBE(n) static bool n(FBHW *) { return true; }
FB_PROBE(bochsProbe) FB_PROBE(intelProbe) FB_PROBE(gen12Probe) FB_PROBE(virtioProbe) FB_PROBE(svgaProbe) FB_PROBE(amdProbe)
#define FB_FREE(n) static void n(FBHW *) {}
FB_FREE(virtioStop) FB_FREE(virtioFree) FB_FREE(svgaFree) FB_FREE(intelFree) FB_FREE(amdFree)
#define bzero(p, n) memset((void *)(p), 0, n)
#define anxOff(...) false
struct IOFramebuffer : IOService { IOService *probe(IOService *, SInt32 *) { return this; } };
struct AnathemaFB : IOFramebuffer { FBHW hw; IOService *probe(IOService *provider, SInt32 *score); };
#include "fb.inc"

// ---- AnathemaAccel
static bool anathemaNouveauCard(IOService *, uint32_t) { return false; }
static bool anathemaVMwareWithout3D(IOPCIDevice *) { return false; }
struct AppleGraphicsDeviceControl : IOService { bool start(IOService *) { return true; } };
struct AnathemaAGDC : AppleGraphicsDeviceControl { bool start(IOService *provider); };
#include "agdc.inc"
static bool intelWithOurScreen(IOService *, uint32_t) { return true; }
static bool gpu3DUnder(IOService *, bool expected, const char * = nullptr) { return expected; }
struct GAState { IOPCIDevice *pci; uint32_t pciID; bool nouveau, intel, metal, pipes; uint32_t vblPeriodNS; };
struct AnathemaGA { GAState st; };
#include "ga.inc"

struct Chip { uint16_t device; bool marked, agdc, ga; };        // marked: AnathemaHSW is there; then: is the class offered this chip at all
static const Chip chips[] = {
#include "match.inc"
};

// one letter for each setting: anametal unset, 0, 1, 2; within each anfb unset, 0, 5, 33; within each neither, anaiop=1, anxefb=1, both
static void answers(const Chip &c, std::string out[3])
{
	for (int i = 0; i < 64; i++) {
		args.clear();
		if (int m = i / 16) args["anametal"] = m - 1;
		if (int f = i / 4 % 4) args["anfb"] = f == 1 ? 0 : f == 2 ? 5 : 33;
		if (i & 1) args["anaiop"] = 1;
		if (i & 2) args["anxefb"] = 1;
		IOPCIDevice pci; pci.device = c.device; pci.marked = c.marked;
		AnathemaFB fb; SInt32 score = 0;
		out[0] += fb.probe(&pci, &score) ? "?BHGVSAX"[fb.hw.kind] : '.';
		AnathemaAGDC agdc;
		out[1] += c.agdc && agdc.start(&pci) ? 'A' : '.';
		AnathemaGA ga = {};
		out[2] += c.ga && startOn(&ga, (uintptr_t)(IOService *)&pci) ? (ga.st.pipes ? 'P' : ga.st.metal ? 'M' : '0') : '.';
	}
}
static const char *const names[] = {"AnathemaFB", "AnathemaAGDC", "AnathemaGA"};

static const struct { uint16_t device; bool marked; const char *a[3]; } before[] = {      // PRINT=1 with e3c273b7
#include "off_answers.inc"
};

int main(int argc, char **)
{
	int bad = 0;
	if (argc > 1) {
		for (const Chip &c : chips) {
			std::string a[3]; answers(c, a);
			printf("\t{0x%04x, %d, {\"%s\",\n\t             \"%s\",\n\t             \"%s\"}},\n", c.device, c.marked, a[0].c_str(), a[1].c_str(), a[2].c_str());
		}
		return 0;
	}
	for (int there = 0; there < 2; there++) for (unsigned n = 0; n < sizeof chips / sizeof *chips; n++) {
		driverThere = there;
		const Chip &c = chips[n]; std::string a[3]; answers(c, a);
		if (sizeof before / sizeof *before <= n || before[n].device != c.device || before[n].marked != c.marked) { printf("no old answers for %04x\n", c.device); return 1; }
		const bool xe = c.device == 0xa7ad || c.device == 0xa7a8;
		for (int k = 0; k < 3; k++) {
			std::string want = before[n].a[k];
			// switched on: anametal=1 and 2, the last 32. The screen of a7a8 also wants anxefb=1, and so does the service for it; the pipes anaiop=1
			if (xe && there) for (int i = 32; i < 64; i++) {
				const bool screen = c.device == 0xa7ad || (i & 2);
				const int anfb = i / 4 % 4;
				want[i] = k == 2 ? (screen && (i & 1) ? 'P' : 'M') : k == 1 ? (screen ? 'A' : '.') : screen && anfb >= 2 ? 'X' : '.';
			}
			if (a[k] != want) { printf("%s on 8086:%04x%s, AnathemaXe %s:\n  is     %s\n  should %s\n", names[k], c.device, c.marked ? " (AnathemaHSW)" : "", there ? "there" : "not there", a[k].c_str(), want.c_str()); bad = 1; }
		}
	}
	puts(bad ? "xe off: FAILED" : "xe off: ok");
	return bad;
}
