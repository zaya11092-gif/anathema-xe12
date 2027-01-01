// SPDX-License-Identifier: MIT
// xb/xtx_fw_files.h with a played file system, then with real files below a temporary folder. The names are the real ones,
// every byte is made up here, and so are the pins: no AMD firmware is needed or looked for.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../probe/xtx_fw_intake.h"
#include "../../shared/fw_file.h"

#define XTX_C8_PINS_H	// in place of probe/xtx_c8_pins.h
static struct xtx_fw_pin xtx_c8_pins[] = {
	{"amdgpu/gc_11_0_0_imu.bin", 101, {0}}, {"amdgpu/gc_11_0_0_me.bin", 102, {0}}, {"amdgpu/gc_11_0_0_mec.bin", 103, {0}},
	{"amdgpu/gc_11_0_0_mes1.bin", 104, {0}}, {"amdgpu/gc_11_0_0_mes_2.bin", 105, {0}}, {"amdgpu/gc_11_0_0_pfp.bin", 106, {0}},
	{"amdgpu/gc_11_0_0_rlc.bin", 5000, {0}}, {"amdgpu/psp_13_0_0_sos.bin", 108, {0}}, {"amdgpu/psp_13_0_0_ta.bin", 109, {0}},
	{"amdgpu/sdma_6_0_0.bin", 96, {0}}, {"amdgpu/smu_13_0_0.bin", 111, {0}},
};
#include "../xb/xtx_fw_files.h"

// shared/fw_check.c wants a table; only its SHA-256 is used
const char anx_fw_dir[] = "";
const struct anx_fw_pin anx_fw_pins[] = {{0, 0, {0}}};

#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
enum { N = XTX_C8_COUNT, SDMA = 9, ROOM = 5008 };

static uint8_t good[N][ROOM];
static int live, handles, noise = 1;	// allocations, open files and directories
static char said[160];

static void le32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

static void make(void)
{
	for (int i = 0; i < N; i++)
		for (size_t k = 0; k < ROOM; k++) good[i][k] = (uint8_t)(k * 7 + (size_t)i * 31 + 1);
	uint8_t *b = good[SDMA];
	memset(b, 0, 64);
	le32(b, 96); le32(b + 4, 64); le32(b + 8, 2); le32(b + 12, 6); le32(b + 20, 32); le32(b + 24, 64);
	le32(b + 36, 12); le32(b + 48, 76); le32(b + 52, 20);
	for (int i = 0; i < N; i++) anx_fw_sha256(good[i], xtx_c8_pins[i].size, xtx_c8_pins[i].sha256);
}

static int fail_alloc_at, allocs, fail_hash;
static void *allocate(void *c, size_t n)
{
	(void)c;
	if (++allocs == fail_alloc_at) return NULL;
	__atomic_add_fetch(&live, 1, __ATOMIC_SEQ_CST);
	void *p = malloc(n);
	CHECK(p);
	return p;
}
static void discard(void *c, void *p, size_t n) { (void)c; memset(p, 0xdd, n); free(p); __atomic_sub_fetch(&live, 1, __ATOMIC_SEQ_CST); }
static int hash(void *c, const void *p, size_t n, uint8_t out[32]) { (void)c; anx_fw_sha256((const uint8_t *)p, n, out); return fail_hash; }
static void say(void *c, const char *name, const char *what) { (void)c; if (noise) snprintf(said, sizeof(said), "%s: %s", name, what); }

// ---- the played file system ----

static const char *const dirs[] = {"/", "/Library", "/Library/Application Support", "/Library/Application Support/Anathema",
	"/Library/Application Support/Anathema/Firmware", XTX_FILES_DIR};
enum { D = sizeof(dirs) / sizeof(dirs[0]) };
struct node { struct xtx_files_stat st; int open_as; uint8_t bytes[ROOM]; };
static struct node dir[D], file[N];
static uint64_t now, root_at, dirs_at, longest;
static int stands_still, stat_fails, read_fails, read_lies, chunk, sleeps, reads;
static struct node *victim;
static void (*meddle)(struct node *);	// done to the victim between the first look and the read

static void fresh(void)
{
	memset(dir, 0, sizeof(dir));
	memset(file, 0, sizeof(file));
	for (int i = 0; i < D; i++) dir[i].st = (struct xtx_files_stat){.kind = XTX_KIND_DIR, .mode = 0755};
	for (int i = 0; i < N; i++) {
		file[i].st = (struct xtx_files_stat){.kind = XTX_KIND_FILE, .mode = 0644, .links = 1, .size = xtx_c8_pins[i].size, .id = 50 + (uint64_t)i};
		memcpy(file[i].bytes, good[i], xtx_c8_pins[i].size);
	}
	now = 5; root_at = dirs_at = longest = 0;
	stands_still = stat_fails = read_fails = read_lies = sleeps = reads = allocs = fail_alloc_at = fail_hash = 0;
	chunk = ROOM; victim = NULL; meddle = NULL; said[0] = 0;
}

static int root_ready(void *c) { (void)c; return now >= root_at; }
static uint64_t now_ns(void *c) { (void)c; return now; }
static void sleep_ns(void *c, uint64_t n) { (void)c; CHECK(n > 0); sleeps++; if (n > longest) longest = n; if (!stands_still) now += n; }
static int open_node(void *c, const char *path, int d, void **f)
{
	(void)c;
	CHECK(now >= root_at);		// a lookup without a root
	struct node *n = NULL;
	if (d) {
		for (int i = 0; i < D; i++) if (!strcmp(path, dirs[i])) n = &dir[i];
		if (n && n - dir >= 3 && now < dirs_at) return XTX_OPEN_MISSING;
	} else {
		for (int i = 0; i < N; i++) {
			char want[200];
			snprintf(want, sizeof(want), "%s/%s", dirs[D - 1], xtx_c8_pins[i].name + 7);
			if (!strcmp(path, want)) n = &file[i];
		}
	}
	CHECK(n);			// nothing but the fixed names is ever asked for
	if (n->open_as) return n->open_as;
	handles++;
	*f = n;
	return XTX_OPEN_OK;
}
static int stat_node(void *c, void *f, struct xtx_files_stat *st)
{
	(void)c;
	if (f == victim && stat_fails) return EIO;
	*st = ((struct node *)f)->st;
	if (f == victim && meddle) { void (*m)(struct node *) = meddle; meddle = NULL; m(victim); }
	return 0;
}
static int read_node(void *c, void *f, uint64_t at, void *to, size_t n, size_t *got)
{
	(void)c;
	struct node *e = (struct node *)f;
	reads++;
	if (f == victim && read_fails) return EIO;
	size_t left = at < e->st.size ? (size_t)(e->st.size - at) : 0;
	if (left > n) left = n;
	if (left > (size_t)chunk) left = (size_t)chunk;
	memcpy(to, e->bytes + at, left);
	*got = f == victim && read_lies ? n + 1 : left;
	return 0;
}
static void close_node(void *c, void *f, int d) { (void)c; (void)d; CHECK(f); handles--; }

static const struct xtx_files_ops played = {NULL, root_ready, now_ns, sleep_ns, open_node, stat_node, read_node, close_node,
	allocate, discard, hash, say};
static struct xtx_files s;

static void nothing_kept(void)
{
	const void *p = &s;
	size_t n = 9;
	CHECK(!xtx_files_ready(&s) && !live && !handles && !s.lost && s.state == XTX_FILES_IDLE);
	for (int i = 0; i < N; i++) CHECK(!s.set.slot[i].data && xtx_files_get(&s, xtx_c8_pins[i].name, &p, &n) && !p && !n);
	p = &s; n = 9; s.state = XTX_FILES_CLOSED;	// while load or unload is at work
	CHECK(xtx_files_get(&s, xtx_c8_pins[0].name, &p, &n) && !p && !n);
	s.state = XTX_FILES_IDLE;
	CHECK(xtx_files_get(&s, xtx_c8_pins[0].name, NULL, &n) && xtx_files_get(&s, xtx_c8_pins[0].name, &p, NULL));
	CHECK(s.state == XTX_FILES_IDLE && !s.lost);
}

static void refused(int why, const char *name)
{
	char want[160];
	int r = xtx_files_load(&s, &played);
	snprintf(want, sizeof(want), "%s: %s", name, xtx_files_text(why));
	if (r != why || strcmp(want, said)) { printf("FAIL: got %d \"%s\", expected %d \"%s\"\n", r, said, why, want); exit(1); }
	nothing_kept();
	fresh();
}

static void loaded(const struct xtx_files_ops *o)
{
	const void *p;
	size_t n;
	CHECK(xtx_files_load(&s, o) == XTX_FILES_OK && xtx_files_ready(&s) && live == N && !handles);
	for (int i = 0; i < N; i++) {
		CHECK(!xtx_files_get(&s, xtx_c8_pins[i].name, &p, &n) && n == xtx_c8_pins[i].size && !memcmp(p, good[i], n));
		xtx_files_put(&s);
	}
	CHECK(xtx_files_get(&s, "amdgpu/gc_11_0_0_toc.bin", &p, &n) && !p && xtx_files_get(&s, "gc_11_0_0_me.bin", &p, &n) && s.state == XTX_FILES_READY);
}

static void unloaded(void) { CHECK(xtx_files_unload(&s) == XTX_FILES_OK); nothing_kept(); }

static void m_shorter(struct node *n) { n->st.size--; }
static void m_longer(struct node *n) { n->st.size++; }
static void m_bytes(struct node *n) { n->bytes[3] ^= 1; n->st.mtime[1]++; }
static void m_quiet(struct node *n) { n->bytes[3] ^= 1; }
static void m_ctime(struct node *n) { n->st.ctime[0]++; }
static void m_other(struct node *n) { n->st.id++; }
static void m_mode(struct node *n) { n->st.mode = 0666; }
static void m_owner(struct node *n) { n->st.uid = 501; }
static void m_links(struct node *n) { n->st.links = 2; }

static void play(void)
{
	loaded(&played);
	CHECK(!sleeps && !strcmp(said, "set: complete, every SHA-256 as pinned"));
	// a second load changes nothing, and nothing is freed under a user
	const void *p, *q;
	size_t n;
	CHECK(!xtx_files_get(&s, xtx_c8_pins[2].name, &p, &n));
	CHECK(s.state == XTX_FILES_READY + 1);
	CHECK(xtx_files_load(&s, &played) == XTX_FILES_BUSY && live == N && xtx_files_unload(&s) == XTX_FILES_BUSY);
	CHECK(xtx_files_ready(&s) && !memcmp(p, good[2], n) && !xtx_files_get(&s, xtx_c8_pins[2].name, &q, &n) && p == q);
	CHECK(s.state == XTX_FILES_READY + 2);
	const void *missing = q;
	size_t length = n;
	CHECK(xtx_files_get(&s, "unknown", &missing, &length) && !missing && !length);
	CHECK(xtx_files_unload(&s) == XTX_FILES_BUSY && s.state == XTX_FILES_READY + 2);
	xtx_files_put(&s);
	CHECK(s.state == XTX_FILES_READY + 1 && !memcmp(q, good[2], n));
	CHECK(xtx_files_unload(&s) == XTX_FILES_BUSY);
	xtx_files_put(&s);
	unloaded();
	CHECK(xtx_files_unload(&s) == XTX_FILES_OK);
	fresh(); chunk = 7; loaded(&played); unloaded();	// a read may give less than was asked for
	fresh();

	// waiting: the root, then the Data volume, then for no longer than the limit
	root_at = 7 * XTX_FILES_POLL_NS; dirs_at = 20 * XTX_FILES_POLL_NS;
	loaded(&played); CHECK(sleeps == 20 && longest == XTX_FILES_POLL_NS); unloaded(); fresh();
	root_at = UINT64_MAX; refused(XTX_FILES_NO_ROOT, "/");
	dirs_at = UINT64_MAX; CHECK(xtx_files_load(&s, &played) == XTX_FILES_NO_DIR && now - 5 == XTX_FILES_LIMIT_NS); nothing_kept();
	CHECK(!strcmp(said, "/Library/Application Support/Anathema: the directory did not come in time")); fresh();
	stands_still = 1; root_at = UINT64_MAX; CHECK(xtx_files_load(&s, &played) == XTX_FILES_NO_ROOT);
	CHECK((uint64_t)sleeps == XTX_FILES_LIMIT_NS / XTX_FILES_POLL_NS); fresh();

	for (int i = 0; i < D; i++) {
#define DIR(change, why) dir[i].change; refused(why, dirs[i])
		DIR(st.uid = 501, XTX_FILES_OWNER);
		DIR(st.mode = 0775, XTX_FILES_MODE);
		DIR(st.mode = 0757, XTX_FILES_MODE);
		DIR(st.mode = 01777, XTX_FILES_MODE);
		DIR(st.acl = 1, XTX_FILES_ACL);
		DIR(st.kind = XTX_KIND_LINK, XTX_FILES_LINK);
		DIR(st.kind = XTX_KIND_FILE, XTX_FILES_KIND);
		DIR(open_as = XTX_OPEN_LINK, XTX_FILES_LINK);
		DIR(open_as = XTX_OPEN_ERROR, XTX_FILES_OPEN);
		victim = &dir[i]; stat_fails = 1; refused(XTX_FILES_STAT, dirs[i]);
	}
	// each file in turn: whatever was read before it goes too
	for (int i = 0; i < N; i++) {
		const char *name = xtx_c8_pins[i].name;
#define FILE_(change, why) file[i].change; refused(why, name)
		FILE_(open_as = XTX_OPEN_MISSING, XTX_FILES_NO_FILE);
		FILE_(open_as = XTX_OPEN_LINK, XTX_FILES_LINK);
		FILE_(open_as = XTX_OPEN_ERROR, XTX_FILES_OPEN);
		FILE_(st.kind = XTX_KIND_LINK, XTX_FILES_LINK);
		FILE_(st.kind = XTX_KIND_DIR, XTX_FILES_KIND);
		FILE_(st.kind = XTX_KIND_OTHER, XTX_FILES_KIND);
		FILE_(st.uid = 501, XTX_FILES_OWNER);
		FILE_(st.mode = 0664, XTX_FILES_MODE);
		FILE_(st.mode = 0646, XTX_FILES_MODE);
		FILE_(st.acl = 1, XTX_FILES_ACL);
		FILE_(st.links = 2, XTX_FILES_NAMES);
		FILE_(st.links = 0, XTX_FILES_NAMES);
		FILE_(st.size--, XTX_FILES_SIZE);
		FILE_(st.size++, XTX_FILES_SIZE);
		FILE_(st.size = 0, XTX_FILES_SIZE);
		FILE_(bytes[xtx_c8_pins[i].size - 1] ^= 0x80, XTX_FILES_HASH);
#define MEDDLE(m, why) victim = &file[i]; meddle = m; refused(why, name)
		MEDDLE(m_shorter, XTX_FILES_SHORT);
		MEDDLE(m_longer, XTX_FILES_LONG);
		MEDDLE(m_bytes, XTX_FILES_CHANGED);
		MEDDLE(m_ctime, XTX_FILES_CHANGED);
		MEDDLE(m_other, XTX_FILES_CHANGED);
		MEDDLE(m_quiet, XTX_FILES_HASH);	// a change that no time stamp shows
		MEDDLE(m_mode, XTX_FILES_MODE);
		MEDDLE(m_owner, XTX_FILES_OWNER);
		MEDDLE(m_links, XTX_FILES_NAMES);
		victim = &file[i]; stat_fails = 1; refused(XTX_FILES_STAT, name);
		victim = &file[i]; read_fails = 1; refused(XTX_FILES_READ, name);
		victim = &file[i]; read_lies = 1; refused(XTX_FILES_READ, name);
		fail_alloc_at = 2 * i + 1; refused(XTX_FILES_MEMORY, name);
		fail_alloc_at = 2 * i + 2; refused(XTX_FILES_MEMORY, name);
	}
	// a wrong size is not read at all
	file[0].st.size++; CHECK(xtx_files_load(&s, &played) == XTX_FILES_SIZE && !reads); fresh();
	fail_hash = 1; refused(XTX_FILES_HASH, xtx_c8_pins[0].name);
	// the pinned bytes of a file that the SDMA check refuses
	good[SDMA][36]++; anx_fw_sha256(good[SDMA], 96, xtx_c8_pins[SDMA].sha256);
	fresh(); refused(XTX_FILES_LAYOUT, xtx_c8_pins[SDMA].name);
	make(); fresh();

	struct xtx_files_ops hole = played;
	hole.stat = NULL;
	CHECK(xtx_files_load(&s, &hole) == XTX_FILES_BAD_CALL && xtx_files_load(&s, NULL) == XTX_FILES_BAD_CALL && xtx_files_load(NULL, &played) == XTX_FILES_BAD_CALL);
	nothing_kept();
	for (int i = 0; i < XTX_FILES_WHYS; i++) CHECK(xtx_files_text(i) && strcmp(xtx_files_text(i), "?"));
	CHECK(!strcmp(xtx_files_text(-1), "?") && !strcmp(xtx_files_text(XTX_FILES_WHYS), "?"));
	loaded(&played); unloaded();		// after all those refusals
}

// Neither a saturated count nor an unmatched put can make the set unloadable.
static void one_too_many(void)
{
	static struct xtx_files bad;
	const void *p;
	size_t n;
	fresh();
	CHECK(xtx_files_load(&bad, &played) == XTX_FILES_OK);
	bad.state = INT32_MAX - 1;
	CHECK(!xtx_files_get(&bad, xtx_c8_pins[2].name, &p, &n));
	CHECK(xtx_files_get(&bad, xtx_c8_pins[2].name, &p, &n) && !p && !n);
	CHECK(bad.state == INT32_MAX && xtx_files_unload(&bad) == XTX_FILES_BUSY);
	xtx_files_put(&bad);
	CHECK(bad.state == INT32_MAX - 1);
	bad.state = XTX_FILES_READY;
	xtx_files_put(&bad);
	CHECK(xtx_files_get(&bad, xtx_c8_pins[2].name, &p, &n) && !p && !n);
	CHECK(bad.lost);
	xtx_files_put(&bad);
	CHECK(xtx_files_unload(&bad) == XTX_FILES_BUSY && xtx_files_ready(&bad));
	xtx_c8_clear(&bad.set);		// only the test may
	CHECK(!live);
}

// ---- users against load and unload ----

static int done;
static void *user(void *arg)
{
	const int i = (int)(size_t)arg;
	const void *p;
	size_t n;
	for (; !__atomic_load_n(&done, __ATOMIC_SEQ_CST); usleep(20))	// or one of them always has something
		if (!xtx_files_get(&s, xtx_c8_pins[i].name, &p, &n)) { CHECK(!memcmp(p, good[i], n)); xtx_files_put(&s); }
	return NULL;
}

static void race(void)
{
	pthread_t t[4];
	int busy = 0, freed = 0;
	noise = 0;
	for (size_t i = 0; i < 4; i++) CHECK(!pthread_create(&t[i], NULL, user, (void *)i));
	for (int i = 0; i < 300; i++) {
		CHECK(xtx_files_load(&s, &played) == XTX_FILES_OK);
		while (xtx_files_unload(&s) == XTX_FILES_BUSY) { busy++; usleep(1); }
		freed++;
	}
	__atomic_store_n(&done, 1, __ATOMIC_SEQ_CST);
	for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
	noise = 1;
	nothing_kept();
	printf("race: %d loads, unload refused %d times\n", freed, busy);
}

// ---- real files ----
// "/" is a temporary folder, and who runs the test counts as root. The descriptors, links, modes and pipes are the system's.

static char top[] = "/tmp/xtxfwXXXXXX";
static const char *at(const char *path) { static char b[2][300]; static int k; k ^= 1; snprintf(b[k], sizeof(b[k]), "%s%s", top, path); return b[k]; }
static const char *of(int i) { static char b[200]; snprintf(b, sizeof(b), "%s/%s", XTX_FILES_DIR, xtx_c8_pins[i].name + 7); return at(b); }
static int yes(void *c) { (void)c; return 1; }
static int r_open(void *c, const char *path, int d, void **f)
{
	(void)c;
	int fd = open(at(path), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC | (d ? O_DIRECTORY : 0));
	if (fd < 0) {
		struct stat st;		// O_DIRECTORY on a link: ENOTDIR on Linux
		if (errno == ENOTDIR && !lstat(at(path), &st) && S_ISLNK(st.st_mode)) return XTX_OPEN_LINK;
		return errno == ENOENT ? XTX_OPEN_MISSING : errno == ELOOP ? XTX_OPEN_LINK : XTX_OPEN_ERROR;
	}
	handles++;
	*f = (void *)(size_t)(fd + 1);
	return XTX_OPEN_OK;
}
#define FD(f) ((int)(size_t)(f) - 1)
static int r_stat(void *c, void *f, struct xtx_files_stat *o)
{
	(void)c;
	struct stat st;
	if (fstat(FD(f), &st)) return errno;
	o->kind = S_ISREG(st.st_mode) ? XTX_KIND_FILE : S_ISDIR(st.st_mode) ? XTX_KIND_DIR : XTX_KIND_OTHER;
	o->uid = st.st_uid == getuid() ? 0 : st.st_uid + 1;
	o->mode = st.st_mode & 07777; o->links = st.st_nlink; o->size = (uint64_t)st.st_size; o->volume = st.st_dev; o->id = st.st_ino;
#ifdef __APPLE__
	o->mtime[0] = st.st_mtimespec.tv_sec; o->mtime[1] = st.st_mtimespec.tv_nsec;
	o->ctime[0] = st.st_ctimespec.tv_sec; o->ctime[1] = st.st_ctimespec.tv_nsec;
#else
	o->mtime[0] = st.st_mtim.tv_sec; o->mtime[1] = st.st_mtim.tv_nsec; o->ctime[0] = st.st_ctim.tv_sec; o->ctime[1] = st.st_ctim.tv_nsec;
#endif
	return 0;
}
static int r_read(void *c, void *f, uint64_t off, void *to, size_t n, size_t *got)
{
	(void)c;
	ssize_t r = pread(FD(f), to, n, (off_t)off);
	if (r < 0) return errno;
	*got = (size_t)r;
	return 0;
}
static void r_close(void *c, void *f, int d) { (void)c; (void)d; close(FD(f)); handles--; }
static const struct xtx_files_ops system_ = {NULL, yes, now_ns, sleep_ns, r_open, r_stat, r_read, r_close, allocate, discard, hash, say};

static void put(int i, size_t n)
{
	int fd = open(of(i), O_CREAT | O_TRUNC | O_WRONLY, 0644);
	CHECK(fd >= 0 && write(fd, good[i], n) == (ssize_t)n && !fchmod(fd, 0644) && !close(fd));
}
static void real(int why)
{
	int r = xtx_files_load(&s, &system_);
	if (r != why) { printf("FAIL: real files: %s, expected %s\n", said, xtx_files_text(why)); exit(1); }
	nothing_kept();
}

static void files(void)
{
	fresh();
	CHECK(mkdtemp(top));
	real(XTX_FILES_NO_DIR);
	for (int i = 1; i < D; i++) CHECK(!mkdir(at(dirs[i]), 0755) && !chmod(at(dirs[i]), 0755));
	fresh(); real(XTX_FILES_NO_FILE); CHECK(!sleeps);
	for (int i = 0; i < N; i++) put(i, xtx_c8_pins[i].size);
	loaded(&system_); unloaded();
	const size_t n = xtx_c8_pins[6].size;
	put(6, n - 1); real(XTX_FILES_SIZE);
	put(6, n + 1); real(XTX_FILES_SIZE);
	put(6, n);
	CHECK(!chmod(of(6), 0664)); real(XTX_FILES_MODE); CHECK(!chmod(of(6), 0644));
	CHECK(!link(of(6), at("/second"))); real(XTX_FILES_NAMES); CHECK(!unlink(at("/second")));
	CHECK(!rename(of(6), at("/aside")) && !symlink(at("/aside"), of(6))); real(XTX_FILES_LINK); CHECK(!unlink(of(6)));
	CHECK(!mkfifo(of(6), 0644)); real(XTX_FILES_KIND); CHECK(!unlink(of(6)));
	CHECK(!mkdir(of(6), 0755)); real(XTX_FILES_KIND); CHECK(!rmdir(of(6)));
	real(XTX_FILES_NO_FILE);
	CHECK(!rename(at("/aside"), of(6)));
	int fd = open(of(6), O_WRONLY); CHECK(fd >= 0 && pwrite(fd, "x", 1, 0) == 1 && !close(fd)); real(XTX_FILES_HASH); put(6, n);
	CHECK(!chmod(at(dirs[3]), 0777)); real(XTX_FILES_MODE); CHECK(!chmod(at(dirs[3]), 0755));
	CHECK(!rename(at(dirs[3]), at("/aside")) && !symlink(at("/aside"), at(dirs[3]))); real(XTX_FILES_LINK);
	CHECK(!unlink(at(dirs[3])) && !rename(at("/aside"), at(dirs[3])));
	loaded(&system_); unloaded();
	for (int i = 0; i < N; i++) CHECK(!unlink(of(i)));
	for (int i = D - 1; i > 0; i--) CHECK(!rmdir(at(dirs[i])));
	CHECK(!rmdir(top));
}

// FIPS 180-4's examples: the test's own hash is a real one (the kext takes the kernel's)
static void vectors(void)
{
	static const struct { const char *in, *out; } v[] = {
		{"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
		{"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
		{"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
	};
	for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
		uint8_t h[32];
		char hex[65];
		anx_fw_sha256((const uint8_t *)v[i].in, strlen(v[i].in), h);
		for (int k = 0; k < 32; k++) snprintf(hex + 2 * k, 3, "%02x", h[k]);
		CHECK(!strcmp(hex, v[i].out));
	}
}

int main(void)
{
	vectors();
	make();
	fresh();
	play();
	one_too_many();
	race();
	files();
	CHECK(!live && !handles);
	puts("XTX firmware files: every refusal, waiting, users, unload and real files ok (synthetic bytes)");
	return 0;
}
