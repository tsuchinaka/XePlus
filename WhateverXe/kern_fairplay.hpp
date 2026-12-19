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
// AppleGVA reads its model through these adjacent cstrings; both sides keep
// the same length so the page layout does not change.
static constexpr char BoardIdOriginal[] = "board-id\0hw.model";
static constexpr char BoardIdPatched[] = "hwgva-id\0hw.model";
// Same length as a real board-id, absent from AppleGVA's support table.
static constexpr char HwGvaId[] = "Mac-0000000000000000";

static_assert(sizeof(BoardIdOriginal) == sizeof(BoardIdPatched), "patch must keep length");
static_assert(sizeof(HwGvaId) == sizeof("Mac-5F9802EFE386AA28"), "board-id length");

// Pure policy, kept separate for the CPU test.
constexpr bool wanted(bool disableGfxFirmware, bool forceOn, bool forceOff) {
	return !forceOff && (forceOn || disableGfxFirmware);
}

void init();
} // namespace XeFairPlay
