// SPDX-License-Identifier: MIT
// The real pin table (names, sizes and hashes only) against what xtx_fw_files.h needs of it, the SDMA check against
// struct sdma_firmware_header_v2_0's offsets, and the names the set must refuse. No firmware.
#include <assert.h>
#include <stdio.h>
#include "../xb/xtx_fw_files.h"

static void put(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

int main(void)
{
	uint8_t b[96] = {0};
	assert(XTX_C8_COUNT == 11);
	for (size_t i = 0; i < XTX_C8_COUNT; i++) {
		const struct xtx_fw_pin *p = &xtx_c8_pins[i];
		static const uint8_t zero[32];
		assert(xtx_fw_name_ok(p->name, strlen(p->name)) && strlen(p->name) - 7 < 64 && p->size && p->size < 1u << 20);
		assert(memcmp(p->sha256, zero, 32));
		for (size_t k = 0; k < i; k++) assert(strcmp(p->name, xtx_c8_pins[k].name) && memcmp(p->sha256, xtx_c8_pins[k].sha256, 32));
	}
	put(b, 96); put(b + 4, 64); put(b + 8, 2); put(b + 12, 6); put(b + 20, 32); put(b + 24, 64); put(b + 36, 12); put(b + 48, 76); put(b + 52, 20);
	assert(xtx_c8_sdma_layout(b, 96) && !xtx_c8_sdma_layout(b, 95) && !xtx_c8_sdma_layout(b, 63) && !xtx_c8_sdma_layout(NULL, 96));
	static const int fields[] = {0, 4, 8, 12, 20, 24, 36, 48, 52};
	static const uint32_t wrong[] = {0, 1, 95, 97, 0x7fffffff, 0x80000000, 0xffffffc0, 0xffffffff};
	for (size_t f = 0; f < sizeof(fields) / sizeof(fields[0]); f++) {
		const uint32_t was = xtx_c8_le32(b + fields[f]);
		for (size_t w = 0; w < sizeof(wrong) / sizeof(wrong[0]); w++) { put(b + fields[f], wrong[w]); assert(!xtx_c8_sdma_layout(b, 96)); }
		put(b + fields[f], was);
	}
	// a name is a span: bytes after a NUL do not hide in it
	struct xtx_c8_set s = {0};
	assert(xtx_c8_add(&s, NULL, "amdgpu/smu_13_0_0.bin\0x", 23, b, 96) && xtx_c8_add(&s, NULL, "amdgpu/smu_13_0_0.bin", 22, b, 96));
	puts("XTX C8 pins, SDMA layout and names ok");
	return 0;
}
