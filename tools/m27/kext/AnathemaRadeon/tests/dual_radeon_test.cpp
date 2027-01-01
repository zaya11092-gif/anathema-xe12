// SPDX-License-Identifier: MIT
// Exercise two isolated address spaces with intentionally identical GPU VAs.
#include "../scanout/mapped_copy.h"
#include <cassert>
#include <cstring>
#include <cstdio>
#include <vector>
#include <algorithm>
using namespace AnaSDMA;
constexpr uint64_t page=4096, from=0xfffff000ULL, to=0x800000000ULL;
static uint64_t va(const uint32_t *p) { return p[0] | (uint64_t(p[1])<<32); }

static void exercise(const Discovery &ip, uint64_t cookie, unsigned width, unsigned height,
                     unsigned pad, unsigned gap)
{
    const Space vm{cookie,42,7,1ULL<<48};
    Binding read{vm,1,true,true,false}, write{vm,2,true,false,true};
    AnaScanoutFrame f{};
    f.w=width; f.h=height; f.stride=4*width+pad;
    f.format=0x42475241; f.mdOffset=pad ? 12 : 0;
    f.need=uint64_t(f.stride)*height-pad;
    const size_t pages=(f.need+f.mdOffset+page-1)/page;
    std::vector<Mapping> spans;
    for (size_t i=0;i<pages;++i)
        spans.push_back({from+i*page+(gap ? i/gap*page : 0),page});
    const Head head{{to,f.need},width,height,f.stride,f.format};
    const uint32_t poison=0xdeadbeef;
    std::vector<uint32_t> out(words*(pages+height+16),poison);
    auto plan=[&](size_t cap) {
        return planMapped(ip,f,vm,read,spans.data(),pages,write,head,out.data(),cap);
    };
    const size_t n=plan(out.size());
    assert(n && n%words==0 && n<=out.size());
    std::fill(out.begin(),out.end(),poison);
    assert(plan(n)==n);
    for (size_t i=n;i<out.size();++i) assert(out[i]==poison);
    // Replay the encoded addresses into separate CPU buffers, including
    // unmapped holes between source runs and guard regions on both sides.
    const size_t guard=4096;
    std::vector<unsigned char> input, output, expected;
    const bool replay=!gap || (pad==128 && gap==11);
    if (replay) {
        input.assign(spans.back().va-from+page,0xcc);
        output.assign(guard*2+f.need,0xaa);
        expected=output;
        for(unsigned y=0; y<height; ++y) {
            for(unsigned x=0; x<width*4; ++x) {
                const size_t pos=size_t(y)*f.stride+x, off=f.mdOffset+pos;
                const unsigned char value=(x*17+y*37+cookie*101+(x>>9))&255;
                input[spans.at(off/page).va-from+off%page]=value;
                expected[guard+pos]=value;
            }
        }
    }
    // Walk every covered page independently. Verify both VA streams and exact
    // copy lengths, including padding skipped between rows and 32-bit carries.
    uint64_t done=0;
    for(size_t i=0;i<n;i+=words) {
        auto *p=&out[i];
        assert(p[0]==1 && p[2]==0 && p[1]<limit);
        const uint64_t size=uint64_t(p[1])+1;
        if (replay) {
            const uint64_t readOffset=va(p+3)-from, writeOffset=va(p+5)-to;
            assert(readOffset<input.size() && size<=input.size()-readOffset);
            assert(writeOffset<f.need && size<=f.need-writeOffset);
            std::memcpy(output.data()+guard+writeOffset,input.data()+readOffset,size);
        }
        uint64_t left=size;
        while(left) {
            const uint64_t y=done/(4*width), x=done%(4*width);
            assert(y<height);
            const uint64_t pos=y*f.stride+x, off=f.mdOffset+pos;
            assert(va(p+3)+size-left==spans.at(off/page).va+off%page);
            assert(va(p+5)+size-left==to+pos);
            uint64_t step=std::min(left,std::min(page-off%page,4*width-x));
            done+=step; left-=step;
        }
    }
    assert(done==uint64_t(width)*height*4);
    if (replay) assert(output==expected);
    if (!gap && !pad) {
        std::printf("%s %ux%u: %zu pages, %zu packet(s)\n", cookie==1?"610M":"XTX",width,height,pages,n/words);
        assert(n/words==(f.need+limit-1)/limit);
    }
    if (!pad && gap) {
        // Each group of consecutive virtual pages needs its own packets.
        const uint64_t run=gap*page;
        const size_t full=f.need/run, tail=f.need%run;
        assert(n/words==full*((run+limit-1)/limit)+(tail+limit-1)/limit);
    }
    // Translate all runs equally so gaps and packet count stay unchanged.
    // The last mapping may end at the exclusive VM ceiling, never beyond it.
    const uint64_t shift=vm.end-(spans.back().va+spans.back().bytes);
    for (auto &m:spans) m.va+=shift;
    assert(plan(n)==n);
    const auto *last=out.data()+n-words;
    const uint64_t unused=pages*page-(f.mdOffset+f.need);
    assert(va(last+3)+last[1]+1==vm.end-unused);
    std::fill(out.begin(),out.end(),poison);
    spans.back().bytes+=4;
    assert(!plan(out.size()));
    spans.back().bytes-=4;
    assert(!plan(n-1));
    read.space.adapter=3-cookie;
    assert(!plan(out.size()));
    read.space=vm; write.space.generation++;
    assert(!plan(out.size()));
    write.space=vm; spans.back().va=to;
    assert(!plan(out.size()));
    for(auto word:out) assert(word==poison);
}
int main()
{
    for(uint64_t cookie:{1,2}) {
        const Discovery ip=cookie==1 ? Discovery{{10,3,0},{5,2,0},Engine::V52}
                                     : Discovery{{11,0,0},{6,0,0},Engine::V60};
        exercise(ip,cookie,1024,768,0,0);
        exercise(ip,cookie,1920,1080,0,0);
        exercise(ip,cookie,1920,1080,128,0);
        exercise(ip,cookie,3840,2160,0,0);
        for (unsigned pad:{0,4,128}) for (unsigned gap:{1,2,11,511,1025})
            exercise(ip,cookie,1920,1080,pad,gap);
    }
}
