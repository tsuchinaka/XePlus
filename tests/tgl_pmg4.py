#!/usr/bin/env python3
"""Exercise Tiger Lake-U / UHD G4 -wex-pmg4 helpers and optional kernel binary match."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
XEPM_CPP = (ROOT / 'WhateverXe/kern_xepm.cpp').read_text()
HOST_CPP = (ROOT / 'WhateverXe/kern_host.cpp').read_text()

assert 'checkKernelArgument("-wex-pmg4")' in XEPM_CPP
assert 'int gXpEpp = -1;' in XEPM_CPP
assert 'WEXPowerProfile' in XEPM_CPP
assert 'WEXRaplState' in XEPM_CPP
assert 'xePmInstall(patcher);' in HOST_CPP

HARNESS = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
#include "kern_xepm.hpp"

static void placeHwpFn(std::vector<uint8_t> &buf, uint32_t off) {
	static constexpr uint8_t kPrologue[8] = {
		0x55, 0x48, 0x89, 0xE5, 0x53, 0x50, 0x89, 0xFB
	};
	static constexpr uint8_t kWrMsr774[12] = {
		0x89, 0xF8, 0xC1, 0xEA, 0x18, 0xB9, 0x74, 0x07, 0x00, 0x00, 0x0F, 0x30
	};
	std::memcpy(buf.data() + off, kPrologue, sizeof(kPrologue));
	std::memcpy(buf.data() + off + XEPM::kHwpWrOffset, kWrMsr774, sizeof(kWrMsr774));
}

int main() {
	// 1. Bounded HWP writer signature scan (Sequoia +0x1140, Tahoe +0x1190, negative & ambiguity checks)
	{
		std::vector<uint8_t> buf(0x1800, 0x90);
		assert(XEPM::findHwpWriteFunction(buf.data(), buf.size()) == 0);

		placeHwpFn(buf, 0x1140);
		assert(XEPM::findHwpWriteFunction(buf.data(), buf.size()) == 0x1140);

		// Corrupt one byte of wrmsr 0x774 -> must fail
		buf[0x1140 + XEPM::kHwpWrOffset + 6] = 0x72;
		assert(XEPM::findHwpWriteFunction(buf.data(), buf.size()) == 0);

		// Tahoe offset +0x1190
		std::fill(buf.begin(), buf.end(), 0x90);
		placeHwpFn(buf, 0x1190);
		assert(XEPM::findHwpWriteFunction(buf.data(), buf.size()) == 0x1190);

		// Duplicate matches -> ambiguous, must refuse (return 0)
		placeHwpFn(buf, 0x1140);
		assert(XEPM::findHwpWriteFunction(buf.data(), buf.size()) == 0);

		// Out-of-window hit -> ignored
		std::fill(buf.begin(), buf.end(), 0x90);
		placeHwpFn(buf, 0x0F00);
		assert(XEPM::findHwpWriteFunction(buf.data(), buf.size()) == 0);
	}

	// 2. HWP request EPP update preserves all other bits (including Package Control bit 42)
	{
		const uint64_t stock = (1ULL << 42) | (0x80ULL << 24) | (0x00ULL << 16) | (0x29ULL << 8) | 0x04ULL;
		assert(XEPM::computeHwpRequest(stock, -1) == stock);
		assert(XEPM::computeHwpRequest(stock, 256) == stock);
		assert(XEPM::computeHwpRequest(stock, -42) == stock);

		const uint64_t balanced = XEPM::computeHwpRequest(stock, 0x40);
		assert((balanced & ~(0xFFULL << 24)) == (stock & ~(0xFFULL << 24)));
		assert(((balanced >> 24) & 0xFFU) == 0x40U);

		const uint64_t perf = XEPM::computeHwpRequest(stock, 0);
		assert(((perf >> 24) & 0xFFU) == 0x00U);
		assert((perf & (1ULL << 42)) != 0);
	}

	// 3. Intel SDM CPUID.05H.EDX decoding on Tiger Lake i3-1115G4 (0x11121020)
	{
		const uint32_t tglEdx = 0x11121020U;
		assert(XEPM::mwaitHintSupported(tglEdx, 0x00));  // C1
		assert(XEPM::mwaitHintSupported(tglEdx, 0x01));  // C1E
		assert(!XEPM::mwaitHintSupported(tglEdx, 0x10)); // C3 absent on TGL
		assert(XEPM::mwaitHintSupported(tglEdx, 0x20));  // C6
		assert(XEPM::mwaitHintSupported(tglEdx, 0x30));  // C7
		assert(XEPM::mwaitHintSupported(tglEdx, 0x31));  // C7 sub 1
		assert(!XEPM::mwaitHintSupported(tglEdx, 0x33)); // C7s absent on i3-1115G4
		assert(XEPM::mwaitHintSupported(tglEdx, 0x40));  // C8
		assert(XEPM::mwaitHintSupported(tglEdx, 0x50));  // C9
		assert(XEPM::mwaitHintSupported(tglEdx, 0x60));  // C10
	}

	// 4. Sequoia tbl3_460 replay (C10/C9/C8/C7s/C7 disabled, C6/C3/C1E/C1 enabled)
	{
		XEPM::CStateEntry tbl3[] = {
			{1000, 0x60, 0, 0, 2600000ULL},
			{ 900, 0x50, 0, 0, 1000000ULL},
			{ 800, 0x40, 0, 0, 1000000ULL},
			{ 701, 0x33, 0, 0, 1000000ULL},
			{ 700, 0x31, 0, 0, 1000000ULL},
			{ 600, 0x20, 1, 0,  100000ULL},
			{ 300, 0x10, 1, 0,   66000ULL},
			{ 101, 0x01, 1, 0,   20000ULL},
			{ 100, 0x00, 1, 0,       0ULL},
		};
		const auto res = XEPM::tuneCStateTable(tbl3, 9, 0x11121020U);
		assert(res.valid);
		assert(res.enabled == 2);           // C10 + C8
		assert(res.disabled == 1);          // C3
		assert(res.thresholdAdjusted == 1); // C8: 1000000 -> 300000
		assert(tbl3[0].enabled == 1 && tbl3[0].threshold == 2600000ULL);
		assert(tbl3[1].enabled == 0); // C9 untouched
		assert(tbl3[2].enabled == 1 && tbl3[2].threshold == 300000ULL);
		assert(tbl3[3].enabled == 0); // C7s unsupported
		assert(tbl3[5].enabled == 1 && tbl3[5].threshold == 100000ULL);
		assert(tbl3[6].enabled == 0); // C3 disabled
		assert(tbl3[8].enabled == 1); // C1 terminator preserved

		// Idempotent on second pass (60 s timer re-check)
		const auto res2 = XEPM::tuneCStateTable(tbl3, 9, 0x11121020U);
		assert(res2.valid && res2.enabled == 0 && res2.disabled == 0 && res2.thresholdAdjusted == 0);
	}

	// 5. Sequoia tbl6_680 replay (ICL 5 ms thresholds + C3 enabled)
	{
		XEPM::CStateEntry tbl6[] = {
			{1000, 0x60, 1, 0, 5000000ULL},
			{ 900, 0x50, 1, 0, 5000000ULL},
			{ 800, 0x40, 1, 0, 5000000ULL},
			{ 701, 0x33, 1, 0, 5000000ULL},
			{ 700, 0x31, 1, 0, 5000000ULL},
			{ 600, 0x20, 1, 0, 1000000ULL},
			{ 300, 0x10, 1, 0, 1000000ULL},
			{ 101, 0x01, 1, 0, 1000000ULL},
			{ 100, 0x00, 1, 0,       0ULL},
		};
		const auto res = XEPM::tuneCStateTable(tbl6, 9, 0x11121020U);
		assert(res.valid);
		assert(res.disabled == 2); // C3 + C7s
		assert(res.thresholdAdjusted == 3); // C10, C8, C6
		assert(tbl6[0].threshold == 2600000ULL);
		assert(tbl6[2].threshold == 300000ULL);
		assert(tbl6[3].enabled == 0); // C7s unsupported
		assert(tbl6[5].threshold == 100000ULL);
		assert(tbl6[6].enabled == 0); // C3 unsupported
	}

	// 6. Corrupt table rejected without mutation
	{
		XEPM::CStateEntry bad[] = {
			{9999, 0x60, 0, 0, 5000000ULL},
			{ 100, 0x00, 1, 0,       0ULL},
		};
		const auto res = XEPM::tuneCStateTable(bad, 2, 0x11121020U);
		assert(!res.valid);
		assert(bad[0].enabled == 0 && bad[0].threshold == 5000000ULL);
	}

	// 7. Driverless Tiger Lake auxiliary PCI device allowlist
	{
		for (uint16_t dev : {0x9A03U, 0x9A11U, 0x9A19U, 0x9A1BU, 0x9A1DU, 0xA0FCU}) {
			assert(XEPM::isDriverlessTglD3Device(0x8086, dev));
			assert(!XEPM::isDriverlessTglD3Device(0x10DE, dev));
		}
		for (uint16_t dev : {0x9A78U, 0x9A49U, 0x9A40U, 0xA0C8U, 0xA0EDU, 0x9A14U}) {
			assert(!XEPM::isDriverlessTglD3Device(0x8086, dev));
		}
	}

	// 8. RAPL unit math, PL1/PL2 lock/clamp safety, MCHBAR validation, PP0/PP1 policy
	{
		assert(XEPM::raplPowerUnitShift(0x000A0E03ULL) == 3U); // 1/8 W on TGL
		assert(XEPM::raplPowerUnitShift(0x0ULL) == 0U);
		assert(XEPM::raplPowerUnitShift(0xFULL) == 0U);
		assert(XEPM::raplRawToMilliwatts(120U, 3U) == 15000U); // 15 W
		assert(XEPM::raplMilliwattsToRaw(22000U, 3U) == 176U); // 22 W
		assert(XEPM::raplRawToMilliwatts(176U, 3U) == 22000U);

		// Stock 15W/15W with time windows and clamp bits preserved
		const uint64_t stock = (0x00428078ULL << 32) | 0x00DD8078ULL;
		assert(!XEPM::isRaplLocked(stock));
		const uint64_t up = XEPM::computePkgPowerLimit(stock, 22000, 28000, 3U);
		assert(!XEPM::isRaplLocked(up));
		assert(XEPM::raplRawToMilliwatts(static_cast<uint32_t>(up & 0x7FFFULL), 3U) == 22000U);
		assert(XEPM::raplRawToMilliwatts(static_cast<uint32_t>((up >> 32) & 0x7FFFULL), 3U) == 28000U);
		assert(((up >> 16) & 0xFFULL) == ((stock >> 16) & 0xFFULL)); // PL1 clamp + window preserved
		assert(((up >> 48) & 0xFFULL) == ((stock >> 48) & 0xFFULL)); // PL2 clamp + window preserved

		// Clamp extreme requests to Tiger Lake-U bounds and enforce PL2 >= PL1
		const uint64_t hi = XEPM::computePkgPowerLimit(stock, 90000, 99000, 3U);
		assert(XEPM::raplRawToMilliwatts(static_cast<uint32_t>(hi & 0x7FFFULL), 3U) == XEPM::kRaplPl1MaxMw);
		assert(XEPM::raplRawToMilliwatts(static_cast<uint32_t>((hi >> 32) & 0x7FFFULL), 3U) == XEPM::kRaplPl2MaxMw);
		const uint64_t lo = XEPM::computePkgPowerLimit(stock, 1000, 1000, 3U);
		assert(XEPM::raplRawToMilliwatts(static_cast<uint32_t>(lo & 0x7FFFULL), 3U) == XEPM::kRaplPl1MinMw);
		assert(XEPM::raplRawToMilliwatts(static_cast<uint32_t>((lo >> 32) & 0x7FFFULL), 3U) == XEPM::kRaplPl2MinMw);
		const uint64_t inv = XEPM::computePkgPowerLimit(stock, 25000, 18000, 3U);
		assert(XEPM::raplRawToMilliwatts(static_cast<uint32_t>((inv >> 32) & 0x7FFFULL), 3U) == 25000U);

		// Locked RAPL (bit 63 = 1) must be left completely untouched
		const uint64_t locked = stock | (1ULL << 63);
		assert(XEPM::isRaplLocked(locked));
		assert(XEPM::computePkgPowerLimit(locked, 22000, 28000, 3U) == locked);

		// Host bridge & MCHBAR validation
		assert(XEPM::isTglHostBridge(0x8086, 0x9A04));
		assert(!XEPM::isTglHostBridge(0x8086, 0x9A78));
		assert(XEPM::extractMchbarBase(0xFEDC0001ULL) == 0xFEDC0000ULL);
		assert(XEPM::extractMchbarBase(0xFEDC0000ULL) == 0ULL); // enable bit 0 clear
		assert(XEPM::extractMchbarBase(0x6000000001ULL) == 0x6000000000ULL); // 39-bit field
		assert(XEPM::isTglOnlyHostBridge(0x8086, 0x9A04));
		assert(!XEPM::isTglOnlyHostBridge(0x8086, 0x4621));
		// Only a page whose unit register agrees with MSR 0x606 may be written
		assert(XEPM::raplUnitsMatch(0x000A0E03U, 0x000A0E03ULL));
		assert(!XEPM::raplUnitsMatch(0U, 0x000A0E03ULL));
		assert(!XEPM::raplUnitsMatch(0xFFFFFFFFU, 0x000A0E03ULL));
		assert(!XEPM::raplUnitsMatch(0x000A0E02U, 0x000A0E03ULL));
		assert(!XEPM::raplUnitsMatch(0xFFFFFFFFU, 0xFFFFFFFFULL));
		// wexpl1=<watts>
		assert(XEPM::bootPl1Mw(22) == 22000 && XEPM::bootPl1Mw(28) == 28000 && XEPM::bootPl1Mw(8) == 8000);
		assert(XEPM::bootPl1Mw(0) == 0 && XEPM::bootPl1Mw(29) == 0 && XEPM::bootPl1Mw(-5) == 0 && XEPM::bootPl1Mw(22000) == 0);
		assert(XEPM::capPl1Mw(28000, 22000) == 22000 && XEPM::capPl1Mw(15000, 22000) == 15000 && XEPM::capPl1Mw(28000, 0) == 28000);
		// Configurable TDP: i3-1115G4 levels are 12 W (1) and 15 W (2), nominal 28 W
		assert(XEPM::nominalTdpControl(2, 0x00110060, 0x00160078, 22000, 3U) == 0);
		assert(XEPM::nominalTdpControl(1, 0x00110060, 0x00160078, 22000, 3U) == 0);
		assert(XEPM::nominalTdpControl(2, 0x00110060, 0x00160078, 15000, 3U) == 2); // cap not above the level
		assert(XEPM::nominalTdpControl(2, 0x00110060, 0x00160078, 0, 3U) == 2);     // no wexpl1
		assert(XEPM::nominalTdpControl(0x80000002ULL, 0x00110060, 0x00160078, 22000, 3U) == 0x80000002ULL); // locked
		assert(XEPM::nominalTdpControl(0, 0x00110060, 0x00160078, 22000, 3U) == 0);
		assert(XEPM::nominalTdpControl(3, 0x00110060, 0x00160078, 22000, 3U) == 3);
		assert(XEPM::nominalTdpControl(2, 0, 0, 22000, 3U) == 2);
		// Stock mirror 15/35 W -> 22 W, PL2 untouched
		assert(XEPM::computePkgPowerLimit(0x0042811800DD8078ULL, 22000, -1, 3U) == 0x0042811800DD80B0ULL);

		// Policy weights
		assert(XEPM::sanitizePolicyWeight(0) == 0);
		assert(XEPM::sanitizePolicyWeight(31) == 31);
		assert(XEPM::sanitizePolicyWeight(-1) == -1);
		assert(XEPM::sanitizePolicyWeight(32) == -1);

		// Auto PL1 boost uses silicon TDP ceiling safely and is idempotent
		assert(XEPM::recommendedAutoPl1Mw(28000U, 15000U, 15000U) == 28000U);
		assert(XEPM::recommendedAutoPl1Mw(28000U, 28000U, 15000U) == 28000U); // MCH lagging
		assert(XEPM::recommendedAutoPl1Mw(28000U, 28000U, 28000U) == 0U);     // already applied
		assert(XEPM::recommendedAutoPl1Mw(28000U, 28000U, 0U) == 0U);         // no MCHBAR
		assert(XEPM::recommendedAutoPl1Mw(15000U, 15000U, 15000U) == 0U);     // 15W-rated die stays 15W
		assert(XEPM::recommendedAutoPl1Mw(0U, 15000U, 15000U) == 0U);
		assert(XEPM::recommendedAutoPl1Mw(45000U, 15000U, 15000U) == 0U);     // > 28W rejected
	}
	// 9. Gen12 HostRPS active GT frequency floor (debug.xepm.gpu_min_mhz)
	{
		// RPn = 2 (100 MHz), STATE_CAP byte1 = 8 (legacy field, not RPe on Gen12), RP0 = 25 (1250 MHz) -> caps = 0x00020819
		constexpr uint32_t kCaps = (2U << 16) | (8U << 8) | 25U;
		// Stock behavior when minMhz == 0
		assert(XEPM::applyGpuMinMhzFloor(4U, 0U, kCaps, 0) == ((4U * 3U) << 23));
		assert(XEPM::applyGpuMinMhzFloor(4U, 12U, kCaps, 0) == ((12U * 3U) << 23));
		assert(XEPM::applyGpuMinMhzFloor(1U, 0U, kCaps, 0) == ((2U * 3U) << 23));   // clamp lo
		assert(XEPM::applyGpuMinMhzFloor(30U, 0U, kCaps, 0) == ((25U * 3U) << 23)); // clamp hi
		// Active floor lifts low requests without capping higher boost requests
		assert(XEPM::applyGpuMinMhzFloor(4U, 0U, kCaps, 800) == ((16U * 3U) << 23));
		assert(XEPM::applyGpuMinMhzFloor(4U, 20U, kCaps, 800) == ((20U * 3U) << 23));
		assert(XEPM::applyGpuMinMhzFloor(4U, 0U, kCaps, 775) == ((16U * 3U) << 23)); // ceil(775/50)=16
		assert(XEPM::applyGpuMinMhzFloor(4U, 0U, kCaps, 1250) == ((25U * 3U) << 23));
		assert(XEPM::applyGpuMinMhzFloor(4U, 0U, kCaps, 1400) == ((25U * 3U) << 23)); // clamp hi
		// Invalid caps safely returns 0
		assert(XEPM::applyGpuMinMhzFloor(4U, 0U, 0U, 800) == 0U);
		assert(XEPM::applyGpuMinMhzFloor(4U, 0U, (26U << 16) | 25U, 800) == 0U);
		assert(XEPM::applyGpuMinMhzFloor(4U, 0U, (2U << 16) | 86U, 800) == 0U);
		// Live sysctl bounds validator
		assert(XEPM::isValidGpuMinMhz(0));
		assert(XEPM::isValidGpuMinMhz(100));
		assert(XEPM::isValidGpuMinMhz(800));
		assert(XEPM::isValidGpuMinMhz(1250));
		assert(!XEPM::isValidGpuMinMhz(-1));
		assert(!XEPM::isValidGpuMinMhz(50));
		assert(!XEPM::isValidGpuMinMhz(99));
		assert(!XEPM::isValidGpuMinMhz(1251));
	}
	// 10. Non-root sensors decoding & broad hybrid P-core HWP scaling
	{
		static_assert(sizeof(XEPM::SensorSnapshot) == 56, "SensorSnapshot must stay 56 bytes");
		assert(XEPM::decodeTjMaxC(0x00640000ULL) == 100);
		assert(XEPM::decodeTjMaxC(0x00690000ULL) == 105);
		assert(XEPM::decodeTjMaxC(0ULL) == 100); // fallback when invalid
		// RPSTAT1 actual GT clock: [19:11] in 50/3 MHz units, sane range only
		assert(XEPM::decodeGtActualMhz((75U << 11)) == 1250U); // RP0
		assert(XEPM::decodeGtActualMhz((57U << 11)) == 950U);
		assert(XEPM::decodeGtActualMhz((3U << 11)) == 50U);
		assert(XEPM::decodeGtActualMhz((2U << 11)) == 0U);
		assert(XEPM::decodeGtActualMhz(0U) == 0U);
		// PG_ENABLE is observed, not programmed. 0x7FFFF is every VCS, not this G4.
		assert(XEPM::gtPgEnableForVcs(0) == 0x7U);
		assert(XEPM::gtPgEnableForVcs(1) == 0x1FU);
		assert(XEPM::gtPgEnableForVcs(8) == XEPM::kGtPgEnableAllVcs);
		assert(XEPM::gtPgEnableForVcs(9) == 0x7FFFFU);
		assert(XEPM::gtPgEnableForVcs(1) != XEPM::kGtPgEnableAllVcs);
		assert(XEPM::gtPerfLimitReasonOther(0x01000100U));
		assert(XEPM::gtPerfLimitReasonOther(0x29000100U));
		assert(!XEPM::gtPerfLimitReasonOther(0U));
		assert(XEPM::decodeGtActualMhz((121U << 11)) == 0U);
		int32_t tempC = 0;
		assert(!XEPM::decodeThermalTempC(0x00280000ULL, 100, tempC)); // bit 31 invalid
		assert(XEPM::decodeThermalTempC((1ULL << 31) | (40ULL << 16), 100, tempC) && tempC == 60);
		assert(XEPM::raplEnergyUnitShift(0x000A0E03ULL) == 14U);
		assert(XEPM::raplEnergyUnitShift(0ULL) == 0U);

		// Uniform Tiger Lake CPU (isHybridPCore == false): strictly preserves max/desired
		const uint64_t stockReq = (128ULL << 24) | (30ULL << 16) | (41ULL << 8) | 4ULL;
		assert(XEPM::computeHybridHwpRequest(stockReq, -1, 64U, 50U, false) == stockReq);
		assert(XEPM::computeHybridHwpRequest(stockReq, 160, 64U, 50U, false) ==
		       ((160ULL << 24) | (30ULL << 16) | (41ULL << 8) | 4ULL));

		// Broad support: hybrid P-core (e.g. RPL 5.0 GHz nominal=50, highestCap=64)
		const uint64_t hybReq = (128ULL << 24) | (40ULL << 16) | (50ULL << 8) | 4ULL;
		const uint64_t scaled = XEPM::computeHybridHwpRequest(hybReq, -1, 64U, 50U, true);
		assert(((scaled >> 8) & 0xFFULL) == 64ULL);   // 50 * 64 / 50 = 64
		assert(((scaled >> 16) & 0xFFULL) == 51ULL);  // round(40 * 64 / 50) = 51
		assert(((scaled >> 24) & 0xFFULL) == 128ULL); // EPP preserved when -1
		assert((scaled & 0xFFULL) == 4ULL);           // min preserved

		// Broad host bridge & driverless D3 devices (ADL/RPL untested)
		assert(XEPM::isTglHostBridge(0x8086, 0x9A04));
		assert(XEPM::isTglHostBridge(0x8086, 0x4621));
		assert(XEPM::isTglHostBridge(0x8086, 0xA706));
		assert(XEPM::isDriverlessTglD3Device(0x8086, 0x9A03));
		assert(XEPM::isDriverlessTglD3Device(0x8086, 0x461D));
		assert(XEPM::isDriverlessTglD3Device(0x8086, 0xA71D));
	}
	return 0;
}
'''

with tempfile.TemporaryDirectory(prefix='wex-pmg4-') as tmp:
    tmp_path = Path(tmp)
    cpp, exe = tmp_path / 'test.cpp', tmp_path / 'test'
    cpp.write_text(HARNESS)
    subprocess.run([
        'clang++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined',
        '-fno-omit-frame-pointer', '-Wall', '-Wextra',
        '-I' + str(ROOT / 'WhateverXe'), str(cpp), '-o', str(exe)
    ], check=True)
    subprocess.run([str(exe)], check=True)

# Optional real host kernel binary verification when path is passed
if len(sys.argv) > 1:
    kpath = Path(sys.argv[1])
    kdata = kpath.read_bytes()
    nm_out = subprocess.check_output(['nm', str(kpath)], text=True)
    pstate_va = None
    cstate_va = None
    has_rdmsr64 = False
    has_wrmsr = False
    has_sleep_reg = False
    has_sleep_ack = False
    for line in nm_out.splitlines():
        parts = line.split()
        if len(parts) == 3:
            if parts[2] == '_xcpm_enable_pstate_ctrs':
                pstate_va = int(parts[0], 16)
            elif parts[2] == '_xcpm_cstate_table':
                cstate_va = int(parts[0], 16)
            elif parts[2] == '_rdmsr64_carefully':
                has_rdmsr64 = True
            elif parts[2] == '_wrmsr_carefully':
                has_wrmsr = True
            elif parts[2] == '_registerSleepWakeInterest':
                has_sleep_reg = True
            elif parts[2] == '_acknowledgeSleepWakeNotification':
                has_sleep_ack = True
    assert pstate_va is not None and cstate_va is not None, 'missing XCPM symbols in kernel'
    assert has_rdmsr64 and has_wrmsr, 'missing safe MSR KPI symbols in kernel'
    assert has_sleep_reg and has_sleep_ack, 'missing sleep/wake interest KPI symbols in kernel'
    ncmds = struct.unpack_from('<I', kdata, 16)[0]
    off = 32
    pstate_fo = None
    for _ in range(ncmds):
        cmd, sz = struct.unpack_from('<II', kdata, off)
        if cmd == 0x19:
            vmaddr, vmsize, fileoff, _ = struct.unpack_from('<QQQQ', kdata, off + 24)
            if vmaddr <= pstate_va < vmaddr + vmsize:
                pstate_fo = fileoff + (pstate_va - vmaddr)
                break
        off += sz
    assert pstate_fo is not None, 'could not map _xcpm_enable_pstate_ctrs to file offset'
    window = kdata[pstate_fo:pstate_fo + 0x1600]
    prologue = bytes([0x55, 0x48, 0x89, 0xE5, 0x53, 0x50, 0x89, 0xFB])
    wrmsr774 = bytes([0x89, 0xF8, 0xC1, 0xEA, 0x18, 0xB9, 0x74, 0x07, 0x00, 0x00, 0x0F, 0x30])
    hits = [
        o for o in range(0x1000, 0x1401)
        if window[o:o + 8] == prologue and window[o + 0x168:o + 0x168 + 12] == wrmsr774
    ]
    assert len(hits) == 1, f'expected unique HWP write function match, got {hits}'
    print(f'tgl_pmg4: CPU tests passed + kernel binary verified unique HWP writer at +{hex(hits[0])}')
else:
    print('tgl_pmg4: CPU tests passed')
