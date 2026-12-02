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

constexpr uint32_t kMsrPmEnable      = 0x770;
constexpr uint32_t kMsrHwpRequestPkg = 0x772;
constexpr uint32_t kMsrHwpRequest    = 0x774;

// Intel RAPL & Power Plane Priority MSRs / Tiger Lake MCHBAR MMIO mirror.
constexpr uint32_t kMsrRaplPowerUnit      = 0x606;
constexpr uint32_t kMsrPkgPowerLimit      = 0x610;
constexpr uint32_t kMsrPkgPowerInfo       = 0x614;
constexpr uint32_t kMsrPp0Policy          = 0x63A;
constexpr uint32_t kMsrPp1Policy          = 0x642;
constexpr uint32_t kMsrPlatformPowerLimit = 0x65C;
constexpr uint32_t kMchbarCfgOffset       = 0x48;
constexpr uint32_t kMchbarRaplOffset      = 0x59A0;
constexpr uint32_t kMchbarPageOffset      = 0x5000;
constexpr uint32_t kMchbarInPageOff       = 0x9A0;

constexpr uint32_t kRaplPl1MinMw     = 8000;  // 8 W safety floor
constexpr uint32_t kRaplPl1MaxMw     = 28000; // 28 W Tiger Lake-U cTDP-up ceiling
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
	case 0x9A02:
	case 0x9A04:
	case 0x9A12:
	case 0x9A14:
	case 0x9A26:
	case 0x9A36:
		return true;
	default:
		return false;
	}
}

// Validate Tiger Lake Host Bridge MCHBAR register (PCI 00:00.0 offset 0x48).
inline uint64_t extractMchbarBase(uint64_t reg48) {
	if ((reg48 & 1ULL) == 0ULL)
		return 0ULL;
	const uint64_t base = reg48 & ~0x7FFFULL;
	if (base == 0ULL || base >= 0x100000000ULL)
		return 0ULL;
	return base;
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

// Tiger Lake-U/LP auxiliary PCI functions that lack macOS drivers and otherwise
// stay in D0, blocking Package C8/C10 residency.
inline bool isDriverlessTglD3Device(uint16_t vendor, uint16_t device) {
	if (vendor != 0x8086)
		return false;
	switch (device) {
	case 0x9A03: // DPTF / Processor Thermal (TCPU)
	case 0x9A11: // Gaussian & Neural Accelerator (GNA)
	case 0x9A19: // Image Processing Unit (IPU)
	case 0x9A1B: // Thunderbolt 4 DMA 0
	case 0x9A1D: // Thunderbolt 4 DMA 1
	case 0xA0FC: // Integrated Sensor Hub (ISH)
		return true;
	default:
		return false;
	}
}

// Compute Gen12 HostRPS encoded frequency word (50 MHz policy units -> 16.67 MHz
// hardware units at bits [31:23]) with an optional active-frame minimum MHz floor.
// Preserves exact upstream tglHostRPSEncode behavior when minMhz <= 0.
inline uint32_t applyGpuMinMhzFloor(uint32_t requested, uint32_t boost, uint32_t caps, int minMhz) {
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
	if (f < lo) f = lo;
	if (f > hi) f = hi;
	return (f * 3U) << 23;
}

// Validate live debug.xepm.gpu_min_mhz values (0 = stock/off, or 100..1250 MHz).
inline bool isValidGpuMinMhz(int mhz) {
	return mhz == 0 || (mhz >= 100 && mhz <= 1250);
}

} // namespace XEPM

#ifdef KERNEL
class KernelPatcher;
void xePmInstall(KernelPatcher &patcher);
int  xePmGpuMinMhz();
bool xePmFenceKickEnabled();
void xePmRecordFenceMiss();
void xePmRecordFenceKick();
#endif

#endif // KERN_XEPM_HPP
