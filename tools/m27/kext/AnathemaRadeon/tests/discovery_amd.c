/* SPDX-License-Identifier: MIT */
/* Compiled with amdgpu's flags for the Linux host test only. */
#include "amdgpu.h"
#include "amdgpu_discovery.h"
#include "gfxhub_v2_1.h"
#include "mmhub_v2_3.h"
#include "mmhub_v3_0.h"

extern int discovery_requests;
static struct amdgpu_device gpu;
static struct pci_dev pci;
static struct device dev;
static const uint8_t *table;
static unsigned int ready, size_reads, copies, unexpected, fb_reads;
enum { VRAM_MB = 512 };

/* Discovery and the framebuffer callbacks read only these synthetic words. */
uint32_t __wrap_amdgpu_device_rreg(struct amdgpu_device *adev, uint32_t reg, uint32_t flags)
{
	if (adev == &gpu && !flags) {
		if (reg == 0x16061) { ready++; return 0x80000000; } /* MP0_SMN_C2PMSG_33 */
		if (reg == 0xde3) { size_reads++; return VRAM_MB; } /* RCC_CONFIG_MEMSIZE */
		/* Segment 0 of the fixture's GC and MMHUB blocks, in dwords.
		 * gc_10_3_0 GCMC_VM_FB_LOCATION_BASE and _OFFSET, mmhub_3_0_0 MMMC_VM_FB_LOCATION_BASE. */
		if (reg == 0x1000 + 0x16fc) { fb_reads++; return 0xab012345; }
		if (reg == 0x1000 + 0x16e7) { fb_reads++; return 0x6789a; }
		if (reg == 0x7000 + 0x08ec) { fb_reads++; return 0xcd045678; }
	}
	unexpected++;
	return 0;
}

void __wrap_amdgpu_device_vram_access(struct amdgpu_device *adev, loff_t pos, void *data, size_t n, bool write)
{
	if (adev != &gpu || write || pos != (VRAM_MB << 20) - DISCOVERY_TMR_OFFSET || n != DISCOVERY_TMR_SIZE) {
		unexpected++;
		return;
	}
	copies++;
	memcpy(data, table, n);
}

static unsigned int triple(unsigned int v)
{
	return (IP_VERSION_MAJ(v) << 16) | (IP_VERSION_MIN(v) << 8) | IP_VERSION_REV(v);
}

#define CHECK(c) do { if (!(c)) { printf("discovery comparison failed at %d: %s\n", __LINE__, #c); return 1; } } while (0)

/* GMC early_init selects the hub callbacks. No sw_init or hw_init. The
 * address words come from independent test data, never a BAR. */
static int framebuffer(int apu)
{
	struct amdgpu_ip_block *gmc = &gpu.ip_blocks[1];
	CHECK(gmc->adev == &gpu && gmc->version->type == AMD_IP_BLOCK_TYPE_GMC);
	CHECK(!strcmp(gmc->version->funcs->name, apu ? "gmc_v10_0" : "gmc_v11_0"));
	CHECK(amdgpu_ip_version(&gpu, MMHUB_HWIP, 0) == (apu ? IP_VERSION(2, 3, 0) : IP_VERSION(3, 0, 0)));
	CHECK(gmc->version->funcs->early_init && !gmc->version->funcs->early_init(gmc));
	CHECK(!gmc->status.sw && !gmc->status.hw && gpu.mmhub.funcs);
	CHECK(!unexpected && !fb_reads);
	if (apu) {
		/* For this non-passthrough x86-64 APU model, GMC takes the CPU aperture base from GFXHUB. */
		CHECK(gpu.gfxhub.funcs == &gfxhub_v2_1_funcs && gpu.mmhub.funcs == &mmhub_v2_3_funcs);
		CHECK(!gpu.mmhub.funcs->get_fb_location);
		CHECK(gpu.gfxhub.funcs->get_fb_location && gpu.gfxhub.funcs->get_mc_fb_offset);
		CHECK(gpu.gfxhub.funcs->get_fb_location(&gpu) == 0x12345000000ULL && fb_reads == 1);
		CHECK(gpu.gfxhub.funcs->get_mc_fb_offset(&gpu) == 0x6789a000000ULL);
	} else {
		/* gmc_v11_0 gets the discrete MC base from MMHUB. The CPU aperture is a separate PCI resource. */
		CHECK(gpu.mmhub.funcs == &mmhub_v3_0_funcs && gpu.mmhub.funcs->get_fb_location);
		CHECK(gpu.mmhub.funcs->get_fb_location(&gpu) == 0x45678000000ULL);
	}
	CHECK(fb_reads == (apu ? 2 : 1) && !unexpected);
	printf("GMC framebuffer location from %s (simulated register reads)\n", apu ? "GFXHUB 2.1" : "MMHUB 3.0");
	return 0;
}

int amd_discovery_test(const uint8_t *input, size_t n, unsigned int gc, unsigned int sdma, int apu)
{
	struct amdgpu_ip_block *copy = &gpu.ip_blocks[6];

	CHECK(n == DISCOVERY_TMR_SIZE);
	table = input;
	gpu.dev = &dev;
	gpu.pdev = &pci;
	gpu.asic_type = CHIP_IP_DISCOVERY;
	gpu.firmware.load_type = AMDGPU_FW_LOAD_PSP;
	amdgpu_dc = 0;
	CHECK(!amdgpu_discovery_set_ip_blocks(&gpu));
	CHECK(!!(gpu.flags & AMD_IS_APU) == apu);
	CHECK(triple(amdgpu_ip_version(&gpu, GC_HWIP, 0)) == gc);
	CHECK(triple(amdgpu_ip_version(&gpu, SDMA0_HWIP, 0)) == sdma);

	/* Slots used by the stage masks. Descriptor versions can differ from IP revisions. */
	CHECK(gpu.num_ip_blocks == (apu ? 9 : 10));
	CHECK(gpu.ip_blocks[5].version->type == AMD_IP_BLOCK_TYPE_GFX);
	CHECK(!strcmp(gpu.ip_blocks[5].version->funcs->name, apu ? "gfx_v10_0" : "gfx_v11_0"));
	CHECK(copy->version->type == AMD_IP_BLOCK_TYPE_SDMA);
	CHECK(!strcmp(copy->version->funcs->name, apu ? "sdma_v5_2" : "sdma_v6_0"));
	CHECK(apu || gpu.ip_blocks[9].version->type == AMD_IP_BLOCK_TYPE_MES);

	CHECK(!framebuffer(apu));

	/* Call the selected SDMA block's early_init. The host checks the name and supplies no file. */
	CHECK(!discovery_requests);
	CHECK(copy->version->funcs->early_init != NULL);
	CHECK(copy->version->funcs->early_init(copy) == -ENODEV);
	CHECK(discovery_requests == 1);
	CHECK(!gpu.sdma.instance[0].fw && !copy->status.sw && !copy->status.hw);
	CHECK(ready == 1 && size_reads == 1 && copies == 1 && fb_reads == (apu ? 2 : 1) && !unexpected);
	return 0;
}
