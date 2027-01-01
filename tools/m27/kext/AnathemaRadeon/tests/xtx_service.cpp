// SPDX-License-Identifier: MIT
// The driver personality, default probe, supported chips and user gate are
// independent. No service is registered and no real device is involved.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "../../shared/radeon_desk.h"
#include "user/AnathemaRadeonUser.h"
#include "xkpi_chip.h"
#include "xkpi_smu_rules.h"
#include "xkpi_guard_read.h"

const xkpi_guard_regs xkpi_regs_dcn35{}, xkpi_regs_dcn21{}, xkpi_regs_dcn10{};
#include "chips.inc"

using SInt32 = int32_t;
enum { kIOPCIConfigVendorID, kIOPCIConfigDeviceID };
struct IOService {
    IOService *probe(IOService *provider, SInt32 *) { return provider; }
};
struct IOPCIDevice : IOService {
    uint16_t device = 0;
    bool waiting = false;
    uint16_t configRead16(int reg) const { return reg == kIOPCIConfigVendorID ? 0x1002 : device; }
    void setProperty(const char *key, bool value) {
        assert(!strcmp(key, kRadeonDeskWait));
        waiting = value;
    }
};
struct AnathemaRadeon : IOService {
    char mode[32]{};
    IOService *probe(IOService *, SInt32 *);
};
#define OSDynamicCast(type, object) static_cast<type *>(object)
#define strlcpy(dst, src, cap) snprintf(dst, cap, "%s", src)
static int xkpi_apps_default;
static int aks_boot_arg(const char *, char *, size_t) { return -1; }
static bool anxOff(const char *) { return false; }
static bool PE_parse_boot_argn(const char *, void *, size_t) { return false; }
IOService *
#include "probe.inc"

enum { AMDGPU_RING_TYPE_GFX, AMDGPU_RING_TYPE_SDMA };
struct ring_ops { int type; };
struct amdgpu_ring {
    struct { bool ready; } sched;
    const ring_ops *funcs;
};
struct drm_device { void *render; };
struct amdgpu_device {
    drm_device drm;
    int accel_working, num_rings;
    amdgpu_ring *rings[3];
};
static drm_device *gate_dev;
static drm_device *adev_to_drm(amdgpu_device *a) { return &a->drm; }
#define smp_store_release(dst, value) (*(dst) = (value))
int
#include "enable.inc"

// Opening a client adds another prerequisite after the ring check.
// Only pointer selection is modeled. No actual pages, DMA or TLB flush.
struct amdgpu_vm_update_funcs { void (*commit)(); };
struct amdgpu_vm { const amdgpu_vm_update_funcs *update_funcs; };
static void commit() { assert(false); }
static void commit_and_flush() { assert(false); }
static const amdgpu_vm_update_funcs amdgpu_vm_sdma_funcs{commit};
static amdgpu_vm_update_funcs vm_funcs;
static int workqueue, *flush_wq;
static bool queue_available;
static int *alloc_ordered_workqueue(const char *, int) { return queue_available ? &workqueue : nullptr; }
#define DEFINE_MUTEX(name) bool name
static void mutex_lock(bool *held) { assert(!*held); *held = true; }
static void mutex_unlock(bool *held) { assert(*held); *held = false; }
#ifndef ENOTSUPP
#define ENOTSUPP 524
#endif
int
#include "vm.inc"

static void check_vm()
{
    // An identical copy of the function table is still a different provider.
    const auto other = amdgpu_vm_sdma_funcs;
    for (int i = 0; i < 4; ++i) {
        flush_wq = nullptr;
        vm_funcs = {};
        queue_available = i & 1;
        const auto *original = i & 2 ? &amdgpu_vm_sdma_funcs : &other;
        amdgpu_vm vm{original};
        assert(xkpi_vm_setup(&vm) == (i == 3 ? 0 : -ENOTSUPP));
        assert(vm.update_funcs == (i == 3 ? &vm_funcs : original));
        if (i == 3) assert(vm.update_funcs->commit == commit_and_flush);
    }
}

int main()
{
    assert(!strcmp(ANRADEON_SERVICE, "AnathemaRadeon"));
    bool cezanne = false;
    for (const auto &chip : chips) {
        assert(chip.device != 0x744c && chip.device != 0x13c0);
        cezanne |= chip.device == 0x1638;
    }
    assert(cezanne);
    for (uint16_t id : {0x1638, 0x744c, 0x13c0}) {
        IOPCIDevice pci;
        pci.device = id;
        AnathemaRadeon driver;
        SInt32 score = 0;
        bool accepted = driver.probe(&pci, &score) != nullptr;
        assert(accepted == (id == 0x1638));
        assert(pci.waiting == accepted);
        if (accepted) assert(xkpi_apps_default && !strcmp(driver.mode, "sdma"));
    }
    for (int i = 0; i < 8; i++)
        assert(bool(xkpi_guard_can_submit(i & 1, i & 2, i & 4)) == (i == 3));

    const ring_ops gfx{AMDGPU_RING_TYPE_GFX}, sdma{AMDGPU_RING_TYPE_SDMA};
    for (int i = 0; i < 16; i++) {
        amdgpu_ring g{{bool(i & 1)}, &gfx}, d{{bool(i & 2)}, &sdma};
        amdgpu_device a{{i & 4 ? &g : nullptr}, int(bool(i & 8)), 3, {&d, nullptr, &g}};
        gate_dev = nullptr;
        assert(xkpi_gate_enable(&a) == (i == 15));
        assert(gate_dev == (i == 15 ? &a.drm : nullptr));
    }
    // A ready SDMA ring in the middle suffices. A second ready ring is also valid.
    for (bool extra : {false, true}) {
        amdgpu_ring g{{true}, &gfx}, d{{true}, &sdma}, second{{true}, &sdma};
        amdgpu_device a{{&g}, 1, 3, {extra ? &second : nullptr, &d, &g}};
        gate_dev = nullptr;
        assert(xkpi_gate_enable(&a) == 1);
        assert(gate_dev == &a.drm);
    }
    check_vm();
    puts("Host only: default probe, chip list, 8 display guard, 18 ring gate and 4 VM setup combinations passed");
}
