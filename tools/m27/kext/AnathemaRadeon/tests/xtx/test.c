// SPDX-License-Identifier: MIT
#undef NDEBUG
// Pure host test. Deliberately never links a DRM or IOKit transport.
#include <assert.h>
#include <stdio.h>
#include "copy.h"
enum scenario { OK,PROBE,IGPU,NO_RING,NO_BLOCKS,FAIL_DEVICE,FAIL_GFX,FAIL_DMA,
    WRONG_ENGINE,MISSING_IP,MIXED_IP,WRONG_BOARD,SHORT_VM,BAD_ALIGN,ALIAS,CPU_ALIAS,MAP_NULL,NO_LIST,NO_FENCE,MAX_FENCE,TIMEOUT,RESET,NO_OP,SHORT_COPY,
    SOURCE_HIT,GUARD_HIT,COMMAND_HIT,UNMAP_FAIL,COUNT };
static enum scenario test;
static unsigned created,mapped,released,submitted,waited;
static uint64_t va[NOBJ];
static _Alignas(4096) uint8_t data[NOBJ][XTX_SIZE];
static void *map_mock(int fd,uint64_t off) {
    assert(fd==7 && off==(mapped+1)*4096 && mapped<NOBJ);
    unsigned i=mapped++;
    if (test==CPU_ALIAS && i==DEST) return data[SOURCE];
    if (test==MAP_NULL && i==IB) return NULL;
    return data[i];
}
static int drop(void *p) {
    assert(released<NOBJ && p==data[released++]);
    return test==UNMAP_FAIL && released==1 ? -1 : 0;
}
static int call(int fd,unsigned long cmd,void *arg) {
    assert(fd==7);
    if (cmd==DRM_IOCTL_AMDGPU_INFO) {
        struct drm_amdgpu_info *q=arg;
        if (q->query==AMDGPU_INFO_DEV_INFO) {
            struct drm_amdgpu_info_device *d=(void*)(uintptr_t)q->return_pointer;
            assert(q->return_size==sizeof *d);
            if (test==FAIL_DEVICE) return -1;
            d->device_id=test==IGPU ? 0x13c0 : 0x744c;
            d->pci_rev=test==WRONG_BOARD ? 0 : 0xc8;
            d->family=AMDGPU_FAMILY_GC_11_0_0;
            d->virtual_address_max=test==SHORT_VM ? START_VA+NOBJ*XTX_SIZE-1 : (1ULL<<47);
            d->virtual_address_alignment=4096;
        } else {
            assert(q->query==AMDGPU_INFO_HW_IP_INFO);
            struct drm_amdgpu_info_hw_ip *i=(void*)(uintptr_t)q->return_pointer;
            int gfx=q->query_hw_ip.type==AMDGPU_HW_IP_GFX;
            assert(gfx || q->query_hw_ip.type==AMDGPU_HW_IP_DMA);
            assert(q->return_size==sizeof *i && !q->query_hw_ip.ip_instance);
            if (test==(gfx ? FAIL_GFX : FAIL_DMA)) return -1;
            if (test==NO_BLOCKS) return 0;
            i->hw_ip_version_major=gfx ? 11 : (test==WRONG_ENGINE ? 5 : 6);
            i->ip_discovery_version=gfx ? 0x0b0000 : 0x060000;
            if(test==MISSING_IP) i->ip_discovery_version=0;
            if(test==MIXED_IP && gfx) i->ip_discovery_version=0x0a0300;
            i->available_rings=(!gfx && test==NO_RING) ? 0 : 1;
            i->ib_start_alignment=gfx ? 32 : 256;
            // The SDMA reply in the pinned driver uses 4. Keep an accepted 32-byte case too.
            i->ib_size_alignment=(gfx || test==PROBE) ? 32 : 4;
            if (!gfx && test==BAD_ALIGN) i->ib_size_alignment=64;
        }
    } else if (cmd==DRM_IOCTL_AMDGPU_CTX) {
        union drm_amdgpu_ctx *q=arg;
        if (q->in.op==AMDGPU_CTX_OP_ALLOC_CTX) q->out.alloc.ctx_id=17;
        else {
            assert(q->in.op==AMDGPU_CTX_OP_QUERY_STATE2 && q->in.ctx_id==17);
            memset(q,0,sizeof *q);
            if (waited && test==RESET) q->out.state.flags=AMDGPU_CTX_QUERY2_FLAGS_RESET;
        }
    } else if (cmd==DRM_IOCTL_AMDGPU_GEM_CREATE) {
        union drm_amdgpu_gem_create *a=arg;
        assert(a->in.bo_size==XTX_SIZE && a->in.domains==AMDGPU_GEM_DOMAIN_GTT);
        ++created;
        a->out.handle=test==ALIAS?1:created;
    } else if (cmd==DRM_IOCTL_AMDGPU_GEM_VA) {
        struct drm_amdgpu_gem_va *v=arg;
        assert(created>0 && created<=NOBJ && v->map_size==XTX_SIZE && !v->offset_in_bo);
        assert(v->operation==AMDGPU_VA_OP_MAP && (v->flags&AMDGPU_VM_PAGE_READABLE));
        assert(!!(v->flags&AMDGPU_VM_PAGE_WRITEABLE)==(created-1==DEST));
        va[created-1]=v->va_address;
    } else if (cmd==DRM_IOCTL_AMDGPU_GEM_MMAP) {
        union drm_amdgpu_gem_mmap *m=arg; m->out.addr_ptr=created*4096;
    } else if (cmd==DRM_IOCTL_AMDGPU_BO_LIST) {
        union drm_amdgpu_bo_list *l=arg;
        assert(l->in.bo_number==3 && l->in.operation==AMDGPU_BO_LIST_OP_CREATE);
        struct drm_amdgpu_bo_list_entry *e=(void*)(uintptr_t)l->in.bo_info_ptr;
        for(unsigned i=0;i<NOBJ;i++) assert(e[i].bo_handle==i+1);
        if (test==NO_LIST) return -1;
        l->out.list_handle=8;
    } else if (cmd==DRM_IOCTL_AMDGPU_CS) {
        union drm_amdgpu_cs *cs=arg;
        assert(!submitted++ && cs->in.ctx_id==17 && cs->in.num_chunks==1 && cs->in.bo_list_handle==8);
        uint64_t *addr=(void*)(uintptr_t)cs->in.chunks;
        struct drm_amdgpu_cs_chunk *chunk=(void*)(uintptr_t)*addr;
        assert(chunk->chunk_id==AMDGPU_CHUNK_ID_IB && chunk->length_dw==8);
        struct drm_amdgpu_cs_chunk_ib *ib=(void*)(uintptr_t)chunk->chunk_data;
        assert(ib->ip_type==AMDGPU_HW_IP_DMA && !ib->ring && !ib->ip_instance);
        assert(ib->va_start==va[IB] && ib->ib_bytes==32);
        cs->out.handle=test==NO_FENCE ? 0 : (test==MAX_FENCE ? UINT64_MAX : 42);
    } else if (cmd==DRM_IOCTL_AMDGPU_WAIT_CS) {
        union drm_amdgpu_wait_cs *w=arg;
        assert(submitted && !waited++ && w->in.ctx_id==17 && w->in.handle==42);
        assert(w->in.ip_type==AMDGPU_HW_IP_DMA && !w->in.ring && w->in.timeout>ticks());
        w->out.status=test==TIMEOUT;
        if (test==TIMEOUT || test==NO_OP) return 0;
        uint32_t p[8]; memcpy(p,data[IB],sizeof p);
        assert(p[0]==1 && !p[2] && !p[7] && p[1]+1==XTX_BYTES);
        uint64_t a=p[3]|((uint64_t)p[4]<<32), b=p[5]|((uint64_t)p[6]<<32);
        assert(a==va[SOURCE]+XTX_GUARD && b==va[DEST]+XTX_GUARD);
        memcpy(data[DEST]+(b-va[DEST]),data[SOURCE]+(a-va[SOURCE]),p[1]+1-(test==SHORT_COPY));
        if (test==SOURCE_HIT) data[SOURCE][1234]^=1;
        if (test==GUARD_HIT) data[DEST][XTX_SIZE-1]^=1;
        if (test==COMMAND_HIT) data[IB][19]^=1;
    } else assert(0);
    return 0;
}
int main(void) {
    struct transport t={7,call,map_mock,drop};
    for (test=0;test<COUNT;test++) {
        created=mapped=released=submitted=waited=0;
        const char *e=run_copy(&t,test!=PROBE,0x12597631u+test);
        assert((e==NULL)==(test==OK||test==PROBE));
        // Count map attempts separately from the unique views requiring cleanup.
        if (test==CPU_ALIAS || test==MAP_NULL) {
            unsigned attempts=test==CPU_ALIAS ? 2 : 3;
            assert(created==attempts && mapped==attempts && released==attempts-1);
            assert(e && !strcmp(e,"private buffer allocation, mapping or identity failed"));
        } else {
            assert(mapped==released && (test!=PROBE||!created));
        }
        if (test==UNMAP_FAIL) {
            assert(released==NOBJ && e && !strcmp(e,"CPU mapping release failed"));
        }
        if (test==MAX_FENCE) {
            assert(created==NOBJ && mapped==NOBJ && released==NOBJ);
            assert(e && !strcmp(e,"submission failed or missing fence"));
        }
        assert(submitted==(test==OK||test>=NO_FENCE));
        assert(waited==(test==OK||test>=TIMEOUT));
    }
    printf("Host transport only: %u scenarios passed. No GPU used.\n",(unsigned)COUNT);
}
