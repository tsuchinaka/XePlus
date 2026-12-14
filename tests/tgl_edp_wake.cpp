#include "kern_tgl_edp_wake.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

static void writeU32(uint8_t *buf, size_t off, uint32_t v) {
	memcpy(buf + off, &v, sizeof(v));
}

static uint32_t readU32(const uint8_t *buf, size_t off) {
	uint32_t v = 0;
	memcpy(&v, buf + off, sizeof(v));
	return v;
}

int main() {
	using namespace TGLEDPWake;

	// 1. All-zero timing from unprogrammed firmware pipe must fail timingUsable().
	uint8_t t[0xA0] {};
	assert(!timingUsable(nullptr));
	assert(!timingUsable(t));

	// Zero active+blank sums or zero active dimensions must be rejected.
	uint8_t zeroTotal[0xA0] {};
	assert(!timingUsable(zeroTotal));
	writeU32(zeroTotal, 0x50, 1080);
	assert(!timingUsable(zeroTotal)); // hActive == 0

	writeU32(t, 0x40, 1920);
	writeU32(t, 0x44, 160);
	writeU32(t, 0x50, 1080);
	writeU32(t, 0x54, 32);
	writeU32(t, 0x58, 40); // bogus VS offset > vBlank
	writeU32(t, 0x5C, 4);
	assert(timingUsable(t));

	clampVerticalSync(t);
	assert(readU32(t, 0x58) == 1U && readU32(t, 0x5C) == 4U);

	// Already valid VS inside blanking is preserved untouched.
	writeU32(t, 0x58, 3);
	writeU32(t, 0x5C, 5);
	clampVerticalSync(t);
	assert(readU32(t, 0x58) == 3U && readU32(t, 0x5C) == 5U);

	// Small vBlank clamps without unsigned underflow.
	writeU32(t, 0x54, 1);
	writeU32(t, 0x58, 0);
	writeU32(t, 0x5C, 0);
	clampVerticalSync(t);
	assert(readU32(t, 0x58) == 1U && readU32(t, 0x5C) == 1U);

	writeU32(t, 0x54, 3);
	writeU32(t, 0x58, 2);
	writeU32(t, 0x5C, 2); // 2 + 2 > 3
	clampVerticalSync(t);
	assert(readU32(t, 0x58) == 1U && readU32(t, 0x5C) == 2U);

	// 2. Panel matching and wake link-teardown policy.
	assert(matchesPanelTiming(t, 1920, 1080));
	assert(!matchesPanelTiming(t, 2560, 1440));
	assert(!matchesPanelTiming(t, 0, 1080));

	// Cold pipe (completedModeSets == 0, sawFBDisable == false): do not reset.
	assert(!shouldResetLinkOnModeSet(0, false, t, 1920, 1080));
	// Subsequent modeset (sleep/wake or refresh change) on internal panel: reset.
	assert(shouldResetLinkOnModeSet(1, false, t, 1920, 1080));
	// -wex-tgl-edp-keep boot where GOP held initial mode before first sleep (FBDisable ran): reset.
	assert(shouldResetLinkOnModeSet(0, true, t, 1920, 1080));
	// External display timings never trigger internal eDP teardown.
	assert(!shouldResetLinkOnModeSet(1, true, t, 2560, 1440));

	std::puts("PASS tgl_edp_wake: timing repair, VS clamp, cold/keep/wake eDP link teardown policy");
	return 0;
}
