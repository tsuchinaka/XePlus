#include "kern_xepm.hpp"
#include <cassert>
#include <cstdint>

static uint32_t decodeEncodedMhz(uint32_t encoded) {
	return ((encoded >> 23) / 3U) * 50U;
}

int main() {
	// HP 240 G8 UHD G4 GEN6_RP_STATE_CAP = 0x00020819 -> RPn=100, RP1=400, RP0=1250 MHz
	constexpr uint32_t kG4Caps = 0x00020819U;

	// Stock behavior (min=0, max=0): respects requested/boost clamped to [100, 1250].
	assert(decodeEncodedMhz(XEPM::applyGpuFreqBounds(25U, 0U, kG4Caps, 0, 0)) == 1250U);
	assert(decodeEncodedMhz(XEPM::applyGpuFreqBounds(8U, 0U, kG4Caps, 0, 0)) == 400U);
	assert(decodeEncodedMhz(XEPM::applyGpuFreqBounds(1U, 0U, kG4Caps, 0, 0)) == 100U);

	// Active floor (gpu_min_mhz) raises low requests without exceeding RP0.
	assert(decodeEncodedMhz(XEPM::applyGpuFreqBounds(8U, 0U, kG4Caps, 700, 0)) == 700U);
	assert(decodeEncodedMhz(XEPM::applyGpuFreqBounds(8U, 0U, kG4Caps, 1400, 0)) == 1250U);

	// Active ceiling (gpu_max_mhz) caps RP0 requests for CPU-heavy 15W budgets.
	assert(decodeEncodedMhz(XEPM::applyGpuFreqBounds(25U, 25U, kG4Caps, 0, 850)) == 850U);
	assert(decodeEncodedMhz(XEPM::applyGpuFreqBounds(25U, 0U, kG4Caps, 0, 600)) == 600U);
	assert(decodeEncodedMhz(XEPM::applyGpuFreqBounds(25U, 0U, kG4Caps, 0, 50)) == 100U); // never below RPn

	// When both min and max are set, ceiling bounds floor cleanly.
	assert(decodeEncodedMhz(XEPM::applyGpuFreqBounds(8U, 0U, kG4Caps, 900, 750)) == 750U);
	assert(decodeEncodedMhz(XEPM::applyGpuFreqBounds(8U, 0U, kG4Caps, 600, 900)) == 600U);

	// Invalid caps return 0.
	assert(XEPM::applyGpuFreqBounds(10U, 0U, 0U, 0, 800) == 0U);
	assert(XEPM::applyGpuFreqBounds(10U, 0U, 0xFFFFFFFFU, 0, 800) == 0U);
	return 0;
}
