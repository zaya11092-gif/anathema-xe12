// SPDX-License-Identifier: MIT
// Caller serializes intake, use, and teardown. No kernel or hardware calls.
#ifndef XTX_C8_SET_H
#define XTX_C8_SET_H
#include "xtx_c8_pins.h"

enum { XTX_C8_COUNT = sizeof(xtx_c8_pins)/sizeof(xtx_c8_pins[0]) };
struct xtx_c8_set {
    struct xtx_fw_image slot[XTX_C8_COUNT];
};

static inline uint32_t xtx_c8_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}

// This particular SDMA v2.0 profile has two adjacent, nonempty thread images.
// Both offsets are absolute. Check before making either view available.
static inline int xtx_c8_sdma_layout(const void *data, size_t n)
{
    const uint8_t *b = (const uint8_t *)data;
    if (!b || n < 64 || n > UINT32_MAX || xtx_c8_le32(b) != n ||
        xtx_c8_le32(b+4) != 64 || xtx_c8_le32(b+8) != 2 || xtx_c8_le32(b+12) != 6) return 0;
    uint32_t start = xtx_c8_le32(b+24), first = xtx_c8_le32(b+36);
    uint32_t next = xtx_c8_le32(b+48), second = xtx_c8_le32(b+52);
    return start >= 64 && start < n && xtx_c8_le32(b+20) == n-start &&
           first && first <= n-start && next == start+first && second && second == n-next;
}

static inline void xtx_c8_clear(struct xtx_c8_set *s)
{
    if (s) for (size_t i=0; i<XTX_C8_COUNT; ++i) xtx_fw_drop(&s->slot[i]);
}

// Only accept an empty slot in a zero-initialized set. A bad entry drops
// the entire partial set. Never ingest into a published or borrowed set.
static inline int xtx_c8_add(struct xtx_c8_set *s, const struct xtx_fw_ops *ops,
                             const char *name, size_t len, const void *bytes, size_t n)
{
    if (!s) return -1;
    for (size_t i=0; name && i<XTX_C8_COUNT; ++i) {
        const char *want = xtx_c8_pins[i].name;
        if (len != strlen(want) || memcmp(name,want,len)) continue;
        if (xtx_fw_intake(&s->slot[i], ops, xtx_c8_pins, XTX_C8_COUNT, name, len, bytes, n)) break;
        if (!strcmp(want,"amdgpu/sdma_6_0_0.bin") && !xtx_c8_sdma_layout(s->slot[i].data,n)) break;
        return 0;
    }
    xtx_c8_clear(s);
    return -1;
}

// Match xb_firmware naming and return convention. Lifetime ends at clear.
// A partial set is invisible. A driver must drain users before teardown.
static inline int xtx_c8_lookup(const struct xtx_c8_set *s, const char *name,
                                const void **data, size_t *size)
{
    if (!data || !size) return -1;
    *data=NULL; *size=0;
    if (!s || !name) return -1;
    const struct xtx_fw_image *match=NULL;
    for (size_t i=0; i<XTX_C8_COUNT; ++i) {
        const struct xtx_fw_image *image=&s->slot[i];
        if (!image->data || !image->name || strcmp(image->name,xtx_c8_pins[i].name) || image->size!=xtx_c8_pins[i].size) return -1;
        if (!strcmp(name,image->name)) match=image;
    }
    if (!match) return -1;
    *data=match->data; *size=match->size;
    return 0;
}
#endif
