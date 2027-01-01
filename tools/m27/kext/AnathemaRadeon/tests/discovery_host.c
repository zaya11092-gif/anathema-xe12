// SPDX-License-Identifier: MIT
// One process per fixture. Both parsers see the same synthetic bytes.
#ifdef NDEBUG
#error "This comparison requires active assertions"
#endif
#include <assert.h>
#include <stdio.h>
#include "probe/host-tests/discovery_fixture.h"

int xkpi_init(int);
int amd_discovery_test(const uint8_t *, size_t, unsigned gc, unsigned sdma, int apu);

static const struct ipdef apu[] = {
	{11, 0, 10, 3, 6, 0, 0, 3}, {271, 0, 3, 1, 5, 0, 0, 3}, {255, 0, 13, 0, 5, 0, 0, 3},
	{1, 0, 13, 0, 5, 0, 0, 3}, {42, 0, 5, 2, 6, 0, 0, 3}, {12, 0, 3, 1, 2, 0, 0, 3},
	{34, 0, 2, 3, 0, 0, 0, 3}, {40, 0, 5, 2, 1, 0, 0, 3},
};
static const struct ipdef dgpu[] = {
	{11, 0, 11, 0, 0, 0, 0, 3}, {271, 0, 3, 2, 0, 0, 0, 3}, {255, 0, 13, 0, 0, 0, 0, 3},
	{1, 0, 13, 0, 0, 0, 0, 3}, {42, 0, 6, 0, 0, 0, 0, 3}, {12, 0, 4, 0, 0, 0, 0, 3},
	{34, 0, 3, 0, 0, 0, 0, 3}, {40, 0, 6, 0, 0, 0, 0, 3},
};

static char expected[64];
int discovery_requests;

// Never look up a file, even with a firmware directory set in the environment.
int __wrap_xb_firmware(const char *name, const void **data, size_t *size)
{
	printf("SDMA requested %s, P0 predicted %s\n", name, expected);
	assert(!strcmp(name, expected));
	++discovery_requests;
	return -1;
}

int main(int argc, char **argv)
{
	struct rp_result result;
	char error[128], prefix[32];
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc != 2 || (strcmp(argv[1], "apu") && strcmp(argv[1], "dgpu"))) return 2;
	const int integrated = !strcmp(argv[1], "apu");
	_Static_assert(sizeof(apu) == sizeof(dgpu), "same number of blocks");
	size_t n = build(integrated ? apu : dgpu, sizeof(apu) / sizeof(*apu), integrated ? 4 : 3, integrated);

	// An empty harvest table for the v3 and v4 records.
	const unsigned bytes = 8 + 32 * 4;
	assert(n + bytes <= sizeof(bin));
	w32(n, 0x56524148); w32(n + 4, 1);
	w16(28, n); w16(30, sum(n, bytes)); w16(32, bytes);
	n += bytes;
	w16(10, n); w16(8, sum(10, n - 10));

	assert(!rp_parse_discovery(bin, n, &result, error, sizeof(error)));
	assert(rp_ucode_prefix(&result, 42, prefix, sizeof(prefix)));
	assert(!strcmp(prefix, integrated ? "sdma_5_2_6" : "sdma_6_0_0"));
	snprintf(expected, sizeof(expected), "amdgpu/%s.bin", prefix);
	assert(!xkpi_init(0));
	assert(!amd_discovery_test(bin, sizeof(bin), rp_version(&result, 11), rp_version(&result, 42), integrated));
	assert(discovery_requests == 1);
	printf("CPU discovery comparison passed (%s, no image supplied)\n", argv[1]);
	return 0;
}
