/* SPDX-License-Identifier: MIT */
/* Host only. Replay XTX-04 through the current andrm and gate checks.
 * No kernel, IOKit, render node or real firmware. The fixture copies bytes
 * on the CPU and intentionally damages them in some scenarios. */
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include "user/andrm.h"
#include "user/andrm_backend.h"
#include "xkpi_gate.h"

/* Keep the fixture's two-second deadline independent of host scheduling. */
static int fixture_clock(clockid_t id, struct timespec *ts)
{
    assert(id == CLOCK_MONOTONIC);
    *ts = (struct timespec){10, 0};
    return 0;
}
#define clock_gettime fixture_clock
#include "transport.inc"
#undef clock_gettime
#include "client_open.inc"
#define do_ioctl andrm_ioctl
#define do_map andrm_mmap
#define do_unmap andrm_munmap
#include "client_maps.inc"
#undef do_ioctl
#undef do_map
#undef do_unmap
#define BACKEND "Mock XTX"
#include "client_result.inc"
#undef BACKEND

/* Only the nested submission copy needs kernel stand-ins. */
#define CTASSERT(expr) _Static_assert(expr, #expr)
#ifndef IOCPARM_MAX
#define IOCPARM_MAX 8192
#endif
#define kzalloc(size, flags) calloc(1, size)
#define kfree free
static int xb_copyin(const void *src, void *dst, size_t n)
{
    memcpy(dst, src, n);
    return 0;
}
#include "submission.inc"

static const struct anradeon_info board = {
    ANRADEON_ABI, 0x1002, 0x744c, 0x1eae, 0x7901, 0xc8, 3, 0, 0
};
static struct anradeon_info info;
static unsigned services, remaining, refs, attempts, denied, opened, closed, requests, retries;
static unsigned fail_map, map_attempts, lists;
static enum { NORMAL, FINAL_COPY, FINAL_SHORT, WAIT_ERROR, TIMEOUT_UNMAP } wait_case;
static unsigned waits, queries, unmap_errors;
enum { PORT = 7, ITERATOR = 10, TASK = 11 };

static void *match_service(const char *name)
{
    assert(!strcmp(name, "AnathemaRadeon") && !refs);
    return &services;
}
static int list_services(uint32_t root, void *query, uint32_t *it)
{
    assert(!root && query == &services);
    remaining = services;
    *it = ITERATOR;
    ++refs;
    return 0;
}
static uint32_t next_service(uint32_t it)
{
    assert(it == ITERATOR && refs);
    if (!remaining) return 0;
    ++refs;
    return remaining--;
}
static int release_object(uint32_t obj)
{
    assert(refs && (obj == ITERATOR || (obj && obj <= services)));
    --refs;
    return 0;
}
static int open_service(uint32_t obj, uint32_t task, uint32_t type, uint32_t *port)
{
    assert(obj == 1 && task == TASK && !type && opened == closed);
    ++attempts;
    if (denied) return 1;
    ++opened;
    *port = PORT;
    return 0;
}
static int close_port(uint32_t port)
{
    assert(port == PORT && opened == closed + 1 && mapped == released && !refs);
    ++closed;
    return 0;
}

/* Advance past the client deadline after the first simulated timeout. */
int64_t andrm_be_user_now(void)
{
    return (int64_t)ticks() + (test == TIMEOUT && waited ? 3000000000LL : 0);
}
int64_t andrm_be_kernel_now(void) { return (int64_t)ticks(); }

/* Check the kernel copy, translating its verified offsets back to local
 * pointers so the mock consumes that copy instead of the original tree. */
static int issue_copy(union drm_amdgpu_cs *cs)
{
    int error;
    struct submission *s = submission_get(cs, &error);
    assert(!error && s && s->cs.in.num_chunks == 1);
    assert(s->cs.in.chunks == LINUX_IOCTL_MIN_PTR + offsetof(struct submission, at));
    assert(s->at[0] == LINUX_IOCTL_MIN_PTR + offsetof(struct submission, head));
    assert(s->head[0].chunk_id == AMDGPU_CHUNK_ID_IB);
    assert(s->head[0].chunk_data == LINUX_IOCTL_MIN_PTR + offsetof(struct submission, ib));
    assert(!s->ib[0].flags);
    s->cs.in.chunks = (uintptr_t)s->at;
    s->at[0] = (uintptr_t)s->head;
    s->head[0].chunk_data = (uintptr_t)s->ib;
    int result = call(PORT, DRM_IOCTL_AMDGPU_CS, &s->cs);
    cs->out = s->cs.out;
    free(s);
    return result;
}

static int mock_method(uint32_t port, uint32_t sel, const uint64_t *in, uint32_t nin,
                       const void *sin, size_t slen, uint64_t *out, uint32_t *count,
                       void *sout, size_t *length)
{
    assert(port == PORT && opened == closed + 1 && !sin && !slen);
    uint32_t nout = *count;
    if (sel == ANRADEON_INFO) {
        assert(!nin && !nout && sout && length && *length == sizeof info);
        memcpy(sout, &info, sizeof info);
        return 0;
    }
    ++requests;
    assert(!sout && !length && in && out);
    out[0] = 0;
    if (sel == ANRADEON_MMAP) {
        assert(nin == 3 && nout == 2 && in[1] == XTX_SIZE && !in[2]);
        if (++map_attempts == fail_map) {
            out[0] = ENOMEM;
            return 0;
        }
        out[1] = (uintptr_t)map_mock(PORT, in[0]);
    } else if (sel == ANRADEON_MUNMAP) {
        assert(nin == 1 && nout == 1);
        if (drop((void *)(uintptr_t)in[0])) out[0] = EINVAL;
        if (wait_case == TIMEOUT_UNMAP && released == 1) {
            ++unmap_errors;
            out[0] = EINVAL;
        }
    } else {
        assert(sel == ANRADEON_IOCTL && nin == 2 && nout == 1 && in[0] <= UINT32_MAX);
        unsigned cmd = (unsigned)in[0], size = (cmd >> 16) & 0x1fff;
        void *arg = (void *)(uintptr_t)in[1];
        uint64_t now = andrm_be_kernel_now();
        assert(xkg_check(cmd, arg, size, now, ANRADEON_WAIT_NS));
        if (cmd == DRM_IOCTL_AMDGPU_CTX &&
            ((union drm_amdgpu_ctx *)arg)->in.op == AMDGPU_CTX_OP_QUERY_STATE2)
            ++queries;
        if (cmd == DRM_IOCTL_AMDGPU_BO_LIST) ++lists;
        if (cmd == DRM_IOCTL_AMDGPU_GEM_CREATE)
            assert(((union drm_amdgpu_gem_create *)arg)->in.domain_flags & XKG_ALWAYS_VALID);
        if (cmd == DRM_IOCTL_AMDGPU_WAIT_CS) {
            union drm_amdgpu_wait_cs *w = arg;
            ++waits;
            assert(submitted == 1 && queries == 1 && !released && waits <= 2);
            assert(w->in.ctx_id == 17 && w->in.handle == 42);
            assert(w->in.ip_type == AMDGPU_HW_IP_DMA && !w->in.ip_instance && !w->in.ring);
            if (test == TIMEOUT && waited) {
                assert(++retries == 1 && !w->in.timeout);
                if (wait_case == FINAL_COPY || wait_case == FINAL_SHORT) {
                    /* Only the last poll makes these bytes visible. */
                    memcpy(data[DEST] + XTX_GUARD, data[SOURCE] + XTX_GUARD,
                           XTX_BYTES - (wait_case == FINAL_SHORT));
                    w->out.status = 0;
                    return 0;
                }
                w->out.status = 1;
                return 0;
            }
            assert(w->in.timeout == now + ANRADEON_WAIT_NS);
            if (wait_case == WAIT_ERROR) {
                w->out.status = 0; /* a failed transport has no usable status */
                return -1;
            }
        }
        int rc = cmd == DRM_IOCTL_AMDGPU_CS ? issue_copy(arg) : call(PORT, cmd, arg);
        if (rc) out[0] = EINVAL;
    }
    return 0;
}

/* Run the same busy-fence fixture with alternative outcomes at the IOKit boundary. */
static void check_waits(void)
{
    test = TIMEOUT;
    for (wait_case = FINAL_COPY; wait_case <= TIMEOUT_UNMAP; ++wait_case) {
        unsigned before = closed;
        created = mapped = released = submitted = waited = retries = 0;
        queries = waits = unmap_errors = lists = map_attempts = 0;
        int fd = xtx_open_node();
        assert(fd >= 0);
        struct transport t = {fd, andrm_ioctl, map_bo, unmap_bo};
        const uint32_t seed = 0x729fc3a1u + wait_case;
        const char *err = run_copy(&t, 1, seed);
        if (wait_case == FINAL_COPY) {
            assert(!err && !xtx_verify(data[SOURCE], data[DEST], seed));
        } else if (wait_case == FINAL_SHORT) {
            assert(err && !strcmp(err, "readback, source, guard or packet mismatch"));
        } else {
            assert(err && !strcmp(err, "fence wait failed or timed out"));
            assert(!xtx_check(data[SOURCE], data[DEST], seed, 0));
        }
        assert(created == NOBJ && map_attempts == NOBJ && mapped == NOBJ);
        assert(lists == 1 && submitted == 1 && released == NOBJ);
        assert(waits == (wait_case == WAIT_ERROR ? 1u : 2u));
        assert(retries == (wait_case != WAIT_ERROR));
        assert(queries == (wait_case == FINAL_COPY || wait_case == FINAL_SHORT ? 2u : 1u));
        assert(unmap_errors == (wait_case == TIMEOUT_UNMAP));
        assert(!andrm_close(fd) && closed == before + 1 && opened == closed);
        // Replay the client's exit decision with successful and failed closes.
        if (wait_case == FINAL_COPY || wait_case == FINAL_SHORT)
            assert(xtx_result(err, 0) == (wait_case == FINAL_COPY ? 0 : 3));
        if (wait_case == FINAL_COPY || wait_case == TIMEOUT_UNMAP) {
            errno = EIO;
            assert(xtx_result(err, -1) == 4);
        }
    }
    wait_case = NORMAL;
    puts("Host only: final poll copy, short copy, wait error and timeout with failed unmap passed");
}

/* Resolve the native client's entire IOKit surface locally. */
static void *mock_symbol(void *lib, const char *name)
{
    assert(lib == &services);
    if (!strcmp(name, "IOServiceMatching")) return match_service;
    if (!strcmp(name, "IOServiceGetMatchingServices")) return list_services;
    if (!strcmp(name, "IOIteratorNext")) return next_service;
    if (!strcmp(name, "IOObjectRelease")) return release_object;
    if (!strcmp(name, "IOServiceOpen")) return open_service;
    if (!strcmp(name, "IOServiceClose")) return close_port;
    if (!strcmp(name, "IOConnectCallMethod")) return mock_method;
    abort();
}
#define dlopen(path, flags) (&services)
#define dlsym mock_symbol
#define mach_task_self() TASK
#include "native.inc"
#undef mach_task_self
#undef dlsym
#undef dlopen

static const char *expected(enum scenario which)
{
    switch (which) {
    case OK: case PROBE: return NULL;
    case IGPU: case WRONG_BOARD: return "wrong device or family";
    case FAIL_DEVICE: return "device query failed";
    case FAIL_GFX: case FAIL_DMA: return "IP query failed";
    case NO_BLOCKS: case NO_RING: case WRONG_ENGINE: return "GC 11.0 and SDMA 6.0 ring 0 required";
    case MISSING_IP: case MIXED_IP: return "missing or conflicting hardware IP discovery versions";
    case SHORT_VM: case BAD_ALIGN: return "incompatible VM or IB alignment";
    case ALIAS: case CPU_ALIAS: case MAP_NULL: return "private buffer allocation, mapping or identity failed";
    case NO_LIST: return "residency list failed";
    case NO_FENCE: case MAX_FENCE: return "submission failed or missing fence";
    case TIMEOUT: return "fence wait failed or timed out";
    case RESET: return "reset or fault reported";
    case NO_OP: case SHORT_COPY: case SOURCE_HIT: case GUARD_HIT: case COMMAND_HIT:
        return "readback, source, guard or packet mismatch";
    case UNMAP_FAIL: return "CPU mapping release failed";
    case COUNT: break;
    }
    abort();
}

int main(void)
{
    assert(xtx_open_node() < 0 && !attempts && !refs);
    services = 2;
    assert(xtx_open_node() < 0 && !attempts && !refs);
    services = denied = 1;
    assert(xtx_open_node() < 0 && attempts == 1 && !opened && !requests && !refs);
    denied = 0;
    /* Every identity mismatch must close before the first DRM request. */
#define REJECT(field) do { info = board; ++info.field; assert(xtx_open_node() < 0); \
                           assert(opened == closed && !requests); } while (0)
    REJECT(abi);
    REJECT(vendor);
    REJECT(device);
    REJECT(subvendor);
    REJECT(subdevice);
    REJECT(revision);
    REJECT(func);
#undef REJECT
    /* A different Radeon can own the only service. Its reply identifies it
     * even though the XTX client must stop before sending any DRM requests. */
    info = (struct anradeon_info){ANRADEON_ABI, 0x1002, 0x13c0, 0x1234, 0xabcd, 0x81, 0x75, 0, 0};
    assert(xtx_open_node() < 0 && opened == closed && !requests);

    /* Bus and slot can change between boots. They are observations only. */
    info = board;
    info.bus = 0x2a;
    info.slot = 0x1b;
    int moved = xtx_open_node();
    assert(moved >= 0 && !requests);
    assert(!andrm_close(moved) && opened == closed);
    info = board;
    unsigned replayed = 0;
    for (test = 0; test < COUNT; ++test) {
        /* Direct transport tests can return an alias or NULL from map.
         * Here each successful andrm mapping owns a separate reference.
         * Inject mapping failures at the IOKit boundary below. */
        if (test == CPU_ALIAS || test == MAP_NULL) continue;
        ++replayed;
        created = mapped = released = submitted = waited = retries = requests = 0;
        waits = queries = 0;
        int fd = xtx_open_node();
        assert(fd >= 0);
        const char *err = xtx_run(fd, test != PROBE, 0x12597631u + test);
        const char *want = expected(test);
        assert(want ? err && !strcmp(err, want) : !err);
        assert(mapped == released);
        if (test == FAIL_DEVICE || test == IGPU || test == WRONG_BOARD)
            assert(requests == 1 && !created);
        else if (test == FAIL_GFX)
            assert(requests == 2 && !created);
        else if (test == PROBE || test == FAIL_DMA || test == NO_BLOCKS || test == NO_RING)
            assert(requests == 3 && !created);
        assert(submitted == (test == OK || test >= NO_FENCE));
        assert(waited == (test == OK || test >= TIMEOUT));
        assert(retries == (test == TIMEOUT));
        assert(!andrm_close(fd) && opened == closed);
    }
    printf("Host only: 11 open refusals and %u XTX-04 scenarios passed via andrm and gate checks\n", (unsigned)replayed);
    check_waits();
    /* Fail each CPU mapping. andrm returns MAP_FAILED and map_bo returns
     * NULL. The fixture's drop() checks every unique address in order. */
    test = OK;
    for (fail_map = 1; fail_map <= NOBJ; fail_map++) {
        created = mapped = released = submitted = waited = requests = 0;
        lists = map_attempts = 0;
        int fd = xtx_open_node();
        assert(fd >= 0 && andrm_is(fd));
        struct transport t = {fd, andrm_ioctl, map_bo, unmap_bo};
        const char *err = run_copy(&t, 1, 123);
        assert(err && !strcmp(err, "private buffer allocation, mapping or identity failed"));
        assert(created == fail_map && map_attempts == fail_map);
        assert(mapped == fail_map - 1 && released == mapped);
        assert(!lists && !submitted && !waited);
        assert(!andrm_close(fd) && opened == closed);
        printf("Mock map failure %u: creates=%u attempts=%u releases=%u submissions=%u waits=%u\n",
               fail_map, created, map_attempts, released, submitted, waited);
    }
    return 0;
}
