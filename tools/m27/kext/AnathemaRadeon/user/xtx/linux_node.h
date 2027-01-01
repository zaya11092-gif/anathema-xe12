// SPDX-License-Identifier: MIT
// Fedora comparison mode. Inspect render functions, never DRM master nodes.
#pragma once
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
static int attr(int dir,const char *key,char *out,size_t cap) {
    int fd=openat(dir,key,O_RDONLY|O_CLOEXEC);
    if (fd<0) return -1;
    ssize_t n=read(fd,out,cap-1);
    close(fd);
    if(n<=0 || (size_t)n==cap-1) return -1;
    if(out[n-1]=='\n') n--;
    out[n]=0;
    return 0;
}
static int board(int dir) {
    char buf[256];
    if(attr(dir,"device/vendor",buf,sizeof buf)) return -1;
    if(strcmp(buf,"0x1002")) return 0;
    if(attr(dir,"device/device",buf,sizeof buf)) return -1;
    if(strcmp(buf,"0x744c")) return 0;
    if(attr(dir,"device/revision",buf,sizeof buf) || strcmp(buf,"0xc8") ||
       attr(dir,"device/subsystem_vendor",buf,sizeof buf) || strcmp(buf,"0x1eae") ||
       attr(dir,"device/subsystem_device",buf,sizeof buf) || strcmp(buf,"0x7901")) return -1;
    ssize_t n=readlinkat(dir,"device/driver",buf,sizeof buf-1);
    if(n<=0 || (size_t)n>=sizeof buf-1) return -1;
    buf[n]=0;
    char *name=strrchr(buf,'/');
    return name && !strcmp(name,"/amdgpu") ? 1 : -1;
}
// Return only reference versions, never the MMIO bases or raw firmware.
// These values must not be reused as live macOS admission evidence.
static void reference_versions(int dir) {
    static const struct { int id; const char *name; } blocks[]={
        {11,"GC"},{42,"SDMA"},{255,"MP0"},{1,"MP1"},{271,"DCN"}
    };
    static const char *keys[]={"major","minor","revision","harvest"};
    for(size_t k=0;k<sizeof blocks/sizeof *blocks;k++) {
        unsigned long values[4]={0};
        int valid=1;
        for(size_t i=0;i<4;i++) {
            char path[128],s[32],*end;
            snprintf(path,sizeof path,"device/ip_discovery/die/0/%d/0/%s",blocks[k].id,keys[i]);
            if(attr(dir,path,s,sizeof s)) { valid=0; break; }
            values[i]=strtoul(s,&end,i==3?0:10);
            if(end==s || *end || values[i]>255) { valid=0; break; }
        }
        if(valid) printf("Linux reference %s %lu.%lu.%lu harvest=%lu\n",blocks[k].name,
                         values[0],values[1],values[2],values[3]);
        else printf("Linux reference %s unavailable\n",blocks[k].name);
    }
}
static int xtx_open_node(void) {
    DIR *devices=opendir("/sys/class/drm");
    if(!devices) return -1;
    int fd=-1, root=-1;
    struct stat chosen={0};
    char sysnode[80]={0};
    for (;;) {
        errno=0;
        struct dirent *e=readdir(devices);
        if(!e) { if(errno) goto fail; break; }
        const char *s=e->d_name;
        if(strncmp(s,"renderD",7)||!s[7]||strspn(s+7,"0123456789")!=strlen(s+7)) continue;
        root=openat(dirfd(devices),s,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
        if(root<0) goto fail;
        int m=board(root);
        if(m<0 || (m && fd>=0)) goto fail;
        if(m) {
            char path[128],expected[64],reported[64];
            if(snprintf(path,sizeof path,"/dev/dri/%s",s)>=(int)sizeof path) goto fail;
            fd=open(path,O_RDWR|O_CLOEXEC|O_NOFOLLOW);
            struct stat st;
            if(fd<0 || fstat(fd,&st) || !S_ISCHR(st.st_mode) ||
               attr(root,"dev",reported,sizeof reported) || board(root)!=1) goto fail;
            snprintf(expected,sizeof expected,"%u:%u",major(st.st_rdev),minor(st.st_rdev));
            if(strcmp(expected,reported) || major(st.st_rdev)!=226 || minor(st.st_rdev)<128 ||
               fstat(root,&chosen)) goto fail;
            snprintf(path,sizeof path,"renderD%u",minor(st.st_rdev));
            if(strcmp(s,path)) goto fail;
            snprintf(sysnode,sizeof sysnode,"/sys/dev/char/%u:%u",major(st.st_rdev),minor(st.st_rdev));
        }
        close(root); root=-1;
    }
    if(fd>=0) {
        struct stat live;
        root=open(sysnode,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
        if(root<0 || fstat(root,&live) || live.st_dev!=chosen.st_dev ||
           live.st_ino!=chosen.st_ino || board(root)!=1) goto fail;
        reference_versions(root);
        close(root);
    }
    closedir(devices);
    return fd;
fail:
    if(root>=0) close(root);
    if(fd>=0) close(fd);
    closedir(devices);
    return -1;
}
