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

} // namespace XEPM

#ifdef KERNEL
class KernelPatcher;
void xePmInstall(KernelPatcher &patcher);
#endif

#endif // KERN_XEPM_HPP
