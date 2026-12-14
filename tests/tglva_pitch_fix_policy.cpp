#include "../WhateverXe/kern_tglva_pitch_fix_policy.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

static void testFunctionSignatureMatching() {
	using namespace TGLVAPitchFixPolicy;

	const size_t symOff = 0x1000;
	std::vector<uint8_t> img(symOff + MinFunctionSpan + 0x20, 0xCC);
	memcpy(img.data() + symOff, PrologueBytes, sizeof(PrologueBytes));
	memcpy(img.data() + symOff + OffsetSidebandEndCheck, SidebandEndCheckBytes, sizeof(SidebandEndCheckBytes));
	memcpy(img.data() + symOff + OffsetFirstEntryCheck, FirstEntryCheckBytes, sizeof(FirstEntryCheckBytes));
	memcpy(img.data() + symOff + OffsetBaseDwAdd, BaseDwAddBytes, sizeof(BaseDwAddBytes));
	memcpy(img.data() + symOff + OffsetEntryStride, EntryStrideBytes, sizeof(EntryStrideBytes));

	assert(matchesPatchFunction(img.data(), img.size(), symOff));
	assert(!matchesPatchFunction(nullptr, img.size(), symOff));
	assert(!matchesPatchFunction(img.data(), symOff + MinFunctionSpan - 1, symOff));
	assert(!matchesPatchFunction(img.data(), img.size(), symOff + 1));

	// Mutating each guarded region must reject
	const size_t mutationOffsets[] {
		0,
		OffsetSidebandEndCheck + 7, // 0x628 offset byte
		OffsetFirstEntryCheck + 3,  // 0x18 immediate
		OffsetBaseDwAdd + 5,        // addl %eax, %ecx
		OffsetEntryStride + 8,      // 0x14 stride immediate
	};
	for (size_t off : mutationOffsets) {
		auto bad = img;
		bad[symOff + off] ^= 0x01;
		assert(!matchesPatchFunction(bad.data(), bad.size(), symOff));
	}
}

static void testEntryClassification() {
	using namespace TGLVAPitchFixPolicy;

	// Real captured MEDIA_SURFACE_STATE (MBENC + HME) and MFX_SURFACE_STATE pitch entries
	assert(isLeftShift3SurfacePitchEntry(0x86002443U));
	assert(isLeftShift3SurfacePitchEntry(0x86004643U));
	assert(isLeftShift3SurfacePitchEntry(0x86000E43U));
	assert(isLeftShift3SurfacePitchEntry(0x860002D3U));
	// Bit 31 clear (0x06002443) still matches patchOp=1, shift=3, left
	assert(isLeftShift3SurfacePitchEntry(0x06002443U));

	// Invalid / terminator entry (bit 0 == 0)
	assert(!isLeftShift3SurfacePitchEntry(0x86002442U));
	// Different patchOp (0 = address, 2 = chroma Y offset, 6 = V offset)
	assert(!isLeftShift3SurfacePitchEntry(0x800024C1U));
	assert(!isLeftShift3SurfacePitchEntry(0x86002445U));
	assert(!isLeftShift3SurfacePitchEntry(0x8600244DU));
	// Different shift (0 = RENDER_SURFACE_STATE, 4 = other)
	assert(!isLeftShift3SurfacePitchEntry(0x80002443U));
	assert(!isLeftShift3SurfacePitchEntry(0x88002443U));
	// Right shift (bit 30 == 1)
	assert(!isLeftShift3SurfacePitchEntry(0xC6002443U));
}

static void testSanitizeRealCapturedEntries() {
	using namespace TGLVAPitchFixPolicy;

	// Block layout: token[0] header + 6 entries (5 dwords each) + 1 terminator entry
	std::vector<uint32_t> buf(1 + 7 * EntryDwords, 0U);
	buf[0] = 0x000001B1U; // separate SSH BO (bit 0 = 1)

	auto setEntry = [&](size_t idx, uint32_t h, uint32_t bo, uint32_t dw, uint32_t e3 = 0, uint32_t e4 = 0) {
		size_t base = 1 + idx * EntryDwords;
		buf[base + 0] = h;
		buf[base + 1] = bo;
		buf[base + 2] = dw;
		buf[base + 3] = e3;
		buf[base + 4] = e4;
	};

	// 0: Normal BO address relocation (patchOp=0) -> untouched
	setEntry(0, 0x80000C63U, 0x00F000EFU, 0x12345678U);
	// 1: 1080p MBENC MEDIA_SURFACE_STATE with duplicated pitch (1919 << 3 = 0x3BF8) -> cleared to 0x24000003
	setEntry(1, 0x86002443U, 0x00F000EFU, 0x24003BFBU);
	// 2: HME MEDIA_SURFACE_STATE with bit 20 set (0x24100003) -> cleared to 0x24000003
	setEntry(2, 0x86000E43U, 0x00FD00FCU, 0x24100003U);
	// 3: MFX_SURFACE_STATE (already zeroed pitch bits) -> untouched, not counted
	setEntry(3, 0x860002D3U, 0x00F200F1U, 0x48000003U);
	// 4: Already-fixed MEDIA_SURFACE_STATE -> untouched, not counted
	setEntry(4, 0x86004643U, 0x00F000EFU, 0x24000003U);
	// 5: 4K MBENC MEDIA_SURFACE_STATE with duplicated pitch (3839 << 3 = 0x77F8) -> cleared to 0x24000003
	setEntry(5, 0x86002643U, 0x00F200F1U, 0x240077FBU);
	// 6: Terminator (bit 0 == 0), even if it looks like pitch entry after terminator
	setEntry(6, 0x00000000U, 0x00000000U, 0x24003BFBU);

	const uintptr_t end = reinterpret_cast<uintptr_t>(buf.data() + buf.size());
	const uint32_t fixed = sanitizeSidebandPatchList(buf.data(), end);
	assert(fixed == 3U);

	assert(buf[1 + 0 * EntryDwords + 2] == 0x12345678U);
	assert(buf[1 + 1 * EntryDwords + 2] == 0x24000003U);
	assert(buf[1 + 2 * EntryDwords + 2] == 0x24000003U);
	assert(buf[1 + 3 * EntryDwords + 2] == 0x48000003U);
	assert(buf[1 + 4 * EntryDwords + 2] == 0x24000003U);
	assert(buf[1 + 5 * EntryDwords + 2] == 0x24000003U);
	assert(buf[1 + 6 * EntryDwords + 2] == 0x24003BFBU); // past terminator, untouched

	// Idempotent second pass -> 0 fixes
	assert(sanitizeSidebandPatchList(buf.data(), end) == 0U);
}

static void testBoundarySafety() {
	using namespace TGLVAPitchFixPolicy;

	assert(sanitizeSidebandPatchList(nullptr, 0x10000) == 0U);

	std::vector<uint32_t> tiny(1 + 2 * EntryDwords, 0U);
	tiny[0] = 0x1U;
	tiny[1 + 0] = 0x86002443U;
	tiny[1 + 2] = 0x24003BFBU;
	tiny[1 + EntryDwords + 0] = 0x86004643U;
	tiny[1 + EntryDwords + 2] = 0x24003BFBU;

	const uintptr_t base = reinterpret_cast<uintptr_t>(tiny.data());
	// sidebandEnd < base
	assert(sanitizeSidebandPatchList(tiny.data(), base - 4) == 0U);
	// sidebandEnd too small for even 1 entry (0x17 < 0x18)
	assert(sanitizeSidebandPatchList(tiny.data(), base + FirstEntryEndOffset - 1) == 0U);
	assert(tiny[1 + 2] == 0x24003BFBU);

	// sidebandEnd covers exactly 1 entry, truncating the 2nd entry by 1 byte
	assert(sanitizeSidebandPatchList(tiny.data(), base + FirstEntryEndOffset + EntryBytes - 1) == 1U);
	assert(tiny[1 + 2] == 0x24000003U);
	assert(tiny[1 + EntryDwords + 2] == 0x24003BFBU); // 2nd truncated entry untouched
}

int main() {
	testFunctionSignatureMatching();
	testEntryClassification();
	testSanitizeRealCapturedEntries();
	testBoundarySafety();
	puts("tglva_pitch_fix_policy: all assertions passed");
	return 0;
}
