// Native userspace Vulkan (Mesa ANV) kernel ABI and pure-logic primitives for
// Tiger Lake (8086:9A78). Gated behind -wex-anv (default OFF).
#ifndef kern_xe_anv_hpp
#define kern_xe_anv_hpp

#include <stdint.h>
#include <stddef.h>

namespace XeAnv {

static constexpr uint32_t kMagic = 0x5845414EU; // 'XEAN'
static constexpr uint32_t kAbiVersion = 1;
static constexpr uint32_t kPageSize = 4096;
static constexpr uint64_t kPageMask = ~(uint64_t(kPageSize) - 1ULL);
static constexpr uint64_t kMaxCanonical48 = (1ULL << 47) - 1ULL;
static constexpr uint32_t kMaxBos = 4096;
static constexpr uint32_t kMaxVmas = 4096;

enum Method : uint32_t {
	kMethodDeviceInfo = 0,
	kMethodGemCreate  = 1,
	kMethodGemClose   = 2,
	kMethodGemMmap    = 3,
	kMethodVmBind     = 4,
	kMethodExecBuf    = 5,
	kMethodCount      = 6,
};

enum Caching : uint32_t {
	kCacheWB = 0,
	kCacheWC = 1,
	kCacheUC = 2,
};

enum GemFlags : uint32_t {
	kGemScanout    = 1u << 0,
	kGemCpuVisible = 1u << 1,
	kGemExternal   = 1u << 2,
};

enum VmBindOp : uint32_t {
	kVmBind      = 0,
	kVmUnbind    = 1,
	kVmUnbindAll = 2,
};

enum Engine : uint32_t {
	kEngineRCS = 0,
	kEngineBCS = 1,
	kEngineVCS = 2,
};

enum ExecFlags : uint32_t {
	kExecSync      = 1u << 0,
	kExecNoSubmit  = 1u << 1, // Validate + encode ring packet without HW kick
};

enum Status : uint32_t {
	kStatusOk         = 0,
	kStatusInvalidArg = 1,
	kStatusOutOfMem   = 2,
	kStatusBadHandle  = 3,
	kStatusBadRange   = 4,
	kStatusOverlap    = 5,
	kStatusNotReady   = 6,
	kStatusTimeout    = 7,
};

// Gen12 MI / PIPE_CONTROL opcodes
static constexpr uint32_t kMiNoop            = 0x00000000U;
static constexpr uint32_t kMiUserInterrupt   = 0x02000000U;
static constexpr uint32_t kMiBatchBufferEnd  = 0x05000000U;
static constexpr uint32_t kMiBatchBufStart   = 0x18800101U; // 2nd-level, PPGTT, 3 dwords
static constexpr uint32_t kPipeControlHdr    = 0x7A000004U; // 6 dwords (4+2)
static constexpr uint32_t kPcDepthStall      = 1u << 13;
static constexpr uint32_t kPcPostSyncImm     = 1u << 14;
static constexpr uint32_t kPcCsStall         = 1u << 20;
static constexpr uint32_t kPcDcFlush         = 1u << 5;
static constexpr uint32_t kPcRtFlush         = 1u << 12;
static constexpr uint32_t kPcHdcFlush        = 1u << 9;
static constexpr uint32_t kPcCmdCacheInv     = 1u << 29;

struct DeviceInfo {
	uint32_t magic;
	uint32_t abi_version;
	uint32_t vendor_id;
	uint32_t device_id;
	uint32_t revision;
	uint32_t gt_type;
	uint32_t eu_total;
	uint32_t subslice_mask;
	uint32_t slice_mask;
	uint32_t exec_engines;     // bit0=RCS, bit1=BCS, bit2=VCS
	uint32_t has_llc;
	uint32_t has_ppgtt_48b;
	uint64_t timestamp_freq_hz;
	uint64_t ppgtt_size;
	uint64_t stolen_size;
	uint32_t max_ctx;
	uint32_t hw_submit_ready;  // 1 when live Accelerator stamp channel is bound
};

struct GemCreateIn {
	uint64_t size;
	uint32_t caching;
	uint32_t flags;
};

struct GemCreateOut {
	uint32_t handle;
	uint32_t status;
	uint64_t actual_size;
};

struct GemCloseIn {
	uint32_t handle;
	uint32_t pad;
};

struct GemMmapIn {
	uint32_t handle;
	uint32_t pad;
	uint64_t offset;
	uint64_t size;
};

struct GemMmapOut {
	uint64_t user_va;
	uint32_t status;
	uint32_t pad;
};

struct VmBindIn {
	uint32_t handle;
	uint32_t op;
	uint64_t gpu_va;
	uint64_t bo_offset;
	uint64_t size;
	uint32_t pat_index;
	uint32_t pad;
};

struct VmBindOut {
	uint32_t status;
	uint32_t pad;
};

struct ExecBufIn {
	uint32_t ctx_id;
	uint32_t engine;
	uint64_t batch_gpu_va;
	uint32_t batch_len;
	uint32_t flags;
	uint64_t wait_fence;
	uint64_t signal_fence;
	uint64_t fence_gpu_va;
	uint32_t timeout_us;
	uint32_t pad;
};

struct ExecBufOut {
	uint64_t retired_fence;
	uint32_t status;
	uint32_t dwords_emitted;
};

struct Stats {
	uint64_t gem_creates;
	uint64_t gem_closes;
	uint64_t gem_mmaps;
	uint64_t vm_binds;
	uint64_t vm_unbinds;
	uint64_t execbufs;
	uint64_t exec_errors;
};

static inline bool isPageAligned(uint64_t v) {
	return (v & (uint64_t(kPageSize) - 1ULL)) == 0;
}

static inline uint64_t alignPageUp(uint64_t v) {
	if (v > UINT64_MAX - (kPageSize - 1ULL))
		return 0;
	return (v + (kPageSize - 1ULL)) & kPageMask;
}

static inline bool isCanonicalRange(uint64_t addr, uint64_t size) {
	if (!size || !isPageAligned(addr) || !isPageAligned(size))
		return false;
	if (addr > kMaxCanonical48)
		return false;
	if (size > (kMaxCanonical48 + 1ULL) - addr)
		return false;
	return true;
}

// Gen12 4-level PPGTT PTE encoding (matching Linux gen8_pte_encode + TGL PAT).
static inline uint64_t encodePte(uint64_t physAddr, bool writable, uint32_t patIndex) {
	uint64_t pte = (physAddr & 0x0007FFFFFFF000ULL) | 1ULL; // PRESENT
	if (writable)
		pte |= (1ULL << 1); // RW
	// PAT bits: bit3 (PWT), bit4 (PCD), bit7 (PAT)
	if (patIndex & 1u) pte |= (1ULL << 3);
	if (patIndex & 2u) pte |= (1ULL << 4);
	if (patIndex & 4u) pte |= (1ULL << 7);
	return pte;
}

static inline uint64_t encodePde(uint64_t childPhysAddr) {
	return (childPhysAddr & 0x0007FFFFFFF000ULL) | 3ULL; // PRESENT | RW
}

// Pure-logic ring command emitter for submitting a PPGTT 2nd-level batch buffer
// followed by a QWORD fence writeback PIPE_CONTROL.
// Returns number of dwords written, or 0 on invalid arguments.
static inline uint32_t emitBatchSubmission(uint32_t *out, uint32_t capDwords,
                                           uint64_t batchGpuVa,
                                           uint64_t fenceGpuVa,
                                           uint64_t fenceValue,
                                           bool emitInterrupt) {
	const uint32_t need = emitInterrupt ? 12u : 10u;
	if (!out || capDwords < need)
		return 0;
	if (!batchGpuVa || (batchGpuVa & 7ULL) != 0 || batchGpuVa > kMaxCanonical48)
		return 0;
	if (fenceGpuVa && ((fenceGpuVa & 7ULL) != 0 || fenceGpuVa > kMaxCanonical48))
		return 0;

	uint32_t n = 0;
	// MI_BATCH_BUFFER_START (PPGTT 2nd-level)
	out[n++] = kMiBatchBufStart;
	out[n++] = static_cast<uint32_t>(batchGpuVa & 0xFFFFFFFFULL);
	out[n++] = static_cast<uint32_t>(batchGpuVa >> 32);

	// PIPE_CONTROL: full compute/render flush + optional QWORD immediate write
	const uint32_t dw1 = kPcCsStall | kPcDcFlush | kPcRtFlush | kPcHdcFlush |
	                     kPcDepthStall | (fenceGpuVa ? kPcPostSyncImm : 0u);
	out[n++] = kPipeControlHdr;
	out[n++] = dw1;
	out[n++] = static_cast<uint32_t>(fenceGpuVa & 0xFFFFFFFFULL);
	out[n++] = static_cast<uint32_t>(fenceGpuVa >> 32);
	out[n++] = static_cast<uint32_t>(fenceValue & 0xFFFFFFFFULL);
	out[n++] = static_cast<uint32_t>(fenceValue >> 32);

	if (emitInterrupt) {
		out[n++] = kMiUserInterrupt;
		out[n++] = kMiNoop;
	} else {
		out[n++] = kMiNoop;
	}
	return n;
}

// Validate a batch buffer contains a properly aligned MI_BATCH_BUFFER_END
// before end-of-buffer.
static inline bool validateBatchTerminator(const uint32_t *words, uint32_t dwordCount) {
	if (!words || dwordCount == 0)
		return false;
	for (uint32_t i = 0; i < dwordCount; ++i) {
		if (words[i] == kMiBatchBufferEnd)
			return true;
	}
	return false;
}

// Pure-logic per-client BO & VMA range validator (zero heap allocations).
struct BoSlot {
	uint32_t handle;
	uint32_t caching;
	uint32_t flags;
	uint32_t active;
	uint64_t size;
	uint64_t phys_base;
};

struct VmaSlot {
	uint32_t handle;
	uint32_t pat_index;
	uint32_t active;
	uint32_t pad;
	uint64_t gpu_va;
	uint64_t bo_offset;
	uint64_t size;
};

static inline bool rangesOverlap(uint64_t a, uint64_t asz, uint64_t b, uint64_t bsz) {
	return a < (b + bsz) && b < (a + asz);
}

static inline Status validateBindRequest(const BoSlot *bos, uint32_t boCount,
                                         const VmaSlot *vmas, uint32_t vmaCount,
                                         const VmBindIn &in) {
	if (in.op == kVmUnbindAll) {
		if (in.gpu_va != 0 || in.size != 0)
			return kStatusInvalidArg;
		for (uint32_t i = 0; i < boCount; ++i)
			if (bos[i].active && bos[i].handle == in.handle)
				return kStatusOk;
		return kStatusBadHandle;
	}
	if (!isCanonicalRange(in.gpu_va, in.size))
		return kStatusBadRange;
	if (in.op == kVmUnbind)
		return kStatusOk;
	if (in.op != kVmBind)
		return kStatusInvalidArg;

	// Verify handle & BO offset/size bounds
	const BoSlot *bo = nullptr;
	for (uint32_t i = 0; i < boCount; ++i) {
		if (bos[i].active && bos[i].handle == in.handle) {
			bo = &bos[i];
			break;
		}
	}
	if (!bo)
		return kStatusBadHandle;
	if (!isPageAligned(in.bo_offset) || in.bo_offset > bo->size || in.size > bo->size - in.bo_offset)
		return kStatusBadRange;

	// Reject overlapping active VMAs
	for (uint32_t i = 0; i < vmaCount; ++i) {
		if (!vmas[i].active)
			continue;
		if (rangesOverlap(in.gpu_va, in.size, vmas[i].gpu_va, vmas[i].size))
			return kStatusOverlap;
	}
	return kStatusOk;
}

static inline bool isRangeMapped(const VmaSlot *vmas, uint32_t vmaCount,
                                 uint64_t addr, uint64_t size) {
	if (!size || addr > kMaxCanonical48 || size > (kMaxCanonical48 + 1ULL) - addr)
		return false;
	for (uint32_t i = 0; i < vmaCount; ++i) {
		if (!vmas[i].active)
			continue;
		if (addr >= vmas[i].gpu_va && (addr + size) <= (vmas[i].gpu_va + vmas[i].size))
			return true;
	}
	return false;
}

// Default Tiger Lake UHD Graphics G4 (8086:9A78) capability profile.
static inline DeviceInfo makeDefaultTglG4Info(bool hwSubmitReady) {
	DeviceInfo info {};
	info.magic = kMagic;
	info.abi_version = kAbiVersion;
	info.vendor_id = 0x8086;
	info.device_id = 0x9A78;
	info.revision = 0x01;
	info.gt_type = 1; // GT1/GT2 LP (48 EU)
	info.eu_total = 48;
	info.subslice_mask = 0x3F;
	info.slice_mask = 0x1;
	info.exec_engines = (1u << kEngineRCS) | (1u << kEngineBCS) | (1u << kEngineVCS);
	info.has_llc = 1;
	info.has_ppgtt_48b = 1;
	info.timestamp_freq_hz = 19200000ULL; // 19.2 MHz TGL crystal
	info.ppgtt_size = 1ULL << 48;
	info.stolen_size = 64ULL * 1024ULL * 1024ULL;
	info.max_ctx = 64;
	info.hw_submit_ready = hwSubmitReady ? 1u : 0u;
	return info;
}

} // namespace XeAnv

#ifdef KERNEL
class IOService;
void xeAnvOnAcceleratorReady(IOService *owner);
#endif

#endif // kern_xe_anv_hpp
