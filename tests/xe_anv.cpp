#include <cassert>
#include <cstdio>
#include <cstring>
#include "kern_xe_anv.hpp"

int main() {
	using namespace XeAnv;

	// 1. DeviceInfo sanity
	const DeviceInfo info = makeDefaultTglG4Info(false);
	assert(info.magic == kMagic);
	assert(info.abi_version == kAbiVersion);
	assert(info.vendor_id == 0x8086 && info.device_id == 0x9A78);
	assert(info.eu_total == 48 && info.has_ppgtt_48b == 1);
	assert(info.timestamp_freq_hz == 19200000ULL);
	assert(info.hw_submit_ready == 0);

	// 2. Canonical / alignment helpers
	assert(isPageAligned(0x1000) && !isPageAligned(0x1001));
	assert(alignPageUp(1) == 4096 && alignPageUp(4096) == 4096);
	assert(alignPageUp(UINT64_MAX) == 0);
	assert(isCanonicalRange(0x100000, 0x2000));
	assert(!isCanonicalRange(0x100000, 0));
	assert(!isCanonicalRange(0x100001, 0x1000));
	assert(!isCanonicalRange(1ULL << 47, 0x1000));

	// 3. PTE / PDE encoding
	const uint64_t pde = encodePde(0x200000);
	assert((pde & 3ULL) == 3ULL && (pde & 0x0007FFFFFFF000ULL) == 0x200000);
	const uint64_t pte = encodePte(0x300000, true, 5);
	assert((pte & 3ULL) == 3ULL && (pte & (1ULL << 3)) && (pte & (1ULL << 7)) && !(pte & (1ULL << 4)));

	// 4. BO / VMA validation (bind, overlap, bounds, unbind_all, range map)
	BoSlot bos[2] {};
	bos[0] = { 1, kCacheWB, kGemCpuVisible, 1, 0x4000, 0x1000000 };
	bos[1] = { 2, kCacheWC, kGemScanout,    1, 0x8000, 0x2000000 };
	VmaSlot vmas[2] {};

	VmBindIn b0 { 1, kVmBind, 0x40000000, 0, 0x4000, 0, 0 };
	assert(validateBindRequest(bos, 2, vmas, 2, b0) == kStatusOk);
	vmas[0] = { 1, 0, 1, 0, b0.gpu_va, b0.bo_offset, b0.size };

	// Overlap rejected
	VmBindIn ov { 2, kVmBind, 0x40002000, 0, 0x2000, 0, 0 };
	assert(validateBindRequest(bos, 2, vmas, 2, ov) == kStatusOverlap);

	// Out-of-bounds BO offset rejected
	VmBindIn oob { 1, kVmBind, 0x50000000, 0x2000, 0x4000, 0, 0 };
	assert(validateBindRequest(bos, 2, vmas, 2, oob) == kStatusBadRange);

	// Bad handle rejected
	VmBindIn badh { 99, kVmBind, 0x50000000, 0, 0x1000, 0, 0 };
	assert(validateBindRequest(bos, 2, vmas, 2, badh) == kStatusBadHandle);

	// Non-overlapping bind accepted
	VmBindIn b1 { 2, kVmBind, 0x40004000, 0, 0x8000, 1, 0 };
	assert(validateBindRequest(bos, 2, vmas, 2, b1) == kStatusOk);
	vmas[1] = { 2, 1, 1, 0, b1.gpu_va, b1.bo_offset, b1.size };

	// Range mapped check
	assert(isRangeMapped(vmas, 2, 0x40001000, 0x1000));
	assert(!isRangeMapped(vmas, 2, 0x40003000, 0x2000)); // spans two separate VMAs

	// Unbind all contract
	VmBindIn ubBad { 1, kVmUnbindAll, 0x40000000, 0, 0, 0, 0 };
	assert(validateBindRequest(bos, 2, vmas, 2, ubBad) == kStatusInvalidArg);
	VmBindIn ubOk { 1, kVmUnbindAll, 0, 0, 0, 0, 0 };
	assert(validateBindRequest(bos, 2, vmas, 2, ubOk) == kStatusOk);

	// 5. Batch emitter + terminator validation
	uint32_t ring[16] {};
	const uint32_t n = emitBatchSubmission(ring, 16, 0x40000000ULL, 0x40003F00ULL, 0x123456789ABCDEF0ULL, true);
	assert(n == 11);
	assert(ring[0] == kMiBatchBufStart && ring[1] == 0x40000000U && ring[2] == 0);
	assert(ring[3] == kPipeControlHdr && (ring[4] & kPcPostSyncImm));
	assert(ring[5] == 0x40003F00U && ring[6] == 0);
	assert(ring[7] == 0x9ABCDEF0U && ring[8] == 0x12345678U);
	assert(ring[9] == kMiUserInterrupt && ring[10] == kMiNoop);
	assert(emitBatchSubmission(ring, 4, 0x40000000ULL, 0, 0, false) == 0);
	assert(emitBatchSubmission(ring, 16, 0x40000001ULL, 0, 0, false) == 0);

	uint32_t bb[] = { kMiNoop, kMiNoop, kMiBatchBufferEnd };
	assert(validateBatchTerminator(bb, 3));
	assert(!validateBatchTerminator(bb, 2));

	std::printf("xe_anv: ALL TESTS PASS\n");
	return 0;
}
