/* timercheck.c: NVKMS's lock, timers and events (src/nvos/kms.c with kmsq.h) on this machine: somebody who keeps the lock for long, a client that goes,
 * a sleep. The kernel's thread calls are modelled as they are: each one that fires has a thread, and xnu panics when 500 of them are blocked.
 * Proves what the driver does with its threads, nothing about a card. SPDX-License-Identifier: MIT */
#include "../src/nvos/kms.c"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define SIM_TIMERS

enum { SPEED = 4 };                                     /* the driver's clock against the wall's */
static int bad;
static void nap(int ms) { usleep((useconds_t)(ms * 1000 / SPEED)); }
#define IS(e, want) do { long g_ = (long)(e), w_ = (long)(want); if (g_ != w_) { printf("timercheck:%d: " #e " is %ld, not %ld\n", __LINE__, g_, w_); bad++; } } while (0)
#define UNDER(e, most) do { long g_ = (long)(e), w_ = (long)(most); if (g_ > w_) { printf("timercheck:%d: " #e " is %ld, more than %ld\n", __LINE__, g_, w_); bad++; } } while (0)
#define WITHIN(e, ms) do { int n_ = (ms); while (!(e) && n_ > 0) { nap(5); n_ -= 5; } if (!(e)) { printf("timercheck:%d: " #e " not within %d ms\n", __LINE__, (int)(ms)); bad++; } } while (0)
static struct NvKmsSize core_in __attribute__((unused));
#include "plugsim-mk.h"
#undef main

/* ---- thread calls: one that is armed again before it fires moves; one that runs can be armed and run a second time beside the first */
enum { CAP = 500 };
struct mk_timer { mk_timer *next; mk_thread_fn *fn; void *arg; uint64_t due; int armed, runs, gone; };
static mk_timer *calls;
static pthread_mutex_t calls_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t calls_c = PTHREAD_COND_INITIALIZER;
static volatile int busy, busiest, capped;
static void call_off(mk_timer *t) { mk_timer **p; for (p = &calls; *p != t; p = &(*p)->next) { } *p = t->next; t->armed = 0; }
static void *call_run(void *x)
{
    mk_timer *t = x;
    t->fn(t->arg);
    pthread_mutex_lock(&calls_m);
    busy--;
    if (!--t->runs && t->gone) free(t);
    pthread_cond_broadcast(&calls_c);
    pthread_mutex_unlock(&calls_m);
    return NULL;
}
static void *calls_go(void *x)
{
    pthread_attr_t a;
    pthread_attr_init(&a); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED); pthread_attr_setstacksize(&a, 256 << 10);
    for (;; usleep(200)) {
        mk_timer *t, *next;
        const uint64_t now = mk_now_ns();
        pthread_mutex_lock(&calls_m);
        for (t = calls; t; t = next) {
            pthread_t p;
            next = t->next;
            if (t->due > now) continue;
            if (busy >= CAP) { if (!capped++) printf("timercheck: PANIC thread_call group 'kernel' reached max thread cap (%d)\n", CAP); break; }
            call_off(t); t->runs++;
            if (++busy > busiest) busiest = busy;
            if (pthread_create(&p, &a, call_run, t)) { printf("timercheck: no thread, NOT RUN\n"); exit(2); }
        }
        pthread_mutex_unlock(&calls_m);
    }
    return x;
}
mk_timer *mk_timer_alloc(mk_thread_fn *f, void *a) { mk_timer *t = calloc(1, sizeof(*t)); t->fn = f; t->arg = a; return t; }
void mk_timer_arm(mk_timer *t, uint64_t us)
{
    pthread_mutex_lock(&calls_m);
    if (!t->armed) { mk_timer **p; for (p = &calls; *p; p = &(*p)->next) { } *p = t; t->next = NULL; t->armed = 1; }
    t->due = mk_now_ns() + us * 1000;
    pthread_mutex_unlock(&calls_m);
}
int mk_timer_cancel(mk_timer *t) { int was; pthread_mutex_lock(&calls_m); was = t->armed; if (was) call_off(t); pthread_mutex_unlock(&calls_m); return was; }
void mk_timer_cancel_wait(mk_timer *t) { pthread_mutex_lock(&calls_m); if (t->armed) call_off(t); while (t->runs) pthread_cond_wait(&calls_c, &calls_m); pthread_mutex_unlock(&calls_m); }
void mk_timer_free(mk_timer *t) { pthread_mutex_lock(&calls_m); if (t->armed) call_off(t); if (t->runs) t->gone = 1; else free(t); pthread_mutex_unlock(&calls_m); }

/* ---- the modesetting core */
static volatile int in_core, asleep, hold, held, look_ms = 1;
static void (*volatile inside)(void);                   /* done under the lock, in an ioctl */
static void enter(const char *who) { if (__sync_add_and_fetch(&in_core, 1) != 1) { printf("timercheck: %s beside somebody else in the core\n", who); bad++; } if (asleep) { printf("timercheck: %s while the machine sleeps\n", who); bad++; } }
static void leave(void) { __sync_fetch_and_sub(&in_core, 1); }
NvBool nvKmsModuleLoad(void) { return 1; }
void *nvKmsOpen(NvU32 pid, enum NvKmsClientType t, nvkms_per_open_handle_t *p) { (void)pid; (void)t; return p; }
void nvKmsClose(void *p) { (void)p; enter("close"); leave(); }
void nvKmsSuspend(NvU32 id) { (void)id; enter("suspend"); leave(); asleep = 1; }
void nvKmsResume(NvU32 id) { (void)id; asleep = 0; }
void nvKmsKapiSuspendResume(NvBool on) { (void)on; }
void *nvc_kapi_map(const struct NvKmsKapiDevice *d, const struct NvKmsKapiMemory *m, NvU64 b) { (void)d; (void)m; (void)b; return NULL; }
NvBool nvKmsKapiGetFunctionsTableInternal(struct NvKmsKapiFunctionsTable *t) { memset(t, 0, sizeof(*t)); return 1; }
NvBool nvKmsIoctl(void *p, NvU32 c, NvU64 a, const size_t n)
{
    (void)p; (void)a; (void)n;
    enter("an ioctl");
    if (c == NVKMS_IOCTL_QUERY_DPY_DYNAMIC_DATA) {
        if (inside) inside();
        nvkms_call_rm(NULL);
        for (held = 1; hold; ) { nvkms_get_usec(); nap(look_ms); }
        held = 0;
    }
    leave();
    return 1;
}
struct client { volatile int events, together, ms, again; struct nvkms_per_open *p; char pad[64]; };
void nvKmsKapiHandleEventQueueChange(struct NvKmsKapiDevice *d)
{
    struct client *c = (void *)d;
    if (__sync_add_and_fetch(&c->together, 1) != 1) { static int said; if (!said++) printf("timercheck: the kernel API's event runs beside itself\n"); bad++; }
    nvkms_ioctl_from_kapi(c->p, NVKMS_IOCTL_GET_NEXT_EVENT, NULL, 0);
    if (c->ms) nap(c->ms);
    if (c->again && !__sync_fetch_and_sub(&c->again, 1)) c->again = 0;
    __sync_fetch_and_add(&c->events, 1);
    __sync_fetch_and_sub(&c->together, 1);
}
/* the rest of what kms.c links */
int nvc_accel_drain(NvU32 ms) { (void)ms; return 0; }
NV_STATUS NV_API_CALL os_allocate_temporary_file(void **f, NvU64 n) { (void)f; (void)n; return NV_ERR_GENERIC; }
void NV_API_CALL os_close_file(void *f) { (void)f; }
NV_STATUS NV_API_CALL os_write_file(void *f, NvU8 *b, NvU64 n, NvU64 at) { (void)f; (void)b; (void)n; (void)at; return NV_ERR_GENERIC; }
NV_STATUS NV_API_CALL os_read_file(void *f, NvU8 *b, NvU64 n, NvU64 at) { (void)f; (void)b; (void)n; (void)at; return NV_ERR_GENERIC; }

/* ---- the tests' own timers: each notes that it ran */
enum { MANY = 8192 };
static volatile NvU32 ran_no[MANY];
static volatile uint64_t ran_at[MANY];
static volatile int ran;
static void note(void *data, NvU32 no)
{
    const int i = __sync_fetch_and_add(&ran, 1);
    enter("a timer");
    if (data) (*(volatile int *)data)++;                /* gone after a free: the address sanitizer sees it */
    if (i < MANY) { ran_no[i] = no; ran_at[i] = mk_now_ns(); }
    leave();
}
static nvkms_timer_handle_t *own;
static void frees_itself(void *data, NvU32 no) { note(data, no); nvkms_free_timer(own); own = NULL; }

static struct client *cl;
static void *ioctl6(void *x) { nvkms_ioctl_from_kapi(cl->p, NVKMS_IOCTL_QUERY_DPY_DYNAMIC_DATA, NULL, 0); return x; }
static pthread_t holder;
static void hold_on(void) { hold = 1; pthread_create(&holder, NULL, ioctl6, NULL); WITHIN(held, 2000); }
static void let_go(void) { hold = 0; pthread_join(holder, NULL); }

static struct client *client(void) { struct client *c = calloc(1, sizeof(*c)); c->p = nvkms_open_from_kapi((void *)c); return c; }
static void client_gone(struct client *c) { nvkms_close_from_kapi(c->p); free(c); }
static void started(const char *what) { ran = 0; busiest = busy; if (talk) printf("---- %s\n", what); }

static nvkms_timer_handle_t *some[64];
static void free_some(void) { for (int i = 0; i < 64; i++) nvkms_free_timer(some[i]); }
static void order_and_delays(void)
{
    static const int ms[] = { 300, 100, 200, 0, 0, 100, 400, 0 }, want[] = { 3, 4, 7, 1, 5, 2, 0, 6 };
    enum { N = 8 };
    nvkms_timer_handle_t *t[N];
    uint64_t t0[N];
    int one = 0;
    started("order and delays");
    hold_on();                                          /* nobody runs before all are there */
    for (int i = 0; i < N; i++) { t0[i] = mk_now_ns(); t[i] = nvkms_alloc_timer(note, &one, (NvU32)i, (NvU64)ms[i] * 1000); }
    let_go();
    WITHIN(ran == N, 3000);
    nap(100); IS(ran, N); IS(one, N);
    for (int i = 0; i < N; i++) {
        const long late = (long)((ran_at[i] - t0[ran_no[i]]) / 1000000) - ms[ran_no[i]];
        IS(ran_no[i], want[i]);
        IS(late >= 0, 1); UNDER(late, 600);             /* a loaded machine is late; early is wrong */
        nvkms_free_timer(t[i]);
    }
    /* one that is due before the one the thread sleeps for */
    started("a sooner one");
    t[0] = nvkms_alloc_timer(note, &one, 0, 1500000);
    nap(200);
    t[1] = nvkms_alloc_timer(note, &one, 1, 100000);
    nap(700); IS(ran, 1); IS(ran_no[0], 1);
    WITHIN(ran == 2, 3000);
    nvkms_free_timer(t[0]); nvkms_free_timer(t[1]);
}

int main(int argc, char **argv)
{
    pthread_t th;
    int base, i;
    (void)argv; talk = argc > 1; setvbuf(stdout, NULL, _IOLBF, 0);
    pthread_create(&th, NULL, calls_go, NULL);
    IS(kms_start(), 1);
    plug_lock = mk_mutex_alloc();
    cl = client();
    base = pieces;

    order_and_delays();
    IS(pieces, base);

    {   /* the lock is kept for 20 s and 60 times a second somebody wants a timer and says that there are events */
        struct nvkms_ref_ptr *ref;
        int one = 0, e0 = cl->events;
        uint64_t t0;
        started("20 s with the lock held");
        ref = nvkms_alloc_ref_ptr(&one);
        look_for = "display lock: held for"; look_way = "nvkms ioctl 6 (monitor, dynamic)"; look_text = "last RM call control 0x730291 -> 0x31";
        hold_on();
        t0 = mk_now_ns();
        for (i = 0; i < 1200; i++) {
            const uint64_t at = t0 + (uint64_t)(i + 1) * 1000000000 / 60, now = mk_now_ns();
            nvkms_alloc_timer_with_ref_ptr(note, ref, (NvU32)i, 0);
            nvkms_event_queue_changed(cl->p, NV_TRUE);
            if (i == 60) IS(found, 0);                  /* a second is nothing to talk about */
            if (i == 240) { IS(found, 1); UNDER(1, found_way); UNDER(1, found_text); }     /* after 4 s who, and where */
            if (at > now) usleep((useconds_t)((at - now) / 1000 / SPEED));
        }
        IS(ran, 0);
        printf("timercheck: the lock held for %.1f s, %d timers and events: at most %d thread calls blocked at once\n", (double)(mk_now_ns() - t0) / 1e9, 2 * i, busiest);
        UNDER(busiest, 2); IS(capped, 0);
        IS(found, 3);                                   /* after 2, 6 and 14 s */
        found_way = 0; look_way = "display lock: given back by nvkms ioctl 6";
        let_go();
        WITHIN(ran == 1200, 8000); nap(200);
        IS(ran, 1200); IS(one, 1200);
        for (i = 0; i < 1200; i++) if (ran_no[i] != (NvU32)i) { printf("timercheck: number %u ran as the %dth\n", ran_no[i], i); bad++; break; }
        IS(cl->events > e0, 1); UNDER(cl->events - e0, 3);      /* one report for all of them */
        IS(found_way, 1);
        nvkms_free_ref_ptr(ref);
        IS(pieces, base);
        found = 0;
    }

    {   /* many who hold it for a second each: nobody of them is a culprit */
        started("a busy lock");
        for (i = 0; i < 5; i++) { nvkms_event_queue_changed(cl->p, NV_TRUE); hold_on(); nvkms_event_queue_changed(cl->p, NV_TRUE); nap(1000); let_go(); }
        IS(found, 0);
    }
    {   /* two wait already when the lock goes from one to the next, and that one keeps it */
        pthread_t two[2];
        started("the second one keeps it");
        mk_mutex_lock(kms_lock);
        hold = 1;
        for (i = 0; i < 2; i++) pthread_create(&two[i], NULL, ioctl6, NULL);
        nap(1000);
        kms_give();
        nap(1000); IS(found, 0);                        /* he has it for a second only */
        nap(2000); IS(found, 1);
        hold = 0;
        for (i = 0; i < 2; i++) pthread_join(two[i], NULL);
        look_for = look_way = look_text = NULL;
    }

    {   /* free: before it is due, while its thread waits for the lock the caller has, in its own callback, after it ran */
        int one = 0;
        started("cancel");
        for (int k = 0; k < 50; k++) {
            for (i = 0; i < 64; i++) some[i] = nvkms_alloc_timer(note, &one, 7, i & 1 ? 0 : 50000);
            inside = NULL;
            nap(k % 5); inside = free_some; ioctl6(NULL); inside = NULL;
        }
        i = ran; nap(300); IS(ran, i);
        IS(pieces, base);
        /* sure to be waiting for the lock */
        ran = 0;
        {
            volatile int gone = 0;
            nvkms_timer_handle_t *t;
            mk_mutex_lock(kms_lock);
            t = nvkms_alloc_timer(note, (void *)&gone, 1, 0);
            nap(200);
            nvkms_free_timer(t);
            mk_mutex_unlock(kms_lock);
            nap(200);
            IS(ran, 0); IS(pieces, base);
        }
        {   /* its object goes while it waits: not called, and nothing stays */
            struct nvkms_ref_ptr *ref = nvkms_alloc_ref_ptr(&one);
            mk_mutex_lock(kms_lock);
            nvkms_alloc_timer_with_ref_ptr(note, ref, 1, 0);
            nap(200);
            nvkms_free_ref_ptr(ref);
            mk_mutex_unlock(kms_lock);
            nap(200);
            IS(ran, 0); IS(pieces, base);
        }
        mk_mutex_lock(kms_lock); own = nvkms_alloc_timer(frees_itself, &one, 2, 0); mk_mutex_unlock(kms_lock);
        WITHIN(!own, 1000); nap(50); IS(ran, 1); IS(pieces, base);
    }

    {   /* a client goes while the list is full, its own report in it or running */
        started("a client goes");
        for (int k = 0; k < 400; k++) {
            struct client *c = client();
            int *obj = calloc(1, sizeof(int));
            struct nvkms_ref_ptr *ref = nvkms_alloc_ref_ptr(obj);
            c->ms = k % 3;
            for (i = 0; i < 20; i++) nvkms_alloc_timer_with_ref_ptr(note, ref, 0, (NvU64)(i % 4) * 500);
            for (i = 0; i < 16; i++) some[i] = nvkms_alloc_timer(note, obj, 0, (NvU64)(i % 4) * 500);
            nvkms_event_queue_changed(c->p, NV_TRUE);
            if (k % 4) usleep((useconds_t)(k % 4) * 100);
            if (k & 1) nvkms_event_queue_changed(c->p, NV_TRUE);
            mk_mutex_lock(kms_lock);
            for (i = 0; i < 16; i++) nvkms_free_timer(some[i]);
            nvkms_free_ref_ptr(ref);
            free(obj);                                  /* from here on a timer that runs is caught */
            mk_mutex_unlock(kms_lock);
            client_gone(c);
        }
        WITHIN(pieces == base, 3000);
        IS(pieces, base);
    }

    {   /* a report that comes while the one before is worked on is not lost */
        int e0 = cl->events;
        started("a report during a report");
        cl->ms = 200;
        nvkms_event_queue_changed(cl->p, NV_TRUE);
        WITHIN(cl->together, 1000); nap(50);
        nvkms_event_queue_changed(cl->p, NV_TRUE);
        WITHIN(cl->events == e0 + 2, 3000); nap(300); IS(cl->events, e0 + 2);
        cl->ms = 0;
    }

    {   /* sleep and wake through the driver's own way: nothing runs in between, all of it after */
        struct nvkms_ref_ptr *ref;
        int one = 0;
        started("sleep and wake");
        kdev = (void *)1;
        ref = nvkms_alloc_ref_ptr(&one);
        for (int k = 0; k < 3; k++) {
            ran = 0;
            IS(nvc_display_rest(), 0);
            IS(asleep, 1);
            busiest = busy;
            for (i = 0; i < 300; i++) nvkms_alloc_timer_with_ref_ptr(note, ref, (NvU32)i, 0);
            some[0] = nvkms_alloc_timer(note, &one, 999, 0);
            nvkms_event_queue_changed(cl->p, NV_TRUE);
            nap(1000);
            IS(ran, 0); UNDER(busiest, 2);
            nvkms_free_timer(some[0]);                  /* taken away while everybody sleeps */
            IS(nvc_display_wake(), 0);
            IS(asleep, 0);
            WITHIN(ran == 300, 3000); nap(50); IS(ran, 300);
            for (i = 0; i < 300; i++) if (ran_no[i] != (NvU32)i) { printf("timercheck: after the wake number %u ran as the %dth\n", ran_no[i], i); bad++; break; }
        }
        /* the one that is due is taken away in between: the next one keeps its time */
        ran = 0;
        IS(nvc_display_rest(), 0);
        some[0] = nvkms_alloc_timer(note, &one, 0, 0);
        some[1] = nvkms_alloc_timer(note, &one, 1, 1500000);
        nap(200);
        nvkms_free_timer(some[0]);
        IS(nvc_display_wake(), 0);
        nap(500); IS(ran, 0);
        WITHIN(ran == 1, 3000); nap(50);
        nvkms_free_timer(some[1]);
        IS(pieces, base + 1);
        /* the card does not come back: nothing runs any more, nothing stays */
        ran = 0;
        i = cl->events;
        IS(nvc_display_rest(), 0);
        for (int k = 0; k < 300; k++) nvkms_alloc_timer_with_ref_ptr(note, ref, 0, 0);
        some[0] = nvkms_alloc_timer(note, &one, 999, 0);
        nvkms_event_queue_changed(cl->p, NV_TRUE);
        nap(100);
        nvc_display_lost();
        WITHIN(pieces <= base + 2, 3000); nap(100);
        IS(ran, 0); IS(cl->events, i);
        nvkms_free_timer(some[0]); nvkms_free_ref_ptr(ref);
        IS(pieces, base);
        asleep = 0;
        client_gone(cl);
    }
    printf("timercheck: %s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}
