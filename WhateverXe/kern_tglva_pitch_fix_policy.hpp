// Opt-in (-wex-tglva-pitch-fix) sideband SurfacePitch sanitizer for
// IGAccelVideoContext::patch_codechal_command_buffer.
//
// Root cause in AppleIntelTGLGraphicsVADriver (MhwStateHeapG12::SetSurfaceState):
// The MEDIA_SURFACE_STATE builder writes (dwPitch - 1) << 3 into DW2[20:3] before
// checking osInterface->bUsesPatchList, and forgets to clear DW2[20:3] before
// emitting a PatchList entry (patchOp=1 SurfacePitch, left-shift by 3). Because
// AppleIntelTGLGraphics::IGAccelVideoContext::patch_codechal_command_buffer adds
// ((real_pitch - 1) << 3) onto entry[2] (base_dw), every MBENC/HME MEDIA_SURFACE_STATE
// receives ~2x pitch, corrupting motion estimation and mode decisions.
// Clearing bits [20:3] (mask 0x001FFFF8, matching the driver's own 0xFFE00007 mask)
// on matching left-shift-3 SurfacePitch entries restores exact pitch while leaving
// already-zeroed MFX_SURFACE_STATE decode/PAK entries and fixed VA builds untouched.
#ifndef kern_tglva_pitch_fix_policy_hpp
#define kern_tglva_pitch_fix_policy_hpp

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace TGLVAPitchFixPolicy {

constexpr const char *BootArg = "-wex-tglva-pitch-fix";
constexpr const char *PatchSymbol =
	"__ZN19IGAccelVideoContext29patch_codechal_command_bufferER24IOAccelCommandStreamInfoPj";

// Verified offsets within IGAccelVideoContext::patch_codechal_command_buffer (Tahoe Graphics 0.4.6):
//   +0x000: function prologue + movq %rdx, %r15 (token)
//   +0x026: leaq 0x4(%rdx), %rbx; movq 0x628(%rdi), %rax; cmpq %rax, %rbx
//   +0x058: leaq 0x18(%r15), %rcx; cmpq %rax, %rcx
//   +0x2A5: movl -0x20(%r12), %ecx; addl %eax, %ecx
//   +0x2F9: movl -0x14(%r12), %eax; addq $0x14, %r12
constexpr size_t SidebandEndOffset = 0x628;
constexpr size_t EntryDwords = 5;
constexpr size_t EntryBytes = EntryDwords * sizeof(uint32_t); // 0x14
constexpr size_t FirstEntryEndOffset = sizeof(uint32_t) + EntryBytes; // 0x18
constexpr size_t MaxEntries = 4096;

constexpr uint32_t PitchFieldMask = 0x001FFFF8U; // DW2[20:3] 18-bit SurfacePitch
constexpr uint32_t PitchClearMask = ~PitchFieldMask; // 0xFFE00007U

constexpr size_t OffsetSidebandEndCheck = 0x026;
constexpr size_t OffsetFirstEntryCheck = 0x058;
constexpr size_t OffsetBaseDwAdd = 0x2A5;
constexpr size_t OffsetEntryStride = 0x2F9;

constexpr uint8_t PrologueBytes[20] {
	0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
	0x41, 0x54, 0x53, 0x48, 0x83, 0xEC, 0x58, 0x49, 0x89, 0xD7,
};
constexpr uint8_t SidebandEndCheckBytes[14] {
	0x48, 0x8D, 0x5A, 0x04, 0x48, 0x8B, 0x87, 0x28, 0x06, 0x00, 0x00, 0x48, 0x39, 0xC3,
};
constexpr uint8_t FirstEntryCheckBytes[7] {
	0x49, 0x8D, 0x4F, 0x18, 0x48, 0x39, 0xC1,
};
constexpr uint8_t BaseDwAddBytes[7] {
	0x41, 0x8B, 0x4C, 0x24, 0xE0, 0x01, 0xC1,
};
constexpr uint8_t EntryStrideBytes[9] {
	0x41, 0x8B, 0x44, 0x24, 0xEC, 0x49, 0x83, 0xC4, 0x14,
};
constexpr size_t MinFunctionSpan = OffsetEntryStride + sizeof(EntryStrideBytes);

inline bool matchesPatchFunction(const uint8_t *image, size_t imageSize, size_t symOffset) {
	if (!image || symOffset > imageSize || (imageSize - symOffset) < MinFunctionSpan)
		return false;
	const uint8_t *fn = image + symOffset;
	return memcmp(fn, PrologueBytes, sizeof(PrologueBytes)) == 0 &&
	       memcmp(fn + OffsetSidebandEndCheck, SidebandEndCheckBytes, sizeof(SidebandEndCheckBytes)) == 0 &&
	       memcmp(fn + OffsetFirstEntryCheck, FirstEntryCheckBytes, sizeof(FirstEntryCheckBytes)) == 0 &&
	       memcmp(fn + OffsetBaseDwAdd, BaseDwAddBytes, sizeof(BaseDwAddBytes)) == 0 &&
	       memcmp(fn + OffsetEntryStride, EntryStrideBytes, sizeof(EntryStrideBytes)) == 0;
}

// CodecHAL sideband patch entry header (entry[0]):
//   bit  0     : valid (1 = active entry, 0 = list terminator)
//   bits 3..1  : patchOp (1 = SurfacePitch: value = resource_pitch - 1)
//   bits 29..25: shift count (3 for MEDIA_SURFACE_STATE.DW2 / MFX_SURFACE_STATE.DW3)
//   bit  30    : shift direction (0 = left shift, 1 = right shift)
inline bool isLeftShift3SurfacePitchEntry(uint32_t header) {
	return (header & 1U) != 0U &&
	       ((header >> 1U) & 0x7U) == 1U &&
	       ((header >> 25U) & 0x1FU) == 3U &&
	       ((header >> 30U) & 0x1U) == 0U;
}

inline uint32_t sanitizeSidebandPatchList(uint32_t *token, uintptr_t sidebandEnd) {
	if (!token) return 0U;
	const uintptr_t tokenAddr = reinterpret_cast<uintptr_t>(token);
	if (sidebandEnd < tokenAddr || (sidebandEnd - tokenAddr) < FirstEntryEndOffset)
		return 0U;

	uint32_t *entry = token + 1;
	uint32_t fixed = 0U;
	for (size_t i = 0; i < MaxEntries; ++i) {
		const uintptr_t entryAddr = reinterpret_cast<uintptr_t>(entry);
		if (entryAddr > sidebandEnd || (sidebandEnd - entryAddr) < EntryBytes)
			break;
		const uint32_t header = entry[0];
		if ((header & 1U) == 0U)
			break;
		if (isLeftShift3SurfacePitchEntry(header)) {
			const uint32_t baseDw = entry[2];
			if ((baseDw & PitchFieldMask) != 0U) {
				entry[2] = baseDw & PitchClearMask;
				++fixed;
			}
		}
		entry += EntryDwords;
	}
	return fixed;
}

} // namespace TGLVAPitchFixPolicy

#endif // kern_tglva_pitch_fix_policy_hpp
