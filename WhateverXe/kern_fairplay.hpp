// FairPlay software key path for Intel iGPU-only systems (port of
// WhateverXe #48 / iqsanfm's hwgva-id patch).
//
// With -disablegfxfirmware (or on this TGL stack without the missing ME/VAME
// client) the TGL VA driver cannot reach Intel ME, so AppleGVA's hardware key
// exchange (flow_KE1, getParam 7) fails with "ME not loaded" and CoreMedia DRM
// reports -15842: Apple Music/Safari FairPlay never starts.
// AppleGVA only offers that key exchange to board-ids listed in its
// "System Support" table. Pointing its lookup at hwgva-id with an unlisted
// board-id makes it log "KE not supported", so FairPlay uses its software
// key path. Hardware decode stays available (same approach as WhateverGreen
// unfairgva and NootedGreen).
//
// On by default when -disablegfxfirmware is present. -wexhwgvaid forces it on,
// -wexnohwgvaid turns it off. sysctl debug.wexgvapatched counts patched pages.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace XeFairPlay {
// Keep AppleGVA's real board-id lookup intact so AVDLoadAllAccelerators
// succeeds on multi-session / reopen paths and preserves burstSize/hwe/facetime
// settings. Disable only AppleGVA's hardware KE1 capability lookup ("ke1" ->
// "ke0") so FairPlay uses the software key path, and keep hwgva-id scoped to
// AppleVPA's adjacent cstring pair.
static constexpr char BoardIdOriginal[] = "uneCameraNR\0board-id\0hw.model";
static constexpr char BoardIdPatched[] = "uneCameraNR\0hwgva-id\0hw.model";
static constexpr char GvaKe1Original[] = "tance = %p\n\0ke1\0GVA error:";
static constexpr char GvaKe1Patched[] = "tance = %p\n\0ke0\0GVA error:";
// Same length as a real board-id, absent from AppleGVA/AppleVPA support tables.
static constexpr char HwGvaId[] = "Mac-0000000000000000";

static_assert(sizeof(BoardIdOriginal) == sizeof(BoardIdPatched), "vpa patch must keep length");
static_assert(sizeof(GvaKe1Original) == sizeof(GvaKe1Patched), "gva ke1 patch must keep length");
static_assert(sizeof(HwGvaId) == sizeof("Mac-5F9802EFE386AA28"), "board-id length");

// Pure policy, kept separate for the CPU test.
constexpr bool wanted(bool disableGfxFirmware, bool forceOn, bool forceOff) {
	return !forceOff && (forceOn || disableGfxFirmware);
}

void init();
} // namespace XeFairPlay
