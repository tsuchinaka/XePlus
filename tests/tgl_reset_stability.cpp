#include "kern_tgl_reset_poll.hpp"
#include "kern_tgl_recovery.hpp"
#include <cassert>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace {
struct MockIO {
	std::unordered_map<uint32_t, uint32_t> regs;
	std::vector<std::pair<uint32_t, uint32_t>> writes;
	uint32_t read(uint32_t reg) {
		auto it=regs.find(reg);
		return it==regs.end() ? 0U : it->second;
	}
	void write(uint32_t reg, uint32_t val) {
		writes.push_back({reg,val});
		regs[reg]=val;
	}
};
}

int main() {
	// 1. Render domain reset clears stuck RCS/POCS/CCS RESET_CTL only when bit 0 is set.
	{
		MockIO io;
		io.regs[0x20d0U]=0x3U;     // RCS stuck REQUEST_RESET | READY_TO_RESET
		io.regs[0x180d0U]=0x1U;    // POCS stuck REQUEST_RESET
		io.regs[0x1a0d0U]=0xffffffffU; // Fused-off / unmapped must not be written
		io.regs[0x220d0U]=0x3U;    // BCS unrelated to Render domain
		const unsigned cleared=TGLResetPoll::clearResetCtl(io,0x2U);
		assert(cleared==2);
		assert(io.writes.size()==2);
		assert(io.writes[0].first==0x20d0U && io.writes[0].second==0x00010000U);
		assert(io.writes[1].first==0x180d0U && io.writes[1].second==0x00010000U);
		assert(io.regs[0x220d0U]==0x3U);
	}

	// 2. Clean registers (bit 0 == 0) incur zero MMIO writes.
	{
		MockIO io;
		io.regs[0x20d0U]=0x0U;
		io.regs[0x180d0U]=0x2U;
		io.regs[0x1a0d0U]=0x0U;
		assert(TGLResetPoll::clearResetCtl(io,0x2U)==0);
		assert(io.writes.empty());
	}

	// 3. Domain-specific resets (BLT, VCS0, VCS2, VECS0) and Full reset (0x1).
	{
		MockIO io;
		io.regs[0x220d0U]=0x3U;
		io.regs[0x1c00d0U]=0x1U;
		io.regs[0x1d00d0U]=0x3U;
		io.regs[0x1c80d0U]=0x1U;
		assert(TGLResetPoll::clearResetCtl(io,0x4U)==1);
		assert(io.writes.back().first==0x220d0U && io.writes.back().second==0x00010000U);
		assert(TGLResetPoll::clearResetCtl(io,0x20U)==1);
		assert(io.writes.back().first==0x1c00d0U);
		assert(TGLResetPoll::clearResetCtl(io,0x80U)==1);
		assert(io.writes.back().first==0x1d00d0U);
		assert(TGLResetPoll::clearResetCtl(io,0x2000U)==1);
		assert(io.writes.back().first==0x1c80d0U);

		MockIO fullIo;
		fullIo.regs[0x20d0U]=0x1U;
		fullIo.regs[0x1a0d0U]=0x3U;
		fullIo.regs[0x220d0U]=0x1U;
		fullIo.regs[0x1c80d0U]=0x3U;
		assert(TGLResetPoll::clearResetCtl(fullIo,0x1U)==4);
	}

	// 4. Shared Render-domain CCS reset saves and restores wiped RCS registers.
	{
		MockIO io;
		io.regs[0x2080U]=0x40004000U;
		io.regs[0x209cU]=0x00000200U;
		io.regs[0x20a0U]=0xfffffefeU;
		io.regs[0x20a8U]=0x00000010U;
		io.regs[0x229cU]=0x00000008U;
		const auto saved=TGLRecovery::saveRcsBeforeSharedReset(io,1,0x2U);
		assert(saved.valid);
		// Simulate GDRST=0x2 wiping RCS registers to zero.
		io.regs[0x2080U]=0;
		io.regs[0x209cU]=0;
		io.regs[0x20a0U]=0;
		io.regs[0x20a8U]=0;
		io.regs[0x229cU]=0;
		assert(TGLRecovery::restoreRcsAfterSharedReset(io,saved));
		assert(io.regs[0x2080U]==0x40004000U);
		assert(io.regs[0x20a0U]==0xfffffefeU);
		assert(io.regs[0x209cU]==0xffff0200U);
		assert(io.regs[0x20a8U]==0xffff0010U);
		assert(io.regs[0x229cU]==0xffff0008U);
	}

	// 5. Does not restore when RCS HWS_PGA was not wiped, or for non-CCS / invalid reads.
	{
		MockIO io;
		io.regs[0x2080U]=0x40004000U;
		assert(!TGLRecovery::saveRcsBeforeSharedReset(io,0,0x2U).valid);
		assert(!TGLRecovery::saveRcsBeforeSharedReset(io,1,0x4U).valid);
		const auto saved=TGLRecovery::saveRcsBeforeSharedReset(io,1,0x2U);
		assert(saved.valid);
		assert(!TGLRecovery::restoreRcsAfterSharedReset(io,saved));
		assert(io.writes.empty());

		MockIO invalidIo;
		invalidIo.regs[0x2080U]=0;
		assert(!TGLRecovery::saveRcsBeforeSharedReset(invalidIo,1,0x2U).valid);
		invalidIo.regs[0x2080U]=0xffffffffU;
		assert(!TGLRecovery::saveRcsBeforeSharedReset(invalidIo,1,0x2U).valid);
	}
	return 0;
}
