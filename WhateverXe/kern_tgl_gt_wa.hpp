// Intel Tiger Lake-LP/H (Gen12.0) GT, Media VDBox0, and Render/Compute MMIO workarounds.
// Applies architecture-required settings missing from Apple's stock TGL kext:
//   - Wa_14011059788: GEN10_DFR_RATIO_EN_AND_CHICKEN (0x9550, MCR) bit 9 DFR_DISABLE
//   - Wa_14011060649: VDBOX_CGCTL3F10(0x1C0000) (0x1C3F10) bit 22 IECPUNIT_CLKGATE_DIS
//   - Gen12 global RCS/Sampler/Row engine masked WAs (0x20EC, 0x2050, MCR 0xE4F4, 0xE48C, 0xE18C)
//     so they are active from boot/reset before the first LRC context restore runs.
// Caller must already own an acquired GT/Render/Media forcewake domain.
#ifndef KERN_TGL_GT_WA_HPP
#define KERN_TGL_GT_WA_HPP

#include <stdint.h>

namespace TGLGTWorkarounds {
static constexpr uint32_t MCRSelector        = 0x0FDCU;
static constexpr uint32_t MCRMulticast       = 0x80000000U;
static constexpr uint32_t MCRSliceMask       = 0x78000000U;
static constexpr uint32_t MCRSubsliceMask    = 0x07000000U;
static constexpr uint32_t SubsliceFuse       = 0x913CU;

static constexpr uint32_t DFRRatioChicken    = 0x9550U;
static constexpr uint32_t DFRDisableBit      = 1U << 9;

static constexpr uint32_t VDBox0CgCtl        = 0x1C3F10U;
static constexpr uint32_t IECPUnitClkGateDis = 1U << 22;

static constexpr uint32_t CSDebugMode1       = 0x20ECU;
static constexpr uint32_t RingPsmiCtl        = 0x2050U;
static constexpr uint32_t RowChicken2        = 0xE4F4U; // MCR masked
static constexpr uint32_t RowChicken4        = 0xE48CU; // MCR masked
static constexpr uint32_t SamplerMode        = 0xE18CU; // MCR masked

static constexpr uint32_t CSDebugMode1MaskVal = 0x00030002U; // bit1=1 (FF_DOP_CG_DIS), bit0=0 (obj preempt off)
static constexpr uint32_t RingPsmiCtlMaskVal  = 0x10801080U; // Wa_1607297627 bits 12,7
static constexpr uint32_t RowChicken2MaskVal  = 0x41004100U; // Wa_1606931601 | Wa_1409804808 bits 14,8
static constexpr uint32_t RowChicken4MaskVal  = 0x02000200U; // Wa_14010229206 bit 9
static constexpr uint32_t SamplerModeMaskVal  = 0x80018001U; // Wa_1406941453 bits 15,0

struct Result {
    bool qualified {};
    bool dfrApplied {};
    bool dfrVerified {};
    bool vdboxApplied {};
    bool vdboxVerified {};
    uint32_t dfrBefore {};
    uint32_t dfrAfter {};
    uint32_t vdboxBefore {};
    uint32_t vdboxAfter {};
    uint32_t engineWrites {};
    uint32_t mediaFuse[8] {}; // {0x9118, 0x9120, 0x9138, 0x913C, 0x9140, 0x1C3F10, 0x1C009C, 0x1C00C4}
};

inline uint32_t firstSubslice(uint32_t dssMask) {
    if (!dssMask || dssMask == UINT32_MAX) return 0U;
    return static_cast<uint32_t>(__builtin_ctz(dssMask) & 7U);
}

inline uint32_t mcrSteerReadSelector(uint32_t origSelector, uint32_t dssMask) {
    return (origSelector & ~(MCRMulticast | MCRSliceMask | MCRSubsliceMask)) |
           ((firstSubslice(dssMask) << 24U) & MCRSubsliceMask);
}

inline uint32_t mcrMulticastSelector(uint32_t origSelector) {
    return (origSelector & ~(MCRSliceMask | MCRSubsliceMask)) | MCRMulticast;
}

template<class IO>
inline Result apply(IO &io, bool applyDfr, bool applyVdbox, bool applyEngine) {
    Result r;
    const uint32_t origSel = io.read(MCRSelector);
    if (origSel == UINT32_MAX) return r;
    r.qualified = true;

    const uint32_t dssMask = io.read(SubsliceFuse);
    const uint32_t readSel = mcrSteerReadSelector(origSel, dssMask);
    const uint32_t mcastSel = mcrMulticastSelector(origSel);

    if (applyDfr) {
        io.write(MCRSelector, readSel);
        (void)io.read(MCRSelector);
        const uint32_t cur = io.read(DFRRatioChicken);
        r.dfrBefore = cur;
        if (cur != UINT32_MAX) {
            if ((cur & DFRDisableBit) != DFRDisableBit) {
                io.write(MCRSelector, mcastSel);
                (void)io.read(MCRSelector);
                io.write(DFRRatioChicken, cur | DFRDisableBit);
                (void)io.read(DFRRatioChicken);
                r.dfrApplied = true;
                io.write(MCRSelector, readSel);
                (void)io.read(MCRSelector);
            }
            const uint32_t after = io.read(DFRRatioChicken);
            r.dfrAfter = after;
            r.dfrVerified = (after != UINT32_MAX) && ((after & DFRDisableBit) == DFRDisableBit);
        }
        io.write(MCRSelector, origSel);
        (void)io.read(MCRSelector);
    }

    if (applyVdbox) {
        const uint32_t cur = io.read(VDBox0CgCtl);
        r.vdboxBefore = cur;
        if (cur != UINT32_MAX) {
            if ((cur & IECPUnitClkGateDis) != IECPUnitClkGateDis) {
                io.write(VDBox0CgCtl, cur | IECPUnitClkGateDis);
                (void)io.read(VDBox0CgCtl);
                r.vdboxApplied = true;
            }
            const uint32_t after = io.read(VDBox0CgCtl);
            r.vdboxAfter = after;
            r.vdboxVerified = (after != UINT32_MAX) && ((after & IECPUnitClkGateDis) == IECPUnitClkGateDis);
        }
    }

    if (applyEngine) {
        io.write(CSDebugMode1, CSDebugMode1MaskVal);
        io.write(RingPsmiCtl, RingPsmiCtlMaskVal);
        io.write(MCRSelector, mcastSel);
        (void)io.read(MCRSelector);
        io.write(RowChicken2, RowChicken2MaskVal);
        io.write(RowChicken4, RowChicken4MaskVal);
        io.write(SamplerMode, SamplerModeMaskVal);
        (void)io.read(SamplerMode);
        io.write(MCRSelector, origSel);
        (void)io.read(MCRSelector);
        r.engineWrites = 5U;
    }

    // Read-only GT/media/VDBOX fuse & clock-gate snapshot (under caller's forcewake).
    static constexpr uint32_t kMediaFuseRegs[8] {
        0x9118U, 0x9120U, 0x9138U, 0x913CU, 0x9140U, 0x1C3F10U, 0x1C009CU, 0x1C00C4U
    };
    for (unsigned i = 0; i < 8U; ++i) r.mediaFuse[i] = io.read(kMediaFuseRegs[i]);

    return r;
}
} // namespace TGLGTWorkarounds

#endif
