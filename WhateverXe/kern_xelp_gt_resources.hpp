// Shared Gen12 small-GT resource contract, independent of product identity.
#ifndef KERN_XELP_GT_RESOURCES_HPP
#define KERN_XELP_GT_RESOURCES_HPP
#include <stdint.h>
namespace XELP {
struct GTResources {
    uint32_t slices {}, dss {}, nativeSubslices {}, eus {}, l3Banks {}, urbKiB {};
};
using SmallGTResources = GTResources;

// Tiger Lake UHD Graphics G4 (PCI 9A78). TGL PRM Vol4: one slice, 3 DSS,
// 6 native subslices, 48 EU, 6 L3 banks (2880 KiB at 480 KiB/bank) and 384 KiB URB.
// This is not the 9A49 donor (80/96 EU, 8 banks, 3840 KiB L3). A failed fuse
// readout must not replace these with zero.
struct G4Caps {
    static constexpr uint32_t eus = 48, dss = 3, nativeSubslices = 6, l3Banks = 6, urbKiB = 384, l3CacheKiB = 2880;
    static constexpr uint32_t platformID = 0x9A780000, donorPlatformID = 0x9A490000;
};
static_assert(G4Caps::urbKiB == 64 * G4Caps::l3Banks, "URB capacity is 64 KiB per L3 bank");
static_assert(G4Caps::l3CacheKiB == 480 * G4Caps::l3Banks, "Gen12 LP L3 cache is 480 KiB per L3 bank");
static_assert(G4Caps::nativeSubslices == 2 * G4Caps::dss, "one DSS is two native subslices");
static_assert(G4Caps::l3Banks != 8, "G4 must not inherit the donor 8-bank URB layout");

struct RPCaps {
    uint32_t minMHz {}, baseMHz {}, maxMHz {}, raw {};
};
// Gen12 GEN6_RP_STATE_CAP (0x145998): RP0[7:0], RPn[23:16] in 50 MHz policy
// units. The efficient/base point does NOT come from this register on Gen10+:
// Linux takes it from GEN10_FREQ_INFO_REC (0x145ef0) bits [15:8]. On 9A78 the
// STATE_CAP byte reads 8 (400 MHz published by older builds) while hardware
// reports 350 MHz (0x145ef0 = 0x19000700, i915 gt_RP1_freq_mhz=350). A missing
// or out-of-range freqInfo falls back to the STATE_CAP byte for legacy callers.
inline bool decodeRPCaps(uint32_t raw, uint32_t freqInfo, RPCaps &out) {
    out = {};
    if (raw == UINT32_MAX) return false;
    const uint32_t hi = raw & 0xFFU, lo = (raw >> 16) & 0xFFU;
    if (!lo || lo > hi || hi > 85) return false;
    uint32_t base = (raw >> 8) & 0xFFU;
    if (freqInfo != UINT32_MAX) {
        const uint32_t eff = (freqInfo >> 8) & 0xFFU;
        if (eff >= lo && eff <= hi) base = eff;
    }
    if (base && (base < lo || base > hi)) return false;
    out = {lo * 50U, base * 50U, hi * 50U, raw};
    return true;
}
inline bool decodeRPCaps(uint32_t raw, RPCaps &out) {
    return decodeRPCaps(raw, UINT32_MAX, out);
}

// Gen12 SSEU: one slice, up to two DSS in these small GT SKUs, one disable
// bit per EU pair. Native subslices are twice the DSS population. Preserve
// the physical LP backend; capacity is independent of the PCI product label.
// Four L3 banks/256KiB is the supported small-GT capacity, not eus*constant.
inline bool smallGTResources(uint32_t slice, uint32_t dss, uint32_t euDisable,
                      uint32_t l3Disable, SmallGTResources &out) {
    out = {};
    if (slice != 1 || !dss || (dss&~0x3FU) || (euDisable&~0xFFU) || l3Disable != 0xF0)
        return false;
    const auto count=static_cast<uint32_t>(__builtin_popcount(dss));
    const auto eus=2*count*(8-static_cast<uint32_t>(__builtin_popcount(euDisable)));
    if (count>2 || (eus!=16 && eus!=24 && eus!=32)) return false;
    out = {1, count, 2*count, eus, 4, 256};
    return true;
}

// TGL GT1 and ADL/RPL-S use the same Gen12 fuse fields. VCS2 is optional;
// VECS0 is required, and at least one video engine (VCS0 and/or VCS2) must
// be fused. VCS2-only GT1 SKUs (media mask 0x04, e.g. some 9A68) decode the
// same resources; engine selection stays with primaryMobileVideoEngine().
inline bool decodeSmallGT(const uint32_t *fuses, SmallGTResources &out, bool allowVCS2Only = true) {
    out={};
    if(!fuses)return false;
    for(unsigned i=0;i<5;++i)if(fuses[i]==UINT32_MAX)return false;
    const auto video=(~fuses[4])&0xFF,enhance=((~fuses[4])>>16)&0xF;
    const bool videoOK = (video==1 || video==5 || (allowVCS2Only && video==4));
    if(!videoOK || enhance!=1)return false;
    return smallGTResources(fuses[0]&0xFF,fuses[1]&0x3F,
                           fuses[2]&0xFF,fuses[3]&0xFF,out);
}

enum class VideoEngine { Unavailable, VCS0, VCS2 };

// 0x9140 holds disable bits by physical instance. Prefer the donor's
// default VCS0 whenever it exists. This backend knows VCS0, VCS2 and VECS0.
inline VideoEngine primaryMobileVideoEngine(uint32_t mediaDisable) {
    const auto video=(~mediaDisable)&0xFF, enhance=((~mediaDisable)>>16)&0xF;
    if (enhance != 1) return VideoEngine::Unavailable;
    switch (video) {
        case 1:
        case 5: return VideoEngine::VCS0;
        case 4: return VideoEngine::VCS2;
        default: return VideoEngine::Unavailable;
    }
}

// TGL GT2 and ADL-P/U share the Xe-LP fuse encoding and donor backend,
// with up to six DSS and eight L3 banks. Capacity is independent of VCS choice.
// The donor URB backend handles 4/6/8 banks; reject unsupported capacities.
inline bool decodeMobileGT(const uint32_t *fuses, GTResources &out) {
    out={};
    if(!fuses)return false;
    for(unsigned i=0;i<5;++i)if(fuses[i]==UINT32_MAX)return false;
    const auto slice=fuses[0]&0xFF,mask=fuses[1]&0x3F;
    if(slice!=1 || !mask || primaryMobileVideoEngine(fuses[4])==VideoEngine::Unavailable)return false;
    const auto dss=static_cast<uint32_t>(__builtin_popcount(mask));
    const auto perDSS=2*(8-static_cast<uint32_t>(__builtin_popcount(fuses[2]&0xFF)));
    const auto banks=8-static_cast<uint32_t>(__builtin_popcount(fuses[3]&0xFF));
    if((perDSS!=8 && perDSS!=12 && perDSS!=16) || (banks!=4 && banks!=6 && banks!=8))return false;
    out={1,dss,2*dss,dss*perDSS,banks,64*banks};
    return true;
}

// Sanitize optional framebuffer-unifiedmem (bytes) to a safe uint32_t working-set budget.
// Bounds: [512 MiB, min(3584 MiB, physicalRAM / 2)], 1 MiB aligned. Returns fallback if invalid/zero.
inline uint32_t sanitizeUnifiedMemSize(uint32_t requested, uint64_t physicalMemBytes, uint32_t fallback) {
    constexpr uint32_t kMin = 0x20000000U; // 512 MiB
    constexpr uint32_t kMax = 0xE0000000U; // 3584 MiB (< 4 GiB uint32_t safe)
    if (!requested || (requested & 0xFFFFFU) != 0)
        return fallback;
    uint32_t cap = kMax;
    if (physicalMemBytes >= (static_cast<uint64_t>(kMin) * 2ULL)) {
        const uint64_t halfRam = (physicalMemBytes / 2ULL) & ~0xFFFFFULL;
        if (halfRam < cap)
            cap = static_cast<uint32_t>(halfRam);
    } else if (physicalMemBytes > 0) {
        return fallback;
    }
    if (requested < kMin)
        return kMin;
    if (requested > cap)
        return cap;
    return requested;
}

// Physical Tiger Lake-U B0 stepping (8086:9A78 G4 and 8086:9A49 GT2, rev 0x01)
// under host execlist submission requires the TGL B0 / Gen12 RCS silicon
// workarounds (Vol14 UP3/UP4 p43 colored GSYNC disable, equal-tail ForceRestore,
// Wa_18022495364 INDIRECT_CTX cache invalidation, full-slice RPCS, and Vol14
// outer completion constant-cache flush). Never match spoofed/overridden IDs
// or non-B0 steppings here.
inline bool isTGLG4B0Silicon(uint32_t identity, uint8_t revision, bool overridden) {
    return identity == 0x9A788086U && revision == 1 && !overridden;
}
inline bool isTGLB0Silicon(uint32_t identity, uint8_t revision, bool overridden) {
    return (identity == 0x9A788086U || identity == 0x9A498086U) && revision == 1 && !overridden;
}

}
#endif
