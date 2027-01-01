/*
 * Host test of amfi_rules.c, AnathemaAMFI's answers to the kernel's AMFI interface, against a made-up kernel: the
 * kernel functions it calls are defined here. The cases are the ones the loader's tests ran on its blobs before the
 * rules moved here (crates/anathema-xboot tests/boot_data.rs, answers_come_from_what_the_program_declares,
 * validation_category_is_platform_only_for_platform_code, signatures_without_cms_keep_no_team_id_...), so the answers
 * are the same.
 *   cc -I.. amfi_rules_test.c ../amfi_rules.c && ./a.out
 */
#include "../amfi_rules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* the made-up kernel. A process: platform byte at 0x10, p_textvp 0x5d8 (the test's "vnode" is the cs_blob), p_textoff
 * 0x5e0. A cs_blob: entitlements blob pointer at 0xc0; for the signature tests platform byte 0x20, size 0x40, superblob
 * 0x50, CD 0xa0, category 0xe0. */
struct cs_blob *ubc_cs_blob_get(void *vp, int cpu, int sub, long long off)
{
	CHECK(cpu == -1 && sub == -1 && off == 0x4000, "ubc_cs_blob_get(%d, %d, %lld)", cpu, sub, off);
	return vp;
}
int csproc_get_platform_binary(struct proc *p) { return ((uint8_t *)p)[0x10]; }
int csblob_get_platform_binary(struct cs_blob *b) { return ((uint8_t *)b)[0x20] != 0; }
static uint64_t rd64(const void *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint32_t rd32(const void *p) { uint32_t v; memcpy(&v, p, 4); return v; }
const uint8_t *csblob_get_addr(struct cs_blob *b) { return (const uint8_t *)rd64((uint8_t *)b + 0x50); }
unsigned long csblob_get_size(struct cs_blob *b) { return rd64((uint8_t *)b + 0x40); }
const uint8_t *csblob_get_code_directory(struct cs_blob *b) { return (const uint8_t *)rd64((uint8_t *)b + 0xa0); }

static int parsed;
static int value; /* the object the "parser" returns */
void *anx_xml_copy_value(const char *xml, size_t n, const char *key)
{
	(void)key;
	CHECK(n >= 8 && memcmp(xml + n - 8, "</plist>", 8) == 0, "copy_value gets the whole dictionary");
	parsed++;
	return &value;
}

/* The object: its content as text ("key:a,b;"), its reference count, and the call that fails for want of memory
 * (1 the dictionary, 2 an array, 3 a string). The blob's field csb_entitlements is `held`. */
static int no_memory, refs, objects;
static void *held;
static char rights[16384];
void *anx_rights_new(void)
{
	if (no_memory == 1)
		return 0;
	CHECK(refs == 0, "one dictionary per program");
	rights[0] = 0, refs = 1, objects++;
	return &refs;
}
void *anx_rights_list(void *d, const char *key)
{
	CHECK(d == &refs, "the dictionary");
	if (no_memory == 2)
		return 0;
	if (rights[0])
		strcat(rights, ";");
	strcat(strcat(rights, key), ":");
	return rights;
}
int anx_right_add(void *l, const char *s, size_t n)
{
	CHECK(l == rights && n && n <= ANX_RIGHT_MAX, "a string of %zu", n);
	if (no_memory == 3)
		return -1;
	if (rights[strlen(rights) - 1] != ':')
		strcat(rights, ",");
	strncat(rights, s, n);
	return 0;
}
int anx_right_true(void *d, const char *key)
{
	CHECK(d == &refs, "the dictionary");
	if (no_memory == 4)
		return -1;
	if (rights[0])
		strcat(rights, ";");
	strcat(strcat(rights, key), "=true");
	return 0;
}
void anx_object_release(void *o) { CHECK(o == &refs && refs > 0, "release"); refs--; }
void *csblob_os_entitlements_get(struct cs_blob *b) { (void)b; return held; }
void csblob_os_entitlements_set(struct cs_blob *b, void *o)
{
	(void)b;
	CHECK(!held, "the kernel asserts that the field is empty");
	CHECK(o == &refs, "object set");
	refs++;
	held = o;
}

static const char XML[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	"<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
	"<plist version=\"1.0\"><dict>\n"
	"\t<!-- <key>commented</key><true/> -->\n"
	"\t<key>yes</key>\n\t<true/>\n"
	"\t<key>no</key><false/>\n"
	"\t<key>text</key><string>one</string>\n"
	"\t<key>list</key><array><string>one</string><string>two</string></array>\n"
	"\t<key>empty</key><dict/>\n"
	"\t<key>nested</key><dict><key>inner</key><true/></dict>\n"
	"\t<key>number</key><integer>1</integer>\n"
	"\t<key>com.apple.private.responsibility.set-to-other</key><true/>\n"
	"\t<key>com.apple.private.responsibility.set-to-self</key><string>one</string>\n"
	"\t<key>com.apple.keystore.lockunlock</key><true/>\n"
	"\t<key>com.apple.applekeystore.selector.keybag_load</key><true/>\n"
	"\t<key>com.apple.keystoreish</key><true/>\n"
	"%s"
	"\t<key>last</key><true/>\n"
	"</dict></plist>";

struct prog {
	uint8_t proc[0x600] __attribute__((aligned(16)));
	uint8_t csb[0x100];
	uint8_t *ents;
};

/* a process whose file has these entitlements (xml 0: a signature without any) */
static struct prog *process(const char *xml, size_t len, int platform)
{
	struct prog *g = calloc(1, sizeof *g);
	if (xml) {
		g->ents = malloc(len + 8);
		uint32_t m = 0x7171defau, n = __builtin_bswap32((uint32_t)len + 8);
		memcpy(g->ents, &m, 4);
		memcpy(g->ents + 4, &n, 4);
		memcpy(g->ents + 8, xml, len);
		uint64_t p = (uint64_t)g->ents;
		memcpy(g->csb + 0xc0, &p, 8);
	}
	uint64_t vp = (uint64_t)g->csb, off = 0x4000;
	memcpy(g->proc + 0x5d8, &vp, 8);
	memcpy(g->proc + 0x5e0, &off, 8);
	g->proc[0x10] = (uint8_t)platform;
	return g;
}
static void done(struct prog *g) { free(g->ents); free(g); }
#define P(g) ((struct proc *)(g)->proc)

static void entitlements(void)
{
	char xml[8192];
	snprintf(xml, sizeof xml, XML, "");
	struct prog *p = process(xml, strlen(xml), 0), *plat = process(xml, strlen(xml), 1);
	anx_rules_platform_mark = 1;
	CHECK(!anx_ent_bool(P(p), "yes") && !anx_ent_bool(P(p), "last"), "declared true is held");
	const char *not_held[] = { "no", "text", "list", "nested", "inner", "commented", "number", "empty", "ye", "yess", "", "absent" };
	for (size_t i = 0; i < sizeof not_held / sizeof *not_held; i++)
		CHECK(anx_ent_bool(P(p), not_held[i]) == 1, "%s", not_held[i]);
	CHECK(anx_ent_bool(P(p), 0) == 1, "no key");

	CHECK(!anx_ent_string(P(p), "text", "one") && !anx_ent_string(P(p), "list", "one") && !anx_ent_string(P(p), "list", "two"), "strings");
	CHECK(anx_ent_string(P(p), "text", "on") && anx_ent_string(P(p), "text", "ones") && anx_ent_string(P(p), "list", "three") &&
	      anx_ent_string(P(p), "yes", "true") && anx_ent_string(P(p), "absent", "one"), "other strings");

	void *out = (void *)1;
	struct { const char *k; int rc; } obj[] = { { "text", 0 }, { "number", 0 }, { "no", 0 }, { "absent", 1 }, { "inner", 1 } };
	for (size_t i = 0; i < 5; i++) {
		CHECK(anx_ent_object(P(p), obj[i].k, &out) == obj[i].rc, "object %s", obj[i].k);
		CHECK(out == (obj[i].rc ? 0 : (void *)&value), "object %s out", obj[i].k);
	}
	CHECK(parsed == 3, "keys the program lacks never reach the parser (%d)", parsed);
	CHECK(anx_ent_object(P(p), "text", 0) == 1, "no out");

	/* responsibility keys: declared is not enough, the process must be platform code (our trust cache list) */
	const char *other = "com.apple.private.responsibility.set-to-other", *to_self = "com.apple.private.responsibility.set-to-self";
	CHECK(anx_ent_bool(P(p), other) == 1 && anx_ent_string(P(p), to_self, "one") == 1, "responsibility withheld");
	CHECK(anx_ent_object(P(p), other, &out) == 1, "responsibility object withheld");
	CHECK(!anx_ent_bool(P(plat), other) && !anx_ent_bool(P(plat), "yes"), "platform holds them");
	CHECK(!anx_ent_string(P(plat), to_self, "one") && !anx_ent_object(P(plat), other, &out), "platform string/object");
	CHECK(anx_ent_bool(P(plat), "com.apple.private.responsibility.set-arbitrary") == 1, "undeclared");
	CHECK(anx_ent_bool(0, other) == 1, "no process");
	/* the key bag keys (AppleKeyStore's gates) likewise */
	const char *kb[] = { "com.apple.keystore.lockunlock", "com.apple.applekeystore.selector.keybag_load" };
	for (int i = 0; i < 2; i++) {
		CHECK(anx_ent_bool(P(p), kb[i]) == 1 && anx_ent_bool(P(plat), kb[i]) == 0, "%s", kb[i]);
		CHECK(anx_ent_object(P(p), kb[i], &out) == 1, "%s object", kb[i]);
	}
	CHECK(anx_ent_bool(P(p), "com.apple.keystoreish") == 0, "only the key bag families");
	/* without the mark (damaged list, an update onto an install without one) nobody holds the key bag's keys: an
	 * ad-hoc program could otherwise unlock or replace bags through AppleKeyStore */
	anx_rules_platform_mark = 0;
	for (int i = 0; i < 2; i++)
		CHECK(anx_ent_bool(P(p), kb[i]) == 1 && anx_ent_bool(P(plat), kb[i]) == 1 && anx_ent_object(P(p), kb[i], &out) == 1,
		      "%s without the mark", kb[i]);
	CHECK(anx_ent_bool(P(p), "com.apple.keystoreish") == 0, "without the mark: only the key bag families");
	anx_rules_platform_mark = 1;
	done(p);
	done(plat);

	/* the other gated families, one block each: a gated key the ad-hoc program declares is not held, the same key
	 * from platform code is; a neighbour outside the family stays as declared */
	struct { const char *k; int gated; } fam[] = {
		{ "task_for_pid-allow", 1 }, { "com.apple.system-task-ports", 1 }, { "com.apple.system-task-ports.name.safe", 1 },
		{ "com.apple.system-task-ports.control", 1 }, { "com.apple.security.get-task-allow", 0 }, { "task_for_pid", 0 },
		{ "com.apple.private.amfi.can-load-cdhash", 1 }, { "com.apple.private.amfi.can-execute-cdhash", 1 },
		{ "com.apple.private.amfi.can-allow-task-for-pid", 1 }, { "com.apple.private.amfiX", 0 },
		{ "com.apple.rootless.install", 1 }, { "com.apple.rootless.install.heritable", 1 },
		{ "com.apple.rootless.storage.TCC", 1 }, { "com.apple.rootlessX", 0 },
		{ "com.apple.private.security.container-manager", 1 },
		{ "com.apple.private.security.storage.AppDataContainers", 1 },
		{ "com.apple.private.security.disk-device-access", 1 }, { "com.apple.security.app-sandbox", 0 },
	};
	char decl[4096] = "";
	for (size_t i = 0; i < sizeof fam / sizeof *fam; i++)
		snprintf(decl + strlen(decl), sizeof decl - strlen(decl), "\t<key>%s</key><true/>\n", fam[i].k);
	snprintf(xml, sizeof xml, XML, decl);
	struct prog *fp = process(xml, strlen(xml), 0), *fplat = process(xml, strlen(xml), 1);
	for (size_t i = 0; i < sizeof fam / sizeof *fam; i++) {
		CHECK(anx_ent_bool(P(fp), fam[i].k) == fam[i].gated, "%s", fam[i].k);
		CHECK(anx_ent_bool(P(fplat), fam[i].k) == 0, "%s platform", fam[i].k);
	}
	CHECK(!anx_ent_bool(P(fp), "yes") && !anx_ent_bool(P(fp), "last"), "the rest stays");
	/* without the mark nothing is platform, so the table is not applied: everyone holds what they declare (Apple's
	 * daemons keep their keys), as before the mark */
	anx_rules_platform_mark = 0;
	for (size_t i = 0; i < sizeof fam / sizeof *fam; i++)
		CHECK(anx_ent_bool(P(fp), fam[i].k) == 0 && anx_ent_bool(P(fplat), fam[i].k) == 0, "%s without the mark", fam[i].k);
	anx_rules_platform_mark = 1;
	done(fp);
	done(fplat);

	/* no entitlements in the signature; no signature; no file (the kernel) */
	struct prog *plain = process(0, 0, 0);
	CHECK(anx_ent_bool(P(plain), "yes") == 1 && anx_ent_object(P(plain), "yes", &out) == 1, "no entitlements");
	done(plain);
	struct prog *none = calloc(1, sizeof *none);
	CHECK(anx_ent_bool(P(none), "yes") == 1, "no file");
	free(none);
	CHECK(anx_ent_bool(0, "yes") == 1, "no process");
	/* cut off in the middle of a tag, as a damaged blob may be (the sanitizers watch the reads) */
	snprintf(xml, sizeof xml, XML, "");
	for (size_t n = 1; n < strlen(xml); n++) {
		struct prog *cut = process(xml, n, 0);
		anx_ent_bool(P(cut), "absent");
		anx_ent_string(P(cut), "list", "three");
		done(cut);
	}
}

/* An embedded signature: one CodeDirectory (version, team id `team`), then, if cms >= 0, the CMS slot with that many
 * bytes of content (0: the empty wrapper of an ad-hoc signature). Returns its length; *cd_at the CD's offset. */
static size_t signature(uint8_t *sb, const char *team, int cms, uint32_t version, size_t *cd_at)
{
#define BE(p, o, x) do { uint32_t v_ = __builtin_bswap32(x); memcpy((p) + (o), &v_, 4); } while (0)
	uint8_t cd[0x100] = { 0 };
	size_t n = 0x58;
	BE(cd, 0, 0xfade0c02u);
	BE(cd, 8, version);
	BE(cd, 0xc, 2);
	BE(cd, 0x14, 0x58);
	memcpy(cd + n, "com.anathema.csprobe", 21);
	n += 21;
	if (team) {
		BE(cd, 0x30, (uint32_t)n);
		memcpy(cd + n, team, strlen(team) + 1);
		n += strlen(team) + 1;
	}
	BE(cd, 4, (uint32_t)n);
	uint32_t count = 1 + (cms >= 0);
	size_t len = 12 + 8 * count;
	memset(sb, 0, len);
	BE(sb, 0, 0xfade0cc0u);
	BE(sb, 8, count);
	*cd_at = len;
	BE(sb, 16, (uint32_t)len);
	memcpy(sb + len, cd, n);
	len += n;
	if (cms >= 0) {
		BE(sb, 20, 0x10000u);
		BE(sb, 24, (uint32_t)len);
		BE(sb, len, 0xfade0b01u);
		BE(sb, len + 4, 8 + (uint32_t)cms);
		memset(sb + len + 8, 0x30, (size_t)cms);
		len += 8 + (size_t)cms;
	}
	BE(sb, 4, (uint32_t)len);
	return len;
}

/* what the kernel keeps as the blob's team id after the slot (xnu-12377 csblob_parse_teamid; none for platform) */
static const char *kernel_team_id(const uint8_t *cd, int platform)
{
	uint32_t ver = __builtin_bswap32(rd32(cd + 8)), off = __builtin_bswap32(rd32(cd + 0x30));
	return platform || ver < 0x20200 || !off ? 0 : (const char *)cd + off;
}

/* slot 0x1a8 on a blob of sig (size bytes readable, CD at cd_at) with category cat: returns the category after it,
 * *team the team id the kernel then keeps; sig is changed in place */
static uint32_t attach(uint8_t *sig, size_t cd_at, size_t size, int plat, uint32_t cat, const char **team, int *rc)
{
	uint8_t blob[0x100] = { 0 };
	uint64_t a = (uint64_t)sig, c = (uint64_t)(sig + cd_at), s = size;
	blob[0x20] = (uint8_t)plat;
	memcpy(blob + 0xe0, &cat, 4);
	memcpy(blob + 0x40, &s, 8);
	memcpy(blob + 0x50, &a, 8);
	memcpy(blob + 0xa0, &c, 8);
	*rc = anx_adjust_context(0, (struct cs_blob *)blob);
	*team = kernel_team_id(sig + cd_at, plat);
	for (int i = 0; i < 0x100; i++)
		if (blob[i] && !(i >= 0xe0 && i < 0xe4) && i != 0x20 && !(i >= 0x40 && i < 0x58) && !(i >= 0xa0 && i < 0xa8))
			CHECK(0, "byte %#x of the blob changed", i);
	return rd32(blob + 0xe0);
}

static void signatures(void)
{
	const char *T = "ANXTEST001", *team;
	uint8_t adhoc[512], linker[512], cms[2048], work[2048];
	size_t ad_at, li_at, cm_at;
	size_t ad = signature(adhoc, T, 0, 0x20400, &ad_at), li = signature(linker, T, -1, 0x20400, &li_at),
	       cm = signature(cms, T, 0x400, 0x20400, &cm_at);
	int rc;
#define RUN(sig, n, at, plat, cat) (memcpy(work, sig, n), attach(work, at, n, plat, cat, &team, &rc))

	/* mark off: every signature PLATFORM, an ad-hoc program keeps the team id it wrote */
	anx_rules_platform_mark = 0;
	CHECK(RUN(adhoc, ad, ad_at, 0, 0) == 1 && rc == 0 && team && !strcmp(team, T) && !memcmp(work, adhoc, ad), "off: ad hoc");
	CHECK(RUN(adhoc, ad, ad_at, 1, 0) == 1, "off: platform");

	anx_rules_platform_mark = 1;
	/* platform code PLATFORM, ad-hoc code NONE */
	CHECK(RUN(adhoc, ad, ad_at, 1, 0) == ANX_CAT_PLATFORM && rc == 0 && !team && !memcmp(work, adhoc, ad), "on: platform");
	/* ad hoc and linker-signed: no team id; only the low byte of the CD's teamOffset changed */
	uint8_t *sigs[] = { adhoc, linker };
	size_t lens[] = { ad, li }, ats[] = { ad_at, li_at };
	for (int i = 0; i < 2; i++) {
		CHECK(RUN(sigs[i], lens[i], ats[i], 0, 0) == ANX_CAT_NONE && rc == 0 && !team, "on: %s", i ? "linker" : "ad hoc");
		int changed = 0, where = -1;
		for (size_t j = 0; j < lens[i]; j++)
			if (work[j] != sigs[i][j])
				changed++, where = (int)j;
		CHECK(changed == 1 && where == (int)(ats[i] + 0x33), "only teamOffset changed (%d at %d)", changed, where);
	}
	/* a CMS signature keeps its team id (not verified here) and gets NONE, or keeps the category the kext gave */
	CHECK(RUN(cms, cm, cm_at, 0, 0) == ANX_CAT_NONE && team && !strcmp(team, T) && !memcmp(work, cms, cm), "cms");
	for (uint32_t cat = 4; cat <= 6; cat += 2)
		CHECK(RUN(cms, cm, cm_at, 0, cat) == cat && team && !strcmp(team, T), "cms keeps category %u", cat);
	/* no team id to begin with, or a CD too old to have one: nothing to change */
	uint8_t s2[512];
	size_t at2, n2 = signature(s2, 0, 0, 0x20400, &at2);
	CHECK((RUN(s2, n2, at2, 0, 0), !team && !memcmp(work, s2, n2)), "no team id");
	n2 = signature(s2, T, 0, 0x20100, &at2);
	CHECK((RUN(s2, n2, at2, 0, 0), !team && !memcmp(work, s2, n2)), "old CD");
	/* what it cannot read it leaves alone: a superblob longer than the blob, a CD outside it, damaged magics */
	for (size_t n = 0; n < ad; n++) {
		memcpy(work, adhoc, ad);
		attach(work, ad_at, n, 0, 0, &team, &rc);
		CHECK(!memcmp(work, adhoc, ad), "size %zu", n);
	}
	memcpy(work, adhoc, ad);
	attach(work, ad - 8, ad, 0, 0, &team, &rc);
	CHECK(!memcmp(work, adhoc, ad), "CD outside");
	size_t bad_at[] = { 0, ad_at };
	for (int i = 0; i < 2; i++) {
		memcpy(work, adhoc, ad);
		work[bad_at[i]] ^= 1;
		uint8_t keep[512];
		memcpy(keep, work, ad);
		attach(work, ad_at, ad, 0, 0, &team, &rc);
		CHECK(!memcmp(work, keep, ad), "bad magic at %zu", bad_at[i]);
	}
	CHECK(anx_adjust_context(0, 0) == 0, "no blob");
}

/* slot 0x1a8 on a program with these entitlements: what tccd will find on it, "" for nothing at all */
static const char *passed_on(const char *xml, size_t n, int platform)
{
	struct prog *g = process(xml, n, 0);
	g->csb[0x20] = (uint8_t)platform;
	held = 0, refs = 0, objects = 0, rights[0] = 0;
	CHECK(anx_adjust_context(0, (struct cs_blob *)g->csb) == 0, "slot 0x1a8 never refuses");
	CHECK(refs == (held ? 1 : 0), "%d references, the blob's alone is right", refs);
	done(g);
	return held ? rights : "";
}
#define PLIST "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>"
#define PEND "</dict></plist>"
#define ALLOW "<key>com.apple.private.tcc.allow</key>"
#define SCREEN ALLOW "<array><string>kTCCServiceScreenCapture</string></array>"
#define QUIET "<key>com.apple.private.screencapturekit.noprompt</key>"
#define GOTQ "com.apple.private.screencapturekit.noprompt=true"
#define GOT "com.apple.private.tcc.allow:kTCCServiceScreenCapture"

static void rights_for_tccd(void)
{
	static const struct { const char *what, *xml, *want; } c[] = {
		{"the right", PLIST SCREEN PEND "\n", GOT},
		{"several services, as written", PLIST ALLOW "<array><string>kTCCServiceCamera</string><string>kTCCServiceScreenCapture</string></array>" PEND,
		 "com.apple.private.tcc.allow:kTCCServiceCamera,kTCCServiceScreenCapture"},
		{"a blank stays part of the name", PLIST ALLOW "<array><string>kTCCServicePhotosAdd </string></array>" PEND,
		 "com.apple.private.tcc.allow:kTCCServicePhotosAdd "},
		{"no other key comes along", PLIST "<key>com.apple.security.cs.disable-library-validation</key><true/>"
		 "<key>com.apple.private.tcc.manager</key><true/><key>com.apple.private.tcc.allow.overridable</key><array><string>x</string></array>"
		 "<key>com.apple.private.tcc.allo</key><true/><key>com.apple.developer.endpoint-security.client</key><true/>" SCREEN
		 "<key>com.apple.private.tcc.allow-prompting</key><array><string>kTCCServiceAll</string></array>" PEND, GOT},
		{"without the right: no object", PLIST "<key>com.apple.private.tcc.manager</key><true/>" PEND, ""},
		{"both", PLIST QUIET "<true/>" SCREEN PEND, GOT ";" GOTQ},
		{"only the flag", PLIST QUIET "<true/>" PEND, GOTQ},
		{"the flag is false", PLIST QUIET "<false/>" SCREEN PEND, GOT},
		{"only the flag, false: no object", PLIST QUIET "<false/>" PEND, ""},
		{"its neighbours don't come along", PLIST "<key>com.apple.private.screencapturekit.systemRecording</key><true/>"
		 "<key>com.apple.private.screencapturekit</key><true/><key>com.apple.private.screencapturekit.nopromp</key><true/>" SCREEN PEND, GOT},
		{"the flag twice", PLIST QUIET "<true/>" QUIET "<true/>" SCREEN PEND, ""},
		{"the flag twice, false and true", PLIST QUIET "<false/>" SCREEN QUIET "<true/>" PEND, ""},
		{"the flag as a number", PLIST QUIET "<integer>1</integer>" SCREEN PEND, ""},
		{"the flag as a string", PLIST QUIET "<string>true</string>" SCREEN PEND, ""},
		{"the flag as a list", PLIST QUIET "<array><string>x</string></array>" SCREEN PEND, ""},
		{"an opened true", PLIST QUIET "<true></true>" SCREEN PEND, ""},
		{"a true with an attribute", PLIST QUIET "<true a=\"1\"/>" SCREEN PEND, ""},
		{"another word", PLIST QUIET "<truex/>" SCREEN PEND, ""},
		{"the flag without a value", PLIST SCREEN QUIET PEND, ""},
		{"the flag in a nested dictionary", PLIST "<key>x</key><dict>" QUIET "<true/></dict>" SCREEN PEND, GOT},
		{"the flag of a driver", PLIST "<key>com.apple.developer.driverkit</key><true/>" QUIET "<true/>" PEND, ""},
		{"an empty dictionary", PLIST PEND, ""},
		{"only in a nested dictionary", PLIST "<key>x</key><dict>" SCREEN "</dict>" PEND, ""},
		{"only in a comment", PLIST "<!--" SCREEN "-->" PEND, ""},
		{"twice, the same", PLIST SCREEN SCREEN PEND, ""},
		{"twice, the first empty", PLIST ALLOW "<array></array>" SCREEN PEND, ""},
		{"twice, the second behind other keys", PLIST SCREEN "<key>a</key><true/>" ALLOW "<true/>" PEND, ""},
		{"a key with an entity", PLIST "<key>com.apple.private.tcc&#46;allow</key><array><string>kTCCServiceAll</string></array>" SCREEN PEND, ""},
		{"true, not an array", PLIST ALLOW "<true/>" PEND, ""},
		{"a string", PLIST ALLOW "<string>kTCCServiceScreenCapture</string>" PEND, ""},
		{"an array of something else", PLIST ALLOW "<array><true/></array>" PEND, ""},
		{"an array in the array", PLIST ALLOW "<array><array><string>kTCCServiceCamera</string></array></array>" PEND, ""},
		{"an empty string", PLIST ALLOW "<array><string></string></array>" PEND, ""},
		{"a string with an entity", PLIST ALLOW "<array><string>kTCCService&#65;ll</string></array>" PEND, ""},
		{"a comment inside a string", PLIST ALLOW "<array><string>kTCC<!-- -->All</string></array>" PEND, ""},
		{"a driver", PLIST "<key>com.apple.developer.driverkit</key><true/>" SCREEN PEND, ""},
		{"a driver, named last", PLIST SCREEN "<key>com.apple.developer.driverkit</key><true/>" PEND, ""},
		{"cut off after the right", PLIST SCREEN, ""},
		{"no </plist>", PLIST SCREEN "</dict>", ""},
		{"something behind the end", PLIST SCREEN PEND "<dict/>", ""},
		{"an attribute", PLIST ALLOW "<array ID=\"1\"><string>kTCCServiceScreenCapture</string></array>" PEND, ""},
		{"no dictionary", "<plist version=\"1.0\"><array/></plist>", ""},
	};
	uint64_t f0 = anx_ents_filled, m0 = anx_ents_malformed;
	anx_rules_platform_mark = 1;
	for (size_t i = 0; i < sizeof c / sizeof *c; i++) {
		const char *got = passed_on(c[i].xml, strlen(c[i].xml), 1);
		CHECK(!strcmp(got, c[i].want), "%s: \"%s\"", c[i].what, got);
		got = passed_on(c[i].xml, strlen(c[i].xml), 0);
		CHECK(!held && !objects, "%s: a program outside the trust cache got \"%s\"", c[i].what, got);
	}
	CHECK(anx_ents_filled == f0 + 9 && anx_ents_malformed > m0, "counted");

	/* lengths: 64 characters and 128 strings pass, one more of either gives the program nothing */
	static char x[1 << 21];
	for (int len = 64; len <= 65; len++) {
		sprintf(x, PLIST ALLOW "<array><string>%0*d</string></array>" PEND, len, 7);
		CHECK(!!*passed_on(x, strlen(x), 1) == (len == 64), "a string of %d", len);
	}
	for (int items = 128; items <= 129; items++) {
		strcpy(x, PLIST ALLOW "<array>");
		for (int i = 0; i < items; i++)
			strcat(x, "<string>kTCCServiceCamera</string>");
		strcat(x, "</array>" PEND);
		CHECK(!!*passed_on(x, strlen(x), 1) == (items == 128), "%d strings", items);
	}
	/* every cut of a good one: no read past the end (the sanitizer looks), nothing passed on */
	const char *good = PLIST SCREEN PEND;
	for (size_t n = 1; n < strlen(good); n++)
		CHECK(!*passed_on(good, n, 1), "cut to %zu", n);
	/* the largest signature the kernel hands over, full of keys and of nesting: one walk, done at once */
	strcpy(x, PLIST);
	char *e = x + strlen(x);
	while (e - x < 0x100000 - 200)
		e += sprintf(e, "<key>k</key><true/>");
	e += sprintf(e, SCREEN PEND);
	CHECK(!strcmp(passed_on(x, (size_t)(e - x), 1), GOT), "a megabyte of keys");
	e = x + sprintf(x, PLIST "<key>k</key>");
	while (e - x < 0x100000 - 200)
		e += sprintf(e, "<array>");
	CHECK(!*passed_on(x, (size_t)(e - x), 1), "a megabyte of nesting");

	const char *ok = PLIST SCREEN PEND;
	for (no_memory = 1; no_memory <= 3; no_memory++)
		CHECK(!*passed_on(ok, strlen(ok), 1), "no memory at step %d", no_memory);
	no_memory = 4;
	CHECK(!*passed_on(PLIST SCREEN QUIET "<true/>" PEND, strlen(PLIST SCREEN QUIET "<true/>" PEND), 1), "no memory for the flag: nothing half done");
	no_memory = 0;
	anx_rules_ents_object = 0;
	CHECK(!*passed_on(ok, strlen(ok), 1), "anx_ents=0");
	anx_rules_ents_object = 1;
	anx_rules_platform_mark = 0;
	CHECK(!*passed_on(ok, strlen(ok), 1) && !*passed_on(ok, strlen(ok), 0), "without the mark nothing says whose code it is");
	anx_rules_platform_mark = 1;
	CHECK(!*passed_on(0, 0, 1), "a signature without entitlements");

	struct prog *g = process(ok, strlen(ok), 0);
	g->csb[0x20] = 1;
	held = &value, objects = 0;
	anx_adjust_context(0, (struct cs_blob *)g->csb);
	CHECK(held == &value && !objects, "an object already there stays");
	held = 0;
	uint32_t bad[] = { 0x7171defb, 0, 8, 0x100001 }; /* the magic, then lengths */
	for (int i = 0; i < 4; i++) {
		uint8_t keep[8];
		uint32_t v = i ? __builtin_bswap32(bad[i]) : bad[i];
		memcpy(keep, g->ents, 8);
		memcpy(g->ents + (i ? 4 : 0), &v, 4);
		anx_adjust_context(0, (struct cs_blob *)g->csb);
		CHECK(!held && !objects, "damaged entitlements blob %d", i);
		memcpy(g->ents, keep, 8);
	}
	done(g);
}

/* amfi_rules_test FILE: programs' entitlements from an installed system, "path<tab>xml" per line; prints what each passes on */
static int survey(const char *file)
{
	static char line[1 << 21];
	FILE *f = fopen(file, "r");
	if (!f)
		return 2;
	anx_rules_platform_mark = 1;
	while (fgets(line, sizeof line, f)) {
		char *t = strchr(line, '\t');
		if (!t)
			continue;
		*t++ = 0;
		t[strcspn(t, "\n")] = 0;
		uint64_t m = anx_ents_malformed;
		const char *r = *t ? passed_on(t, strlen(t), 1) : "";
		printf("%s\t%s\n", line, anx_ents_malformed != m ? "NOT READ" : r);
	}
	fclose(f);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc > 1)
		return survey(argv[1]);
	entitlements();
	signatures();
	rights_for_tccd();
	printf("amfi_rules_test: %d failures\n", fails);
	return fails != 0;
}
