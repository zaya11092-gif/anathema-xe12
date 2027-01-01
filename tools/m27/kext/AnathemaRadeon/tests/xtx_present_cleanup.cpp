// SPDX-License-Identifier: MIT
// Test presentation source retention across eviction and failed copies.
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../present_pages.h"

using IOByteCount = uint64_t;
using IOReturn = int;
enum { kIOReturnSuccess, kIOReturnUnsupported, kIOReturnNotReady, kIOReturnBadArgument, kIOReturnError };
enum { PAGE_SIZE = 4096, kIODirectionOut = 1, kIOMemoryMapperNone = 0 };
#define IOLog(...) ((void)0)

struct IOMemoryDescriptor;
static IOMemoryDescriptor *pending;
static unsigned attempts, frees, binds, unbinds;
static bool failNext, gateDead;
static void *allocation;

static void *IOMallocData(size_t size)
{
    assert(pending && !allocation && size == 2 * sizeof(uint64_t));
    ++attempts;
    if (failNext) {
        failNext = false;
        return nullptr;
    }
    allocation = std::malloc(size);
    assert(allocation);
    return allocation;
}

static void IOFreeData(void *p, size_t size)
{
    assert(p && p == allocation && size == 2 * sizeof(uint64_t));
    std::free(p);
    allocation = nullptr;
    ++frees;
}

struct IOMemoryDescriptor {
    uint64_t base = 0;
    unsigned prepares = 0, completes = 0, reads = 0, retains = 0, releases = 0;
    bool bound = false;

    uint64_t getLength() const { return PAGE_SIZE + 16; }
    int prepare(int direction) {
        assert(direction == kIODirectionOut && !pending && !bound);
        assert(prepares == completes && retains == releases);
        ++prepares;
        pending = this;
        return kIOReturnSuccess;
    }
    uint64_t getPhysicalSegment(uint64_t offset, IOByteCount *run, int mapper) {
        assert(pending == this && allocation && mapper == kIOMemoryMapperNone);
        assert(offset == 0 || offset == PAGE_SIZE);
        ++reads;
        *run = offset ? 16 : PAGE_SIZE;
        return base + offset;
    }
    void retain() {
        assert(pending == this && bound && retains == releases);
        ++retains;
        pending = nullptr;
    }
    void complete(int direction) {
        assert(direction == kIODirectionOut && !bound && prepares == completes + 1);
        assert(!pending || pending == this);
        ++completes;
        pending = nullptr;
    }
    void release() {
        assert(!bound && prepares == completes && retains == releases + 1);
        ++releases;
    }
};

static bool locked;
static unsigned copies;
static int copyResult;
static IOMemoryDescriptor *expectedSource;
struct gate_call {
    enum { BIND, UNBIND, COPY } what;
    uint64_t offset, addr;
    uint32_t row, w, h;
    void *cookie;
    uint64_t *data;
    unsigned size;
};

static int gate_enter(gate_call *call)
{
    if (call->what == gate_call::COPY) {
        auto *md = static_cast<IOMemoryDescriptor *>(call->cookie);
        assert(locked && md == expectedSource && md->bound && md->retains == md->releases + 1);
        assert(call->offset == PAGE_SIZE - 4 && call->addr == 0x700000);
        assert(call->row == 20 && call->w == 5 && call->h == 1);
        ++copies;
        return copyResult;
    }
    if (call->what == gate_call::BIND) {
        assert(pending && !pending->bound && call->size == 2 && call->data == allocation);
        assert(call->data[0] == pending->base && call->data[1] == pending->base + PAGE_SIZE);
        call->cookie = pending;
        pending->bound = true;
        ++binds;
    } else {
        auto *md = static_cast<IOMemoryDescriptor *>(call->cookie);
        assert(!pending && md && md->bound && md->retains == md->releases + 1);
        md->bound = false;
        ++unbinds;
    }
    return 0;
}

#include "present_source.inc"

// Exercise the caller as well as the cache. The caller must keep a timed-out
// source wired even when enough new surfaces arrive to evict every old entry.
static bool *presentLock = &locked;
static void IOLockLock(bool *p) { assert(p == &locked && !locked); locked = true; }
static void IOLockUnlock(bool *p) { assert(p == &locked && locked); locked = false; }
struct OSSymbol {
    bool isEqualTo(const char *s) const { return !std::strcmp(s, "AnathemaRadeonPresent"); }
};
struct IOService {
    IOReturn callPlatformFunction(const OSSymbol *, bool, void *, void *, void *, void *) {
        std::abort();
    }
};
struct AnathemaRadeon : IOService {
    IOReturn callPlatformFunction(const OSSymbol *, bool, void *, void *, void *, void *);
};
IOReturn
#include "present_call.inc"

static void retention(const char *path)
{
    constexpr size_t slots = sizeof(sources) / sizeof(sources[0]);
    IOMemoryDescriptor md[slots + 1];
    AnathemaRadeon service;
    OSSymbol name;
    auto present = [&](size_t i, int result, IOReturn want) {
        md[i].base = (i + 1) * 2 * PAGE_SIZE;
        copyResult = result;
        expectedSource = &md[i];
        const auto r = service.callPlatformFunction(&name, true, &md[i],
            reinterpret_cast<void *>(PAGE_SIZE - 4),
            reinterpret_cast<void *>((0x700000ULL << 32) | 20),
            reinterpret_cast<void *>((1ULL << 32) | 5));
        assert(r == want && !locked && !pending && !allocation);
    };

    // Temporary refusals can retry the same binding.
    present(0, ENXIO, kIOReturnNotReady);
    present(0, EINVAL, kIOReturnBadArgument);
    assert(!presentDead && binds == 1 && copies == 2);
    const bool ok = !std::strcmp(path, "success");
    const bool timeout = !std::strcmp(path, "timeout");
    assert(ok || timeout || !std::strcmp(path, "error"));
    present(0, ok ? 0 : timeout ? ETIMEDOUT : EIO, ok ? kIOReturnSuccess : kIOReturnError);
    assert(presentDead == !ok && copies == 3 && binds == 1 && !unbinds);
    for (size_t i = 1; i <= slots; ++i)
        present(i, 0, ok ? kIOReturnSuccess : kIOReturnUnsupported);
    assert(copies == (ok ? 3 + slots : 3) && binds == (ok ? 1 + slots : 1));
    assert(unbinds == (ok ? 1u : 0u));
    assert(md[0].bound == !ok && md[0].prepares == 1 && md[0].retains == 1);
    assert(md[0].completes == unbinds && md[0].releases == unbinds);
    for (size_t i = 1; i <= slots; ++i)
        assert(md[i].prepares == (ok ? 1u : 0u) && md[i].bound == ok);
    std::printf("Host presentation %s: copy calls=%u binds=%u unbinds=%u\n", path, copies, binds, unbinds);
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        retention(argv[1]);
        return 0;
    }
    constexpr size_t slots = sizeof(sources) / sizeof(sources[0]);
    static_assert(slots >= 3);
    IOMemoryDescriptor md[slots + 1];
    present_source *out = nullptr;
    auto lookup = [&](size_t i) {
        out = nullptr;
        int result = present_source_for(&md[i], PAGE_SIZE - 4, 20, &out);
        assert(!pending && !allocation);
        return result;
    };

    for (size_t i = 0; i <= slots; ++i)
        md[i].base = (i + 1) * 2 * PAGE_SIZE;
    for (size_t i = 0; i < slots; ++i)
        assert(!lookup(i) && out == &sources[i] && out->md == &md[i]);
    assert(!lookup(0) && out == &sources[0]); // Slot one is now oldest.
    assert(attempts == slots && frees == slots && binds == slots && !unbinds);

    auto &old = md[1];
    auto &next = md[slots];
    failNext = true;
    assert(lookup(slots) == ENOMEM && !out && !failNext);
    assert(!sources[1].md && !sources[1].used);
    assert(!old.bound && old.completes == 1 && old.releases == 1);
    assert(!next.bound && next.prepares == 1 && next.completes == 1);
    assert(!next.reads && !next.retains && !next.releases);
    assert(attempts == slots + 1 && frees == slots && binds == slots && unbinds == 1);

    // Retry must reuse the empty slot without another unbind. A hit does no work.
    assert(!lookup(slots) && out == &sources[1] && out->md == &next);
    assert(!lookup(slots) && out == &sources[1] && out->cookie == &next);
    assert(next.bound && next.prepares == 2 && next.completes == 1);
    assert(next.reads == 2 && next.retains == 1 && !next.releases);
    assert(old.completes == 1 && old.releases == 1);
    assert(attempts == slots + 2 && frees == slots + 1 && binds == slots + 1 && unbinds == 1);
    for (size_t i = 0; i < slots; ++i) {
        if (i == 1) continue;
        assert(sources[i].md == &md[i] && md[i].bound && !md[i].completes && !md[i].releases);
    }
    std::puts("Host present cache passed eviction, allocation failure, retry and cache hit");
}
