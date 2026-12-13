#include <cassert>
#include <cstdint>
#include <cstring>
#include "kern_tgl_priority_binding.hpp"

using namespace TGLPriorityBinding;
static unsigned calls;
static void shared(void *,void *) {++calls;}
static void other(void *,void *) {++calls;}
int main() {
    // Independently specified allocator partitions from the original table.
    const unsigned ownerOf[24]={0,0,0,0,1,1,1,1,2,2,2,2,2,2,2,2,2,2,2,2,3,3,3,3};
    for(unsigned old=0;old<4;++old) for(unsigned request=0;request<4;++request)
        for(unsigned index=0;index<26;++index) {
            unsigned want=request;
            if(index<24 && ownerOf[index]==old)want=old;
            assert(effective(old,request,index)==want);
        }
    assert(effective(0,255,1)==255 && effective(255,1,1)==1);
    alignas(16) uint8_t owner[0x1300]{},scheduler[0x200]{},vt[0x200]{};
    alignas(16) uint8_t ctx[0xd0]{},channel[0x180]{},ring[0x100]{};
    field<void *>(ctx,0x50)=owner;field<void *>(ctx,0xb8)=channel;
    field<void *>(owner,0x1250)=scheduler;field<void *>(scheduler,0)=vt;
    field<void *>(channel,0x18)=owner;field<void *>(channel,0x130)=ring;
    field<void *>(ring,0x10)=owner;field<void *>(ring,0x20)=ctx;
    field<uint32_t>(ring,0x38)=field<uint32_t>(channel,0x20)=1;
    field<uintptr_t>(vt,0x1d0)=11;field<uintptr_t>(vt,0x140)=12;
    field<uintptr_t>(vt,0x130)=reinterpret_cast<uintptr_t>(shared);
    Targets host{11,12,reinterpret_cast<uintptr_t>(shared)};
    auto check=[&](uint8_t expected) {
        field<uint8_t>(ctx,0x78)=0;
        const auto n=calls;finish(ctx,1,host);
        assert(calls==n+1 && field<uint8_t>(ctx,0x78)==expected);
    };
    check(0); // timeout, index remains in old partition
    field<uint32_t>(ring,0x38)=field<uint32_t>(channel,0x20)=5;check(1); // success
    field<uint32_t>(ring,0x38)=field<uint32_t>(channel,0x20)=1;
    field<uint8_t>(ctx,0x6c)=2;check(1);field<uint8_t>(ctx,0x6c)=0;
    field<uint32_t>(owner,0x1190)=0x8000;check(1);field<uint32_t>(owner,0x1190)=0;
    field<uintptr_t>(vt,0x1d0)=13;check(1);field<uintptr_t>(vt,0x1d0)=11;
    field<uintptr_t>(vt,0x140)=13;check(1);field<uintptr_t>(vt,0x140)=12;
    field<uintptr_t>(vt,0x130)=reinterpret_cast<uintptr_t>(other);check(1);
    field<uintptr_t>(vt,0x130)=reinterpret_cast<uintptr_t>(shared);
    field<uint32_t>(ring,0x38)=2;check(1);field<uint32_t>(ring,0x38)=1;
    field<void *>(ring,0x20)=nullptr;check(1);field<void *>(ring,0x20)=ctx;
    field<void *>(channel,0x18)=nullptr;check(1);field<void *>(channel,0x18)=owner;
    field<uint8_t>(ring,0x40)=2;check(1);field<uint8_t>(ring,0x40)=0;
    field<void *>(channel,0x130)=nullptr;check(1);field<void *>(channel,0x130)=ring;
    check(0);
    uint8_t bytes[Size]{};
    assert(!makeTail(0,bytes) && !makeTail(1,nullptr));
    assert(makeTail(0x123456789abcdef0ULL,bytes));
    const uint8_t expected[Size]={0x48,0x89,0xdf,0x44,0x89,0xf6,0x5b,0x41,0x5e,0x5d,
      0xff,0x25,0,0,0,0,0xf0,0xde,0xbc,0x9a,0x78,0x56,0x34,0x12,0x90,0x90,0x90};
    assert(!memcmp(bytes,expected,Size));
    assert(!known(nullptr,MinimumSize));
    return 0;
}
