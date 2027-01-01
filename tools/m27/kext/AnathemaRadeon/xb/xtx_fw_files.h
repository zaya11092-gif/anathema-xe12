// SPDX-License-Identifier: MIT
// Host model of the XTX firmware set. All file operations use caller-supplied callbacks.
// A load checks the entire set in probe/xtx_c8_pins.h before publishing any image.
// The host tests use synthetic content under a temporary directory. No kernel hooks.
//
// The model requires root-owned path components, restricted permissions, regular
// single-link files of the pinned size and a SHA-256 check of the retained copy.
// Any production provider also needs to enforce safe path traversal on every open.
//
// /Library is on the Data volume, which launchd mounts long after the root: a missing directory is waited for, like the
// root itself, up to XTX_FILES_LIMIT_NS. A missing file in a directory that is there isn't.
#ifndef XTX_FW_FILES_H
#define XTX_FW_FILES_H
#include "../probe/xtx_c8_set.h"

// fixed: no boot argument and no property changes it
#define XTX_FILES_DIR "/Library/Application Support/Anathema/Firmware/amdgpu"
#define XTX_FILES_LIMIT_NS (180ull * 1000000000ull)	// from the call until the directory has to be there
#define XTX_FILES_POLL_NS (250ull * 1000000ull)

enum xtx_files_why {
	XTX_FILES_OK,
	XTX_FILES_BAD_CALL,	// an op is missing
	XTX_FILES_BUSY,		// loading, loaded already, or (unload) still in use
	XTX_FILES_NO_ROOT,
	XTX_FILES_NO_DIR,
	XTX_FILES_NO_FILE,
	XTX_FILES_LINK,		// a symbolic link
	XTX_FILES_KIND,		// not a directory, or not a regular file
	XTX_FILES_OWNER,
	XTX_FILES_MODE,		// group or others may write
	XTX_FILES_ACL,		// an access control list gives somebody rights
	XTX_FILES_NAMES,	// more than one hard link
	XTX_FILES_SIZE,
	XTX_FILES_OPEN,
	XTX_FILES_STAT,
	XTX_FILES_READ,
	XTX_FILES_SHORT,
	XTX_FILES_LONG,
	XTX_FILES_CHANGED,	// between the first look and the last
	XTX_FILES_HASH,
	XTX_FILES_LAYOUT,	// the right bytes, but xtx_c8_set.h does not like them
	XTX_FILES_MEMORY,
	XTX_FILES_WHYS
};

static inline const char *xtx_files_text(int why)
{
	static const char *const text[XTX_FILES_WHYS] = {
		"ok", "bad call", "busy or loaded already", "the root file system did not come in time",
		"the directory did not come in time", "missing", "a symbolic link", "not the kind of file it should be",
		"not owned by root", "group or others may write", "an access control list gives rights away",
		"more than one hard link", "wrong size", "cannot be opened", "cannot be examined", "read error",
		"shorter than its size", "longer than its size", "changed while it was read", "wrong SHA-256",
		"unexpected layout", "no memory",
	};
	return why >= 0 && why < XTX_FILES_WHYS ? text[why] : "?";
}

enum { XTX_KIND_OTHER, XTX_KIND_FILE, XTX_KIND_DIR, XTX_KIND_LINK };
struct xtx_files_stat {
	int kind;
	int acl;		// an access control list has an entry that permits something
	uint32_t uid, mode;	// mode: the permission bits
	uint64_t links, size;	// of a file; a directory's are not looked at
	uint64_t volume, id;
	int64_t mtime[2], ctime[2];
};

enum { XTX_OPEN_OK, XTX_OPEN_MISSING, XTX_OPEN_LINK, XTX_OPEN_ERROR };
struct xtx_files_ops {
	void *context;
	int (*root_ready)(void *);
	uint64_t (*now_ns)(void *);		// monotonic
	void (*sleep_ns)(void *, uint64_t);
	// never follows a symbolic link and never blocks on what it opens
	int (*open)(void *, const char *path, int dir, void **file);
	int (*stat)(void *, void *file, struct xtx_files_stat *);	// what is open, not the path; 0 on success
	int (*read)(void *, void *file, uint64_t offset, void *to, size_t size, size_t *got);	// 0 on success
	void (*close)(void *, void *file, int dir);
	void *(*allocate)(void *, size_t);
	void (*discard)(void *, void *, size_t);
	int (*sha256)(void *, const void *, size_t, uint8_t[32]);	// 0 on success
	void (*log)(void *, const char *name, const char *what);
};

enum { XTX_FILES_IDLE, XTX_FILES_CLOSED, XTX_FILES_READY };
// Zero-initialize, and keep it and the ops for as long as the set is loaded. Any thread may call any function.
struct xtx_files {
	// READY + n holds n references. Only READY can transition to CLOSED
	// during unload, so a refused unload never hides a loaded set.
	int state;
	int lost; // permanent refusal after an unmatched release
	const struct xtx_files_ops *ops;
	struct xtx_c8_set set;
	int no_memory;
	uint8_t digest[32];
};

// ---- the intake's ops: ours, and what went wrong in them ----

static inline void *xtx_files_allocate(void *p, size_t n)
{
	struct xtx_files *s = (struct xtx_files *)p;
	void *m = s->ops->allocate(s->ops->context, n);
	s->no_memory = m == NULL;
	return m;
}

static inline void xtx_files_discard(void *p, void *m, size_t n)
{
	struct xtx_files *s = (struct xtx_files *)p;
	s->ops->discard(s->ops->context, m, n);
}

static inline int xtx_files_sha256(void *p, const void *m, size_t n, uint8_t out[32])
{
	struct xtx_files *s = (struct xtx_files *)p;
	int r = s->ops->sha256(s->ops->context, m, n, out);
	if (!r) memcpy(s->digest, out, 32);
	return r;
}

// ---- looking ----

// what a directory and a file have in common
static inline int xtx_files_trusted(const struct xtx_files_stat *st, int kind)
{
	if (st->kind == XTX_KIND_LINK) return XTX_FILES_LINK;
	if (st->kind != kind) return XTX_FILES_KIND;
	if (st->uid != 0) return XTX_FILES_OWNER;
	if (st->mode & 022) return XTX_FILES_MODE;
	if (st->acl) return XTX_FILES_ACL;
	return XTX_FILES_OK;
}

static inline int xtx_files_opened(int r, int missing)
{
	return r == XTX_OPEN_OK ? XTX_FILES_OK : r == XTX_OPEN_MISSING ? missing : r == XTX_OPEN_LINK ? XTX_FILES_LINK : XTX_FILES_OPEN;
}

// "/", "/Library", ...: path is left at the component that failed. Only root could swap one that has passed.
static inline int xtx_files_walk(const struct xtx_files_ops *o, char path[sizeof(XTX_FILES_DIR)])
{
	static const char dir[] = XTX_FILES_DIR;
	for (size_t i = 0; i < sizeof(dir); ++i) {
		if (i && dir[i] != '/' && dir[i] != '\0') continue;
		struct xtx_files_stat st;
		void *f = NULL;
		size_t n = i ? i : 1;
		memcpy(path, dir, n);
		path[n] = '\0';
		int why = xtx_files_opened(o->open(o->context, path, 1, &f), XTX_FILES_NO_DIR);
		if (why) return why;
		memset(&st, 0, sizeof(st));
		why = o->stat(o->context, f, &st) ? XTX_FILES_STAT : xtx_files_trusted(&st, XTX_KIND_DIR);
		o->close(o->context, f, 1);
		if (why) return why;
	}
	return XTX_FILES_OK;
}

static inline int xtx_files_wait(const struct xtx_files_ops *o, char path[sizeof(XTX_FILES_DIR)])
{
	const uint64_t start = o->now_ns(o->context);
	// a sleep takes at least its time; the count ends it even with a clock that stands still
	for (uint64_t polls = 0;; ++polls) {
		int why = XTX_FILES_NO_ROOT;
		if (o->root_ready(o->context)) why = xtx_files_walk(o, path);
		if (why != XTX_FILES_NO_ROOT && why != XTX_FILES_NO_DIR) return why;
		if (o->now_ns(o->context) - start >= XTX_FILES_LIMIT_NS || polls >= XTX_FILES_LIMIT_NS / XTX_FILES_POLL_NS) return why;
		o->sleep_ns(o->context, XTX_FILES_POLL_NS);
	}
}

static inline int xtx_files_look(const struct xtx_files_ops *o, void *f, size_t size, struct xtx_files_stat *st)
{
	memset(st, 0, sizeof(*st));
	if (o->stat(o->context, f, st)) return XTX_FILES_STAT;
	int why = xtx_files_trusted(st, XTX_KIND_FILE);
	if (why) return why;
	if (st->links != 1) return XTX_FILES_NAMES;
	return st->size == size ? XTX_FILES_OK : XTX_FILES_SIZE;
}

static inline int xtx_files_same(const struct xtx_files_stat *a, const struct xtx_files_stat *b)
{
	return a->volume == b->volume && a->id == b->id && a->mode == b->mode &&
	       a->mtime[0] == b->mtime[0] && a->mtime[1] == b->mtime[1] &&
	       a->ctime[0] == b->ctime[0] && a->ctime[1] == b->ctime[1];
}

// ---- reading ----

// exactly size bytes and then the end
static inline int xtx_files_read(const struct xtx_files_ops *o, void *f, uint8_t *to, size_t size)
{
	uint8_t more;
	size_t got = 0;
	for (size_t at = 0; at < size; at += got) {
		got = 0;
		if (o->read(o->context, f, at, to + at, size - at, &got) || got > size - at) return XTX_FILES_READ;
		if (!got) return XTX_FILES_SHORT;
	}
	got = 0;
	if (o->read(o->context, f, size, &more, 1, &got)) return XTX_FILES_READ;
	return got ? XTX_FILES_LONG : XTX_FILES_OK;
}

static inline int xtx_files_one(struct xtx_files *s, const struct xtx_fw_pin *pin)
{
	const struct xtx_files_ops *o = s->ops;
	const struct xtx_fw_ops intake = {s, xtx_files_allocate, xtx_files_discard, xtx_files_sha256};
	const char *base = pin->name + sizeof("amdgpu/") - 1;
	const size_t dir = sizeof(XTX_FILES_DIR) - 1, len = strlen(base);
	struct xtx_files_stat first, last;
	char path[sizeof(XTX_FILES_DIR) + 64];
	void *f = NULL;
	if (dir + 1 + len >= sizeof(path)) return XTX_FILES_BAD_CALL;
	memcpy(path, XTX_FILES_DIR "/", dir + 1);
	memcpy(path + dir + 1, base, len + 1);
	int why = xtx_files_opened(o->open(o->context, path, 0, &f), XTX_FILES_NO_FILE);
	if (why) return why;
	uint8_t *bytes = NULL;
	why = xtx_files_look(o, f, pin->size, &first);
	if (!why && !(bytes = (uint8_t *)o->allocate(o->context, pin->size))) why = XTX_FILES_MEMORY;
	if (!why) why = xtx_files_read(o, f, bytes, pin->size);
	if (!why) why = xtx_files_look(o, f, pin->size, &last);
	if (!why && !xtx_files_same(&first, &last)) why = XTX_FILES_CHANGED;
	o->close(o->context, f, 0);
	if (!why) {
		s->no_memory = 0;
		memset(s->digest, 0, sizeof(s->digest));
		if (xtx_c8_add(&s->set, &intake, pin->name, strlen(pin->name), bytes, pin->size))
			why = s->no_memory ? XTX_FILES_MEMORY :
			      memcmp(s->digest, pin->sha256, 32) ? XTX_FILES_HASH : XTX_FILES_LAYOUT;
	}
	if (bytes) o->discard(o->context, bytes, pin->size);
	return why;
}

// ---- what the provider calls ----

// Waits, so not on a thread that anything else needs. 0, or an xtx_files_why with nothing kept; then it may be tried again.
static inline int xtx_files_load(struct xtx_files *s, const struct xtx_files_ops *o)
{
	int idle = XTX_FILES_IDLE;
	if (!s || !o || !o->root_ready || !o->now_ns || !o->sleep_ns || !o->open || !o->stat || !o->read || !o->close ||
	    !o->allocate || !o->discard || !o->sha256 || !o->log) return XTX_FILES_BAD_CALL;
	if (!__atomic_compare_exchange_n(&s->state, &idle, XTX_FILES_CLOSED, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
		o->log(o->context, "set", xtx_files_text(XTX_FILES_BUSY));
		return XTX_FILES_BUSY;		// the set that is there stays as it is
	}
	char path[sizeof(XTX_FILES_DIR)] = "/";
	const char *name = path;
	s->ops = o;
	int why = xtx_files_wait(o, path);
	for (size_t i = 0; !why && i < XTX_C8_COUNT; ++i) {
		name = xtx_c8_pins[i].name;
		why = xtx_files_one(s, &xtx_c8_pins[i]);
	}
	if (why) {
		xtx_c8_clear(&s->set);
		o->log(o->context, name, xtx_files_text(why));
	} else {
		o->log(o->context, "set", "complete, every SHA-256 as pinned");
	}
	__atomic_store_n(&s->state, why ? XTX_FILES_IDLE : XTX_FILES_READY, __ATOMIC_SEQ_CST);
	return why;
}

static inline int xtx_files_ready(const struct xtx_files *s)
{
	return __atomic_load_n(&s->state, __ATOMIC_SEQ_CST) >= XTX_FILES_READY;
}

// Each successful lookup requires exactly one put. A second put while
// someone else holds a reference cannot be distinguished from their put.
static inline void xtx_files_put(struct xtx_files *s)
{
	int have = __atomic_load_n(&s->state, __ATOMIC_SEQ_CST);
	do {
		if (have <= XTX_FILES_READY) {
			__atomic_store_n(&s->lost, 1, __ATOMIC_SEQ_CST);
			return;
		}
	} while (!__atomic_compare_exchange_n(&s->state, &have, have - 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
}

static inline int xtx_files_get(struct xtx_files *s, const char *name, const void **data, size_t *size)
{
	if (!data || !size) return -1;
	*data = NULL;
	*size = 0;
	// Consult only immutable metadata until a reference is held.
	if (!name) return -1;
	size_t i = 0;
	while (i < XTX_C8_COUNT && strcmp(name, xtx_c8_pins[i].name)) ++i;
	if (i == XTX_C8_COUNT || __atomic_load_n(&s->lost, __ATOMIC_SEQ_CST)) return -1;
	int have = __atomic_load_n(&s->state, __ATOMIC_SEQ_CST);
	do {
		if (have < XTX_FILES_READY || have == INT32_MAX) return -1;
	} while (!__atomic_compare_exchange_n(&s->state, &have, have + 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
	if (!xtx_c8_lookup(&s->set, name, data, size)) return 0;
	xtx_files_put(s);
	return -1;
}

static inline int xtx_files_unload(struct xtx_files *s)
{
	int ready = XTX_FILES_READY;
	if (__atomic_load_n(&s->lost, __ATOMIC_SEQ_CST)) return XTX_FILES_BUSY;
	if (!__atomic_compare_exchange_n(&s->state, &ready, XTX_FILES_CLOSED, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
		return ready == XTX_FILES_IDLE ? XTX_FILES_OK : XTX_FILES_BUSY;
	xtx_c8_clear(&s->set);
	__atomic_store_n(&s->state, XTX_FILES_IDLE, __ATOMIC_SEQ_CST);
	return XTX_FILES_OK;
}
#endif
