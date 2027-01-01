/* AnathemaSandbox: the hooks that only ask for a program started through sandbox-exec, and for what it starts
 * (ANX_OWN_GIVEN in procs.h). Everybody else gets the logging stub, as before: Chromium, WebKit, app containers and
 * Apple's own profiles are asked by the hooks in sandbox.c alone. Which hook asks which operation: spec/14 §2.7; the hooks'
 * arguments: public xnu's security/mac_policy.h (xnu-12377). While no such program runs the cost is one load. */

/* the profile of the current process when it is held through sandbox-exec, with a reference; NULL: nothing to ask */
static struct anx_prof *anx_given_get(struct proc *p, struct anx_ctr **ctr, uint64_t *inst) {
    *ctr = 0;
    if (!anx_eval_on) return 0;
    lck_mtx_lock(anx_Pl);
    struct anx_proc *e = anx_proc_get(&anx_P, proc_uniqueid(p));
    struct anx_prof *f = e && e->own == ANX_OWN_GIVEN ? e->prof : 0;
    if (f) {
        f->refs++;
        if ((*ctr = e->ctr)) (*ctr)->refs++;
        if (inst) *inst = e->inst;
    }
    lck_mtx_unlock(anx_Pl);
    return f;
}
#define ANX_ANY_GIVEN() (anx_eval_on && __atomic_load_n(&anx_P.given, __ATOMIC_RELAXED) > 0)

/* a question that is not about a file; the subject is in q */
static int anx_given_ask(struct anx_sbq *q, const int *ops, int nops, const char *subj, struct proc *target) {
    struct proc *p = current_proc();
    struct anx_ctr *c;
    uint64_t inst = 0;
    struct anx_prof *f = anx_given_get(p, &c, &inst);
    if (!f) return 0;
    if (q->ask_target) {
        /* others: anybody but itself. A target that is gone or not readable is somebody else */
        int r = 1 << 3;
        if (target) {
            r = target == p ? 1 << 1 : 1 << 3;
            if (proc_pgrpid(target) == proc_pgrpid(p)) r |= 1 << 2;
            if (target != p && proc_ppid(target) == proc_pid(p)) r |= 1 << 4;
            if (proc_pid(target) == 1) r |= 1 << 6;
            lck_mtx_lock(anx_Pl);
            struct anx_proc *t = anx_proc_get(&anx_P, proc_uniqueid(target));
            if (t && t->own == ANX_OWN_GIVEN && t->inst == inst) r |= 1 << 5;
            lck_mtx_unlock(anx_Pl);
        }
        q->target_rel = (uint8_t)r;
    }
    char who[ANX_WHO];
    proc_selfname(who, sizeof who);
    int e = 0;
    for (int k = 0; k < nops && !e; k++) {
        q->op = ops[k];
        e = anx_decide_as(1, p, who, f, c, q, subj, 0, 0, 0, 0);
    }
    anx_prof_put(f, c);
    return e;
}

/* ---- files ---- */
#define ANX_GF(hook, args, stub, ...) static int anx_g_##hook args { \
    if (!ANX_ANY_GIVEN()) return anx_h_##hook stub; \
    __VA_ARGS__ }
#define U(x) ((uint64_t)(x))
#define ANX_ASK(vp, ...) do { static const int o_[] = { __VA_ARGS__ }; int e_ = anx_file_as(1, 0, o_, (int)(sizeof o_ / sizeof *o_), vp, 0, 0, 0); if (e_) return e_; } while (0)
#define ANX_ASK_X(vp, x, ...) do { static const int o_[] = { __VA_ARGS__ }; return anx_file_as(1, x, o_, (int)(sizeof o_ / sizeof *o_), vp, 0, 0, 0); } while (0)
#define ANX_ASK_NEW(dvp, cn, t, ...) do { static const int o_[] = { __VA_ARGS__ }; int e_ = (cn) ? anx_file_as(1, 0, o_, (int)(sizeof o_ / sizeof *o_), dvp, (cn)->cn_nameptr, (cn)->cn_namelen, t) : EPERM; if (e_) return e_; } while (0)

ANX_GF(vnode_check_stat, (kauth_cred_t c, kauth_cred_t fc, struct vnode *vp, void *l), (U(c), U(fc), U(vp), U(l), 0, 0),
       ANX_ASK(vp, 27); return 0;)
ANX_GF(vnode_check_getattrlist, (kauth_cred_t c, struct vnode *vp, void *l, struct attrlist *a, uint64_t o), (U(c), U(vp), U(l), U(a), o, 0),
       ANX_ASK(vp, 27); return 0;)
ANX_GF(vnode_check_listextattr, (kauth_cred_t c, struct vnode *vp, void *l), (U(c), U(vp), U(l), 0, 0, 0),
       ANX_ASK(vp, 27); return 0;)
static int anx_g_vnode_check_readlink(kauth_cred_t c, struct vnode *vp, void *l) { /* had no stub */
    if (!ANX_ANY_GIVEN()) return 0;
    ANX_ASK(vp, 27);
    return 0;
}
/* access(2)'s bits (sys/unistd.h): R_OK 4, W_OK 2, X_OK 1, and the extended ones from bit 9. The MAC framework hands them over
 * moved up by 6 (ACCESS_MODE_TO_VNODE_MASK in the published security/mac_vfs.c), whatever mac_policy.h says of the argument. */
ANX_GF(vnode_check_access, (kauth_cred_t c, struct vnode *vp, void *l, int m), (U(c), U(vp), U(l), U(m), 0, 0),
       m = (int)((unsigned)m >> 6);
       if (m & (4 | 1 << 9)) ANX_ASK(vp, 26);
       if (m & (2 | 1 << 10 | 1 << 13)) ANX_ASK(vp, 37);
       if (m & (1 | 1 << 11)) ANX_ASK(vp, 125);
       if (m & (1 << 12 | 1 << 14)) ANX_ASK(vp, 44);
       return 0;)
ANX_GF(vnode_check_getextattr, (kauth_cred_t c, struct vnode *vp, void *l, const char *n, void *u), (U(c), U(vp), U(l), U(n), U(u), 0),
       ANX_ASK_X(vp, n, 28);)
ANX_GF(vnode_check_setextattr, (kauth_cred_t c, struct vnode *vp, void *l, const char *n, void *u), (U(c), U(vp), U(l), U(n), U(u), 0),
       ANX_ASK_X(vp, n, 45);)
ANX_GF(vnode_check_deleteextattr, (kauth_cred_t c, struct vnode *vp, void *l, const char *n), (U(c), U(vp), U(l), U(n), 0, 0),
       ANX_ASK_X(vp, n, 45);)
/* the common attributes' bit for the Finder's 32 bytes is ATTR_CMN_FNDRINFO; every other one is asked as file-write* */
ANX_GF(vnode_check_setattrlist, (kauth_cred_t c, struct vnode *vp, void *l, struct attrlist *a), (U(c), U(vp), U(l), U(a), 0, 0),
       if (!a || (a->commonattr & 0x4000)) ANX_ASK(vp, 38);
       if (!a || (a->commonattr & ~0x4000u) || a->volattr || a->dirattr || a->fileattr || a->forkattr) ANX_ASK(vp, 34);
       return 0;)
ANX_GF(vnode_check_setflags, (kauth_cred_t c, struct vnode *vp, void *l, unsigned long f), (U(c), U(vp), U(l), U(f), 0, 0),
       ANX_ASK(vp, 39); return 0;)
ANX_GF(vnode_check_setmode, (kauth_cred_t c, struct vnode *vp, void *l, mode_t m), (U(c), U(vp), U(l), U(m), 0, 0),
       ANX_ASK(vp, 40); if (m & 06000) ANX_ASK(vp, 42); return 0;)
ANX_GF(vnode_check_setowner, (kauth_cred_t c, struct vnode *vp, void *l, uid_t u, gid_t g), (U(c), U(vp), U(l), U(u), U(g), 0),
       ANX_ASK(vp, 41); return 0;)
/* the two times come by value, on the stack */
ANX_GF(vnode_check_setutimes, (kauth_cred_t c, struct vnode *vp, void *l, struct timespec a, struct timespec m), (U(c), U(vp), U(l), 0, 0, 0),
       ANX_ASK(vp, 43); return 0;)
ANX_GF(vnode_check_setacl, (kauth_cred_t c, struct vnode *vp, void *l, void *a), (U(c), U(vp), U(l), U(a), 0, 0),
       ANX_ASK(vp, 35); return 0;)
ANX_GF(vnode_check_revoke, (kauth_cred_t c, struct vnode *vp, void *l), (U(c), U(vp), U(l), 0, 0, 0),
       ANX_ASK(vp, 29); return 0;)
ANX_GF(vnode_check_chroot, (kauth_cred_t c, struct vnode *dvp, void *l, struct componentname *n), (U(c), U(dvp), U(l), U(n), 0, 0),
       ANX_ASK(dvp, 14); return 0;)
ANX_GF(vnode_check_searchfs, (kauth_cred_t c, struct vnode *vp, void *l, void *r, void *s), (U(c), U(vp), U(l), U(r), U(s), 0),
       ANX_ASK(vp, 30); return 0;)
ANX_GF(vnode_check_link, (kauth_cred_t c, struct vnode *dvp, void *dl, struct vnode *vp, void *l, struct componentname *n), (U(c), U(dvp), U(dl), U(vp), U(l), U(n)),
       ANX_ASK(vp, 19); ANX_ASK_NEW(dvp, n, anx_vtype(vp), 36); return 0;)
ANX_GF(vnode_check_clone, (kauth_cred_t c, struct vnode *dvp, void *dl, struct vnode *vp, void *l, struct componentname *n), (U(c), U(dvp), U(dl), U(vp), U(l), U(n)),
       ANX_ASK(vp, 15, 26); ANX_ASK_NEW(dvp, n, anx_vtype(vp), 36); return 0;)
ANX_GF(vnode_check_copyfile, (kauth_cred_t c, struct vnode *dvp, void *dl, struct vnode *tvp, void *tl, struct vnode *vp, void *l, struct componentname *n, mode_t m, int f),
       (U(c), U(dvp), U(dl), U(tvp), U(tl), U(vp)),
       ANX_ASK(vp, 26); ANX_ASK_NEW(dvp, n, anx_vtype(vp), 36); return 0;)
ANX_GF(vnode_check_exchangedata, (kauth_cred_t c, struct vnode *a, void *al, struct vnode *b, void *bl), (U(c), U(a), U(al), U(b), U(bl), 0),
       ANX_ASK(a, 25, 34); ANX_ASK(b, 25, 34); return 0;)
ANX_GF(vnode_check_swap, (kauth_cred_t c, struct vnode *a, void *al, struct vnode *b, void *bl), (U(c), U(a), U(al), U(b), U(bl), 0),
       ANX_ASK(a, 44, 36); ANX_ASK(b, 44, 36); return 0;)
/* a socket in the file system is asked about as a file */
ANX_GF(vnode_check_uipc_bind, (kauth_cred_t c, struct vnode *dvp, void *dl, struct componentname *n, void *va), (U(c), U(dvp), U(dl), U(n), U(va), 0),
       ANX_ASK_NEW(dvp, n, 6, 116); return 0;)
ANX_GF(vnode_check_uipc_connect, (kauth_cred_t c, struct vnode *vp, void *l, socket_t so), (U(c), U(vp), U(l), U(so), 0, 0),
       ANX_ASK(vp, 117); return 0;)

/* ---- sockets ---- */
/* is this address this computer? On the far side "any" is: a connect to 0.0.0.0 ends here. On the near side it is not: such a
 * socket listens to everybody. */
static int anx_addr_here(const struct sockaddr *sa, int fam, int far) {
    const uint8_t *b = (const uint8_t *)sa;
    int any = 1;
    if (fam == AF_INET) {
        for (int i = 4; i < 8; i++) any &= !b[i];
        if (b[4] == 127 || any) return any ? far : 1;
    } else {
        int mapped = b[18] == 0xff && b[19] == 0xff;
        for (int i = 8; i < 18; i++) mapped &= !b[i];
        for (int i = 8; i < 24; i++) any &= !b[i];
        int v4any = mapped && !b[20] && !b[21] && !b[22] && !b[23], one = b[23] == 1;
        for (int i = 8; i < 23; i++) one &= !b[i];
        if (any || v4any) return far;
        if (one || (mapped && b[20] == 127)) return 1;
    }
    struct sockaddr_storage s = { 0 };
    memcpy(&s, sa, fam == AF_INET ? 8 : 28);
    s.ss_len = fam == AF_INET ? 16 : 28, s.ss_family = (uint8_t)fam;
    ((uint8_t *)&s)[2] = ((uint8_t *)&s)[3] = 0;
    ifaddr_t ia = ifaddr_withaddr((struct sockaddr *)&s);
    if (ia) ifaddr_release(ia);
    return ia != 0;
}
static void anx_addr_set(struct anx_sbaddr *d, const struct sockaddr *sa, int dom, int far) {
    int fam = sa && (sa->sa_family == AF_INET || sa->sa_family == AF_INET6) ? sa->sa_family : dom;
    if (fam != AF_INET && fam != AF_INET6) { d->state = ANX_SBA_OTHER; return; }
    if (!sa || sa->sa_len < (fam == AF_INET ? 8 : 24)) { d->state = ANX_SBA_UNREAD; return; }
    struct sockaddr_storage s = { 0 };
    memcpy(&s, sa, sa->sa_len < sizeof s ? sa->sa_len : sizeof s);
    d->state = fam == AF_INET ? ANX_SBA_V4 : ANX_SBA_V6;
    d->port = (uint16_t)(((uint8_t *)&s)[2] << 8 | ((uint8_t *)&s)[3]);
    d->here = (uint8_t)anx_addr_here((struct sockaddr *)&s, fam, far);
}
/* far: the address the call names (NULL: the one the socket is connected to); near: the one it binds (NULL: the socket's own) */
static int anx_sock_ask(const int *ops, int nops, socket_t so, const struct sockaddr *near, const struct sockaddr *far, int has_far) {
    struct anx_sbq q = { 0 };
    struct sockaddr_storage s;
    if (sock_gettype(so, &q.dom, &q.stype, &q.proto)) return EPERM;
    if (q.dom == AF_UNIX) return 0; /* asked as files (spec/14 §2.2) */
    q.sock = 1;
    if (!near) {
        memset(&s, 0, sizeof s);
        if (!sock_getsockname(so, (struct sockaddr *)&s, sizeof s)) near = (struct sockaddr *)&s;
    }
    anx_addr_set(&q.near, near, q.dom, 0);
    if (has_far) {
        if (!far) {
            memset(&s, 0, sizeof s);
            if (!sock_getpeername(so, (struct sockaddr *)&s, sizeof s)) far = (struct sockaddr *)&s;
        }
        anx_addr_set(&q.far, far, q.dom, 1);
    }
    char t[48];
    size_t at = anx_strlcpy(t, q.dom == AF_INET || q.dom == AF_INET6 ? "ip port " : "socket domain ", sizeof t);
    anx_fmt_i(t + at, sizeof t - at, q.dom != AF_INET && q.dom != AF_INET6 ? (uint64_t)q.dom : has_far ? q.far.port : q.near.port);
    return anx_given_ask(&q, ops, nops, t, 0);
}
static const int anx_op_bind[] = { 116 }, anx_op_out[] = { 117 }, anx_op_in[] = { 115 }, anx_op_listen[] = { 116, 115 };
/* An ordinary internet or unix socket may be made: what it does is asked at bind, connect, listen and send. Apple's own
 * profiles name system-socket for the other kinds only (system.sb: AF_SYSTEM, AF_ROUTE). */
ANX_GF(socket_check_create, (kauth_cred_t c, int d, int t, int pr), (U(c), U(d), U(t), U(pr), 0, 0),
       if (d == AF_UNIX || d == AF_INET || d == AF_INET6) return 0;
       struct anx_sbq q = { 0 }; static const int ops[] = { 194 }; char s[40];
       q.sock = 1; q.dom = d; q.stype = t; q.proto = pr;
       size_t at = anx_strlcpy(s, "socket domain ", sizeof s); anx_fmt_i(s + at, sizeof s - at, U(d));
       return anx_given_ask(&q, ops, 1, s, 0);)
ANX_GF(socket_check_bind, (kauth_cred_t c, socket_t so, void *l, struct sockaddr *a), (U(c), U(so), U(l), U(a), 0, 0),
       return anx_sock_ask(anx_op_bind, 1, so, a, 0, 0);)
ANX_GF(socket_check_connect, (kauth_cred_t c, socket_t so, void *l, struct sockaddr *a), (U(c), U(so), U(l), U(a), 0, 0),
       return anx_sock_ask(anx_op_out, 1, so, 0, a, 1);)
ANX_GF(socket_check_send, (kauth_cred_t c, socket_t so, void *l, struct sockaddr *a), (U(c), U(so), U(l), U(a), 0, 0),
       return anx_sock_ask(anx_op_out, 1, so, 0, a, 1);)
ANX_GF(socket_check_listen, (kauth_cred_t c, socket_t so, void *l), (U(c), U(so), U(l), 0, 0, 0),
       return anx_sock_ask(anx_op_in, 1, so, 0, 0, 0);)
ANX_GF(socket_check_receive, (kauth_cred_t c, socket_t so, void *l), (U(c), U(so), U(l), 0, 0, 0),
       return anx_sock_ask(anx_op_in, 1, so, 0, 0, 0);)
/* Network.framework's connections, which need no socket */
static int anx_flow_ask(const int *ops, int nops, const struct sockaddr *a, int type, int proto, int far) {
    struct anx_sbq q = { 0 };
    q.sock = 1, q.dom = a ? a->sa_family : 0, q.stype = type, q.proto = proto;
    anx_addr_set(far ? &q.far : &q.near, a, AF_INET6, far);
    char t[40];
    size_t at = anx_strlcpy(t, "flow port ", sizeof t);
    anx_fmt_i(t + at, sizeof t - at, far ? q.far.port : q.near.port);
    return anx_given_ask(&q, ops, nops, t, 0);
}
ANX_GF(skywalk_flow_check_connect, (kauth_cred_t c, void *f, const struct sockaddr *a, int t, int pr), (U(c), U(f), U(a), U(t), U(pr), 0),
       return anx_flow_ask(anx_op_out, 1, a, t, pr, 1);)
ANX_GF(skywalk_flow_check_listen, (kauth_cred_t c, void *f, const struct sockaddr *a, int t, int pr), (U(c), U(f), U(a), U(t), U(pr), 0),
       return anx_flow_ask(anx_op_listen, 2, a, t, pr, 0);)

/* ---- signals and sysctls ---- */
/* struct proc_ident (public xnu, bsd/sys/proc_internal.h): the unique id, then 4 bits of flags and 28 of pid. Read with the
 * unique id as the check, so another layout only makes the target "somebody else". */
static int anx_g_proc_check_signal(kauth_cred_t c, const uint64_t *from, const uint64_t *to, int sig) {
    if (!ANX_ANY_GIVEN()) return anx_h_proc_check_signal(U(c), U(from), U(to), U(sig), 0, 0);
    static const int ops[] = { 158 };
    struct proc *t = to ? anx_find((int)((uint32_t)to[1] >> 4), to[0], 1) : 0;
    struct anx_sbq q = { 0 };
    char s[40];
    size_t at = anx_strlcpy(s, "signal ", sizeof s);
    at += anx_fmt_i(s + at, sizeof s - at, U(sig));
    q.ask_target = 1, q.num_id = 0x34, q.num = U(sig);
    int e = anx_given_ask(&q, ops, 1, s, t);
    if (t) proc_rele(t);
    return e;
}
static int anx_g_system_check_sysctlbyname(kauth_cred_t c, const char *n, int *mib, size_t ml, user_addr_t old, size_t ol, user_addr_t nw, size_t nl) {
    if (!ANX_ANY_GIVEN()) return anx_h_system_check_sysctlbyname(U(c), U(n), U(mib), U(ml), U(old), U(ol));
    static const int rd[] = { 168 }, wr[] = { 169 };
    struct anx_sbq q = { 0 };
    q.name = n, q.nlen = n ? (uint32_t)strlen(n) : 0, q.name_id = 0x26;
    /* a name's number is looked up by "writing" the name to sysctl.name2oid: sysctlbyname(3) does it, and it sets nothing */
    int w = (nw || nl) && !(n && anx_streq0(n, "sysctl.name2oid")), e = w ? anx_given_ask(&q, wr, 1, n ? n : "?", 0) : 0;
    return e || (w && !old && !ol) ? e : anx_given_ask(&q, rd, 1, n ? n : "?", 0);
}
#undef U

/* ---- the profiles sandbox-exec -n names ----
 * Apple's are compiled into its kext and not here. These are our own, from what sandbox_init(3) says each forbids. */
#define ANX_NAMED_LEN (ANX_SB_HDR + 2 * ANX_SB_OPS + 4 * 8)
static uint32_t anx_named_build(const char *name, uint8_t *b) {
    /* nodes: 0 AF_INET? 1 AF_INET6? 2 allow, 3 deny */
    static const uint8_t nodes[32] = { 0, 0x0b, AF_INET, 0, 3, 0, 1, 0, 0, 0x0b, 30, 0, 3, 0, 2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 5, 0, 0, 0, 0, 0, 0 };
    int k = anx_streq0(name, "no-internet") ? 1 : anx_streq0(name, "no-network") ? 2 : anx_streq0(name, "no-write") ? 3 : anx_streq0(name, "pure-computation") ? 4 : 0;
    if (!k) return 0;
    memset(b, 0, ANX_NAMED_LEN);
    b[2] = 4, b[4] = ANX_SB_OPS;
    for (int op = 0; op < ANX_SB_OPS; op++) {
        int net = (op >= 113 && op <= 117) || op == 194;
        int wr = op == 15 || op == 16 || op == 19 || (op >= 22 && op <= 24) || (op >= 32 && op <= 45) || (op >= 49 && op <= 53) || (op >= 56 && op <= 61);
        b[ANX_SB_HDR + 2 * op] = k == 4 || (k == 3 && wr) || (k == 2 && net) ? 3 : k == 1 && net ? 0 : 2;
    }
    memcpy(b + ANX_SB_HDR + 2 * ANX_SB_OPS, nodes, sizeof nodes);
    return ANX_NAMED_LEN;
}

/* ---- what the profile forbids and no hook of ours asks: named each time sandbox-exec starts something, never passed over in silence ---- */
static int anx_op_asked(int op) {
    static const uint8_t ours[] = { 14, 15, 19, 21, 26, 27, 28, 29, 30, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 115, 116, 117, 125, 127, 158, 168, 169, 194 };
    /* asked with call 2 by the service that owns the thing (spec/14 §2.7) */
    static const uint8_t service[] = { 1, 3, 10, 11, 90, 91, 100, 104, 122, 157, 198, 199, 200 };
    for (unsigned i = 0; i < sizeof ours; i++) if (ours[i] == op) return 1;
    for (unsigned i = 0; i < sizeof service; i++) if (service[i] == op) return 1;
    size_t n = strlen(anx_sb_op_names[op]);
    return !op || op == 34 || anx_sb_op_names[op][n - 1] == '*'; /* a group: its members are looked at */
}
static void anx_given_open(const char *who, const struct anx_prof *f) {
    char line[700];
    size_t at = 0;
    int more = 0;
    line[0] = 0;
    for (int op = 0; op < ANX_SB_OPS; op++) {
        if (anx_op_asked(op) || anx_sbp_allows(&f->sbp, op)) continue;
        if (at + strlen(anx_sb_op_names[op]) + 24 > sizeof line) { more++; continue; }
        at = anx_cat(line, sizeof line, at, " ");
        at = anx_cat(line, sizeof line, at, anx_sb_op_names[op]);
    }
    if (at) printf("AnathemaSandbox: %s: NOT HELD, the profile limits these and nothing here asks:%s%s\n", who, line, more ? " and more" : "");
}
