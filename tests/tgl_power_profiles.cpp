#include <cassert>
#include <cstdio>

#include "../WhateverXe/kern_xepm.hpp"

int main() {
	assert(!XEPM::isValidPowerProfile(XEPM::kProfileCustom));
	assert(XEPM::isValidPowerProfile(XEPM::kProfileBalanced));
	assert(XEPM::isValidPowerProfile(XEPM::kProfilePerformance));
	assert(XEPM::isValidPowerProfile(XEPM::kProfileQuiet));
	assert(XEPM::isValidPowerProfile(XEPM::kProfileGpuFocus));
	assert(!XEPM::isValidPowerProfile(4));
	assert(!XEPM::isValidPowerProfile(-2));

	// TGL-U G4 with 28 W nominal TDP (HP 240 G8 i3-1115G4).
	const auto bal = XEPM::resolvePowerProfile(XEPM::kProfileBalanced, 28000U);
	assert(bal.pl1Mw == 28000);
	assert(bal.pp0Policy == 4 && bal.pp1Policy == 28);
	assert(bal.epp == -1);
	assert(bal.gpuMinMhz == 0 && bal.gpuMaxMhz == 0);

	const auto perf = XEPM::resolvePowerProfile(XEPM::kProfilePerformance, 28000U);
	assert(perf.pl1Mw == 28000); // sustained PL1 stays at package TDP; 35 W is PL2
	assert(perf.pp0Policy == 8 && perf.pp1Policy == 28);
	assert(perf.epp == 64);
	// GPU scaling is on-demand: no fixed active-frame floor or cap in any profile.
	assert(perf.gpuMinMhz == 0 && perf.gpuMaxMhz == 0);
	assert(XEPM::isValidGpuMinMhz(perf.gpuMinMhz));

	const auto quiet = XEPM::resolvePowerProfile(XEPM::kProfileQuiet, 28000U);
	assert(quiet.pl1Mw == 15000);
	assert(quiet.pp0Policy == 16 && quiet.pp1Policy == 12);
	assert(quiet.epp == 192);
	assert(quiet.gpuMinMhz == 0 && quiet.gpuMaxMhz == 0);
	assert(XEPM::isValidGpuMinMhz(quiet.gpuMaxMhz));

	const auto gpu = XEPM::resolvePowerProfile(XEPM::kProfileGpuFocus, 28000U);
	assert(gpu.pl1Mw == 28000);
	assert(gpu.pp0Policy == 2 && gpu.pp1Policy == 31);
	assert(gpu.epp == 160);
	assert(gpu.gpuMinMhz == 0 && gpu.gpuMaxMhz == 0);
	assert(XEPM::isValidGpuMinMhz(gpu.gpuMinMhz));

	// Respect lower package nominal TDP (e.g. 15 W SKU): never exceed package TDP.
	const auto clamped = XEPM::resolvePowerProfile(XEPM::kProfilePerformance, 15000U);
	assert(clamped.pl1Mw == 15000);
	const auto quiet12 = XEPM::resolvePowerProfile(XEPM::kProfileQuiet, 12000U);
	assert(quiet12.pl1Mw == 12000);

	// Unknown TDP (0) falls back to safe preset defaults within PL1 bounds.
	const auto unknownTdp = XEPM::resolvePowerProfile(XEPM::kProfileGpuFocus, 0U);
	assert(unknownTdp.pl1Mw == 28000);
	assert(XEPM::sanitizePolicyWeight(unknownTdp.pp0Policy) == 2);
	assert(XEPM::sanitizePolicyWeight(unknownTdp.pp1Policy) == 31);

	std::puts("tgl_power_profiles: PASS");
	return 0;
}
