// TGL PRM Vol14 UP3/UP4 p43: disable colored GSYNC for the B0
// multicontext-preemption hang. Vol2c p1146: SCRATCH_LNCF2[2], not CSFE[2].
#ifndef kern_tgl_gsync_hpp
#define kern_tgl_gsync_hpp
#include <stdint.h>
namespace TGLGSYNC {
constexpr uint32_t Register=0xB0A0, Disable=4, Reserved=0xFF800001;
enum Status : uint32_t { Rejected, AlreadyDisabled, Applied, InvalidRegister, ReadbackMismatch, WriteInhibited };
struct Result { Status status=Rejected; uint32_t before=UINT32_MAX,after=UINT32_MAX; bool wrote=false; };
// Permit one-shot initialization on the first quiesced RCS submission at boot
// and after any wake or GT reset that increments the RCS CSB reset generation.
// Never flex SCRATCH_LNCF2[2] during ordinary live submissions.
inline bool needsInitialize(bool ready,uint32_t submitOrdinal,bool starting,
                            uint64_t resetGeneration,uint64_t appliedGeneration) {
 return ready && ((submitOrdinal==0 && starting) || resetGeneration!=appliedGeneration);
}
// RC6 can clear bit 2 without a CSB reset. Two milliseconds is long enough
// that a busy burst does not read MMIO on every submit, and short enough
// that the first submit after idle re-checks before its exec list goes out.
constexpr uint64_t RetentionGapNs=2000000;
inline bool needsRetentionSample(uint64_t nowNs,uint64_t lastConfirmNs,uint64_t gapNs) {
 if(!lastConfirmNs || nowNs<lastConfirmNs)return true;
 return nowNs-lastConfirmNs>=gapNs;
}
template<class Read,class Write>
Result apply(bool admitted,bool awake,bool initialize,Read read,Write write) {
 Result r;
 if(!admitted || !awake)return r;
 r.before=read(Register);r.after=r.before;
 if(r.before&Reserved) {r.status=InvalidRegister;return r;}
 if(r.before&Disable) {r.status=AlreadyDisabled;return r;}
 if(!initialize) {r.status=WriteInhibited;return r;}
 const auto value=r.before|Disable;
 write(Register,value);r.wrote=true;r.after=read(Register);
 r.status=r.after==value ? Applied:ReadbackMismatch;
 return r;
}
}
#endif
