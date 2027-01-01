/* SPDX-License-Identifier: BSD-2-Clause */
/* A controller nobody has told us about, against the model: test_any [DIR of the real files] */
#include "../btfw.h"
#include "model.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct model m;
static struct btfw b;
static int fails, checks;
static char said[8192];
static bool have;
static const char *dir;

static int op_control(void *c, const uint8_t *d, uint32_t n, uint32_t ms) { (void)c; (void)ms; return model_control(&m, d, n); }
static int op_event(void *c, uint8_t *d, uint32_t n, uint32_t ms) { (void)c; int r = model_event(&m, d, n, ms); return r == M_TIMEOUT ? BTFW_TIMEOUT : r; }
static int op_out(void *c, const uint8_t *d, uint32_t n, uint32_t ms) { (void)c; (void)ms; return model_bulk_out(&m, d, n); }
static int op_in(void *c, uint8_t *d, uint32_t n, uint32_t ms) { (void)c; return model_bulk_in(&m, d, n, ms); }
static int op_setup(void *c, uint8_t t, uint8_t r, uint16_t v, uint16_t i, uint8_t *d, uint32_t n, uint32_t ms) { (void)c; (void)ms; return model_setup(&m, t, r, v, i, d, n); }
static uint64_t op_now(void *c) { (void)c; return m.now; }
static void op_sleep(void *c, uint32_t ms) { (void)c; m.now += ms; }
static bool op_known(void *c, const char *n) { (void)c; (void)n; return have; }
static bool op_file(void *c, const char *n, const uint8_t **d, size_t *len)
{
	static uint8_t files[2][1 << 18];
	static int at;
	char path[512];
	(void)c;
	snprintf(path, sizeof path, "%s/%s", dir, n);
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	at = !at;
	*d = files[at];
	*len = fread(files[at], 1, sizeof files[at], f);
	fclose(f);
	return true;
}
static void *op_alloc(size_t n) { return malloc(n); }
static void op_release(void *p, size_t n) { (void)n; free(p); }
static void op_say(void *c, const char *t) { (void)c; size_t n = strlen(said); snprintf(said + n, sizeof said - n, "%s\n", t); }
static const struct btfw_ops ops = { .control = op_control, .event = op_event, .bulk_out = op_out, .bulk_in = op_in, .setup = op_setup,
	.now_ms = op_now, .sleep = op_sleep, .known = op_known, .file = op_file, .alloc = op_alloc, .release = op_release, .say = op_say };

#define CHECK(x) do { checks++; if (!(x)) { if (fails++ < 30) printf("FAIL %d %s\n  %s | %s\n", __LINE__, #x, m.violation, said); } } while (0)

static void start(const char *company, const char *lmp, const char *rev, const char *ver)
{
	model_init(&m);
	model_set(&m, "kind", "rtl");
	model_set(&m, "company", company);
	model_set(&m, "lmp", lmp);
	model_set(&m, "hci_rev", rev);
	model_set(&m, "hci_ver", ver);
	said[0] = 0;
}
static enum btfw_state identify(void) { btfw_init(&b, &ops, 0, BTFW_ANY, 0x1234); return btfw_identify(&b); }

int main(int argc, char **argv)
{
	dir = argc > 1 ? argv[1] : "/nonexistent";
	/* Broadcom 15, Intel 2, CSR 10, Qualcomm 29, MediaTek 70, and two whose low byte is Realtek's 93: whatever files we have, nothing is loaded */
	static const char *const company[] = { "15", "2", "10", "29", "70", "0", "0xffff", "0x015d", "0x5d00" };
	for (unsigned i = 0; i < sizeof company / sizeof *company; i++)
		for (int h = 0; h < 2; h++) {
			have = h;
			start(company[i], "0x8761", "0xb", "0xa");      /* a Realtek's numbers under another's name */
			CHECK(identify() == BTFW_RUNNING && b.maker == BTFW_ANY && !b.nfiles && m.answers == 1 && !m.violation[0]);
			CHECK(strstr(said, "nothing to load"));
			CHECK(btfw_settle(&b) == 0 && !m.violation[0] && !m.running && !m.pieces);
			/* the first answer lost, bad, too long: asked again. None at all, or no device: not ours to hand over */
			for (int f = 0; f < 3; f++) {
				start(company[i], "0x8761", "0xb", "0xa");
				*(f == 0 ? &m.lose : f == 1 ? &m.bad : &m.junk) = 1;
				CHECK(identify() == BTFW_RUNNING && b.maker == BTFW_ANY && m.now < 30000);
			}
			for (int g = 1; g <= 2; g++) {
				start(company[i], "0x8761", "0xb", "0xa");
				m.gone = g;
				CHECK(identify() == BTFW_FAILED && m.now < 60000);
			}
			start(company[i], "0x8761", "0xb", "0xa");
			m.stray = true;
			m.delay = 50;
			m.packet = 16;
			CHECK(identify() == BTFW_RUNNING && !b.nfiles);
		}
	/* a Realtek under a number not on our list */
	have = true;
	start("0x5d", "0x8761", "0xb", "0xa");
	CHECK(identify() == BTFW_NEEDS && b.maker == BTFW_REALTEK && b.nfiles && strstr(b.files[0], "rtl8761b"));
	CHECK(btfw_identify(&b) == BTFW_NEEDS && b.maker == BTFW_REALTEK);     /* the kext asks again before it loads */
	if (argc > 1) {
		start("0x5d", "0x8761", "0xb", "0xa");
		model_set(&m, "rom", "1");
		CHECK(identify() == BTFW_NEEDS && btfw_load(&b) == 0 && m.running && !m.violation[0]);
		CHECK(identify() == BTFW_RUNNING && b.maker == BTFW_REALTEK);
	}
	have = false;
	start("0x5d", "0x8761", "0xb", "0xa");
	CHECK(identify() == BTFW_RUNNING && b.maker == BTFW_REALTEK && !b.nfiles);
	have = true;
	start("0x5d", "0x7777", "0x1", "0x9");
	CHECK(identify() == BTFW_RUNNING && !b.nfiles);
	printf("any controller: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
