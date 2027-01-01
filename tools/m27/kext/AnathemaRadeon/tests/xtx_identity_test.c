// SPDX-License-Identifier: MIT
// Mock callbacks only. Revisions deliberately invented for the test.
#include "xtx_identity.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const struct xtx_owner target={44,88,2,0x1002,0x744c};
static const struct xtx_profile profile={2,4,6,8};
static struct mock {
    struct xtx_owner owner;
    unsigned reads, snapshots;
    int no_window, reset, corrupt, fail_after;
    uint8_t table[RP_DISCOVERY_TMR_SIZE];
} m;
static void put(uint8_t *p, unsigned v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); }
static unsigned sum(const uint8_t *p, size_t n) {
    unsigned s=0;
    while (n--) s+=*p++;
    return s;
}
static void fixture(void) {
    memset(&m,0,sizeof m);
    m.owner=target;
    uint8_t *b=m.table, *ip=b+96, *die=ip+80;
    put(b,0x1407); put(b+2,0x2821); put(b+4,1); put(b+10,228);
    put(b+12,96); put(b+16,132);
    put(ip,0x5049); put(ip+2,0x5344); put(ip+4,3); put(ip+6,132);
    put(ip+12,1); put(ip+16,176); put(die+2,4);
    const unsigned ids[]={11,42,255,1}, majors[]={11,6,13,13};
    for (unsigned i=0;i<4;++i) {
        uint8_t *e=die+4+12*i;
        put(e,ids[i]); e[3]=1; e[4]=majors[i]; e[6]=2*i+2; e[9]=i+1;
    }
    put(b+14,sum(ip,132)); put(b+8,sum(b+10,218));
}
static int snap(void *ctx, struct xtx_owner *out) {
    struct mock *s=ctx;
    *out=s->owner;
    return ++s->snapshots==2 && s->fail_after;
}
static uint32_t rd(void *ctx,uint32_t reg) {
    assert(ctx==&m);
    if (reg==RP_mmMP0_SMN_C2PMSG_33) return 0x80000000u;
    assert(reg==RP_mmRCC_CONFIG_MEMSIZE);
    return 24576;
}
static int aper(void *ctx,uint64_t pos,uint8_t *buf,size_t len) {
    struct mock *s=ctx;
    assert(pos==0x5ffff0000ULL && len==sizeof s->table);
    s->reads++;
    if (s->no_window) return -1;
    memcpy(buf,s->table,len);
    if (s->corrupt) buf[190]^=1;
    if (s->reset) s->owner.reset_epoch++;
    return 0;
}
static void wr(void *ctx,uint32_t reg,uint32_t val) {
    (void)ctx; (void)reg; (void)val; assert(0);
}
static void no_sleep(void *ctx,unsigned ms) { (void)ctx; (void)ms; assert(0); }
static struct xtx_provider prov={{&m,rd,NULL,aper,no_sleep,0},snap};
static uint8_t buf[RP_DISCOVERY_TMR_SIZE];
static struct rp_result scratch;
static int check(void) {
    return xtx_identity_matches(&prov,target,&profile,buf,sizeof buf,&scratch);
}
int main(void) {
    fixture();
    assert(check() && m.reads==1 && m.snapshots==2);
    const struct rp_result valid=scratch;
    // Even with a prior successful record in scratch, reading must succeed again.
    fixture(); m.no_window=1; assert(!check());
    fixture(); m.corrupt=1; assert(!check());
    fixture(); m.reset=1; assert(!check() && m.snapshots==2);
    fixture(); m.fail_after=1; assert(!check());
    fixture(); m.owner.boot++; assert(!check() && !m.reads);
    fixture(); m.owner.nub++; assert(!check() && !m.reads);
    fixture(); m.owner.reset_epoch++; assert(!check() && !m.reads);
    fixture(); m.owner.device=0x13c0; assert(!check() && !m.reads);
    fixture(); m.owner.vendor=0x10de; assert(!check() && !m.reads);
    fixture(); m.owner.boot=0; assert(!xtx_same_owner(m.owner,m.owner));
    fixture(); m.owner.nub=0; assert(!xtx_same_owner(m.owner,m.owner));
    fixture(); m.owner.reset_epoch=0; assert(!xtx_same_owner(m.owner,m.owner));
    fixture(); prov.io.allow_index=1; assert(!check()); prov.io.allow_index=0;
    prov.io.wr=wr; assert(!check()); prov.io.wr=NULL;
    assert(!xtx_identity_matches(NULL,target,&profile,buf,sizeof buf,&scratch));
    assert(!xtx_identity_matches(&prov,target,NULL,buf,sizeof buf,&scratch));
    assert(!xtx_identity_matches(&prov,target,&profile,buf,sizeof buf-1,&scratch));
    assert(!xtx_blocks_match(NULL,&profile));
    struct rp_result r=valid;
    r.num_dies=2; assert(!xtx_blocks_match(&r,&profile));
    r=valid; r.count=RP_MAX_BLOCKS; assert(!xtx_blocks_match(&r,&profile));
    r=valid; r.ip_version=4; assert(!xtx_blocks_match(&r,&profile));
    for (int i=0;i<4;++i) {
        r=valid; r.block[i].revision++; assert(!xtx_blocks_match(&r,&profile));
        r=valid; r.block[i].harvest=1; assert(!xtx_blocks_match(&r,&profile));
        r=valid; r.block[i].num_base=0; assert(!xtx_blocks_match(&r,&profile));
        r=valid; r.block[i].hw_id=12; assert(!xtx_blocks_match(&r,&profile));
        r=valid; r.block[4]=r.block[i]; r.count=5; assert(!xtx_blocks_match(&r,&profile));
    }
    puts("XTX mock identity: aperture, epochs, profile and rejection cases passed");
}
