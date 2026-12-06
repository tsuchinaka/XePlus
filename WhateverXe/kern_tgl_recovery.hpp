// Exact TGL donor layout, with single-pass reset and bounded BCS completion.
// The caller must qualify the binary and select host scheduler 5 first.
#ifndef kern_tgl_recovery_hpp
#define kern_tgl_recovery_hpp
#include <stdint.h>

namespace TGLRecovery {
template<typename T> inline T &field(void *p, unsigned offset) {
	return *reinterpret_cast<T *>(static_cast<uint8_t *>(p)+offset);
}

using SubmitStamp=void (*)(void *);
using WaitStamp=bool (*)(void *,uint32_t *,uint32_t,uint32_t);
struct StampOps { SubmitStamp submit; WaitStamp wait; };
enum class StampStatus : uint8_t { NotRun, Complete, TimedOut };

// Donor 0x4ca5b: after resetOK, engine 0 takes the stamp path with no
// status read. The retry jmp at 0x4cab8 is not copied.
constexpr bool rcsLostStamp(bool resetOK,uint8_t engine,bool affected) {
	return resetOK && engine==0 && affected;
}

struct Result {
	uintptr_t ring, context, affected;
	uint32_t index, failuresBefore, failuresAfter;
	bool resetOK;
	uint8_t engine;
	StampStatus stamp;
	uint32_t targetStamp, observedStamp;
};

struct RcsBackup {
	uint32_t hwsPga {};
	uint32_t miMode {};
	uint32_t imr {};
	uint32_t instpm {};
	uint32_t gfxMode {};
	bool valid {};
};

// CCS (engine 1) and RCS (engine 0) share GEN11_GRDOM_RENDER (GDRST bit 1),
// yet native _ccsResetRegisters only restores four CCS registers. Save key
// RCS control registers before a CCS render-domain reset and restore them
// under forcewake if GDRST wiped RCS HWS_PGA (0x2080) to zero.
template<class IO> inline RcsBackup saveRcsBeforeSharedReset(IO &io, uint8_t engine, uint32_t domain) {
	RcsBackup saved {};
	if (engine!=1 || !(domain&0x2U)) return saved;
	const auto hwsPga=io.read(0x2080U);
	if (hwsPga==0 || hwsPga==0xffffffffU) return saved;
	saved.hwsPga=hwsPga;
	saved.miMode=io.read(0x209cU);
	saved.imr=io.read(0x20a0U);
	saved.instpm=io.read(0x20a8U);
	saved.gfxMode=io.read(0x229cU);
	saved.valid=true;
	return saved;
}

template<class IO> inline bool restoreRcsAfterSharedReset(IO &io, const RcsBackup &saved) {
	if (!saved.valid) return false;
	if (io.read(0x2080U)!=0) return false;
	io.write(0x2080U,saved.hwsPga);
	io.write(0x20a0U,saved.imr);
	io.write(0x209cU,(saved.miMode&0xffffU)|0xffff0000U);
	io.write(0x20a8U,(saved.instpm&0xffffU)|0xffff0000U);
	io.write(0x229cU,(saved.gfxMode&0xffffU)|0xffff0000U);
	return true;
}

// Donor 0x4ca56: RCS (engine 0) is the stamp path. Its retry jmp is not
// copied. Blit keeps the same one-shot stamp. A timeout accounts a failure
// and returns; never retry under IOAccel's recovery locks. No second resume.
inline Result resetAndResume(void *channel,const StampOps &stamp) {
	void *ring=field<void *>(channel,0x130);
	void *context=field<void *>(ring,0x20);
	void *affected=field<void *>(context,0xB8); // ICL uses B0, NOT compatible.
	Result result {reinterpret_cast<uintptr_t>(ring),reinterpret_cast<uintptr_t>(context),
		reinterpret_cast<uintptr_t>(affected),affected ? field<uint32_t>(affected,0x20) : 0,
		affected ? field<uint32_t>(affected,0x17C) : 0,0,false,0,StampStatus::NotRun,0,0};
	using Reset=bool (*)(void *,void *);
	result.resetOK=field<Reset>(field<void *>(ring,0),0x168)(ring,context);
	result.engine=field<uint8_t>(ring,0x40); // Donor's Blit ring type is 2.
	if (affected) {
		if (!result.resetOK) ++field<uint32_t>(affected,0x17C);
		result.failuresAfter=field<uint32_t>(affected,0x17C);
	}
	// Reload after reset, as the native ICL caller does.
	void *owner=field<void *>(channel,0x18);
	void *scheduler=field<void *>(owner,0x1250); // ICL uses1280.
	using Resume=void (*)(void *);
	field<Resume>(field<void *>(scheduler,0),0x180)(scheduler);
	// One stamp and one wait. No post-reset status read, no retry, no second resume.
	if ((result.resetOK && result.engine==2 && affected) || rcsLostStamp(result.resetOK,result.engine,affected)) {
		// Native resume can change owner state; reload exactly as the TGL caller.
		owner=field<void *>(channel,0x18);
		void *events=field<void *>(owner,0x380);
		using IncrementStamp=void (*)(void *,int);
		field<IncrementStamp>(field<void *>(events,0),0x1D8)(events,field<int>(affected,0x20));
		stamp.submit(affected);
		result.targetStamp=field<uint32_t>(affected,0x178);
		// Donor sleepForStamp returns true for timeout, false if stamp reached.
		const bool timedOut=stamp.wait(ring,&result.observedStamp,result.targetStamp,1000000);
		result.stamp=timedOut ? StampStatus::TimedOut : StampStatus::Complete;
		if (timedOut) ++field<uint32_t>(affected,0x17C);
		result.failuresAfter=field<uint32_t>(affected,0x17C);
	}
	return result;
}
}
#endif
