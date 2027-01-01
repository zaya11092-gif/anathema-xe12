// SPDX-License-Identifier: MIT
#include "scanout/discovered_copy.h"
#include "user/xtx/verify.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace AnaSDMA;
using Buffer=std::array<uint8_t,XTX_SIZE>;
using Command=std::array<uint32_t,8>;
constexpr uint64_t va=1ULL<<32;
// COPY_LINEAR, 57344 bytes minus one, control, two addresses, then NOP.
constexpr Command reference={1,0xdfff,0,0x1000,1,0x11000,1,0};
static Command planned[2];
extern "C" void exercise_client(uint32_t,int);
enum Delivery { Both, WrongSource, WrongDestination, Exchange, MissingXtx, MissingApu, StaleApu, StaleXtx };
static Delivery mode;

constexpr uint32_t height=768, stride=4224, split=32*4096;
constexpr uint64_t target=va+(4u<<20);
using Rows=std::array<uint32_t,height*words>;

static Command plan(bool discrete,const char *path,Rows &rows)
{
    uint8_t bytes[10240];
    auto *file=std::fopen(path,"rb");
    assert(file);
    const size_t length=std::fread(bytes,1,sizeof bytes,file);
    assert(std::fgetc(file)==EOF && !std::ferror(file) && !std::fclose(file));
    ProbeOwner owner{1,discrete?2u:1u,7,0x1002,uint16_t(discrete?0x744c:0x13c0)};
    ProbeRecord capture{owner,bytes,length};
    rp_result scratch{};
    const Space active{owner.adapter,42,3,1ULL<<48};
    Binding src{active,1,true,true,false},dst{active,2,true,false,true};
    // Same 14 pages of pixels as the guarded offscreen copy, in two spans.
    AnaScanoutFrame f{};
    f.mdOffset=XTX_GUARD; f.w=1024; f.h=14; f.stride=4096;
    f.format=0x42475241; f.need=XTX_BYTES;
    Mapping spans[]={{va,8192},{va+8192,XTX_SIZE-8192}};
    const Head head{{va+XTX_SIZE+XTX_GUARD,XTX_BYTES},f.w,f.h,f.stride,f.format};
    Command cmd{};
    auto build=[&] {
        return planDiscovered(capture,owner,scratch,f,active,src,spans,2,dst,head,cmd.data(),words);
    };
    const auto peer=3-owner.adapter;
    Command untouched;
    untouched.fill(0xdeadbeef);
    cmd=untouched;
    auto reject=[&] { assert(!build() && cmd==untouched); };
    capture.owner.adapter=peer; reject(); capture.owner=owner;
    src.space.adapter=peer; reject(); src.space=active;
    dst.space.adapter=peer; reject(); dst.space=active;
    ++dst.space.generation; reject(); dst.space=active;
    cmd.fill(0); // include the client's trailing NOP
    assert(build()==words && cmd==reference);

    // A separate host-only picture, larger than the client buffers. The
    // first row crosses two adjacent mappings after its first 12 bytes.
    f.h=height; f.stride=stride; f.mdOffset=split-12;
    f.need=(height-1)*stride+4096;
    const Mapping image[]={{va,split},{va+split,height*stride}};
    const unsigned pitch=discrete?4352:4224;
    const Head view{{target,height*pitch},f.w,height,pitch,f.format};
    assert(planDiscovered(capture,owner,scratch,f,active,src,image,2,dst,view,
                          rows.data(),rows.size())==rows.size());
    return cmd;
}

static uint64_t address(const uint32_t *p) { return p[0]|(uint64_t(p[1])<<32); }

static void picture(const Rows &rows,unsigned pitch,uint32_t tag,bool reused=false)
{
    const size_t columns=pitch/4;
    std::vector<uint32_t> src((split+height*stride)/4,0xcccccccc);
    std::vector<uint32_t> expected(height*columns,0xdeadbeef),dst=expected;
    for (unsigned y=0;y<height;++y)
        for (unsigned x=0;x<1024;++x)
            src[(split-12+y*stride)/4+x]=expected[y*columns+x]=tag+y*1024+x;
    for (size_t i=0;i<rows.size();i+=words) {
        const auto *p=rows.data()+i;
        assert(p[0]==1 && p[1]==4095 && !p[2]);
        const auto from=address(p+3)-va, to=address(p+5)-target;
        assert(!((from|to)&3) && from/4<=src.size()-1024 && to/4<=dst.size()-1024);
        std::memcpy(dst.data()+to/4,src.data()+from/4,4096);
    }
    // A peer plan fits the wider backing and gets the first visible row right.
    assert(!std::memcmp(dst.data(),expected.data(),4096));
    size_t visible=0,padding=0;
    for (size_t i=0;i<dst.size();++i) {
        if (dst[i]==expected[i]) continue;
        if (i%columns<1024) ++visible;
        else ++padding;
    }
    assert(visible==(reused ? (height-1)*1024 : 0));
    assert((padding!=0)==reused);
}

static void replay(const Command &ib,const uint8_t *from,uint8_t *to)
{
    assert(ib==reference);
    const auto read=address(ib.data()+3),write=address(ib.data()+5);
    std::memcpy(to+(write-(va+XTX_SIZE)),from+(read-va),ib[1]+1);
}

extern "C" void deliver(const uint32_t *wordsIn,const uint8_t *src,uint8_t *dst,
                        uint32_t seed)
{
    Command ib;
    std::memcpy(ib.data(),wordsIn,ib.size()*sizeof(uint32_t));
    assert(ib==planned[1] && ib==planned[0]);
    Buffer apuSrc,apuDst;
    const uint32_t other=seed^0x92ac5d7bu;
    xtx_seed(apuSrc.data(),apuDst.data(),other);
    assert(std::memcmp(apuSrc.data()+XTX_GUARD,src+XTX_GUARD,XTX_BYTES));
    // Both queues have the same virtual layout. Vary only which private
    // buffers actually participate. A clean XTX readback can miss a lost APU job.
    if (mode!=MissingXtx)
        replay(ib,(mode==WrongSource || mode==Exchange)?apuSrc.data():src,
               mode==WrongDestination?apuDst.data():dst);
    if (mode!=WrongDestination && mode!=MissingApu)
        replay(planned[0],mode==Exchange?src:apuSrc.data(),apuDst.data());
    // Save a middle row from each good result. Reuse one at a time
    // with fresh guards and all the other payload rows current.
    constexpr size_t rowBytes=1024*4, at=XTX_GUARD+7*rowBytes;
    static std::array<uint8_t,rowBytes> apuRow,xtxRow;
    static bool saved;
    if (mode==Both) {
        std::memcpy(apuRow.data(),apuDst.data()+at,apuRow.size());
        std::memcpy(xtxRow.data(),dst+at,xtxRow.size());
        saved=true;
    } else if (mode==StaleApu || mode==StaleXtx) {
        assert(!xtx_verify(apuSrc.data(),apuDst.data(),other));
        assert(!xtx_verify(src,dst,seed));
        const auto &prior=mode==StaleApu?apuRow:xtxRow;
        auto *row=(mode==StaleApu?apuDst.data():dst)+at;
        assert(saved && std::memcmp(row,prior.data(),prior.size()));
        std::memcpy(row,prior.data(),prior.size());
    }
    const bool apuOk=mode==Both || mode==WrongSource || mode==MissingXtx || mode==StaleXtx;
    assert((xtx_verify(apuSrc.data(),apuDst.data(),other)==0)==apuOk);
    if (mode==MissingApu) assert(!xtx_check(apuSrc.data(),apuDst.data(),other,0));
    if (mode==MissingXtx || mode==WrongDestination) assert(!xtx_check(src,dst,seed,0));
}

int main(int argc,char **argv)
{
    assert(argc==3);
    Rows apu{},xtx{};
    planned[0]=plan(false,argv[1],apu);
    planned[1]=plan(true,argv[2],xtx);
    picture(apu,4224,0x31000000);
    picture(xtx,4352,0x79000000);
    picture(apu,4352,0x79000000,true);
    std::puts("Host 1024x768 pitch replay passed, peer plan rejected by readback");
    for (auto route:{Both,StaleApu,StaleXtx,WrongSource,WrongDestination,Exchange,MissingXtx,MissingApu}) {
        mode=route;
        exercise_client(0x12597631u+route,route==Both || route==MissingApu || route==StaleApu);
    }
    std::puts("Host SDMA replay: both planners matched the client, seven delivery faults detected");
}
