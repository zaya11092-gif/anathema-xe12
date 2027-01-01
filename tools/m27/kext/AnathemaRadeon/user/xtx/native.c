// SPDX-License-Identifier: MIT
// Runtime IOKit binding for the MIT andrm client. No kernel SDK needed.
// Only one AnathemaRadeon service is accepted. The client separately checks
// the connected function's PCI identity before sending DRM requests.
#include <dlfcn.h>
#include <mach/mach.h>
#include <time.h>
#include <stdio.h>
#include "../andrm_backend.h"
#include "../AnathemaRadeonUser.h"

typedef uint32_t port;
static int (*close_service)(port);
static int (*method)(port,uint32_t,const uint64_t*,uint32_t,const void*,size_t,
                     uint64_t*,uint32_t*,void*,size_t*);

int andrm_be_open(port *out) {
    void *lib=dlopen("/System/Library/Frameworks/IOKit.framework/IOKit",RTLD_LOCAL|RTLD_NOW);
    if (!lib) { fputs("IOKit unavailable\n",stderr); return -1; }
    void *(*match)(const char *)=dlsym(lib,"IOServiceMatching");
    int (*list)(port,void*,port*)=dlsym(lib,"IOServiceGetMatchingServices");
    port (*next)(port)=dlsym(lib,"IOIteratorNext");
    int (*release)(port)=dlsym(lib,"IOObjectRelease");
    int (*open_service)(port,port,uint32_t,port*)=dlsym(lib,"IOServiceOpen");
    close_service=dlsym(lib,"IOServiceClose");
    method=dlsym(lib,"IOConnectCallMethod");
    if (!match || !list || !next || !release || !open_service || !method || !close_service)
        { fputs("IOKit entry points unavailable.\n",stderr); return -1; }
    port it=0;
    void *sel=match(ANRADEON_SERVICE);
    if (!sel) { fputs("IOKit match failed.\n",stderr); return -1; }
    int kr=list(0,sel,&it);
    if (kr) { fprintf(stderr,"IOKit query failed (0x%x).\n",(unsigned)kr); return -1; }
    if (!it) { fputs("No AnathemaRadeon service. No GPU submission.\n",stderr); return -1; }
    port service=next(it), extra=service ? next(it) : 0;
    release(it);
    if (!service) { fputs("No AnathemaRadeon service. No GPU submission.\n",stderr); return -1; }
    if (extra) {
        release(extra); release(service);
        fputs("Ambiguous Radeon services.\n",stderr); return -1;
    }
    int status=open_service(service,mach_task_self(),0,out);
    release(service);
    if (status) fprintf(stderr,"Radeon client unavailable (0x%x).\n",(unsigned)status);
    return status ? -1 : 0;
}
void andrm_be_close(port conn) { close_service(conn); }
int andrm_be_call(port conn,uint32_t selector,const uint64_t *in,uint32_t nin,
                  uint64_t *out,uint32_t nout,void *sout,size_t len) {
    uint32_t n=nout;
    size_t actual=len;
    return method(conn,selector,in,nin,NULL,0,out,&n,sout,sout?&actual:NULL)
        || n!=nout || actual!=len ? -1 : 0;
}
int64_t andrm_be_user_now(void) { return clock_gettime_nsec_np(CLOCK_MONOTONIC); }
int64_t andrm_be_kernel_now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
