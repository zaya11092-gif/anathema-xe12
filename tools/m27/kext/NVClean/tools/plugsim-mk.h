/* plugsim-mk.h: the kernel's and the resource manager's side for plugsim.c, as far as kms.c asks. SPDX-License-Identifier: MIT */
#include <sched.h>

struct mk_mutex { pthread_mutex_t m; };
static int talk;                                /* a word on the command line: the driver's own lines too */
static nvc_dev the_dev = { .bar1_ok = 1 };
nvc_dev *nvc_the_dev = &the_dev;

uint64_t mk_now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return ((uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec) * SPEED; }
static volatile int pieces;                      /* of memory that somebody has */
void *mk_alloc(size_t n) { __sync_fetch_and_add(&pieces, 1); return calloc(1, n); }
void mk_free(void *p, size_t n) { (void)n; if (p) __sync_fetch_and_sub(&pieces, 1); free(p); }
void *mk_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
void *mk_memmove(void *d, const void *s, size_t n) { return memmove(d, s, n); }
void *mk_memset(void *d, int c, size_t n) { return memset(d, c, n); }
int mk_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
int mk_vsnprintf(char *b, size_t n, const char *f, va_list ap) { return vsnprintf(b, n, f, ap); }
mk_mutex *mk_mutex_alloc(void) { mk_mutex *m = calloc(1, sizeof(*m)); pthread_mutex_init(&m->m, NULL); return m; }
void mk_mutex_free(mk_mutex *m) { free(m); }
void mk_mutex_lock(mk_mutex *m) { pthread_mutex_lock(&m->m); }
int mk_mutex_trylock(mk_mutex *m) { return !pthread_mutex_trylock(&m->m); }
void mk_mutex_unlock(mk_mutex *m) { pthread_mutex_unlock(&m->m); }
/* as in the kernel: a wake-up goes to those who sleep on that event, one that comes before the wait is lost, and the lock isn't needed to send one */
struct sleeper { struct sleeper *next; void *ev; int up; pthread_cond_t c; };
static struct sleeper *sleepers;
static pthread_mutex_t sleepers_m = PTHREAD_MUTEX_INITIALIZER;
int mk_mutex_sleep(mk_mutex *m, void *ev, uint64_t us)
{
    struct sleeper me = { .ev = ev }, **p;
    struct timespec t;
    int r = 0;
    if (us) us = us / SPEED + 1;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += (time_t)(us / 1000000); t.tv_nsec += (long)(us % 1000000) * 1000;
    if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    pthread_cond_init(&me.c, NULL);
    pthread_mutex_lock(&sleepers_m);
    me.next = sleepers; sleepers = &me;
    pthread_mutex_unlock(&m->m);
    while (!me.up && !r) r = us ? pthread_cond_timedwait(&me.c, &sleepers_m, &t) : pthread_cond_wait(&me.c, &sleepers_m);
    for (p = &sleepers; *p != &me; p = &(*p)->next) { }
    *p = me.next;
    pthread_mutex_unlock(&sleepers_m);
    pthread_cond_destroy(&me.c);
    pthread_mutex_lock(&m->m);
    return me.up;
}
void mk_wakeup(void *ev, int all)
{
    struct sleeper *s;
    pthread_mutex_lock(&sleepers_m);
    for (s = sleepers; s; s = s->next) if (s->ev == ev && !s->up) { s->up = 1; pthread_cond_signal(&s->c); if (!all) break; }
    pthread_mutex_unlock(&sleepers_m);
}
void mk_sleep_ms(uint32_t ms) { nap((int)ms); }
void mk_delay_us(uint64_t us) { (void)us; }
void mk_yield(void) { sched_yield(); }
static volatile uint64_t arg_heads;                     /* headsim.c: nvc_heads */
static int arg_swap;                                    /* nvc_mock_swap */
static int arg_lower, boot_died;                        /* nvc_lower; the start before this one did not finish */
int mk_boot_died(void) { return boot_died; }
uint64_t mk_boot_arg(const char *n, uint64_t def)
{
    if (arg_swap && !strcmp(n, "nvc_mock_swap")) return 1;
    if (arg_lower && !strcmp(n, "nvc_lower")) return 1;
    return arg_heads && !strcmp(n, "nvc_heads") ? arg_heads : def;
}
extern int sim_mock;
int mk_boot_screen(mk_screen *s)
{
    if (!sim_mock) return 0;
    memset(s, 0, sizeof(*s));
    s->base = the_dev.desc.bar[1].phys; s->width = 1280; s->height = 800; s->pitch = 5120;
    return 1;
}
void mk_backtrace(void) {}
int mk_desktop_offered(void) { return 1; }
uint64_t mk_mapped_phys(const void *va) { return (uint64_t)(uintptr_t)va; }
void *mk_map_phys(uint64_t p, uint64_t n, int c) { (void)p; (void)c; return calloc(1, n); }
void mk_unmap(void *va) { (void)va; }
void mk_picture_on(void *va, uint32_t pitch, uint32_t w, uint32_t h, const char *t) { (void)va; (void)pitch; (void)w; (void)h; (void)t; }
void mk_picture_off(void) {}
uint32_t mk_stack_low(void) { return 0; }
void mk_stack_mark(void) {}
void mk_stack_probe(const char *w) { (void)w; }
void mk_stack_run(int kind, mk_thread_fn *fn, void *arg) { (void)kind; fn(arg); }
uint64_t mk_thread_id(void) { return (uint64_t)pthread_self(); }
void mk_trace_sync(int a, int b) { (void)a; (void)b; }
#define SAY(f) void f(const char *fmt, ...) { va_list ap; if (!talk) return; va_start(ap, fmt); printf("%8.3f ", (double)(mk_now_ns() / 1000000 % 10000000) / 1000); vprintf(fmt, ap); va_end(ap); putchar('\n'); }
/* the driver's log; the test counts the lines that have `look_for` in them */
static const char *volatile look_for, *volatile look_way, *volatile look_text;
static volatile int found, found_way, found_text;
static volatile int refusals;                          /* lines about a monitor there is no room for */
void mk_log(const char *fmt, ...)
{
    char b[512]; va_list ap; const char *f = look_for;
    va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    if (f && strstr(b, f)) found++;
    if (look_way && strstr(b, look_way)) found_way++;
    if (look_text && strstr(b, look_text)) found_text++;
    if (strstr(b, "stays dark")) refusals++;
    if (talk) printf("%8.3f %s\n", (double)(mk_now_ns() / 1000000 % 10000000) / 1000, b);
}
SAY(mk_trace) SAY(mk_trace_all) SAY(mk_trace_error) SAY(mk_trace_pin) SAY(mk_trace_pin_error)

#ifndef SIM_TIMERS              /* timercheck.c has some that run */
struct mk_timer { int x; };
mk_timer *mk_timer_alloc(mk_thread_fn *f, void *a) { (void)f; (void)a; return calloc(1, sizeof(struct mk_timer)); }
void mk_timer_arm(mk_timer *t, uint64_t us) { (void)t; (void)us; }
int mk_timer_cancel(mk_timer *t) { (void)t; return 0; }
void mk_timer_cancel_wait(mk_timer *t) { (void)t; }
void mk_timer_free(mk_timer *t) { free(t); }
#endif

int nvc_card_given_up(void) { return 0; }
void nvc_display_failed(void) {}
NvU32 nvc_enumerate_gpus(nv_gpu_info_t *i) { (void)i; return 1; }
void nvc_kapi_memory(const struct NvKmsKapiDevice *d, const struct NvKmsKapiMemory *m, NvU32 *c, NvU32 *h, NvU64 *s) { (void)d; (void)m; *c = *h = 1; *s = 1ull << 30; }
int sim_mock;                                        /* 1: the simulated card's made-up screens (kms.c) */
int nvc_mock(void) { return sim_mock; }
volatile uint32_t *sim_switch; void (*sim_changed)(void);
void mk_test_switch(const char *n, volatile uint32_t *v, void (*c)(void)) { (void)n; sim_switch = v; sim_changed = c; }
int nvc_mock_at(const char *s) { (void)s; return 0; }
int nvc_mock_injected(const char *s) { (void)s; return 0; }
int nvc_open_gpu(NvU32 id) { (void)id; return 0; }
void nvc_rmapi_op(void *o) { (void)o; }
const char *nvc_rmapi_name(void *o, NvU32 *what) { (void)o; *what = 0x730291; return "control"; }
NvU32 nvc_rmapi_status(void *o) { (void)o; return 0x31; }
void nvc_stage(const char *s) { (void)s; }
int nvc_start_done(void) { return 1; }
int nvc_start_late(void) { return 0; }
void nvc_steps_begin(void) {}
void nvc_steps_end(void) {}
int nvc_steps_stage(const char *n) { (void)n; return 0; }
int nvc_sync_lines(void) { return 0; }

#ifndef SIM_TIMERS
NvBool nvKmsModuleLoad(void) { return 1; }
void *nvKmsOpen(NvU32 pid, enum NvKmsClientType t, nvkms_per_open_handle_t *p) { (void)pid; (void)t; return p; }
void nvKmsClose(void *p) { (void)p; }
/* the calls under the kernel API. A set of a head as it reaches the modesetting core: the size it fetches, and where that goes on the monitor;
 * and the core's words about a mode, which go where the request says, if it says so */
static const char *volatile core_says;
NvBool nvKmsIoctl(void *p, NvU32 c, NvU64 a, const size_t n)
{
    (void)p;
    if (c == NVKMS_IOCTL_VALIDATE_MODE_INDEX) {
        struct NvKmsValidateModeIndexParams *v = (void *)(uintptr_t)a;
        if (v->request.pInfoString && core_says) snprintf((char *)(uintptr_t)v->request.pInfoString, v->request.infoStringSize, "%s", core_says);
        return 1;
    }
    if (c == NVKMS_IOCTL_QUERY_DPY_DYNAMIC_DATA) { ((struct NvKmsQueryDpyDynamicDataParams *)(uintptr_t)a)->reply.maxPixelClockKHz = 600000; return 1; }
    if (c != NVKMS_IOCTL_SET_MODE || n != sizeof(struct NvKmsSetModeParams)) return 0;
    const struct NvKmsSetModeOneDispRequest *d = &((const struct NvKmsSetModeParams *)(uintptr_t)a)->request.disp[0];
    const NvU32 h = (NvU32)__builtin_ctz(d->requestedHeadsBitMask);
    core_in = d->head[h].viewPortSizeIn;
    if (d->head[h].viewPortOutSpecified) core_out = d->head[h].viewPortOut;
    else { memset(&core_out, 0, sizeof(core_out)); core_out.width = d->head[h].mode.timings.hVisible; core_out.height = d->head[h].mode.timings.vVisible; }
    return 1;
}
void nvKmsKapiHandleEventQueueChange(struct NvKmsKapiDevice *d) { (void)d; }
#endif
NvS32 os_string_compare(const char *a, const char *b) { return strcmp(a, b); }

struct run { mk_thread_fn *fn; void *arg; };
static void *run_it(void *x) { struct run r = *(struct run *)x; free(x); r.fn(r.arg); return NULL; }
int mk_thread_start(mk_thread_fn *fn, void *arg)
{
    struct run *r = malloc(sizeof(*r));
    pthread_t t;
    r->fn = fn; r->arg = arg;
    if (pthread_create(&t, NULL, run_it, r)) { free(r); return -1; }
    pthread_detach(t);
    return 0;
}
