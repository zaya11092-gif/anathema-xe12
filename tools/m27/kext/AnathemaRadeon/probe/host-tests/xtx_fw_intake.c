// SPDX-License-Identifier: MIT
// Synthetic only. SHA-256("abc") is a test vector, never a firmware pin.
#include "../xtx_fw_intake.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#if defined(__APPLE__) && !defined(XTX_TEST_STUB)
#include <CommonCrypto/CommonDigest.h>
#endif

static const struct xtx_fw_pin fixture = {
	"amdgpu/xtx_fixture.bin", 3,
	{0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
	 0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad}
};
static char src[] = "abc";
static int fail_alloc, fail_hash, allocations, releases, hashes;
static void *live;
static struct xtx_fw_image image;

static void *reserve(void *ctx, size_t n)
{
	assert(ctx == &image && !live && n == 3);
	if (fail_alloc) return NULL;
	++allocations;
	live = malloc(n);
	assert(live);
	return live;
}

static void discard(void *ctx, void *p, size_t n)
{
	assert(ctx == &image && p == live && n == 3 && !image.data);
	++releases;
	free(p);
	live = NULL;
}

static int hash(void *ctx, const void *p, size_t n, uint8_t out[32])
{
	assert(ctx == &image && p == live && p != src && n == 3 && !image.data);
	++hashes;
	src[0] = 'x'; // change the provider's bytes before hashing
#if defined(__APPLE__) && !defined(XTX_TEST_STUB)
	assert(CC_SHA256(p, (CC_LONG)n, out) == out);
#else
	// Portable callback contract test. Only the synthetic known answer is modeled.
	memset(out, 0, 32);
	if (!memcmp(p, "abc", 3)) memcpy(out, fixture.sha256, 32);
#endif
	return fail_hash;
}

int main(void)
{
	struct xtx_fw_ops ops = {&image, reserve, discard, hash};
	struct xtx_fw_pin pins[] = {fixture, fixture};
	const char *name = fixture.name;
	size_t n = strlen(name);
	const char *bad[] = {"", "xtx_fixture.bin", "amdgpu/../xtx_fixture.bin",
	                     "amdgpu/xtx_fixture.bin.zst", "amdgpu/dcn_fixture.bin",
	                     "amdgpu/xtx_Fixture.bin", "amdgpu/wrong.bin"};
	for (size_t i = 0; i < sizeof(bad)/sizeof(bad[0]); ++i) {
		assert(xtx_fw_intake(&image, &ops, pins, 1, bad[i], strlen(bad[i]), src, 3));
		if (i + 1 < sizeof(bad)/sizeof(bad[0])) {
			pins[1].name = bad[i];
			assert(xtx_fw_intake(&image, &ops, pins, 2, bad[i], strlen(bad[i]), src, 3));
		}
	}
	pins[1] = fixture;
	assert(xtx_fw_intake(&image, &ops, pins, 2, name, n, src, 3)); // ambiguous
	assert(xtx_fw_intake(&image, &ops, pins, 0, name, n, src, 3));
	assert(xtx_fw_intake(&image, &ops, pins, 1, name, n+1, src, 3));
	assert(xtx_fw_intake(&image, &ops, pins, 1, name, n-1, src, 3));
	assert(xtx_fw_intake(&image, &ops, pins, 1, name, n, src, 0));
	assert(xtx_fw_intake(&image, &ops, pins, 1, name, n, src, 2));
	assert(xtx_fw_intake(&image, &ops, pins, 1, name, n, src, 4));
	assert(xtx_fw_intake(&image, &ops, pins, 1, name, n, NULL, 3));
#define INTAKE() xtx_fw_intake(&image, &ops, pins, 1, name, n, src, 3)
	memset(pins[0].sha256, 0, 32);
	assert(INTAKE());
	pins[0] = fixture;
	ops.sha256 = NULL;
	assert(INTAKE());
	ops.sha256 = hash;
	ops.discard = NULL;
	assert(INTAKE());
	ops.discard = discard;
	fail_alloc = 1;
	assert(INTAKE() && !allocations && !hashes && !image.data);
	fail_alloc = 0;
	fail_hash = 1;
	assert(INTAKE() && releases == 1 && !image.data); // correct digest, callback failed
	fail_hash = 0;
	assert(INTAKE() && releases == 2 && !image.data); // altered input
	src[0] = 'a';
	pins[0].sha256[31] ^= 1;
	assert(INTAKE() && releases == 3 && !image.data);
	pins[0] = fixture;
	src[0] = 'a';
	assert(!INTAKE() && image.data == live && image.size == 3 && !strcmp(image.name, name));
	assert(src[0] == 'x' && !memcmp(image.data, "abc", 3));
	assert(INTAKE() && image.data == live && hashes == 4); // occupied
	xtx_fw_drop(&image);
	xtx_fw_drop(&image);
	assert(!image.data && !image.name && !image.size && !live && releases == 4 && allocations == releases);

#if defined(__APPLE__) && !defined(XTX_TEST_STUB)
	puts("XTX firmware intake passed with CommonCrypto SHA-256 on synthetic input");
#else
	puts("XTX firmware intake passed with a test double (no cryptographic validation)");
#endif
	return 0;
}
