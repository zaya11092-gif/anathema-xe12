// SPDX-License-Identifier: MIT
// One uncompressed image. No I/O, kernel hooks, firmware pins or device access.
#ifndef RP_XTX_FW_INTAKE_H
#define RP_XTX_FW_INTAKE_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

// The driver supplies an immutable, authenticated allowlist and trusted ops.
// Neither may come from the external image or its provider. Names are NUL-
// terminated canonical xb_firmware names. The external name is a byte span.
struct xtx_fw_pin {
	const char *name;
	size_t size;
	uint8_t sha256[32];
};

struct xtx_fw_ops {
	void *context;
	void *(*allocate)(void *, size_t); // fresh, private, disjoint allocation
	void (*discard)(void *, void *, size_t);
	int (*sha256)(void *, const void *, size_t, uint8_t[32]); // 0 after writing all 32 bytes
};

// Zero-initialize. One owner, serialized access. Keep the manifest and
// context alive until release. An occupied slot is never replaced.
struct xtx_fw_image {
	const char *name;
	const void *data;
	size_t size;
	void *context;
	void (*discard)(void *, void *, size_t);
};

static inline void xtx_fw_drop(struct xtx_fw_image *image)
{
	if (!image || !image->data) return;
	struct xtx_fw_image old = *image;
	const struct xtx_fw_image empty = {NULL, NULL, 0, NULL, NULL};
	*image = empty;
	old.discard(old.context, (void *)old.data, old.size);
}

static inline int xtx_fw_name_ok(const char *name, size_t n)
{
	if (!name || n <= 11 || memcmp(name, "amdgpu/", 7) || memcmp(name + n - 4, ".bin", 4))
		return 0;
	if (!memcmp(name + 7, "dcn", 3)) return 0; // no display core in P1a
	for (size_t i = 7; i < n - 4; ++i) {
		char c = name[i];
		if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '_') return 0;
	}
	return 1;
}

// name_len excludes a terminator. Size and digest refer to raw file bytes.
// Trust exactly the private bytes retained on success, never a previous
// measurement of a mutable source. Returns 0 on success like xb_firmware.
static inline int xtx_fw_intake(struct xtx_fw_image *out, const struct xtx_fw_ops *ops,
                                const struct xtx_fw_pin *pins, size_t count,
                                const char *name, size_t name_len, const void *src, size_t size)
{
	const struct xtx_fw_pin *pin = NULL;
	const uint8_t zero[32] = {0};
	uint8_t digest[32] = {0};
	if (!out || out->data || !ops || !ops->allocate || !ops->discard || !ops->sha256 ||
	    !pins || !name || !src || !size || size > UINT32_MAX) return -1;
	for (size_t i = 0; i < count; ++i) {
		if (!pins[i].name) return -1;
		size_t n = strlen(pins[i].name);
		if (n != name_len || memcmp(name, pins[i].name, n)) continue;
		if (pin || !xtx_fw_name_ok(pins[i].name, n)) return -1;
		pin = &pins[i];
	}
	if (!pin || pin->size != size || !memcmp(pin->sha256, zero, sizeof(zero))) return -1;
	void *owned = ops->allocate(ops->context, size);
	if (!owned) return -1;
	memcpy(owned, src, size);
	if (ops->sha256(ops->context, owned, size, digest) ||
	    memcmp(digest, pin->sha256, sizeof(digest))) {
		ops->discard(ops->context, owned, size);
		return -1;
	}
	const struct xtx_fw_image accepted = {pin->name, owned, size, ops->context, ops->discard};
	*out = accepted;
	return 0;
}
#endif
