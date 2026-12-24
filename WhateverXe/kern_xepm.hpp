// Tiger Lake-U / UHD G4 opt-in power management profile (-wex-pmg4).
// Adapted from the XE-PM design concept (JulioNectar / retropineaple, WhateverXe #227)
// as an independent clean-room implementation tuned for 15 W shared CPU+iGPU TDP.
#ifndef KERN_XEPM_HPP
#define KERN_XEPM_HPP

#include <stddef.h>
#include <stdint.h>

namespace XEPM {

// Matches XNU _xcpm_cstate_table entries verified on Sequoia 15.8.3 (24H241).
struct CStateEntry {
	uint32_t id;
	uint32_t hint;
	uint32_t enabled;
	uint32_t pad;
	uint64_t threshold;
};
static_assert(sizeof(CStateEntry) == 0x18, "Unexpected XCPM C-state entry size");

constexpr uint32_t kHwpScanStart = 0x1000;
constexpr uint32_t kHwpScanEnd   = 0x1400;
constexpr uint32_t kHwpWrOffset  = 0x168;

constexpr uint32_t kMsrPlatformInfo       = 0xCE;
constexpr uint32_t kMsrThermStatus        = 0x19C;
constexpr uint32_t kMsrTemperatureTarget  = 0x1A2;
constexpr uint32_t kMsrPackageThermStatus = 0x1B1;

constexpr uint32_t kMsrPmEnable      = 0x770;
constexpr uint32_t kMsrHwpCap        = 0x771;
constexpr uint32_t kMsrHwpRequestPkg = 0x772;
constexpr uint32_t kMsrHwpRequest    = 0x774;

// Intel RAPL & Power Plane Priority MSRs / Gen12 MCHBAR MMIO mirror.
constexpr uint32_t kMsrRaplPowerUnit      = 0x606;
constexpr uint32_t kMsrPkgPowerLimit      = 0x610;
constexpr uint32_t kMsrPkgEnergyStatus    = 0x611;
constexpr uint32_t kMsrPkgPowerInfo       = 0x614;
constexpr uint32_t kMsrPp0EnergyStatus    = 0x639;
constexpr uint32_t kMsrPp0Policy          = 0x63A;
constexpr uint32_t kMsrPp1EnergyStatus    = 0x641;
constexpr uint32_t kMsrPp1Policy          = 0x642;
constexpr uint32_t kMsrPlatformPowerLimit = 0x65C;
constexpr uint32_t kMsrConfigTdpLevel1    = 0x649; // [14:0] TDP in RAPL units, [23:16] ratio
constexpr uint32_t kMsrConfigTdpLevel2    = 0x64A;
constexpr uint32_t kMsrConfigTdpControl   = 0x64B; // [1:0] level (0 = nominal), [31] lock
constexpr uint32_t kMchbarCfgOffset       = 0x48;
constexpr uint32_t kMchbarRaplOffset      = 0x59A0;
constexpr uint32_t kMchbarPageOffset      = 0x5000;
constexpr uint32_t kMchbarInPageOff       = 0x9A0;
constexpr uint32_t kMchbarUnitInPageOff   = 0x938; // PACKAGE_POWER_SKU_UNIT, same layout as MSR 0x606
constexpr uint64_t kTglMchbarDefault      = 0xFEDC0000ULL; // DSDT MCHB on HP 240 G8

// Where the live PACKAGE_RAPL_LIMIT mapping came from.
constexpr uint32_t kMchSourceNone    = 0;
constexpr uint32_t kMchSourceBridge  = 1; // 00:00.0 config 0x48
constexpr uint32_t kMchSourceDefault = 2; // kTglMchbarDefault
constexpr uint32_t kMchSourceThermal = 3; // 00:04.0 BAR0, the route Linux intel-rapl-mmio uses

constexpr uint32_t kRaplPl1MinMw     = 8000;  // 8 W safety floor
constexpr uint32_t kRaplPl1MaxMw     = 35000; // manual sysctl ceiling; profiles do not sustain this (it is the PL2 burst on this SKU)
constexpr uint32_t kRaplPl1SafeMw    = 28000; // fallback PL1 ceiling when package TDP is unknown
constexpr uint32_t kRaplPl2MinMw     = 12000; // 12 W safety floor
constexpr uint32_t kRaplPl2MaxMw     = 35000; // 35 W Tiger Lake-U burst ceiling

// Verified Tiger Lake-U G4 power-plane priority split: keeps UI/CPU snappy while
// giving iGPU PP1 priority whenever CPU+GPU share a package power cap.
constexpr int kAutoPp0Policy = 4;
constexpr int kAutoPp1Policy = 28;

constexpr uint32_t kRaplLockMsrBit     = 1U << 0;
constexpr uint32_t kRaplLockMchbarBit  = 1U << 1;
constexpr uint32_t kRaplMchbarReadyBit = 1U << 2;

inline uint32_t raplPowerUnitShift(uint64_t unitMsr) {
	const uint32_t shift = static_cast<uint32_t>(unitMsr & 0xFU);
	return (shift >= 1U && shift <= 8U) ? shift : 0U;
}

inline uint32_t raplRawToMilliwatts(uint32_t raw15, uint32_t shift) {
	if (!shift || shift > 8U)
		return 0U;
	const uint64_t raw = static_cast<uint64_t>(raw15 & 0x7FFFU);
	return static_cast<uint32_t>((raw * 1000ULL) >> shift);
}

inline uint32_t raplMilliwattsToRaw(uint32_t mw, uint32_t shift) {
	if (!shift || shift > 8U)
		return 0U;
	const uint64_t raw = ((static_cast<uint64_t>(mw) << shift) + 500ULL) / 1000ULL;
	return raw > 0x7FFFULL ? 0x7FFFU : static_cast<uint32_t>(raw);
}

inline bool isRaplLocked(uint64_t pkgPowerLimit) {
	return (pkgPowerLimit & (1ULL << 63)) != 0ULL;
}

// Compute updated MSR_PKG_POWER_LIMIT / MCHBAR PACKAGE_RAPL_LIMIT value.
// Refuses writes when bit 63 (LOCK) is set, clamps to Tiger Lake-U safe bounds,
// preserves time-window and clamp bits, and never sets bit 63.
inline uint64_t computePkgPowerLimit(uint64_t current, int pl1Mw, int pl2Mw, uint32_t shift) {
	if (!shift || shift > 8U || isRaplLocked(current))
		return current;
	uint64_t next = current;
	uint32_t effPl1 = raplRawToMilliwatts(static_cast<uint32_t>(current & 0x7FFFULL), shift);
	if (pl1Mw >= 0) {
		uint32_t clamped = static_cast<uint32_t>(pl1Mw);
		if (clamped < kRaplPl1MinMw) clamped = kRaplPl1MinMw;
		if (clamped > kRaplPl1MaxMw) clamped = kRaplPl1MaxMw;
		const uint32_t raw1 = raplMilliwattsToRaw(clamped, shift);
		next = (next & ~0x7FFFULL) | static_cast<uint64_t>(raw1) | (1ULL << 15);
		effPl1 = clamped;
	}
	if (pl2Mw >= 0) {
		uint32_t clamped = static_cast<uint32_t>(pl2Mw);
		if (clamped < kRaplPl2MinMw) clamped = kRaplPl2MinMw;
		if (clamped < effPl1) clamped = effPl1;
		if (clamped > kRaplPl2MaxMw) clamped = kRaplPl2MaxMw;
		const uint32_t raw2 = raplMilliwattsToRaw(clamped, shift);
		next = (next & ~(0x7FFFULL << 32)) | (static_cast<uint64_t>(raw2) << 32) | (1ULL << 47);
	}
	return next & ~(1ULL << 63);
}

inline int sanitizePolicyWeight(int val) {
	if (val < 0 || val > 31)
		return -1;
	return val;
}

inline bool isTglHostBridge(uint16_t vendor, uint16_t device) {
	if (vendor != 0x8086)
		return false;
	switch (device) {
	// Tiger Lake-U/H/UP3/UP4 (verified on 0x9A04 / 8086:9A78 UHD G4)
	case 0x9A02:
	case 0x9A04:
	case 0x9A12:
	case 0x9A14:
	case 0x9A26:
	case 0x9A36:
	// Broad support: Alder Lake / Raptor Lake host bridges (untested)
	case 0x4601:
	case 0x4602:
	case 0x4609:
	case 0x460A:
	case 0x4621:
	case 0x4629:
	case 0x4641:
	case 0x4648:
	case 0x4660:
	case 0x4668:
	case 0xA700:
	case 0xA702:
	case 0xA703:
	case 0xA706:
	case 0xA707:
	case 0xA708:
	case 0xA716:
	case 0xA718:
	case 0xA721:
		return true;
	default:
		return false;
	}
}

// Validate Tiger Lake Host Bridge MCHBAR register (PCI 00:00.0 offset 0x48).
inline uint64_t extractMchbarBase(uint64_t reg48) {
	if ((reg48 & 1ULL) == 0ULL)
		return 0ULL;
	// 39-bit field. raplUnitsMatch() decides whether the address is really MCHBAR.
	return reg48 & 0x7FFFFF8000ULL;
}

inline bool isTglOnlyHostBridge(uint16_t vendor, uint16_t device) {
	return isTglHostBridge(vendor, device) && (device & 0xFF00U) == 0x9A00U;
}

// The MMIO mirror must report the same power/energy/time units as MSR 0x606.
// Nothing is written through a mapping that fails this.
inline bool raplUnitsMatch(uint32_t mmioUnit, uint64_t msrUnit) {
	constexpr uint32_t kMask = 0x000F1F0FU;
	return mmioUnit != 0U && mmioUnit != 0xFFFFFFFFU && raplPowerUnitShift(msrUnit) != 0U &&
	       (mmioUnit & kMask) == (static_cast<uint32_t>(msrUnit) & kMask);
}

// wexpl1=<watts>: package PL1 cap, 8..28 W. Anything else is ignored (0).
inline int bootPl1Mw(int watts) {
	return (watts >= static_cast<int>(kRaplPl1MinMw / 1000U) && watts <= static_cast<int>(kRaplPl1SafeMw / 1000U))
		? watts * 1000 : 0;
}

// Firmware can boot the package in a configurable-TDP level below nominal (15 W on
// the i3-1115G4, whose "Up" level is lower than its 28 W nominal). PL1 above that
// level has no effect. Returns the control value to write, or the input to leave it.
inline uint64_t nominalTdpControl(uint64_t control, uint64_t level1, uint64_t level2, int wantMw, uint32_t shift) {
	const uint32_t level = static_cast<uint32_t>(control & 3ULL);
	if ((control & (1ULL << 31)) != 0ULL || level == 0U || level == 3U || wantMw <= 0)
		return control;
	const uint32_t levelMw = raplRawToMilliwatts(static_cast<uint32_t>((level == 1U ? level1 : level2) & 0x7FFFULL), shift);
	return (levelMw != 0U && static_cast<uint32_t>(wantMw) > levelMw) ? (control & ~3ULL) : control;
}

inline int capPl1Mw(int pl1Mw, int bootCapMw) {
	return (bootCapMw > 0 && pl1Mw > bootCapMw) ? bootCapMw : pl1Mw;
}

// Compute automatic PL1 target from silicon MSR_PKG_POWER_INFO TDP rating.
// Only raises up to the chip's own rated TDP (<= 28 W), and returns 0 when
// both MSR and active MCHBAR limits are already at or above that target.
inline uint32_t recommendedAutoPl1Mw(uint32_t tdpInfoMw, uint32_t msrPl1Mw, uint32_t mchPl1Mw) {
	if (tdpInfoMw < 15000U || tdpInfoMw > kRaplPl1MaxMw)
		return 0U;
	const bool msrNeedsBoost = msrPl1Mw > 0U && msrPl1Mw < tdpInfoMw;
	const bool mchNeedsBoost = mchPl1Mw > 0U && mchPl1Mw < tdpInfoMw;
	return (msrNeedsBoost || mchNeedsBoost) ? tdpInfoMw : 0U;
}

// Locate XCPM's HWP write helper in a bounded window after _xcpm_enable_pstate_ctrs.
// Matches Sequoia 15.8.3 (+0x1140) and Tahoe (+0x1190) while refusing ambiguous hits.
inline uint32_t findHwpWriteFunction(const uint8_t *base, size_t bufLen) {
	if (!base) return 0;
	static constexpr uint8_t kPrologue[8] = {
		0x55, 0x48, 0x89, 0xE5, 0x53, 0x50, 0x89, 0xFB
	};
	static constexpr uint8_t kWrMsr774[12] = {
		0x89, 0xF8, 0xC1, 0xEA, 0x18, 0xB9, 0x74, 0x07, 0x00, 0x00, 0x0F, 0x30
	};
	uint32_t found = 0;
	for (uint32_t off = kHwpScanStart; off <= kHwpScanEnd; ++off) {
		if (static_cast<size_t>(off) + kHwpWrOffset + sizeof(kWrMsr774) > bufLen)
			break;
		bool match = true;
		for (size_t i = 0; i < sizeof(kPrologue); ++i) {
			if (base[off + i] != kPrologue[i]) {
				match = false;
				break;
			}
		}
		if (!match) continue;
		for (size_t i = 0; i < sizeof(kWrMsr774); ++i) {
			if (base[off + kHwpWrOffset + i] != kWrMsr774[i]) {
				match = false;
				break;
			}
		}
		if (!match) continue;
		if (found != 0)
			return 0; // Ambiguous match: refuse to route.
		found = off;
	}
	return found;
}

// Update only the EPP byte [31:24] of IA32_HWP_REQUEST / IA32_HWP_REQUEST_PKG.
// Leaves all other fields (min, max, desired, activity window, package control) intact.
inline uint64_t computeHwpRequest(uint64_t current, int eppOverride) {
	if (eppOverride < 0 || eppOverride > 255)
		return current;
	return (current & ~(0xFFULL << 24)) | (static_cast<uint64_t>(eppOverride) << 24);
}

// Intel SDM CPUID.05H.EDX nibble encoding: nibble (cstate + 1) = supported sub-states.
inline bool mwaitHintSupported(uint32_t cpuid05Edx, uint32_t hint) {
	const uint32_t cstateIdx = (hint >> 4) & 0xFU;
	const uint32_t substate  = hint & 0xFU;
	const uint32_t nibbleIdx = cstateIdx + 1U;
	if (nibbleIdx >= 8U)
		return false;
	const uint32_t count = (cpuid05Edx >> (nibbleIdx * 4U)) & 0xFU;
	return substate < count;
}

inline bool isKnownXcpmCStateId(uint32_t id) {
	switch (id) {
	case 100:  // C1
	case 101:  // C1E
	case 300:  // C3
	case 600:  // C6
	case 700:  // C7
	case 701:  // C7s
	case 800:  // C8
	case 900:  // C9
	case 1000: // C10
		return true;
	default:
		return false;
	}
}

struct CStateTuneResult {
	bool valid = false;
	uint32_t enabled = 0;
	uint32_t disabled = 0;
	uint32_t thresholdAdjusted = 0;
};

// Validate and tune _xcpm_cstate_table against hardware CPUID.05H.EDX support.
// Disables unsupported states (e.g. C3 on Tiger Lake) and enables Tiger Lake's
// primary package idle steps (C6, C8, C10) with Apple mobile U-series thresholds.
inline CStateTuneResult tuneCStateTable(CStateEntry *entries, size_t maxEntries, uint32_t cpuid05Edx) {
	CStateTuneResult res {};
	if (!entries || maxEntries < 2)
		return res;

	size_t c1Index = 0;
	for (size_t i = 0; i < maxEntries; ++i) {
		if (!isKnownXcpmCStateId(entries[i].id))
			return res;
		if (entries[i].id == 100 && entries[i].hint == 0x00) {
			c1Index = i;
			break;
		}
	}
	if (c1Index == 0)
		return res;

	res.valid = true;
	for (size_t i = 0; i < c1Index; ++i) {
		CStateEntry &e = entries[i];
		if (!mwaitHintSupported(cpuid05Edx, e.hint)) {
			if (e.enabled != 0) {
				e.enabled = 0;
				++res.disabled;
			}
			continue;
		}
		if (e.hint == 0x60) { // C10
			if (e.enabled == 0) {
				e.enabled = 1;
				++res.enabled;
			}
			if (e.threshold > 2600000ULL) {
				e.threshold = 2600000ULL;
				++res.thresholdAdjusted;
			}
		} else if (e.hint == 0x40) { // C8
			if (e.enabled == 0) {
				e.enabled = 1;
				++res.enabled;
			}
			if (e.threshold > 300000ULL) {
				e.threshold = 300000ULL;
				++res.thresholdAdjusted;
			}
		} else if (e.hint == 0x20) { // C6
			if (e.enabled == 0) {
				e.enabled = 1;
				++res.enabled;
			}
			if (e.threshold > 100000ULL) {
				e.threshold = 100000ULL;
				++res.thresholdAdjusted;
			}
		}
	}
	return res;
}

// Intel Gen12+ (Tiger Lake verified; Alder Lake / Raptor Lake broad support, untested)
// auxiliary PCI functions that lack macOS drivers and otherwise stay in D0,
// blocking Package C8/C10 residency.
inline bool isDriverlessTglD3Device(uint16_t vendor, uint16_t device) {
	if (vendor != 0x8086)
		return false;
	switch (device) {
	// Tiger Lake-U/LP (verified on HP 240 G8: 0x9A03 + 0x9A11)
	case 0x9A03: // DPTF / Processor Thermal (TCPU)
	case 0x9A11: // Gaussian & Neural Accelerator (GNA)
	case 0x9A19: // Image Processing Unit (IPU)
	case 0x9A1B: // Thunderbolt 4 DMA 0
	case 0x9A1D: // Thunderbolt 4 DMA 1
	case 0xA0FC: // Integrated Sensor Hub (ISH)
	// Broad support: Alder Lake / Raptor Lake (untested)
	case 0x461D: // ADL DPTF / TCPU
	case 0x464F: // ADL GNA
	case 0x465D: // ADL IPU
	case 0x463E: // ADL TBT4 DMA 0
	case 0x466D: // ADL TBT4 DMA 1
	case 0x51FC: // ADL-P ISH
	case 0x54FC: // ADL-N ISH
	case 0xA71D: // RPL DPTF / TCPU
	case 0xA74F: // RPL GNA
	case 0xA75D: // RPL IPU
	case 0xA73E: // RPL TBT4 DMA 0
	case 0xA76D: // RPL TBT4 DMA 1
		return true;
	default:
		return false;
	}
}

// Non-root read-only telemetry snapshot exposed via sysctl debug.xepm.sensors.
struct SensorSnapshot {
	uint32_t version;         // 1
	uint32_t flags;           // b0=pkgTemp, b1=coreTemp, b2=raplEnergy, b3=hybridCpu
	int32_t  tjMaxC;          // TjMax in deg C
	int32_t  pkgTempC;        // Package temperature in deg C
	int32_t  coreTempC;       // Current logical CPU temperature in deg C
	uint32_t energyUnitShift; // MSR 0x606 bits [12:8] (1 / 2^shift Joules)
	uint32_t pkgEnergyRaw;    // MSR 0x611 lower 32 bits
	uint32_t iaEnergyRaw;     // MSR 0x639 lower 32 bits
	uint32_t gtEnergyRaw;     // MSR 0x641 lower 32 bits
	uint32_t gtFreqMhz;       // Latest HostRPS requested GT frequency in MHz
	uint32_t cpuCoreType;     // CPUID 0x1A EAX[31:24]: 0x40=P, 0x20=E, 0=uniform
	uint32_t gtActualMhz;     // Latest RPSTAT1 actual GT frequency in MHz (0 = never observed)
	uint64_t timestampNs;     // Monotonic uptime in nanoseconds
};
static_assert(sizeof(SensorSnapshot) == 56, "Unexpected SensorSnapshot ABI size");

constexpr uint32_t kSensorPkgTempValid  = 1U << 0;
constexpr uint32_t kSensorCoreTempValid = 1U << 1;
constexpr uint32_t kSensorRaplValid     = 1U << 2;
constexpr uint32_t kSensorHybridCpu     = 1U << 3;
constexpr uint32_t kSensorGtActualValid = 1U << 4;

// GEN12_RPSTAT1 mirror [19:11] in 50/3 MHz units (same register and decode
// as the tglPowerSerialize record in kern_xe.cpp). 0 = outside the sane range.
inline uint32_t decodeGtActualMhz(uint32_t rpstat1) {
	const uint32_t mhz = ((rpstat1 >> 11) & 0x1FFU) * 50U / 3U;
	return (mhz >= 50U && mhz <= 2000U) ? mhz : 0U;
}

// GEN9_PG_ENABLE (0xA210) bits, matching i915 gen11_rc6_enable().
// i915 ORs render+media+sampler plus HCP/MFX for each VCS that exists, once,
// with forcewake, after RC6 thresholds. The 8-VCS OR is 0x7FFFF. TGL-U G4 has
// one VCS (0x1F). Apple left this register at 4 (sampler only). Never write
// the all-VCS mask from the host RPS callback. Perf-limit reason bit 8 is OTHER.
constexpr uint32_t kGtPgEnableRender = 1U << 0;
constexpr uint32_t kGtPgEnableMedia = 1U << 1;
constexpr uint32_t kGtPgEnableSampler = 1U << 2;
constexpr uint32_t kGtPgEnableAllVcs = 0x7FFFFU;
inline uint32_t gtPgEnableForVcs(unsigned vcsCount) {
	uint32_t pg = kGtPgEnableRender | kGtPgEnableMedia | kGtPgEnableSampler;
	if (vcsCount > 8U) vcsCount = 8U;
	for (unsigned n = 0; n < vcsCount; ++n)
		pg |= (1U << (3U + 2U * n)) | (1U << (4U + 2U * n));
	return pg;
}
inline bool gtPerfLimitReasonOther(uint32_t reasons) { return reasons & (1U << 8); }

inline int32_t decodeTjMaxC(uint64_t tempTargetMsr) {
	const int32_t tj = static_cast<int32_t>((tempTargetMsr >> 16) & 0xFFULL);
	return (tj >= 60 && tj <= 115) ? tj : 100;
}

inline bool decodeThermalTempC(uint64_t thermStatusMsr, int32_t tjMaxC, int32_t &outTempC) {
	if ((thermStatusMsr & (1ULL << 31)) == 0ULL)
		return false;
	const int32_t readout = static_cast<int32_t>((thermStatusMsr >> 16) & 0x7FULL);
	const int32_t temp = tjMaxC - readout;
	if (temp < -20 || temp > 125)
		return false;
	outTempC = temp;
	return true;
}

inline uint32_t raplEnergyUnitShift(uint64_t unitMsr) {
	const uint32_t shift = static_cast<uint32_t>((unitMsr >> 8) & 0x1FULL);
	return (shift >= 1U && shift <= 24U) ? shift : 0U;
}

// Broad support (untested outside TGL-U G4): hybrid Intel P-cores (CPUID 0x1A
// coreType == 0x40, Alder/Raptor Lake) report HWP performance in non-100MHz
// units (highestCap > nominal 100MHz turbo bin). Rescales XCPM's max/desired
// performance bytes proportionally on P-cores while remaining a strict no-op on
// uniform Tiger Lake CPUs (isHybridPCore == false).
inline uint64_t computeHybridHwpRequest(
	uint64_t current, int epp, uint32_t highestCap, uint32_t nominalRatio, bool isHybridPCore) {
	uint64_t next = current;
	if (isHybridPCore && highestCap > nominalRatio && nominalRatio >= 10U && highestCap <= 255U) {
		const uint32_t minPerf = static_cast<uint32_t>(current & 0xFFULL);
		const uint32_t maxPerf = static_cast<uint32_t>((current >> 8) & 0xFFULL);
		const uint32_t desPerf = static_cast<uint32_t>((current >> 16) & 0xFFULL);
		auto rescale = [&](uint32_t v) -> uint32_t {
			if (v == 0U || v >= highestCap)
				return v;
			uint32_t s = (v * highestCap + (nominalRatio / 2U)) / nominalRatio;
			if (s > highestCap) s = highestCap;
			if (s < minPerf) s = minPerf;
			return s;
		};
		const uint32_t newMax = rescale(maxPerf);
		const uint32_t newDes = (desPerf > 0U) ? rescale(desPerf) : 0U;
		next = (next & ~(0xFFFFULL << 8))
			| (static_cast<uint64_t>(newMax & 0xFFU) << 8)
			| (static_cast<uint64_t>(newDes & 0xFFU) << 16);
	}
	if (epp >= 0 && epp <= 255) {
		next = (next & ~(0xFFULL << 24)) | (static_cast<uint64_t>(epp & 0xFF) << 24);
	}
	return next;
}

// Compute Gen12 HostRPS encoded frequency word (50 MHz policy units -> 16.67 MHz
// hardware units at bits [31:23]) with optional active-frame min/max MHz bounds.
// Preserves exact upstream tglHostRPSEncode behavior when minMhz <= 0 && maxMhz <= 0.
inline uint32_t applyGpuFreqBounds(uint32_t requested, uint32_t boost, uint32_t caps, int minMhz, int maxMhz) {
	const uint32_t lo = (caps >> 16) & 255U;
	const uint32_t hi = caps & 255U;
	if (!lo || lo > hi || hi > 85U)
		return 0U;
	uint32_t f = requested > boost ? requested : boost;
	if (minMhz > 0) {
		const uint32_t floorUnits = static_cast<uint32_t>((minMhz + 49) / 50);
		if (floorUnits > f)
			f = floorUnits;
	}
	if (maxMhz > 0) {
		const uint32_t capUnits = static_cast<uint32_t>(maxMhz / 50);
		if (capUnits < f)
			f = capUnits;
	}
	if (f < lo) f = lo;
	if (f > hi) f = hi;
	return (f * 3U) << 23;
}

inline uint32_t applyGpuMinMhzFloor(uint32_t requested, uint32_t boost, uint32_t caps, int minMhz) {
	return applyGpuFreqBounds(requested, boost, caps, minMhz, 0);
}

// Validate live debug.xepm.gpu_min_mhz / gpu_max_mhz values (0 = stock/off, or 100..1250 MHz).
inline bool isValidGpuMinMhz(int mhz) {
	return mhz == 0 || (mhz >= 100 && mhz <= 1250);
}

// Atomic live power profiles exposed via sysctl debug.xepm.profile.
// Values 0..3 are writable presets; -1 is reported after manual overrides.
enum PowerProfileId : int {
	kProfileCustom      = -1,
	kProfileBalanced    = 0,
	kProfilePerformance = 1,
	kProfileQuiet       = 2,
	kProfileGpuFocus    = 3
};

struct PowerProfileSpec {
	int pl1Mw;
	int pp0Policy;
	int pp1Policy;
	int epp;
	int gpuMinMhz;
	int gpuMaxMhz;
};

constexpr bool isValidPowerProfile(int id) {
	return id >= kProfileBalanced && id <= kProfileGpuFocus;
}

// Resolve a preset while respecting package nominal TDP (when known) and safe PL1 bounds.
inline PowerProfileSpec resolvePowerProfile(int id, uint32_t tdpMw) {
	PowerProfileSpec spec { static_cast<int>(kRaplPl1MaxMw), kAutoPp0Policy, kAutoPp1Policy, -1, 0, 0 };
	switch (id) {
	case kProfilePerformance:
		// GPU frequency stays on-demand (no fixed active-frame floor).
		spec = { static_cast<int>(kRaplPl1MaxMw), 8, 28, 64, 0, 0 };
		break;
	case kProfileQuiet:
		spec = { 15000, 16, 12, 192, 0, 0 };
		break;
	case kProfileGpuFocus:
		// GPU frequency stays on-demand (no fixed active-frame floor).
		spec = { static_cast<int>(kRaplPl1MaxMw), 2, 31, 160, 0, 0 };
		break;
	case kProfileBalanced:
	default:
		break;
	}
	// Sustained PL1 follows package TDP. On this i3-1115G4, Linux RAPL
	// (2026-12-14 turbostat) enables PL1 at 15 W for 28 s and PL2 at 35 W
	// for ~2.4 ms. 35 W is the burst, not a sustained ceiling. Unknown TDP
	// stays at the 28 W safe bound. PROCHOT and PL4 still apply.
	const uint32_t pl1Ceiling = (tdpMw >= kRaplPl1MinMw && tdpMw <= kRaplPl1MaxMw)
		? tdpMw
		: kRaplPl1SafeMw;
	if (spec.pl1Mw > static_cast<int>(pl1Ceiling))
		spec.pl1Mw = static_cast<int>(pl1Ceiling);
	if (spec.pl1Mw < static_cast<int>(kRaplPl1MinMw))
		spec.pl1Mw = static_cast<int>(kRaplPl1MinMw);
	if (spec.pl1Mw > static_cast<int>(kRaplPl1MaxMw))
		spec.pl1Mw = static_cast<int>(kRaplPl1MaxMw);
	return spec;
}

// Decode CPUID leaf 1 EAX and match Intel Tiger Lake-U (0x8C) / Tiger Lake-H (0x8D).
constexpr bool isTigerLakeCpu(uint32_t cpuid1Eax) {
	const uint32_t baseFamily = (cpuid1Eax >> 8) & 0xFU;
	const uint32_t extFamily  = (cpuid1Eax >> 20) & 0xFFU;
	const uint32_t family     = (baseFamily == 0xFU) ? (baseFamily + extFamily) : baseFamily;
	const uint32_t baseModel  = (cpuid1Eax >> 4) & 0xFU;
	const uint32_t extModel   = (cpuid1Eax >> 16) & 0xFU;
	const uint32_t model      = (baseFamily == 6U || baseFamily == 0xFU) ? ((extModel << 4) | baseModel) : baseModel;
	return family == 6U && (model == 0x8CU || model == 0x8DU);
}

} // namespace XEPM

#ifdef KERNEL
class KernelPatcher;
bool xePmEnabled();
void xePmInstall(KernelPatcher &patcher);
int  xePmGpuMinMhz();
int  xePmGpuMaxMhz();
bool xePmFenceKickEnabled();
void xePmRecordFenceMiss();
void xePmRecordFenceKick();
void xePmRecordGtFreqMhz(uint32_t mhz);
void xePmRecordGtActualMhz(uint32_t mhz);
#endif

#endif // KERN_XEPM_HPP
