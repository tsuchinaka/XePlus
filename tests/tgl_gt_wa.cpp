#include "kern_tgl_gt_wa.hpp"
#include <cassert>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace {
struct FakeBar {
    std::unordered_map<uint32_t, uint32_t> regs;
    std::vector<uint32_t> selectorsSeen;
    uint32_t unsteered9550[3] {0x000001FFU, 0x000001FFU, 0x000001FFU};

    uint32_t read(uint32_t reg) const {
        if (reg == TGLGTWorkarounds::DFRRatioChicken) {
            auto selIt = regs.find(TGLGTWorkarounds::MCRSelector);
            const uint32_t sel = (selIt == regs.end()) ? 0U : selIt->second;
            if (sel & TGLGTWorkarounds::MCRMulticast) return 0U;
            const uint32_t ss = (sel & TGLGTWorkarounds::MCRSubsliceMask) >> 24U;
            return ss < 3U ? unsteered9550[ss] : UINT32_MAX;
        }
        auto it = regs.find(reg);
        return it == regs.end() ? 0U : it->second;
    }

    void write(uint32_t reg, uint32_t val) {
        if (reg == TGLGTWorkarounds::MCRSelector) {
            selectorsSeen.push_back(val);
            regs[reg] = val;
            return;
        }
        if (reg == TGLGTWorkarounds::DFRRatioChicken) {
            const uint32_t sel = regs[TGLGTWorkarounds::MCRSelector];
            if (sel & TGLGTWorkarounds::MCRMulticast) {
                for (uint32_t &slot : unsteered9550) slot = val;
            } else {
                const uint32_t ss = (sel & TGLGTWorkarounds::MCRSubsliceMask) >> 24U;
                if (ss < 3U) unsteered9550[ss] = val;
            }
            return;
        }
        regs[reg] = val;
    }
};
} // namespace

int main() {
    // 1. Subslice selection picks lowest enabled DSS.
    assert(TGLGTWorkarounds::firstSubslice(0x7U) == 0U);
    assert(TGLGTWorkarounds::firstSubslice(0x6U) == 1U);
    assert(TGLGTWorkarounds::firstSubslice(0U) == 0U);
    assert(TGLGTWorkarounds::firstSubslice(UINT32_MAX) == 0U);

    // 2. Normal 9A78 apply: 0xFDC starts multicast (0x80000000), DSS mask 0x6 (first DSS=1).
    FakeBar io;
    io.regs[TGLGTWorkarounds::MCRSelector] = 0x80000000U;
    io.regs[TGLGTWorkarounds::SubsliceFuse] = 0x00000006U;
    io.regs[TGLGTWorkarounds::VDBox0CgCtl] = 0x00000010U;

    const auto r1 = TGLGTWorkarounds::apply(io, true, true, true);
    assert(r1.qualified);
    assert(r1.dfrApplied && r1.dfrVerified);
    assert(r1.dfrBefore == 0x000001FFU);
    assert(r1.dfrAfter == 0x000003FFU);
    for (uint32_t v : io.unsteered9550) assert(v == 0x000003FFU);
    assert(r1.vdboxApplied && r1.vdboxVerified);
    assert(r1.vdboxBefore == 0x00000010U);
    assert(r1.vdboxAfter == 0x00400010U);
    assert(r1.engineWrites == 5U);
    assert(io.regs[TGLGTWorkarounds::CSDebugMode1] == 0x00030002U);
    assert(io.regs[TGLGTWorkarounds::RingPsmiCtl] == 0x10801080U);
    assert(io.regs[TGLGTWorkarounds::RowChicken2] == 0x41004100U);
    assert(io.regs[TGLGTWorkarounds::RowChicken4] == 0x02000200U);
    assert(io.regs[TGLGTWorkarounds::SamplerMode] == 0x80018001U);
    // MCR selector restored to caller's original value.
    assert(io.regs[TGLGTWorkarounds::MCRSelector] == 0x80000000U);
    assert(r1.mediaFuse[3] == 0x00000006U); // 0x913C SubsliceFuse
    assert(r1.mediaFuse[5] == (0x00000010U | TGLGTWorkarounds::IECPUnitClkGateDis)); // 0x1C3F10 after WA

    // 3. Re-applying when already set must verify without redundant DFR/VDBox writes.
    const auto r2 = TGLGTWorkarounds::apply(io, true, true, true);
    assert(r2.qualified);
    assert(!r2.dfrApplied && r2.dfrVerified);
    assert(!r2.vdboxApplied && r2.vdboxVerified);

    // 4. All-ones MMIO (unmapped / sleeping / fused VCS0) fails closed safely.
    io.regs[TGLGTWorkarounds::MCRSelector] = UINT32_MAX;
    const auto r3 = TGLGTWorkarounds::apply(io, true, true, true);
    assert(!r3.qualified);

    io.regs[TGLGTWorkarounds::MCRSelector] = 0x80000000U;
    io.regs[TGLGTWorkarounds::VDBox0CgCtl] = UINT32_MAX;
    const auto r4 = TGLGTWorkarounds::apply(io, true, true, false);
    assert(r4.qualified && !r4.vdboxApplied && !r4.vdboxVerified);

    return 0;
}
