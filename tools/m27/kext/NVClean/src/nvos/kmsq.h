/* kmsq.h: part of kms.c. The lock NVKMS runs under, with a record of who has it, and the one thread that runs NVKMS's timers and events.
 *
 * As NVIDIA's own layer on Linux does it (kernel-open/nvidia-modeset/nvidia-modeset-linux.c, MIT): one worker with one list (nvkms_kthread_q :570),
 * timers that are due go onto it (:1043-1220), and so does the kernel API's event (:857), which isn't put there twice. A thread for each timer, as
 * it was here, means a blocked thread for each one that comes while the lock is held: xnu panics at 500 of them ("thread_call group 'kernel'
 * reached max thread cap"). Now they wait in the list.
 * SPDX-License-Identifier: MIT */

/* ---- the lock --------------------------------------------------------------------------------------------------- */
/* Somebody waits for more than two seconds: two lines say who has it and what he does. Told by a timer that the first one who has to wait starts;
 * it needs neither the worker (who may be the one that waits) nor the record's disk. */
#define KMS_LONG_NS 2000000000ULL
enum { KMS_OWN, KMS_RM, KMS_SLEEPS, KMS_SEMA };
static mk_mutex *kms_lock;
static struct {
    volatile NvU64 thread, since;       /* the holder, and since when; thread 0: nobody */
    volatile NvU64 wanted;              /* since when somebody waits for this holder; 0: nobody does */
    const char *volatile who, *volatile detail;
    volatile NvU32 no;
    volatile NvU32 serial, told;        /* told: the holder there are lines about */
    volatile int waiting, armed;
    volatile int step;
    const char *volatile rm_op;         /* his last call into RM; NULL: none yet */
    volatile NvU32 rm_what, rm_status, us, looks, naps;
    volatile NvU64 rm_at;
    mk_timer *watch;
    unsigned times;                     /* the watch's own, like the next */
    NvU64 next;                         /* the next lines about this holder once somebody has waited this long */
} kms_held;

static void kms_watch_arm(NvU64 ns) { mk_timer_arm(kms_held.watch, ns / 1000 + 1); }

static void kms_take(const char *who, NvU32 no, const char *detail)
{
    if (!mk_mutex_trylock(kms_lock)) {
        NvU64 none = 0;
        int off = 0;
        __atomic_add_fetch(&kms_held.waiting, 1, __ATOMIC_SEQ_CST);
        __atomic_compare_exchange_n(&kms_held.wanted, &none, mk_now_ns(), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        if (kms_held.watch && __atomic_compare_exchange_n(&kms_held.armed, &off, 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) kms_watch_arm(KMS_LONG_NS);
        mk_mutex_lock(kms_lock);
        __atomic_sub_fetch(&kms_held.waiting, 1, __ATOMIC_SEQ_CST);
    }
    kms_held.since = mk_now_ns();
    kms_held.wanted = kms_held.waiting ? kms_held.since : 0;
    kms_held.who = who; kms_held.detail = detail; kms_held.no = no;
    kms_held.step = KMS_OWN; kms_held.rm_op = NULL; kms_held.looks = kms_held.naps = 0;
    kms_held.serial++;
    kms_held.thread = mk_thread_id();
}

static void kms_give(void)
{
    const NvU64 held = mk_now_ns() - kms_held.since;
    const int told = kms_held.told == kms_held.serial;
    const char *who = kms_held.who, *detail = kms_held.detail;
    const NvU32 no = kms_held.no;
    kms_held.thread = 0;
    kms_held.wanted = 0;
    mk_mutex_unlock(kms_lock);
    if (!told) return;
    mk_log("display lock: given back by %s %d (%s) after %llu ms", who, (int)no, detail, (unsigned long long)(held / 1000000));
    mk_trace_error("display lock: given back by %s %d after %llu ms", who, (int)no, (unsigned long long)(held / 1000000));
}

/* The kernel API's own calls into RM go without the lock and are nobody's step. */
static int kms_mine(void) { return kms_held.thread == mk_thread_id(); }

/* The holder's fields are read without his lock: a line may mix two holders for a moment, never read anything that is gone (names are constants). */
static void kms_tell(NvU64 waited)
{
    const NvU64 now = mk_now_ns();
    const char *detail = kms_held.detail, *op = kms_held.rm_op, *how;
    char a[160], b[160];
    kms_held.told = kms_held.serial;
    nvkms_snprintf(a, sizeof(a), "display lock: held for %llu ms by %s %d (%s); %d wait, for %llu ms; %u in the list", (unsigned long long)((now - kms_held.since) / 1000000),
                kms_held.who, (int)kms_held.no, detail, kms_held.waiting, (unsigned long long)(waited / 1000000), kmsq_length());
    switch (kms_held.step) {
    case KMS_RM: how = "inside RM"; break;
    case KMS_SLEEPS: how = "in a delay"; break;
    case KMS_SEMA: how = "waits for a semaphore"; break;
    default: how = "in NVKMS's own code"; break;
    }
    if (op) nvkms_snprintf(b, sizeof(b), "display lock: he is %s; last RM call %s 0x%x -> 0x%x, %llu ms ago; since then %u looks at the clock, %u naps", how, op, kms_held.rm_what,
                        kms_held.rm_status, (unsigned long long)((now - kms_held.rm_at) / 1000000), kms_held.looks, kms_held.naps);
    else nvkms_snprintf(b, sizeof(b), "display lock: he is %s; no RM call yet; %u looks at the clock, %u naps", how, kms_held.looks, kms_held.naps);
    mk_log("%s", a); mk_log("%s", b);           /* first: the record may wait for the disk */
    mk_trace_error("%s", a); mk_trace_error("%s", b);
}

/* One look at a time: `armed` is its ticket. */
static void kms_watch(void *arg)
{
    for (;;) {
        const NvU64 wanted = kms_held.wanted, now = mk_now_ns();
        int off = 0;
        if (kms_held.waiting && wanted) {
            const NvU64 waited = now > wanted ? now - wanted : 0;
            NvU64 rest;
            if (kms_held.told != kms_held.serial) { kms_held.times = 0; kms_held.next = KMS_LONG_NS; }
            if (waited >= kms_held.next) {
                kms_tell(waited);
                /* again after 4, 8, 16 ... s, at last once a minute: where he is then tells a loop from a call that hangs */
                if (kms_held.times < 5) kms_held.times++;
                kms_held.next = waited + (kms_held.times < 5 ? KMS_LONG_NS << kms_held.times : 60000000000ULL);
            }
            rest = kms_held.next - waited;
            kms_watch_arm(rest < KMS_LONG_NS ? rest : KMS_LONG_NS);     /* never longer: there may be another holder by then */
            return;
        }
        __atomic_store_n(&kms_held.armed, 0, __ATOMIC_SEQ_CST);
        if (!kms_held.waiting || !__atomic_compare_exchange_n(&kms_held.armed, &off, 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return;
        if (!kms_held.wanted) { kms_watch_arm(100000000); return; }    /* he is on his way in */
    }
}

/* ---- the list ---------------------------------------------------------------------------------------------------- */
/* Its lock is taken for a few instructions only and nothing is taken under it: RM's callbacks add timers with RM's locks held, NVKMS adds and frees
 * them under kms_lock. */
struct kmsq_item {
    struct kmsq_item *next, *prev;
    NvU64 due;
    void (*run)(struct kmsq_item *i, int go);   /* go 0: the card is lost, only tidy up. May free the item. */
    int listed;
};
static struct {
    mk_mutex *lock;
    struct kmsq_item *first, *last;             /* by the time they are due, those of the same time in the order they came */
    struct kmsq_item *running;                  /* only compared, it may be freed already */
    NvU64 thread;
    volatile NvU32 n;
    int leaving;                                /* somebody waits for `running` to end */
} kmsq;

static NvU32 kmsq_length(void) { return kmsq.n; }

static void kmsq_out(struct kmsq_item *i)
{
    if (i->prev) i->prev->next = i->next; else kmsq.first = i->next;
    if (i->next) i->next->prev = i->prev; else kmsq.last = i->prev;
    i->next = i->prev = NULL;
    i->listed = 0;
    kmsq.n--;
}

/* An item that is in the list already stays where it is. One that runs right now is put there again. */
static void kmsq_add(struct kmsq_item *i, NvU64 us)
{
    struct kmsq_item *before;
    mk_mutex_lock(kmsq.lock);
    if (!i->listed) {
        i->due = mk_now_ns() + us * 1000;
        for (before = kmsq.last; before && before->due > i->due; before = before->prev) { }
        i->prev = before;
        i->next = before ? before->next : kmsq.first;
        if (i->next) i->next->prev = i; else kmsq.last = i;
        if (before) before->next = i; else kmsq.first = i;
        i->listed = 1;
        kmsq.n++;
        if (!before) mk_wakeup(&kmsq.first, 0);
    }
    mk_mutex_unlock(kmsq.lock);
}

/* 1: it was in the list and will not run. Never waits. */
static int kmsq_cancel(struct kmsq_item *i)
{
    int was;
    mk_mutex_lock(kmsq.lock);
    was = i->listed;
    if (was) kmsq_out(i);
    mk_mutex_unlock(kmsq.lock);
    return was;
}

/* After this nothing of it runs any more. Not with kms_lock held; the worker itself doesn't wait for itself. */
static void kmsq_drop(struct kmsq_item *i)
{
    mk_mutex_lock(kmsq.lock);
    if (i->listed) kmsq_out(i);
    while (kmsq.running == i && mk_thread_id() != kmsq.thread) {
        kmsq.leaving++;
        mk_mutex_sleep(kmsq.lock, &kmsq.running, 0);
        kmsq.leaving--;
    }
    mk_mutex_unlock(kmsq.lock);
}

struct kmsq_turn { struct kmsq_item *i; int go; };
static void kmsq_run(void *arg) { struct kmsq_turn *t = arg; t->i->run(t->i, t->go); }

static void kmsq_worker(void *arg)
{
    kmsq.thread = mk_thread_id();
    for (;;) {
        struct kmsq_turn t;
        NvU64 now;
        mk_mutex_lock(kmsq.lock);
        while (!kmsq.first || kmsq.first->due > (now = mk_now_ns()))
            mk_mutex_sleep(kmsq.lock, &kmsq.first, kmsq.first ? (kmsq.first->due - now) / 1000 + 1 : 0);
        mk_mutex_unlock(kmsq.lock);
        /* The gate comes first, so that over a sleep they are all still in the list and can be taken out of it. */
        t.go = nvc_gate_enter(&kms_gate, 1, nvc_gate_nap);
        mk_mutex_lock(kmsq.lock);
        t.i = kmsq.first && kmsq.first->due <= mk_now_ns() ? kmsq.first : NULL;
        if (t.i) kmsq_out(t.i);
        kmsq.running = t.i;
        mk_mutex_unlock(kmsq.lock);
        if (t.i) mk_stack_run(MK_STACK_TIMER, kmsq_run, &t);
        mk_mutex_lock(kmsq.lock);
        kmsq.running = NULL;
        if (kmsq.leaving) mk_wakeup(&kmsq.running, 1);
        mk_mutex_unlock(kmsq.lock);
        if (t.go) nvc_gate_leave(&kms_gate);
    }
}

/* 1: the lock and the worker are there. The worker stays: the kext is never unloaded once a thread of ours ran (keep.cpp). */
static int kmsq_start(void)
{
    static int runs;
    if (!kms_lock) kms_lock = mk_mutex_alloc();
    if (!kmsq.lock) kmsq.lock = mk_mutex_alloc();
    if (!kms_held.watch) kms_held.watch = mk_timer_alloc(kms_watch, NULL);
    if (!kms_lock || !kmsq.lock) return 0;
    if (!runs && mk_thread_start(kmsq_worker, NULL)) { mk_log("display: no thread for the timers"); return 0; }
    runs = 1;
    return 1;
}
