// SPDX-License-Identifier: MIT
// A single transfer on a fresh DRM render connection. No MMIO, scanout,
// physical addresses, user-selected packet bytes or externally supplied VAs.
#ifndef XTX_COPY_H
#define XTX_COPY_H
#include <stdint.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>
#include <amdgpu_drm.h>
#include "verify.h"

int xtx_packet(uint32_t *,uint64_t,uint64_t);
struct transport {
    int fd;
    int (*call)(int,unsigned long,void *);
    void *(*map)(int,uint64_t);
    int (*unmap)(void *);
};
struct object { uint64_t va; uint32_t handle; uint8_t *cpu; };
enum { SOURCE, DEST, IB, NOBJ };
#define START_VA (1ULL<<32)
#define REQUEST(op,data) t->call(t->fd,DRM_IOCTL_AMDGPU_##op,&(data))
static int query(struct transport *t,unsigned query,unsigned ip,void *out,uint32_t size) {
    struct drm_amdgpu_info q={0};
    q.query=query; q.return_pointer=(uintptr_t)out; q.return_size=size;
    q.query_hw_ip.type=ip;
    return REQUEST(INFO,q);
}
static int allocate(struct transport *t,struct object *o,unsigned i) {
    union drm_amdgpu_gem_create a={0};
    a.in.bo_size=XTX_SIZE;
    a.in.alignment=4096;
    a.in.domains=AMDGPU_GEM_DOMAIN_GTT;
    if (REQUEST(GEM_CREATE,a) || !a.out.handle) return -1;
    o->handle=a.out.handle;
    o->va=START_VA+(uint64_t)i*XTX_SIZE;
    struct drm_amdgpu_gem_va v={0};
    v.handle=o->handle; v.operation=AMDGPU_VA_OP_MAP;
    v.va_address=o->va; v.map_size=XTX_SIZE;
    v.flags=AMDGPU_VM_PAGE_READABLE;
    if (i==DEST) v.flags|=AMDGPU_VM_PAGE_WRITEABLE;
    if (i==IB) v.flags|=AMDGPU_VM_PAGE_EXECUTABLE;
    if (REQUEST(GEM_VA,v)) return -1;
    union drm_amdgpu_gem_mmap m={0};
    m.in.handle=o->handle;
    if (REQUEST(GEM_MMAP,m) || m.out.addr_ptr>INT64_MAX || m.out.addr_ptr%4096) return -1;
    o->cpu=t->map(t->fd,m.out.addr_ptr);
    return o->cpu ? 0 : -1;
}
static int ctx_ok(struct transport *t,uint32_t ctx) {
    union drm_amdgpu_ctx q={0};
    q.in.op=AMDGPU_CTX_OP_QUERY_STATE2; q.in.ctx_id=ctx;
    return !REQUEST(CTX,q) && !q.out.state.flags && !q.out.state.hangs;
}
static uint64_t ticks(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC,&ts)) return 0;
    return (uint64_t)ts.tv_sec*1000000000ULL+ts.tv_nsec;
}
// NULL means all requested checks passed. A probe never allocates or submits.
static const char *run_copy_with_report(struct transport *t,int submit,uint32_t seed,
    void (*report)(const struct drm_amdgpu_info_hw_ip *,const struct drm_amdgpu_info_hw_ip *)) {
    struct drm_amdgpu_info_device dev={0};
    struct drm_amdgpu_info_hw_ip dma={0},gfx={0};
    if (query(t,AMDGPU_INFO_DEV_INFO,0,&dev,sizeof dev)) return "device query failed";
    if (dev.device_id!=0x744c || dev.pci_rev!=0xc8 || dev.family!=AMDGPU_FAMILY_GC_11_0_0 ||
        (dev.ids_flags&AMDGPU_IDS_FLAGS_FUSION)) return "wrong device or family";
    if (query(t,AMDGPU_INFO_HW_IP_INFO,AMDGPU_HW_IP_GFX,&gfx,sizeof gfx) ||
        query(t,AMDGPU_INFO_HW_IP_INFO,AMDGPU_HW_IP_DMA,&dma,sizeof dma))
        return "IP query failed";
    if (report) report(&gfx,&dma);
    if (gfx.hw_ip_version_major!=11 || gfx.hw_ip_version_minor ||
        dma.hw_ip_version_major!=6 || dma.hw_ip_version_minor ||
        !(dma.available_rings&1)) return "GC 11.0 and SDMA 6.0 ring 0 required";
    // The IP implementation version and hardware discovery are distinct.
    if ((gfx.ip_discovery_version >> 8)!=0x0b00 || (dma.ip_discovery_version >> 8)!=0x0600)
        return "missing or conflicting hardware IP discovery versions";
    if (!dev.virtual_address_alignment || XTX_SIZE%dev.virtual_address_alignment ||
        dev.virtual_address_offset>START_VA || dev.virtual_address_max<START_VA+NOBJ*XTX_SIZE ||
        !dma.ib_start_alignment || XTX_SIZE%dma.ib_start_alignment ||
        !dma.ib_size_alignment || 32%dma.ib_size_alignment) return "incompatible VM or IB alignment";
    if (!submit) return NULL;
    union drm_amdgpu_ctx c={0};
    c.in.op=AMDGPU_CTX_OP_ALLOC_CTX;
    if (REQUEST(CTX,c) || !c.out.alloc.ctx_id) return "context unavailable";
    const uint32_t ctx=c.out.alloc.ctx_id;
    if (!ctx_ok(t,ctx)) return "context unhealthy";
    struct object o[NOBJ]={0};
    struct drm_amdgpu_bo_list_entry entries[NOBJ]={0};
    const char *error="private buffer allocation, mapping or identity failed";
    for (unsigned i=0;i<NOBJ;i++) {
        if (allocate(t,&o[i],i)) goto done;
        for (unsigned j=0;j<i;j++) {
            if (o[i].cpu==o[j].cpu) { o[i].cpu=NULL; goto done; }
            if (o[i].handle==o[j].handle) goto done;
        }
        entries[i].bo_handle=o[i].handle;
    }
    union drm_amdgpu_bo_list list={0};
    list.in.operation=AMDGPU_BO_LIST_OP_CREATE;
    list.in.bo_number=NOBJ; list.in.bo_info_size=sizeof entries[0];
    list.in.bo_info_ptr=(uintptr_t)entries;
    error="residency list failed";
    if (REQUEST(BO_LIST,list) || !list.out.list_handle) goto done;
    uint32_t cmd[8]={0}; // one 7-dword COPY_LINEAR followed by SDMA NOP
    error="packet rejected";
    if (xtx_packet(cmd,o[SOURCE].va,o[DEST].va)) goto done;
    xtx_seed(o[SOURCE].cpu,o[DEST].cpu,seed);
    memcpy(o[IB].cpu,cmd,sizeof cmd);
    atomic_thread_fence(memory_order_seq_cst);
    error="pre-submit content mismatch";
    if (xtx_check(o[SOURCE].cpu,o[DEST].cpu,seed,0)) goto done;
    for (unsigned j=0;j<sizeof cmd;j++)
        if (((volatile uint8_t *)o[IB].cpu)[j]!=((uint8_t *)cmd)[j]) goto done;
    struct drm_amdgpu_cs_chunk_ib ib={0};
    ib.va_start=o[IB].va; ib.ib_bytes=sizeof cmd; ib.ip_type=AMDGPU_HW_IP_DMA;
    struct drm_amdgpu_cs_chunk chunk={AMDGPU_CHUNK_ID_IB,sizeof ib/4,(uintptr_t)&ib};
    uint64_t addr=(uintptr_t)&chunk;
    union drm_amdgpu_cs cs={0};
    cs.in.ctx_id=ctx; cs.in.bo_list_handle=list.out.list_handle;
    cs.in.num_chunks=1; cs.in.chunks=(uintptr_t)&addr;
    error="submission failed or missing fence";
    if (REQUEST(CS,cs) || !cs.out.handle || cs.out.handle==UINT64_MAX) goto done;
    union drm_amdgpu_wait_cs w={0};
    w.in.handle=cs.out.handle; w.in.ip_type=AMDGPU_HW_IP_DMA; w.in.ctx_id=ctx;
    uint64_t now=ticks();
    error="fence wait failed or timed out";
    if (!now) goto done;
    w.in.timeout=now+2000000000ULL;
    if (REQUEST(WAIT_CS,w) || w.out.status) goto done;
    error="reset or fault reported";
    if (!ctx_ok(t,ctx)) goto done;
    atomic_thread_fence(memory_order_seq_cst);
    error="readback, source, guard or packet mismatch";
    if (memcmp(o[IB].cpu,cmd,sizeof cmd) ||
        xtx_verify(o[SOURCE].cpu,o[DEST].cpu,seed)) goto done;
    error=NULL;
done:
    // Drop CPU views only. No explicit VA unmap that could race an unfinished
    // job. The dedicated render connection owns VM, context, list and handles.
    for (unsigned i=0;i<NOBJ;i++) {
        if (o[i].cpu && t->unmap(o[i].cpu) && !error) error="CPU mapping release failed";
    }
    return error;
}
static inline const char *run_copy(struct transport *t,int submit,uint32_t seed) {
    return run_copy_with_report(t,submit,seed,NULL);
}
#undef REQUEST
#endif
