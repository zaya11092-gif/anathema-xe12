// SPDX-License-Identifier: MIT
#include "../scanout/discovered_ib.h"
#include "../xkpi_gate.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <utility>
#include <vector>
using namespace AnaSDMA;

static void put(uint8_t *p, unsigned n) { p[0]=uint8_t(n); p[1]=uint8_t(n>>8); }
static uint16_t sum(const uint8_t *p, size_t n)
{
    uint16_t v=0;
    while (n--) v=uint16_t(v+*p++);
    return v;
}

// Both discovery profiles. A different destination pitch requires one
// packet per row. One to eight rows cover all residues modulo 32 bytes.
static void indirect(const ProbeRecord &capture)
{
    rp_result scratch{};
    const Space vm{capture.owner.adapter,1,2,1ULL<<48};
    const Binding src{vm,1,true,true,false}, dst{vm,2,true,false,true};
    const Mapping spans[]={{1ULL<<32,65536},{2ULL<<32,4096}};
    const IndirectBuffer good{{vm,3,true,true,false},{vm.end-4096,4096},256,32};
    IndirectBuffer ib=good;
    AnaScanoutFrame f{};
    f.w=1024; f.stride=4224; f.format=0x42475241; f.mdOffset=4096;
    Head head{{3ULL<<32,65536},f.w,0,4352,f.format};
    uint32_t raw[56], out[64];
    auto check=[&](size_t capacity, size_t length) {
        for (auto &word:out) word=UINT32_MAX;
        const uint32_t bytes=planDiscoveredIB(capture,capture.owner,scratch,f,vm,src,spans,2,
                                              dst,head,ib,out,capacity);
        assert(bytes==4*length);
        if (bytes) assert(xkg_ib_ok(ib.storage.va,bytes));
        for (size_t i=0;i<64;++i) {
            if (i>=length) assert(out[i]==UINT32_MAX);
            else assert(out[i]==(i<f.h*words ? raw[i] : 0));
        }
    };
    assert(xkg_ib_ok(good.storage.va,ibWordLimit*4));
    assert(!xkg_ib_ok(good.storage.va,(ibWordLimit+1)*4));
    for (unsigned n=1;n<=8;++n) {
        f.h=head.height=n;
        f.need=uint64_t(n-1)*f.stride+4096;
        const size_t used=planDiscovered(capture,capture.owner,scratch,f,vm,src,spans,2,dst,head,raw,56);
        assert(used==words*n);
        const size_t padded=(used+7)/8*8;
        assert(measureDiscoveredIB(capture,capture.owner,scratch,f,vm,src,spans,2,dst,head,32)==padded*4);
        check(padded,padded);
        check(padded-1,0);
        ib.storage.bytes=padded*4-4; check(64,0);
        ib.storage.bytes=padded*4; check(64,padded);
        ib=good;
    }
    auto reject=[&] { check(64,0); ib=good; };
    ib.binding.space.adapter++; reject();
    ib.binding.space.generation++; reject();
    ib.binding.readable=false; reject();
    ib.binding.resident=false; reject();
    ib.binding.backing=src.backing; reject();
    ib.binding.backing=dst.backing; reject();
    ib.storage.va=spans[0].va; reject();  // before the pixels
    ib.storage.va=spans[1].va; reject();  // unused second mapping
    ib.storage.va=head.storage.va+65536-256; reject();
    ib.storage.va+=256; reject();         // crosses the VM ceiling
    ib.storage.va-=4; reject();           // dword aligned but not IB aligned
    ib.startAlignment=0; reject();
    ib.sizeAlignment=12; reject();
    ib.sizeAlignment=0; reject();
    check(64,56);
}

// A 4K source with gaps every 15 pages splits exactly between rows. Larger
// runs can need MORE command space when their breaks land inside rows.
static void commandSize(const ProbeRecord &record)
{
    rp_result scratch{};
    const Space vm{record.owner.adapter,1,2,1ULL<<48};
    const Binding src{vm,1,true,true,false}, dst{vm,2,true,false,true};
    AnaScanoutFrame f{};
    f.w=3840; f.h=2160; f.stride=f.w*4; f.format=0x42475241; f.need=uint64_t(f.stride)*f.h;
    const uint32_t pitch=f.stride+128;
    const Head head{{3ULL<<32,uint64_t(pitch)*f.h},f.w,f.h,pitch,f.format};
    auto check=[&](unsigned pages, uint32_t offset, uint32_t expected) {
        f.mdOffset=offset;
        std::vector<Mapping> spans;
        const uint64_t run=4096*pages;
        for (uint64_t i=0;i<f.need+offset;i+=run)
            spans.push_back({(1ULL<<32)+i+4096*spans.size(),run});
        auto measure=[&](uint32_t alignment) {
            return measureDiscoveredIB(record,record.owner,scratch,f,vm,src,spans.data(),spans.size(),
                                       dst,head,alignment);
        };
        assert(!measure(0) && !measure(12) && !measure(1u<<22));
        assert(measure(32)==expected);
        const IndirectBuffer ib{{vm,3,true,true,false},{4ULL<<32,expected},256,32};
        std::vector<uint32_t> out(expected/4,UINT32_MAX);
        auto plan=[&](size_t room) {
            return planDiscoveredIB(record,record.owner,scratch,f,vm,src,spans.data(),spans.size(),
                                    dst,head,ib,out.data(),room);
        };
        assert(!plan(out.size()-1));
        for (auto word:out) assert(word==UINT32_MAX);
        assert(plan(out.size())==expected);

        // With breaks every 16 pages, 1,920 rows use all 64 KiB. The next
        // rows must resume at different offsets for source and destination.
        if (pages!=16 || offset) return;
        auto small=ib;
        small.storage.bytes=65536;
        std::vector<uint32_t> part(65568/4,UINT32_MAX); // room for one row too many on the host
        auto band=[&](unsigned y, unsigned rows, size_t first, size_t packets, uint32_t bytes) {
            const CopyRows range{y,rows};
            assert(measureDiscoveredRows(record,record.owner,scratch,f,vm,src,spans.data(),spans.size(),
                                         dst,head,range,32)==bytes);
            const auto before=part;
            const auto made=planDiscoveredRows(record,record.owner,scratch,f,vm,src,spans.data(),spans.size(),
                                               dst,head,range,small,part.data(),part.size());
            if (bytes>small.storage.bytes) {
                assert(!made && part==before);
                return;
            }
            assert(made==bytes && xkg_ib_ok(small.storage.va,made));
            assert(std::equal(part.begin(),part.begin()+packets*words,out.begin()+first*words));
            for (size_t i=packets*words;i<made/4;++i) assert(!part[i]);
            assert(std::equal(part.begin()+made/4,part.end(),before.begin()+made/4));
        };
        band(0,1921,0,2341,65568);
        band(0,1920,0,2340,65536);
        band(1920,240,2340,293,8224);
    };
    check(15,0,60480);
    check(16,0,73728);
    check(15,12,75616);

    // The last seven-word packet fits, but rounding up to 32 bytes exceeds the IB limit.
    f.w=1; f.stride=8; f.h=ibWordLimit/words; f.mdOffset=0; f.need=uint64_t(f.h)*8-4;
    const Mapping single{1ULL<<32,f.need};
    const Head slim{{3ULL<<32,uint64_t(f.h)*4},1,f.h,4,f.format};
    auto size=[&](const Binding &binding, uint32_t align) {
        return measureDiscoveredIB(record,record.owner,scratch,f,vm,binding,&single,1,dst,slim,align);
    };
    assert(size(src,16)==4194288 && !size(src,32));
    // An oversized command does not prevent a shorter part from fitting.
    assert(measureDiscoveredRows(record,record.owner,scratch,f,vm,src,&single,1,dst,slim,{f.h-1,1},32)==32);
    Binding stale=src;
    ++stale.space.generation;
    assert(!size(stale,16));
}

// The first selected row starts four bytes before a span boundary. A continuous
// address range can combine rows only when neither side has padding.
static void continuousRows(const ProbeRecord &record)
{
    rp_result scratch{};
    const Space vm{record.owner.adapter,1,2,1ULL<<48};
    const Binding src{vm,1,true,true,false}, dst{vm,2,true,false,true};
    const IndirectBuffer ib{{vm,3,true,true,false},{4ULL<<32,128},256,32};
    auto check=[&](uint32_t width, unsigned inPad, unsigned outPad, unsigned gap, unsigned packets) {
        AnaScanoutFrame f{};
        f.w=width; f.h=4; f.stride=4*width+inPad; f.format=0x42475241; f.mdOffset=4;
        f.need=3*f.stride+4*width;
        const uint32_t pitch=4*width+outPad;
        const Head head{{3ULL<<32,4*pitch},width,4,pitch,f.format};
        const uint64_t split=f.mdOffset+f.stride+4;
        Mapping spans[]={{1ULL<<32,split},{(1ULL<<32)+split+gap,f.mdOffset+f.need-split}};
        const CopyRows rows{1,2};
        const uint32_t bytes=(packets*28+31)&~31u;
        uint32_t out[32];
        assert(measureDiscoveredRows(record,record.owner,scratch,f,vm,src,spans,2,dst,head,rows,4)
               ==packets*28);
        assert(measureDiscoveredRows(record,record.owner,scratch,f,vm,src,spans,2,dst,head,rows,32)==bytes);
        assert(planDiscoveredRows(record,record.owner,scratch,f,vm,src,spans,2,dst,head,rows,ib,out,32)==bytes);
    };
    check(limit/4,0,0,0,2);
    check(limit/4+1,0,0,0,3);
    check(limit/4+1,4,0,0,4);
    check(limit/4+1,0,4,0,4);
    check(limit/4+1,0,0,4096,4);
}

// Even the last row needs the original reservation, including skipped rows.
static void lastRow(const ProbeRecord &record)
{
    rp_result scratch{};
    const Space vm{record.owner.adapter,1,2,1ULL<<48};
    const Binding src{vm,1,true,true,false}, dst{vm,2,true,false,true};
    AnaScanoutFrame f{};
    f.w=5; f.h=5; f.stride=28; f.format=0x42475241; f.mdOffset=12; f.need=132;
    Mapping input{1ULL<<32,144};
    Head head{{3ULL<<32,164},f.w,f.h,36,f.format}; // ends at last visible byte
    IndirectBuffer ib{{vm,3,true,true,false},{4ULL<<32,32},256,32};
    uint32_t out[8];
    auto check=[&](CopyRows rows, bool fits, bool emits) {
        memset(out,0xff,sizeof(out));
        assert(measureDiscoveredRows(record,record.owner,scratch,f,vm,src,&input,1,dst,head,rows,32)
               ==(fits?32u:0u));
        assert(planDiscoveredRows(record,record.owner,scratch,f,vm,src,&input,1,dst,head,rows,ib,out,8)
               ==(emits?32u:0u));
        if (!emits) {
            for (auto word:out) assert(word==UINT32_MAX);
        } else {
            assert(rows.count==1 && out[1]+1==20 && !out[7]);
            assert(out[3]==12+28*rows.first && out[4]==1);
            assert(out[5]==36*rows.first && out[6]==3);
        }
    };
    const CopyRows last{4,1};
    check(last,true,true);
    for (CopyRows rows: {CopyRows{0,0},{5,1},{4,2},{4,UINT32_MAX},{UINT32_MAX,2}})
        check(rows,false,false);
    // Both selected rows still fit locally when the final pixel is missing.
    // Keep the short source aligned to test coverage independently of alignment.
    for (CopyRows rows: {CopyRows{0,1},{2,1}}) {
        check(rows,true,true);
        input.bytes=140;
        check(rows,false,false);
        input.bytes=145; // covers all pixels but is not a whole number of words
        check(rows,false,false);
        input.bytes=144;
        head.storage.bytes=163;
        check(rows,false,false);
        head.storage.bytes=165; // destination extent is in bytes
        check(rows,true,true);
        head.storage.bytes=164;
    }
    input.va=head.storage.va;
    check(last,false,false); // source ends at the start of the last target row
    input.va=1ULL<<32;
    ib.storage.va=head.storage.va;
    check(last,true,false); // IB would replace part of the first row
    ib.storage.va=head.storage.va+256;
    head.storage.bytes=256;
    check(last,true,true);
    head.storage.bytes=288;
    check(last,true,false); // unused destination tail

    // The storage covers both selected rows. Compare the original dimensions
    // before cropping, even for a 5x4 source and a 4x5 destination.
    head.storage.bytes=256;
    f.h=4; f.need=(f.h-1)*f.stride+4*f.w;
    for (unsigned width: {4u,5u,6u}) {
        for (unsigned height: {3u,4u,5u}) {
            head.width=width; head.height=height;
            const bool match=width==f.w && height==f.h;
            check({0,1},match,match);
            check({2,1},match,match);
        }
    }
}

// Equal measured lengths need not describe the same copy. Fourteen source
// pages form seven pairs. Reversing the first pair adds a packet in place of NOPs.
static void remappedRows(const ProbeRecord &record)
{
    constexpr unsigned rows=14, page=4096;
    constexpr uint64_t base=1ULL<<32;
    rp_result scratch{};
    Space vm{record.owner.adapter,1,2,1ULL<<48};
    Binding src{vm,1,true,true,false}, dst{vm,2,true,false,true};
    AnaScanoutFrame f{};
    f.w=page/4; f.h=rows; f.stride=page; f.format=0x42475241; f.need=rows*page;
    const Head head{{2*base,f.need},f.w,f.h,page,f.format};
    Mapping spans[rows];
    for (unsigned y=0;y<rows;++y) spans[y]={base+y*page,page};
    auto measure=[&] {
        return measureDiscoveredIB(record,record.owner,scratch,f,vm,src,spans,rows,dst,head,32);
    };
    IndirectBuffer ib{{vm,3,true,true,false},{3*base,measure()},256,32};
    std::vector<uint32_t> out(ib.storage.bytes/4,UINT32_MAX);
    auto plan=[&] {
        return planDiscoveredIB(record,record.owner,scratch,f,vm,src,spans,rows,dst,head,ib,out.data(),out.size());
    };
    assert(ib.storage.bytes==32 && plan()==32);
    const auto compact=out;
    for (unsigned y=0;y<rows;++y) spans[y].va+=y/2*page;
    ++vm.generation; src.space=dst.space=ib.binding.space=vm;
    assert(!plan() && out==compact);
    ib.storage.bytes=measure();
    out.assign(ib.storage.bytes/4,UINT32_MAX);
    assert(ib.storage.bytes==224 && plan()==224);
    const auto seven=out;
    std::swap(spans[0],spans[1]);
    ++vm.generation; src.space=dst.space=vm;
    assert(measure()==224 && !plan() && out==seven); // command binding still old
    ib.binding.space=vm;
    assert(plan()==224);

    // Read both commands against the new map. All old addresses still exist.
    std::vector<uint8_t> memory(21*page), expected(f.need);
    for (unsigned i=0;i<f.need;++i)
        memory[spans[i/page].va-base+i%page]=expected[i]=uint8_t(i/page+i);
    auto replay=[&](const std::vector<uint32_t> &cmd,unsigned packets) {
        std::vector<uint8_t> picture(f.need);
        for (unsigned i=0;i<packets;++i) {
            const auto *p=cmd.data()+i*words;
            const uint64_t n=uint64_t(p[1])+1;
            assert(p[0]==1 && !p[2] && p[4]==1 && p[6]==2);
            assert(p[3]+n<=memory.size() && p[5]+n<=picture.size());
            memcpy(picture.data()+p[5],memory.data()+p[3],n);
        }
        for (size_t i=packets*words;i<cmd.size();++i) assert(!cmd[i]);
        return picture;
    };
    assert(replay(out,8)==expected);
    std::swap_ranges(expected.begin(),expected.begin()+page,expected.begin()+page);
    assert(replay(seven,7)==expected);

    // Shrinking the command need not clear the remaining bytes of the IB.
    const auto eight=out;
    for (unsigned y=0;y<rows;++y) spans[y].va=base+y*page;
    ++vm.generation; src.space=dst.space=ib.binding.space=vm;
    assert(measure()==32 && plan()==32);
    assert(std::equal(compact.begin(),compact.end(),out.begin()));
    assert(std::equal(eight.begin()+compact.size(),eight.end(),out.begin()+compact.size()));
}

// A matching version on another die or instance must never stand in for a
// missing primary. Marks or missing bases on unrelated rows must be ignored.
static void emitInventory(const uint8_t *buf, const uint8_t *target, const uint8_t *other, const char *issue)
{
    const bool marked=!strcmp(issue,"marked"), missing=!strcmp(issue,"missing");
    const bool duplicate=!strcmp(issue,"duplicate"), remote=!strcmp(issue,"other-die");
    uint8_t sample[512]={};
    uint8_t *t=sample+96, *die=t+80, *next=die+4;
    memcpy(sample,buf,next-sample);
    auto row=[&](const uint8_t *src, unsigned instance, bool base) {
        memcpy(next,src,base ? 12 : 8);
        next[2]=instance; next[3]=base;
        if (instance && src==other) next[4]=99;
        next+=base ? 12 : 8;
    };
    put(die+2,3+duplicate-remote);
    row(other,1,false);
    row(other,0,true);
    if (!remote) row(target,!strcmp(issue,"secondary"),!missing);
    if (duplicate) {
        uint8_t *second=next;
        row(target,0,true);
        second[6]=9; // Preserve the first version in the report.
    }
    put(t+12,2); put(t+18,1); put(t+20,next-sample);
    put(next,1); put(next+2,1); next+=4;
    if (remote) row(target,0,true);
    else row(other,0,false);
    put(t+6,next-t); put(sample+16,next-t); put(sample+14,sum(t,next-t));
    // Only instance 1 of the other block is harvest-marked.
    put(next,0x4148); put(next+2,0x5652); put(next+4,1);
    put(next+8,other[0]); next[10]=1;
    if (marked) put(next+12,target[0]);
    put(sample+28,next-sample); put(sample+32,136); put(sample+30,sum(next,136));
    const size_t size=next-sample+136;
    put(sample+10,size); put(sample+8,sum(sample+10,size-10));
    const size_t written=fwrite(sample,1,size,stdout);
    assert(written==size);
}

// Two synthetic P0 records followed through to the actual display frame ABI.
static void run(bool discrete, bool emit=false, const char *issue=nullptr, bool targetGC=false)
{
    const uint16_t id=discrete ? 0x744c : 0x13c0;
    uint8_t buf[204]={};
    uint8_t *t=buf+96, *die=t+80, *gc=die+4, *dma=gc+12;
    put(buf,0x1407); put(buf+2,0x2821); put(buf+4,1); put(buf+10,sizeof(buf));
    put(buf+12,96); put(buf+16,sizeof(buf)-96);
    put(t,0x5049); put(t+2,0x5344); put(t+4,discrete && !emit ? 4 : 3);
    put(t+6,sizeof(buf)-96); put(t+12,1); put(t+16,176); put(die+2,2);
    put(gc,11); gc[3]=1; gc[4]=discrete?11:10; gc[5]=discrete?0:3; gc[9]=1;
    put(dma,42); dma[3]=1; dma[4]=discrete?6:5; dma[5]=discrete?0:2; dma[9]=2;
    put(buf+14,sum(t,sizeof(buf)-96)); put(buf+8,sum(buf+10,sizeof(buf)-10));
    // The live 744c discovery table uses v3. Exercise both versions without
    // including firmware or hardware dumps in the test suite.
    if (emit) {
        if (issue) return emitInventory(buf,targetGC ? gc : dma,targetGC ? dma : gc,issue);
        const size_t written=fwrite(buf,1,sizeof buf,stdout);
        assert(written==sizeof buf);
        return;
    }
    rp_result table{};
    auto ip=discover(0x1002,id,buf,sizeof(buf),table);
    assert(ip.engine==(discrete ? Engine::V60 : Engine::V52));
    assert(identify(0x1002,discrete?0x13c0:0x744c,table).engine==Engine::Unknown);
    assert(identify(0x10de,id,table).engine==Engine::Unknown);
    assert(identify(0x1002,0x1638,table).engine==Engine::Unknown);

    // A 4K frame split across two mappings, with the source pixels starting
    // one page into the descriptor. The destination is a separate allocation.
    AnaScanoutFrame f{};
    f.w=3840; f.h=2160; f.stride=f.w*4; f.format=0x42475241;
    f.mdOffset=4096; f.need=uint64_t(f.stride)*f.h;
    const ProbeOwner owner{19,discrete ? 41u : 73u,5,0x1002,id};
    Space space{owner.adapter,1,2,1ULL<<48};
    Binding a{space,1,true,true,false}, b{space,2,true,false,true};
    Mapping spans[]={{0x100000000ULL,4096+limit},{0x300000000ULL,f.need-limit}};
    Head head{{0x500000000ULL,f.need},f.w,f.h,f.stride,f.format};

    // Exercise discovery and the direct planner independently. Keep the
    // selected engine when changing a minor version in the direct call.
    auto versions=table;
    versions.block[0].revision=5;
    versions.block[1].revision=9;
    auto revised=identify(0x1002,id,versions);
    assert(revised.engine==ip.engine && compatible(revised,f,head));
    assert(revised.graphics.revision==5 && revised.sdma.revision==9);
    for (unsigned i=0;i<2;i++) {
        versions.block[i].minor++;
        assert(identify(0x1002,id,versions).engine==Engine::Unknown);
        versions.block[i].minor--;
        auto wrong=revised;
        (i ? wrong.sdma : wrong.graphics).minor++;
        assert(!compatible(wrong,f,head));
    }
    revised.engine=discrete ? Engine::V52 : Engine::V60;
    assert(!compatible(revised,f,head));

    uint32_t packets[56]={};
    auto plan=[&] {return planMapped(identify(0x1002,id,table),f,space,a,spans,2,b,head,packets,56);};
    const ProbeRecord record{owner,buf,sizeof buf};
    auto bound=[&](ProbeRecord saved, ProbeOwner now) {
        return planDiscovered(saved,now,table,f,space,a,spans,2,b,head,packets,56);
    };
    indirect(record);
    commandSize(record);
    continuousRows(record);
    lastRow(record);
    remappedRows(record);
    assert(!planMapped(ip,f,space,a,spans,2,b,head,nullptr,56));
    assert(measureDiscoveredIB(record,owner,table,f,space,a,spans,2,b,head,32)==224);
    assert(bound(record,owner)==56);
    uint64_t total=0;
    for (unsigned i=0;i<56;i+=7) {
        uint64_t from=packets[i+3]|(uint64_t(packets[i+4])<<32);
        uint64_t to=packets[i+5]|(uint64_t(packets[i+6])<<32);
        assert(from==(i ? spans[1].va+total-limit : spans[0].va+f.mdOffset));
        assert(to==head.storage.va+total);
        total+=packets[i+1]+1;
    }
    assert(total==f.need);
    memset(packets,0xff,sizeof(packets));
    // A consistent VM and two current bindings alone do not establish which
    // adapter supplied the discovery table. Rejections leave output untouched.
    auto reject=[&](ProbeOwner old, ProbeOwner now) {
        table.count=2;
        assert(!bound({old,buf,sizeof buf},now) && !table.count);
        assert(!measureDiscoveredIB({old,buf,sizeof buf},now,table,f,space,a,spans,2,b,head,32));
    };
    ProbeOwner other=owner;
    other.boot++; reject(owner,other);
    other=owner; other.resetEpoch++; reject(owner,other);
    other=owner; other.vendor=0x10de; reject(other,owner);
    other=owner; other.device=discrete ? 0x13c0 : 0x744c; reject(other,owner);
    assert(!bound({other,buf,sizeof buf},other)); // correct owner stamps, wrong IP pair
    other=owner; other.adapter++; reject(other,owner); // second card of same model
    reject(other,other); // matching provider stamps, wrong VM
    other=owner; other.boot=0; reject(other,other);
    other=owner; other.resetEpoch=0; reject(other,other);
    other=owner; other.adapter=0;
    space.adapter=a.space.adapter=b.space.adapter=0;
    reject(other,other);
    space.adapter=a.space.adapter=b.space.adapter=owner.adapter;
    assert(!bound({owner,nullptr,sizeof buf},owner) && !table.count);
    assert(!bound({owner,buf,sizeof buf-1},owner) && !table.count);
    // Keep the complete binary and both checksums valid. Shorten only the
    // IP table through its header, die, GC, SDMA and final register base.
    for (size_t length=8;length<sizeof(buf)-96;++length) {
        put(t+6,length); put(buf+16,length);
        put(buf+14,sum(t,length)); put(buf+8,sum(buf+10,sizeof(buf)-10));
        assert(!bound(record,owner) && !table.count);
    }
    put(t+6,sizeof(buf)-96); put(buf+16,sizeof(buf)-96);
    put(buf+14,sum(t,sizeof(buf)-96)); put(buf+8,sum(buf+10,sizeof(buf)-10));
    a.space.generation++;
    assert(!bound(record,owner));
    a.space.generation--;
    b.space.adapter++;
    assert(!bound(record,owner));
    b.space.adapter--;
    for (auto word:packets) assert(word==UINT32_MAX);

    // Include the P0 harvest table in a full-sized synthetic discovery window.
    // GC and SDMA instance 0 are required, other instances are independent.
    uint8_t window[RP_DISCOVERY_TMR_SIZE]={};
    memcpy(window,buf,sizeof(buf));
    uint8_t *harvest=window+sizeof(buf);
    put(window+10,sizeof(buf)+136);
    put(window+28,sizeof(buf)); put(window+32,136);
    put(harvest,0x4148); put(harvest+2,0x5652); put(harvest+4,1);
    auto sample=[&](unsigned hw,unsigned instance) {
        put(harvest+8,hw); harvest[10]=uint8_t(instance);
        put(window+30,sum(harvest,136));
        put(window+8,sum(window+10,sizeof(buf)+136-10));
        return discover(0x1002,id,window,sizeof(window),table);
    };
    assert(sample(42,0).engine==Engine::Unknown && !plan());
    assert(sample(11,0).engine==Engine::Unknown && !plan());
    assert(sample(42,1).engine==ip.engine);
    assert(sample(12,0).engine==ip.engine);
    harvest[8]^=1;
    assert(discover(0x1002,id,window,sizeof(window),table).engine==Engine::Unknown && !plan());
    assert(discover(0x1002,id,buf,sizeof(buf),table).engine==ip.engine);
    table.block[2]=table.block[1]; table.count=3; assert(!plan());
    table.count=RP_MAX_BLOCKS; assert(!plan());
    table.count=2;
    auto &block=table.block[1];
    block.instance=1; assert(!plan()); block.instance=0;
    block.harvest=1; assert(!plan()); block.harvest=0;
    block.num_base=0; assert(!plan()); block.num_base=1;
    block.die=1; assert(!plan()); block.die=0;
    table.ip_version=5; assert(!plan());
    for (auto word:packets) assert(word==UINT32_MAX);
    for (size_t size=0;size<sizeof(buf);++size)
        assert(discover(0x1002,id,buf,size,table).engine==Engine::Unknown && !table.count);
    // Both primary records parse, then the missing third record fails.
    put(die+2,3);
    put(buf+14,sum(t,sizeof(buf)-96)); put(buf+8,sum(buf+10,sizeof(buf)-10));
    assert(discover(0x1002,id,buf,sizeof(buf),table).engine==Engine::Unknown);
    assert(!table.count && !plan());
}
int main(int argc, char **argv)
{
    if ((argc==2 || argc==4) && (!strcmp(argv[1],"--emit-xtx") || !strcmp(argv[1],"--emit-apu"))) {
        const bool gc=argc==4 && !strcmp(argv[2],"GC");
        if (argc==4 && !gc && strcmp(argv[2],"SDMA")) return 2;
        if (argc==4 && strcmp(argv[3],"clean") && strcmp(argv[3],"marked") &&
            strcmp(argv[3],"missing") && strcmp(argv[3],"duplicate") &&
            strcmp(argv[3],"secondary") && strcmp(argv[3],"other-die")) return 2;
        run(!strcmp(argv[1],"--emit-xtx"),true,argc==4 ? argv[3] : nullptr,gc);
        return 0;
    }
    if (argc!=1) return 2;
    run(false); run(true);
    puts("P0 discovery to 4K mapped scanout passed for both desktop Radeon fixtures");
}
