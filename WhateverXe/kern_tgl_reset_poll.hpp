// The fixed donor truncates GDRST to eight bits before testing the engine
// domain. VECS uses bit 13. Match the complete domain, and do not enter native
// context replay while that domain still reports reset in progress.
#ifndef KERN_TGL_RESET_POLL_HPP
#define KERN_TGL_RESET_POLL_HPP
#include <stdint.h>
namespace TGLResetPoll {
// Linux v6.12 gen6_hw_domain_reset waits 2000 us for the selected GDRST mask.
// The read cap also bounds a stalled clock. The caller owns native forcewake
// and the recovery context; this helper neither resumes nor retires any job.
template<class IO> bool wait(IO &io,uint32_t mask) {
    const auto start=io.now();
    for(unsigned n=0;n<201;++n) {
        const auto status=io.read(0x941c);
        const auto scratch=io.read(0xcec4);
        if(scratch&1) {
            io.write(0x4100,0xf0f0b1b1);
            io.write(0x4104,0xf0f0b2b2);
            io.write(0xcec4,scratch&~1U);
        }
        if(!(status&mask))return true;
        if(n==200 || io.now()-start>=2000000)break;
        io.delay();
    }
    // Undo native's reset-clock control before its existing false/forcewake
    // release exit. Never clear GDRST or manufacture completion on timeout.
    io.write(0x4a08,0x40000);
    return false;
}

template<class IO> inline bool clearOneResetCtl(IO &io,uint32_t reg) {
    const auto v=io.read(reg);
    if(v!=0xffffffffU && (v&1U)) {
        io.write(reg,0x00010000U);
        return true;
    }
    return false;
}

// Gen12 engines latch RESET_CTL bit 0 (REQUEST_RESET) across domain resets.
// Native resetGraphicsEngine never clears RESET_CTL after GDRST completes;
// de-assert only registers that still read bit 0 set in the reset domain.
template<class IO> inline unsigned clearResetCtl(IO &io,uint32_t mask) {
    unsigned cleared=0;
    const bool full=(mask&0x1U)!=0;
    if(full || (mask&0x2U)) {
        cleared+=clearOneResetCtl(io,0x20d0U);
        cleared+=clearOneResetCtl(io,0x180d0U);
        cleared+=clearOneResetCtl(io,0x1a0d0U);
    }
    if(full || (mask&0x4U)) cleared+=clearOneResetCtl(io,0x220d0U);
    if(full || (mask&0x20U)) cleared+=clearOneResetCtl(io,0x1c00d0U);
    if(full || (mask&0x80U)) cleared+=clearOneResetCtl(io,0x1d00d0U);
    if(full || (mask&0x2000U)) cleared+=clearOneResetCtl(io,0x1c80d0U);
    return cleared;
}
}
#endif
