// SPDX-License-Identifier: MIT
// A pass only binds a parsed discovery profile to a simulated provider.
// Never use it alone to authorize initialization, mapping or submission.
#ifndef XTX_IDENTITY_H
#define XTX_IDENTITY_H
#include "radeon_probe.h"

struct xtx_owner {
    uint64_t boot, nub, reset_epoch; // nonzero, opaque, never serialized
    uint16_t vendor, device;
};

struct xtx_profile {
    // No production default. Caller must independently verify these IP revisions.
    uint8_t gc, sdma, mp0, mp1;
};

struct xtx_provider {
    struct rp_mmio io;
    // Driver-owned callback must sample the provider backing io.ctx.
    // Captured files must never implement this interface in production.
    int (*snapshot)(void *, struct xtx_owner *);
};

static inline int xtx_same_owner(struct xtx_owner a, struct xtx_owner b)
{
    return a.boot && a.nub && a.reset_epoch &&
           a.vendor == 0x1002 && a.device == 0x744c &&
           a.boot == b.boot && a.nub == b.nub && a.reset_epoch == b.reset_epoch &&
           a.vendor == b.vendor && a.device == b.device;
}

// Check packet-family prerequisites separately from provider identity.
static inline int xtx_blocks_match(const struct rp_result *r, const struct xtx_profile *p)
{
    if (!p || !r || r->ip_version != 3 || r->num_dies != 1 ||
        r->count < 4 || r->count >= RP_MAX_BLOCKS) return 0;
    const struct { uint16_t id; uint8_t major, revision; } need[] = {
        {11,11,p->gc}, {42,6,p->sdma}, {255,13,p->mp0}, {1,13,p->mp1}
    };
    for (size_t k=0; k<sizeof need/sizeof *need; ++k) {
        int seen=0;
        for (int i=0; i<r->count; ++i) {
            const struct rp_block *b=&r->block[i];
            if (b->hw_id != need[k].id || b->instance) continue;
            if (seen || b->die || b->harvest || !b->num_base ||
                b->major != need[k].major || b->minor || b->revision != need[k].revision)
                return 0;
            seen=1;
        }
        if (!seen) return 0;
    }
    return 1;
}

// Scratch is temporary, caller-owned, disjoint and untrusted on every return.
// Require a successful read in this call. No interface accepts saved records.
// The owner must hold its provider reference and serialize reset/detach
// throughout the check. Epochs must advance on reset and cannot be reused.
static inline int xtx_identity_matches(const struct xtx_provider *provider,
        struct xtx_owner target, const struct xtx_profile *profile,
        uint8_t *bytes, size_t capacity, struct rp_result *scratch)
{
    if (!provider || !profile || !provider->snapshot || !scratch || !bytes ||
        capacity < RP_DISCOVERY_TMR_SIZE) return 0;
    const struct rp_mmio io=provider->io;
    if (!io.ctx || !io.rd || !io.aper || !io.sleep_ms || io.wr || io.allow_index)
        return 0;
    struct xtx_owner before={0}, after={0};
    if (provider->snapshot(io.ctx,&before) || !xtx_same_owner(before,target)) return 0;
    uint32_t mb=0, msg=0;
    if (rp_read_discovery(&io,bytes,RP_DISCOVERY_TMR_SIZE,&mb,&msg,NULL,0)
            != RP_SRC_APERTURE ||
        rp_parse_discovery(bytes,RP_DISCOVERY_TMR_SIZE,scratch,NULL,0) ||
        !xtx_blocks_match(scratch,profile)) return 0;
    return !provider->snapshot(io.ctx,&after) && xtx_same_owner(after,target);
}
#endif
