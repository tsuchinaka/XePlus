#ifndef kern_tgl_progress_hpp
#define kern_tgl_progress_hpp
#include <stdint.h>
namespace TGLProgress {
// IGScheduler5::checkForProgress waits up to 0x61a8 uninterruptible
// timeouts on the display workloop after IOAF already reported an event
// timeout. That holds the command gate past the 120s userspace watchdog,
// so WindowServer cannot exit and the kernel panics. Give up on wall time
// instead, and let eventTimeout run its own halt/reset path.
constexpr uint32_t NativeIterationLimit=0x61a8;
// checkForProgress entry (donor 0x37f7e) to its limit compare (0x3803b).
constexpr uintptr_t IterationLimitSiteOffset=0xbd;
constexpr uint64_t EventTimeoutBudgetNs=200000000ULL;
enum class Decision : uint8_t { Wait, Progress, GiveUp };
inline Decision decide(uint32_t before,uint32_t now,uint64_t startNs,uint64_t nowNs,
                       uint64_t budgetNs=EventTimeoutBudgetNs) {
 if(static_cast<int32_t>(now-before)>0)return Decision::Progress;
 if(!startNs || nowNs<startNs)return Decision::Wait;
 if(nowNs-startNs>=budgetNs)return Decision::GiveUp;
 return Decision::Wait;
}
inline bool callerIsEventTimeout(uintptr_t ret,uintptr_t start,uintptr_t end) {
 return start && end>start && ret>=start && ret<end;
}
}
#endif
