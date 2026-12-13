// Keep the effective RCS priority paired with its native Stamp Index.
// This is the exact normal host-scheduler-5 donor contract, not a GuC policy.
#ifndef kern_tgl_priority_binding_hpp
#define kern_tgl_priority_binding_hpp
#include <stdint.h>

namespace TGLPriorityBinding {
template<class T> inline T &field(void *p,unsigned offset) {
    return *reinterpret_cast<T *>(static_cast<uint8_t *>(p)+offset);
}
constexpr unsigned first[] {0,4,8,20};
constexpr unsigned last[] {3,7,19,23};
constexpr bool belongs(unsigned priority,unsigned index) {
    return priority<4 && index>=first[priority] && index<=last[priority];
}
constexpr uint8_t effective(uint8_t oldPriority,uint8_t requested,unsigned index) {
    // Successful rebind moves to a disjoint range. Timeout returns the old
    // index without moving either accounting table. Do not publish a priority
    // that owns no binding. Outside this proven case keep native semantics.
    return oldPriority!=requested && requested<4 && belongs(oldPriority,index)
        ? oldPriority : requested;
}
struct Targets { uintptr_t rebind, allocate, shared; };
inline void finish(void *context,unsigned requested,const Targets &host) {
    auto owner=field<void *>(context,0x50);
    auto scheduler=field<void *>(owner,0x1250);
    auto vt=field<void *>(scheduler,0);
    using Shared=void (*)(void *,void *);
    const auto shared=field<Shared>(vt,0x130);
    // Original tail calls this virtual method before publishing priority.
    shared(scheduler,context);
    auto value=static_cast<uint8_t>(requested);
    if (host.rebind && host.allocate && host.shared &&
        field<uintptr_t>(vt,0x1d0)==host.rebind &&
        field<uintptr_t>(vt,0x140)==host.allocate &&
        reinterpret_cast<uintptr_t>(shared)==host.shared &&
        !(field<uint32_t>(owner,0x1190)&0x18000) &&
        field<uint8_t>(context,0x6c)==0) {
        auto channel=field<void *>(context,0xb8);
        auto ring=channel ? field<void *>(channel,0x130) : nullptr;
        if (ring && field<void *>(channel,0x18)==owner &&
            field<void *>(ring,0x10)==owner && field<void *>(ring,0x20)==context &&
            field<uint8_t>(ring,0x40)==0 &&
            field<uint32_t>(ring,0x38)==field<uint32_t>(channel,0x20))
            value=effective(field<uint8_t>(context,0x78),value,field<uint32_t>(ring,0x38));
    }
    field<uint8_t>(context,0x78)=value;
}

// Byte-range fingerprints detect incompatible donor layouts; not an
// authentication mechanism. All code windows are relocation-free in the
// qualified donor. Tail bytes and allocator ranges are also checked directly.
struct Witness { unsigned offset,size; uint64_t fingerprint; };
constexpr Witness witnesses[] {
    {0x7cb10,0xf9,0x1301e3ad9592ecc1ULL}, // updateSchedPriority
    {0x38a14,0x131,0x33bc33c9ed81f19cULL}, // rebind
    {0x38b46,0x7e,0xae1a7780ae69af25ULL}, // unbind
    {0x38112,0x99,0x6c27f0d7ab704a63ULL}, // getNextStampIndex
    {0x8350,0x40,0x66df46d53e78f656ULL}, // task priority-index cache
    {0x415ea,0x16,0x218ced3260e8e0f3ULL}, // RCS ring init
    {0x41571,0x28,0x9bd8a77f38eaa6d7ULL}, // initial bind
    {0x39602,0x6,0x83368e35ab0f258aULL}, // host shared-data no-op
    {0xb00a0,0x20,0x889cccdfd32d18bdULL} // allocator limits
};
constexpr unsigned Site=0x7cbe9, Size=27, MinimumSize=0xb00c0;
constexpr uint8_t before[Size] {
    0x48,0x8b,0x43,0x50,0x48,0x8b,0xb8,0x50,0x12,0,0,0x48,0x8b,0x07,
    0x48,0x89,0xde,0xff,0x90,0x30,0x01,0,0,0x44,0x88,0x73,0x78
};
inline uint64_t fingerprint(const uint8_t *p,unsigned n) {
    uint64_t h=14695981039346656037ULL;
    for (unsigned i=0;i<n;++i) h=(h^p[i])*1099511628211ULL;
    return h;
}
inline bool known(const uint8_t *image,unsigned long size) {
    if (!image || size<MinimumSize) return false;
    for (const auto &w:witnesses)
        if (fingerprint(image+w.offset,w.size)!=w.fingerprint) return false;
    for (unsigned i=0;i<Size;++i)
        if (image[Site+i]!=before[i]) return false;
    for (unsigned p=0;p<4;++p) {
        const auto *hi=image+0xb00a0+p*4;
        const auto *lo=image+0xb00b0+p*4;
        if (hi[0]!=last[p] || lo[0]!=first[p]) return false;
        for (unsigned i=1;i<4;++i) if (hi[i] || lo[i]) return false;
    }
    return true;
}
inline bool makeTail(uintptr_t callback,uint8_t *out) {
    if (!callback || !out) return false;
    // Transfer native RBX=context and R14D=request to SysV args, restore
    // callee-saved registers and original stack, tail-call finish. Original
    // early exits still enter the untouched epilogue at 0x7cc04.
    const uint8_t code[Size] {
        0x48,0x89,0xdf,0x44,0x89,0xf6,0x5b,0x41,0x5e,0x5d,
        0xff,0x25,0,0,0,0,0,0,0,0,0,0,0,0,0x90,0x90,0x90
    };
    for (unsigned i=0;i<Size;++i) out[i]=code[i];
    for (unsigned i=0;i<8;++i) out[16+i]=static_cast<uint8_t>(callback>>(8*i));
    return true;
}
}
#endif
