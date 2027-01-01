// SPDX-License-Identifier: MIT
#include "../scanout/boot_surface.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

using namespace AnaSDMA;

int main()
{
    // The two BAR values were seen in Q35 before and after PCI configuration.
    // The head and GPU mappings below are synthetic.
    constexpr uint64_t mib=1ULL<<20, base=0x2000000000ULL;
    constexpr uint32_t bgrx=0x42475258;
    const Space space{77,3,9,1ULL<<48};
    const Binding src{space,1,true,true,false};
    const Mapping spans[]={{0x400000000ULL,8},{0x500000000ULL,32}};
    const Discovery ip{{11,0,0},{6,0,0},Engine::V60};
    BootSurface boot{{77,base,256*mib},base+2*mib+16,40,3,2,20,bgrx};
    Aperture bar{77,0x90000000,256*mib};
    PinnedSurface dst{{space,2,true,false,true},2*mib,{0x700000000ULL,56}};
    AnaScanoutFrame f{};
    f.w=3; f.h=2; f.format=bgrx; f.stride=16; f.mdOffset=4; f.need=28;
    uint32_t packets[3*words];
    auto plan=[&](size_t cap=3*words) {
        return planBootCopy(ip,f,boot,bar,space,src,spans,2,dst,packets,cap);
    };
    assert(plan()==3*words);

    // Interpret the emitted copies in host memory. Verify the split row,
    // descriptor prefix, reservation prefix and untouched pitch padding.
    uint8_t from[40], to[56];
    for (unsigned i=0;i<40;++i) from[i]=uint8_t(i+1);
    memset(to,0xff,sizeof(to));
    for (size_t k=0;k<3*words;k+=words) {
        assert(packets[k]==1 && !packets[k+2]);
        const uint64_t n=uint64_t(packets[k+1])+1;
        const uint64_t a=packets[k+3]|(uint64_t(packets[k+4])<<32);
        const uint64_t b=packets[k+5]|(uint64_t(packets[k+6])<<32);
        const unsigned i=a>=spans[1].va;
        const uint64_t x=a-spans[i].va, y=b-dst.gpu.va;
        assert(x<spans[i].bytes && n<=spans[i].bytes-x);
        assert(y<sizeof(to) && n<=sizeof(to)-y);
        memcpy(to+y,from+(i?8:0)+x,n);
    }
    for (unsigned i=0;i<56;++i) {
        unsigned pos=i>=16 ? i-16 : 40;
        assert(to[i]==(pos<40 && pos%20<12 ? from[4+(pos/20)*16+pos%20] : 255));
    }

    memset(packets,0xff,sizeof(packets));
    // A supported integrated copy format still cannot use this boot path.
    const Discovery apu{{10,3,0},{5,2,0},Engine::V52};
    assert(!planBootCopy(apu,f,boot,bar,space,src,spans,2,dst,packets,3*words));
    assert(!plan(3*words-1));
    const Mapping alias[]={{dst.gpu.va,8},spans[1]};
    assert(!planBootCopy(ip,f,boot,bar,space,src,alias,2,dst,packets,3*words));
    const auto goodBoot=boot;
    const auto goodBar=bar;
    const auto goodDst=dst;
    // Exercise bootHead directly so later packet checks cannot mask a bad handoff.
    auto reject = [&](BootSurface b, Aperture a, PinnedSurface d) {
        Head h{};
        h.storage.va=123;
        assert(!bootHead(b,a,space,d,h));
        assert(h.storage.va==123);
    };
    // X870 desktop geometry. Only dimensions and byte counts were observed.
    // Model a relocated BAR above 4 GiB, with the image at its final valid offset.
    // The offsets, owner, pitch, pixel format and VM mappings are synthetic.
    {
        constexpr uint64_t bytes=3*mib, off=256*mib-bytes;
        Aperture live{77,0x900000000ULL,256*mib};
        BootSurface image{{77,base,live.bytes},base+off,bytes,1024,768,4096,bgrx};
        PinnedSurface pinned{{space,2,true,false,true},off,{0x700000000ULL,bytes}};
        Head result{};
        constexpr uint32_t bgra=0x42475241, rgbx=0x52474258;
        auto checkHead = [&](uint32_t format) {
            assert(result.storage.va==pinned.gpu.va && result.storage.bytes==bytes);
            assert(result.width==1024 && result.height==768 && result.pitch==4096);
            assert(result.format==format);
        };
        assert(bootHead(image,live,space,pinned,result));
        checkHead(bgrx);
        auto alternate=image;
        alternate.format=bgra;
        assert(bootHead(alternate,live,space,pinned,result));
        checkHead(bgra);
        alternate.format=rgbx;
        assert(!bootHead(alternate,live,space,pinned,result));
        checkHead(bgra); // Rejection must preserve the previous head.
        auto padded=image;
        padded.pitch+=4;
        reject(padded,live,pinned);
        auto shortPin=pinned;
        shortPin.gpu.bytes-=4;
        reject(image,live,shortPin);
        auto resized=live;
        resized.bytes=32ULL*1024*mib;
        resized.base=0x1000000000ULL;
        reject(image,resized,pinned);
        // Same size and a valid address do not establish ownership on a multi-GPU PC.
        auto integrated=live;
        integrated.adapter=78;
        reject(image,integrated,pinned);
    }
    auto other=boot;
    auto moved=bar;
    other.before.adapter=moved.adapter=78; // the aperture agrees, active VM does not
    reject(other,moved,dst);
    moved=bar; moved.bytes/=2;
    reject(boot,moved,dst);
    other=boot; other.address=base+bar.bytes;
    reject(other,bar,dst);
    other.address+=4;
    auto past=dst; past.offset=bar.bytes+4;
    reject(other,bar,past);
    auto bad=dst;
    bad.offset+=20;
    reject(boot,bar,bad);
    // An unchecked subtraction would wrap to a small, apparently valid delta.
    bad.offset=UINT64_MAX-3; bad.gpu.bytes=2*mib+60;
    reject(boot,bar,bad);
    bad=dst; bad.gpu.bytes=bar.bytes-bad.offset+4;
    reject(boot,bar,bad);
    bad=dst; bad.gpu.va=space.end;
    reject(boot,bar,bad);
    bad.gpu.va+=4;
    reject(boot,bar,bad);
    other=boot; other.bytes+=4; // visible rows fit but the full boot allocation does not
    reject(other,bar,dst);
    boot.address=0; assert(!plan());
    boot.address=0x80000000; assert(!plan()); // virtual VGA
    boot.address=bar.base; assert(!plan()); // stale CPU address after relocation
    boot.address=base+bar.bytes-36; assert(!plan());
    boot=goodBoot; boot.bytes--; assert(!plan());
    boot=goodBoot; boot.pitch=8; assert(!plan());
    boot=goodBoot; boot.width=UINT32_MAX; assert(!plan());
    boot=goodBoot; boot.before.adapter++; assert(!plan());
    boot=goodBoot; bar.bytes=16; assert(!plan());
    bar=goodBar; bar.base=UINT64_MAX-bar.bytes+1; assert(!plan());
    bar=goodBar; bar.base++; assert(!plan());
    bar=goodBar; dst.binding.space.generation++; assert(!plan());
    dst=goodDst; dst.binding.backing=src.backing; assert(!plan());
    dst=goodDst; dst.gpu.bytes--; assert(!plan());
    dst=goodDst; dst.gpu.va=space.end-52; assert(!plan());
    dst=goodDst; dst.offset+=20; assert(!plan());
    dst=goodDst; dst.offset=0; assert(!plan());
    for (auto word:packets) assert(word==UINT32_MAX);
    // EFI and OS placements from X870. The 610M actually owned the display.
    // Use a synthetic XTX surface here to test the bounds with a valid owner.
    constexpr uint64_t wide=32768*mib, imageBytes=3*mib;
    const Aperture efi{77,0xe800000000ULL,wide}, os{77,0x1000000000ULL,wide};
    const Mapping linear{0x400000000ULL,imageBytes};
    AnaScanoutFrame frame{};
    frame.w=1024; frame.h=768; frame.format=bgrx; frame.stride=4096; frame.need=imageBytes;
    auto checkRange=[&](uint64_t vram, uint64_t off, uint64_t pinned, bool valid) {
        const BootSurface image{efi,efi.base+off,imageBytes,1024,768,4096,bgrx};
        const PinnedSurface pin{{space,2,true,false,true},off,{0x700000000ULL,pinned}};
        Head head{};
        head.storage.va=123;
        memset(packets,0xff,sizeof packets);
        assert(!bootHead(image,os,space,pin,head));
        assert(!planBootCopy(ip,frame,image,os,space,src,&linear,1,pin,packets,words));
        for (auto word:packets) assert(word==UINT32_MAX);
        assert(bootHead(image,os,vram,space,pin,head)==valid);
        size_t n=planBootCopy(ip,frame,image,os,vram,space,src,&linear,1,pin,packets,words);
        if (!valid) {
            assert(!n && head.storage.va==123);
            for (auto word:packets) assert(word==UINT32_MAX);
            return;
        }
        assert(head.storage.va==pin.gpu.va && head.storage.bytes==imageBytes);
        assert(n==words && packets[1]+1==imageBytes);
        assert((packets[5]|(uint64_t(packets[6])<<32))==pin.gpu.va);
    };
    const uint64_t limits[]={24560*mib,24576*mib};
    for (auto vram:limits) {
        const uint64_t top=vram-imageBytes;
        checkRange(vram,0,imageBytes,true);
        checkRange(vram,top,imageBytes,true);
        checkRange(vram,top+4,imageBytes,false);
        checkRange(vram,top,imageBytes+4,false);
        checkRange(vram,vram,imageBytes,false);
        checkRange(vram,wide,imageBytes,false); // adjacent BAR2
        checkRange(vram-1,0,imageBytes,false);
        checkRange(vram+1,0,imageBytes,false);
    }
    checkRange(0,0,imageBytes,false);
    // A larger VRAM value cannot extend the CPU aperture.
    checkRange(2*wide,wide-imageBytes,imageBytes,true);
    checkRange(2*wide,wide-imageBytes+4,imageBytes,false);
    puts("Radeon boot surface relocation and simulated copy readback passed");
}
