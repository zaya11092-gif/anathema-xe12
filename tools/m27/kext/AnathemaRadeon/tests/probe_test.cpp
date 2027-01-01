// SPDX-License-Identifier: MIT
// Which chips the driver takes with which boot arguments: AnathemaRadeon::probe itself, cut out of AnathemaRadeon.cpp by run.sh (probe.inc).
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include "../../shared/radeon_desk.h"

typedef int32_t SInt32;
static std::map<std::string, std::string> args;
static int aks_boot_arg(const char *n, char *v, size_t len) { auto a = args.find(n); if (a == args.end()) return 0; snprintf(v, len, "%s", a->second.c_str()); return 1; }
static bool PE_parse_boot_argn(const char *n, void *v, int) { auto a = args.find(n); if (a == args.end()) return false; *(uint32_t *)v = (uint32_t)atoi(a->second.c_str()); return true; }
static bool anxOff(const char *) { return false; }
#ifndef __APPLE__
static void put(char *d, const char *s, size_t len) { snprintf(d, len, "%s", s); }
#define strlcpy put
#endif
enum { kIOPCIConfigVendorID = 0, kIOPCIConfigDeviceID = 2 };
struct IOService { virtual ~IOService() {} virtual IOService *probe(IOService *, SInt32 *) { return this; } };
struct IOPCIDevice : IOService {
	uint16_t vendor = 0x1002, device = 0;
	bool waits = false;
	uint16_t configRead16(int r) { return r ? device : vendor; }
	void setProperty(const char *k, bool v) { if (!strcmp(k, kRadeonDeskWait)) waits = v; }
};
#define OSDynamicCast(t, o) dynamic_cast<t *>(o)
static int xkpi_apps_default;
struct AnathemaRadeon : IOService { char mode[64]; IOService *probe(IOService *, SInt32 *) override; };
IOService *
#include "probe.inc"

static int bad;
static void look(const char *what, uint16_t device, std::map<std::string, std::string> a, bool asked, const char *mode, bool waits, int apps)
{
	AnathemaRadeon r;
	IOPCIDevice pci;
	SInt32 score = 0;
	pci.device = device;
	args = a;
	radeonBarceloAsked() = asked;
	xkpi_apps_default = 0;
	r.mode[0] = 0;
	const bool took = r.probe(&pci, &score) != nullptr;
	if (took == (mode != nullptr) && (!took || !strcmp(r.mode, mode)) && pci.waits == waits && xkpi_apps_default == apps) return;
	printf("FAILED: %s: took %d mode '%s' waits %d apps %d\n", what, took, r.mode, pci.waits, xkpi_apps_default);
	bad = 1;
}

int main()
{
	look("Cezanne, nothing said", 0x1638, {}, false, "sdma", true, 1);
	look("Cezanne, radeon=off", 0x1638, {{"radeon", "off"}}, false, nullptr, false, 0);
	look("860M, nothing said", 0x1114, {}, false, nullptr, false, 0);
	look("860M, radeon=sdma", 0x1114, {{"radeon", "sdma"}}, false, "sdma", false, 0);
	look("Barcelo, nothing said", 0x15e7, {}, false, nullptr, false, 0);
	look("Barcelo, radeon=sdma radeonapps=1 only", 0x15e7, {{"radeon", "sdma"}, {"radeonapps", "1"}}, false, nullptr, false, 0);
	look("Barcelo asked for", 0x15e7, {}, true, "sdma", true, 1);
	look("Barcelo asked for, radeonapps=0", 0x15e7, {{"radeonapps", "0"}}, true, "sdma", false, 1);
	look("Barcelo asked for, radeon=off", 0x15e7, {{"radeon", "off"}}, true, nullptr, false, 0);
	if (!bad) printf("probe: ok\n");
	return bad;
}
