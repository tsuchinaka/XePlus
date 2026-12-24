// Tiger Lake-U / UHD G4 opt-in power management profile (-wex-pmg4).
// Adapted from the XE-PM design concept (JulioNectar / retropineaple, WhateverXe #227)
// as an independent clean-room implementation tuned for 15 W shared CPU+iGPU TDP:
// - Enables hardware-verified C6/C8/C10 and disables non-existent C3 in _xcpm_cstate_table.
// - Transitions driverless Tiger Lake auxiliary PCI functions (TCPU, GNA, etc.) to D3hot.
// - Preserves stock XCPM EPP (-1) and Energy-Efficient Turbo by default so CPU boosting
//   does not starve UHD G4 on a 15 W shared-TDP budget, while exposing live sysctl
//   debug.xepm.epp (-1 or 0..255) through a byte-verified HWP write hook.
#include "kern_xepm.hpp"

#include <Headers/kern_api.hpp>
#include <Headers/kern_mach.hpp>
#include <Headers/kern_patcher.hpp>
#include <Headers/kern_util.hpp>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IORegistryEntry.h>
#include <IOKit/IOService.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/sysctl.h>

namespace {

// Read-mostly configuration flags (written only at init or via sysctl).
// Kept on their own 64-byte cache line away from frequently updated IRQ/RPS
// atomic counters below to avoid cross-core MESI false sharing.
alignas(64) int gXpHwp = 0;
int gXpRoute = 0;
int gXpEpp = -1; // -1 = preserve stock XCPM balanced EPP (do not starve UHD G4)
int gXpCstEnabled = 0;
int gXpCstDisabled = 0;
int gXpCstThrAdj = 0;
int gXpD3Count = 0;
int gXpGpuMinMhz = 0;      // 0 = stock HostRPS, or 100..1250 MHz active floor
int gXpGpuMaxMhz = 0;      // 0 = stock RP0 cap, or 100..1250 MHz active ceiling
int gXpProfile = XEPM::kProfileBalanced; // 0=balanced, 1=perf, 2=quiet, 3=gpu, -1=custom
int gXpFenceKick = 1;      // 1 = enabled under -wex-pmg4 (0 = live A/B off)
int gXpCstActive = 1;      // 1 = C6/C8/C10 tuned table active, 0 = original XCPM table restored
int gXpHybridCpu = 0;      // 1 on Intel hybrid P/E CPUs (ADL/RPL broad support, untested)
bool gXpHasLeaf1A = false;
uint32_t gXpNominalRatio = 0;

// Hot IRQ / IOWorkLoop / HostRPS counters (isolated on a dedicated cache line).
alignas(64) int gXpFenceMisses = 0; // flush-notify interrupts that saw no changed stamp
int gXpFenceKicks = 0;              // delayed 200us re-checks that woke IOAccelFenceMachine
uint32_t gXpGtFreqMhz = 0;
uint32_t gXpGtActualMhz = 0;

// Cold C-state backup and RAPL / MCHBAR / Power Plane Policy state.
alignas(64) XEPM::CStateEntry gXpCStateOrig[16] {};
size_t gXpCStateOrigCount = 0;

uint32_t gXpRaplUnitShift = 0;
int gXpPl1Mw = 0;
int gXpPl2Mw = 0;
int gXpRaplFlags = 0;
int gXpPp0Policy = -1;
int gXpPp1Policy = -1;
uint32_t gXpMsrPl1Mw = 0;
uint32_t gXpMsrPl2Mw = 0;
uint32_t gXpMchPl1Mw = 0;
uint32_t gXpMchPl2Mw = 0;
uint32_t gXpTdpMw = 0;
uint32_t gXpMaxMw = 0;
uint32_t gXpMchbarBase = 0;
int gXpPsysMw = 0;
IOMemoryDescriptor *gXpMchDesc = nullptr;
IOMemoryMap *gXpMchMap = nullptr;
volatile uint32_t *gXpMchRapl = nullptr;
bool gXpRaplProbed = false;
int gXpMchPl1Show = 0;     // debug.xepm.mch_pl1_mw, 0 = mirror not reachable
int gXpBootPl1Mw = 0;      // wexpl1=<watts>
uint32_t gXpMchSource = XEPM::kMchSourceNone;
uint32_t gXpMchReg48[2] {};
uint32_t gXpMchUnit[4] {};  // unit word read per source, indexed by kMchSource*
uint32_t gXpMchFirst[2] {}; // limit as found, before any write
bool gXpPl1UserSet = false;
bool gXpPolicyUserSet = false;
int gXpTargetPl1Mw = -1;
int gXpTargetPl2Mw = -1;
int gXpTargetPp0Policy = -1;
int gXpTargetPp1Policy = -1;
int gXpWakeCount = 0;
IONotifier *gXpPmNotifier = nullptr;

using Rdmsr64CarefullyFn   = int (*)(uint32_t msr, uint64_t *val);
using WrmsrCarefullyFn     = int (*)(uint32_t msr, uint64_t val);
using RegSleepWakeFn       = IONotifier *(*)(IOServiceInterestHandler, void *, void *);
using AckSleepWakeFn       = IOReturn (*)(void *);
Rdmsr64CarefullyFn gXpRdmsr64Carefully = nullptr;
WrmsrCarefullyFn   gXpWrmsrCarefully   = nullptr;
RegSleepWakeFn     gXpRegSleepWake     = nullptr;
AckSleepWakeFn     gXpAckSleepWake     = nullptr;

uint32_t gXpFnOffset = 0;
uint32_t gXpMwaitEdx = 0;
bool gXpHwpCap = false;
mach_vm_address_t gXpOrg = 0;
XEPM::CStateEntry **gXpCStateTablePtr = nullptr;
thread_call_t gXpTimer = nullptr;
int gXpPass = 0;
bool gXpSysctlRegistered = false;
bool gXpPerfBootArg = false;

static inline uint64_t xpRdmsr(uint32_t msr) {
	uint32_t lo = 0, hi = 0;
	asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return (static_cast<uint64_t>(hi) << 32) | lo;
}

static inline void xpWrmsr(uint32_t msr, uint64_t val) {
	const uint32_t lo = static_cast<uint32_t>(val & 0xFFFFFFFFULL);
	const uint32_t hi = static_cast<uint32_t>(val >> 32);
	asm volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}

static bool xpRdmsrSafe(uint32_t msr, uint64_t &out) {
	if (!gXpRdmsr64Carefully)
		return false;
	uint64_t v = 0;
	if (gXpRdmsr64Carefully(msr, &v) != 0)
		return false;
	out = v;
	return true;
}

static bool xpWrmsrSafe(uint32_t msr, uint64_t val) {
	if (!gXpWrmsrCarefully)
		return false;
	return gXpWrmsrCarefully(msr, val) == 0;
}

static uint64_t xpReadMchRapl() {
	if (!gXpMchRapl)
		return 0ULL;
	const uint32_t lo = gXpMchRapl[0];
	const uint32_t hi = gXpMchRapl[1];
	return (static_cast<uint64_t>(hi) << 32) | lo;
}

static void xpWriteMchRapl(uint64_t val) {
	if (!gXpMchRapl)
		return;
	gXpMchRapl[0] = static_cast<uint32_t>(val & 0xFFFFFFFFULL);
	gXpMchRapl[1] = static_cast<uint32_t>(val >> 32);
}

static void xpPublishRaplState() {
	auto *root = IORegistryEntry::getRegistryRoot();
	if (!root) return;
	uint32_t state[12] = {
		1U,
		gXpRaplUnitShift,
		gXpMsrPl1Mw,
		gXpMsrPl2Mw,
		gXpMchPl1Mw,
		gXpMchPl2Mw,
		static_cast<uint32_t>(gXpRaplFlags),
		static_cast<uint32_t>(gXpPp0Policy),
		static_cast<uint32_t>(gXpPp1Policy),
		gXpTdpMw,
		gXpMaxMw,
		gXpMchbarBase
	};
	root->setProperty("WEXRaplState", state, static_cast<unsigned>(sizeof(state)));
	const uint64_t mchNow = xpReadMchRapl();
	uint32_t probe[12] = {
		1U,
		gXpMchSource,
		gXpMchReg48[0],
		gXpMchReg48[1],
		gXpMchUnit[XEPM::kMchSourceBridge],
		gXpMchUnit[XEPM::kMchSourceDefault],
		gXpMchUnit[XEPM::kMchSourceThermal],
		gXpMchFirst[0],
		gXpMchFirst[1],
		static_cast<uint32_t>(mchNow),
		static_cast<uint32_t>(mchNow >> 32),
		static_cast<uint32_t>(gXpBootPl1Mw)
	};
	root->setProperty("WEXRaplProbe", probe, static_cast<unsigned>(sizeof(probe)));
}

static void xpRefreshRapl() {
	if (!gXpRaplUnitShift)
		return;
	int flags = gXpMchRapl ? static_cast<int>(XEPM::kRaplMchbarReadyBit) : 0;
	uint64_t msrLim = 0;
	if (xpRdmsrSafe(XEPM::kMsrPkgPowerLimit, msrLim)) {
		gXpMsrPl1Mw = XEPM::raplRawToMilliwatts(static_cast<uint32_t>(msrLim & 0x7FFFULL), gXpRaplUnitShift);
		gXpMsrPl2Mw = XEPM::raplRawToMilliwatts(static_cast<uint32_t>((msrLim >> 32) & 0x7FFFULL), gXpRaplUnitShift);
		if (XEPM::isRaplLocked(msrLim))
			flags |= static_cast<int>(XEPM::kRaplLockMsrBit);
	}
	if (gXpMchRapl) {
		const uint64_t mchLim = xpReadMchRapl();
		if (mchLim != 0xFFFFFFFFFFFFFFFFULL) {
			gXpMchPl1Mw = XEPM::raplRawToMilliwatts(static_cast<uint32_t>(mchLim & 0x7FFFULL), gXpRaplUnitShift);
			gXpMchPl2Mw = XEPM::raplRawToMilliwatts(static_cast<uint32_t>((mchLim >> 32) & 0x7FFFULL), gXpRaplUnitShift);
			if (XEPM::isRaplLocked(mchLim))
				flags |= static_cast<int>(XEPM::kRaplLockMchbarBit);
		}
	}
	uint64_t pp0 = 0, pp1 = 0;
	if (xpRdmsrSafe(XEPM::kMsrPp0Policy, pp0))
		gXpPp0Policy = static_cast<int>(pp0 & 0x1FULL);
	if (xpRdmsrSafe(XEPM::kMsrPp1Policy, pp1))
		gXpPp1Policy = static_cast<int>(pp1 & 0x1FULL);

	uint64_t psys = 0;
	if (xpRdmsrSafe(XEPM::kMsrPlatformPowerLimit, psys))
		gXpPsysMw = static_cast<int>(
			XEPM::raplRawToMilliwatts(static_cast<uint32_t>(psys & 0x7FFFULL), gXpRaplUnitShift));

	gXpRaplFlags = flags;
	gXpMchPl1Show = gXpMchRapl ? static_cast<int>(gXpMchPl1Mw) : 0;
	gXpPl1Mw = static_cast<int>((gXpMchPl1Mw && gXpMchPl1Mw < gXpMsrPl1Mw) ? gXpMchPl1Mw : gXpMsrPl1Mw);
	gXpPl2Mw = static_cast<int>((gXpMchPl2Mw && gXpMchPl2Mw < gXpMsrPl2Mw) ? gXpMchPl2Mw : gXpMsrPl2Mw);
	xpPublishRaplState();
}

// Map the page holding PACKAGE_RAPL_LIMIT and keep it only if its unit register agrees with MSR 0x606.
static bool xpTryMchRapl(uint64_t base, uint32_t source, uint64_t unitMsr) {
	if (gXpMchRapl || !base)
		return false;
	auto *desc = IOMemoryDescriptor::withPhysicalAddress(
		static_cast<IOPhysicalAddress>(base + XEPM::kMchbarPageOffset), 0x1000, kIODirectionInOut);
	if (!desc)
		return false;
	auto *map = desc->map(kIOMapInhibitCache);
	if (map && map->getVirtualAddress()) {
		const auto page = map->getVirtualAddress();
		const uint32_t unit = *reinterpret_cast<volatile uint32_t *>(page + XEPM::kMchbarUnitInPageOff);
		gXpMchUnit[source] = unit;
		auto *regs = reinterpret_cast<volatile uint32_t *>(page + XEPM::kMchbarInPageOff);
		if (XEPM::raplUnitsMatch(unit, unitMsr) && regs[0] != 0xFFFFFFFFU) {
			gXpMchFirst[0] = regs[0];
			gXpMchFirst[1] = regs[1];
			gXpMchDesc = desc;
			gXpMchMap = map;
			gXpMchRapl = regs;
			gXpMchbarBase = static_cast<uint32_t>(base);
			gXpMchSource = source;
			return true;
		}
	}
	if (map) map->release();
	desc->release();
	return false;
}

static void xpInitRapl() {
	if (gXpRaplProbed) {
		xpRefreshRapl();
		return;
	}
	gXpRaplProbed = true;

	uint64_t unitMsr = 0;
	if (!xpRdmsrSafe(XEPM::kMsrRaplPowerUnit, unitMsr))
		return;
	gXpRaplUnitShift = XEPM::raplPowerUnitShift(unitMsr);
	if (!gXpRaplUnitShift)
		return;

	uint64_t infoMsr = 0;
	if (xpRdmsrSafe(XEPM::kMsrPkgPowerInfo, infoMsr)) {
		gXpTdpMw = XEPM::raplRawToMilliwatts(static_cast<uint32_t>(infoMsr & 0x7FFFULL), gXpRaplUnitShift);
		gXpMaxMw = XEPM::raplRawToMilliwatts(static_cast<uint32_t>((infoMsr >> 32) & 0x7FFFULL), gXpRaplUnitShift);
	}

	// PACKAGE_RAPL_LIMIT exists twice (MSR 0x610 and MCHBAR + 0x59A0) and the lower one wins.
	// Try the host bridge register, the DSDT address, then the thermal device BAR.
	OSDictionary *matching = IOService::serviceMatching("IOPCIDevice");
	if (matching) {
		OSIterator *iter = IOService::getMatchingServices(matching);
		matching->release();
		if (iter) {
			bool tglBridge = false;
			uint64_t thermalBase = 0;
			while (OSObject *obj = iter->getNextObject()) {
				auto *dev = OSDynamicCast(IOPCIDevice, obj);
				if (!dev || dev->getBusNumber() != 0 || dev->getFunctionNumber() != 0)
					continue;
				const uint16_t vendor = dev->configRead16(0x00);
				const uint16_t device = dev->configRead16(0x02);
				if (dev->getDeviceNumber() == 0 && XEPM::isTglHostBridge(vendor, device)) {
					gXpMchReg48[0] = dev->configRead32(XEPM::kMchbarCfgOffset);
					gXpMchReg48[1] = dev->configRead32(XEPM::kMchbarCfgOffset + 4);
					tglBridge = XEPM::isTglOnlyHostBridge(vendor, device);
					(void)xpTryMchRapl(XEPM::extractMchbarBase(
						(static_cast<uint64_t>(gXpMchReg48[1]) << 32) | gXpMchReg48[0]),
						XEPM::kMchSourceBridge, unitMsr);
				} else if (dev->getDeviceNumber() == 4 && vendor == 0x8086 && device == 0x9A03 &&
				           (dev->configRead16(0x04) & 2U)) {
					const uint32_t bar = dev->configRead32(0x10);
					if ((bar & 7U) == 4U)
						thermalBase = (static_cast<uint64_t>(dev->configRead32(0x14)) << 32) | (bar & ~0xFU);
				}
			}
			iter->release();
			if (tglBridge) {
				(void)xpTryMchRapl(XEPM::kTglMchbarDefault, XEPM::kMchSourceDefault, unitMsr);
				(void)xpTryMchRapl(thermalBase, XEPM::kMchSourceThermal, unitMsr);
			}
		}
	}

	xpRefreshRapl();
	SYSLOG("xepm", "RAPL ready: mchsrc=%u reg48=%08x:%08x shift=%u msr=%u/%u mW mch=%u/%u mW psys=%d mW flags=0x%x pp0=%d pp1=%d tdp=%u mW",
	       gXpMchSource, gXpMchReg48[1], gXpMchReg48[0], gXpRaplUnitShift, gXpMsrPl1Mw, gXpMsrPl2Mw, gXpMchPl1Mw, gXpMchPl2Mw, gXpPsysMw,
	       gXpRaplFlags, gXpPp0Policy, gXpPp1Policy, gXpTdpMw);
}

static int xpApplyPowerLimit(int pl1Mw, int pl2Mw) {
	if (!gXpRaplUnitShift)
		return ENOTSUP;
	bool wroteAny = false;
	uint64_t msrCur = 0;
	if (xpRdmsrSafe(XEPM::kMsrPkgPowerLimit, msrCur) && !XEPM::isRaplLocked(msrCur)) {
		const uint64_t msrNext = XEPM::computePkgPowerLimit(msrCur, pl1Mw, pl2Mw, gXpRaplUnitShift);
		if (xpWrmsrSafe(XEPM::kMsrPkgPowerLimit, msrNext))
			wroteAny = true;
	}
	if (gXpMchRapl) {
		const uint64_t mchCur = xpReadMchRapl();
		if (mchCur != 0xFFFFFFFFFFFFFFFFULL && !XEPM::isRaplLocked(mchCur)) {
			const uint64_t mchNext = XEPM::computePkgPowerLimit(mchCur, pl1Mw, pl2Mw, gXpRaplUnitShift);
			xpWriteMchRapl(mchNext);
			wroteAny = true;
		}
	}
	xpRefreshRapl();
	return wroteAny ? 0 : EPERM;
}

// wexpl1 only: leave a configurable-TDP level that is below the requested cap.
static void xpSelectNominalTdp() {
	if (!gXpRaplUnitShift || gXpBootPl1Mw <= 0)
		return;
	uint64_t control = 0, level1 = 0, level2 = 0;
	if (!xpRdmsrSafe(XEPM::kMsrConfigTdpControl, control) ||
	    !xpRdmsrSafe(XEPM::kMsrConfigTdpLevel1, level1) ||
	    !xpRdmsrSafe(XEPM::kMsrConfigTdpLevel2, level2))
		return;
	const uint64_t next = XEPM::nominalTdpControl(control, level1, level2, gXpBootPl1Mw, gXpRaplUnitShift);
	const bool wrote = next != control && xpWrmsrSafe(XEPM::kMsrConfigTdpControl, next);
	uint64_t now = control;
	(void)xpRdmsrSafe(XEPM::kMsrConfigTdpControl, now);
	static uint32_t writes = 0;
	if (wrote) ++writes;
	auto *root = IORegistryEntry::getRegistryRoot();
	if (!root) return;
	uint32_t state[6] = {
		1U,
		static_cast<uint32_t>(control),
		static_cast<uint32_t>(now),
		static_cast<uint32_t>(level1),
		static_cast<uint32_t>(level2),
		writes
	};
	root->setProperty("WEXConfigTdp", state, static_cast<unsigned>(sizeof(state)));
}

static void xpAutoApplyRapl() {
	if (!gXpRaplUnitShift)
		return;
	bool changed = false;
	const bool unlocked = !(gXpRaplFlags & static_cast<int>(XEPM::kRaplLockMsrBit | XEPM::kRaplLockMchbarBit));
	if (unlocked) {
		if (gXpPl1UserSet) {
			const bool needPl1 = gXpTargetPl1Mw > 0 &&
				(gXpMsrPl1Mw != static_cast<uint32_t>(gXpTargetPl1Mw) ||
				 (gXpMchPl1Mw != 0 && gXpMchPl1Mw != static_cast<uint32_t>(gXpTargetPl1Mw)));
			const bool needPl2 = gXpTargetPl2Mw > 0 &&
				(gXpMsrPl2Mw != static_cast<uint32_t>(gXpTargetPl2Mw) ||
				 (gXpMchPl2Mw != 0 && gXpMchPl2Mw != static_cast<uint32_t>(gXpTargetPl2Mw)));
			if ((needPl1 || needPl2) &&
			    xpApplyPowerLimit(needPl1 ? gXpTargetPl1Mw : -1, needPl2 ? gXpTargetPl2Mw : -1) == 0)
				changed = true;
		} else {
			const uint32_t targetPl1 = XEPM::recommendedAutoPl1Mw(gXpTdpMw, gXpMsrPl1Mw, gXpMchPl1Mw);
			if (targetPl1 > 0 && xpApplyPowerLimit(static_cast<int>(targetPl1), -1) == 0)
				changed = true;
		}
	}
	const int wantPp0 = (gXpPolicyUserSet && gXpTargetPp0Policy >= 0) ? gXpTargetPp0Policy : XEPM::kAutoPp0Policy;
	const int wantPp1 = (gXpPolicyUserSet && gXpTargetPp1Policy >= 0) ? gXpTargetPp1Policy : XEPM::kAutoPp1Policy;
	if (gXpPp0Policy != wantPp0 &&
	    xpWrmsrSafe(XEPM::kMsrPp0Policy, static_cast<uint64_t>(wantPp0)))
		changed = true;
	if (gXpPp1Policy != wantPp1 &&
	    xpWrmsrSafe(XEPM::kMsrPp1Policy, static_cast<uint64_t>(wantPp1)))
		changed = true;
	if (changed) {
		xpRefreshRapl();
		SYSLOG("xepm", "G4 power applied (profile=%d): msr=%u/%u mW mch=%u/%u mW pp0=%d pp1=%d",
		       gXpProfile, gXpMsrPl1Mw, gXpMsrPl2Mw, gXpMchPl1Mw, gXpMchPl2Mw, gXpPp0Policy, gXpPp1Policy);
	}
}

static IOReturn xpSleepWakeCallback(void *, void *, UInt32 messageType, IOService *, void *messageArgument, vm_size_t) {
	if (messageArgument &&
	    (messageType == kIOMessageCanSystemSleep || messageType == kIOMessageSystemWillSleep)) {
		if (gXpAckSleepWake)
			gXpAckSleepWake(messageArgument);
	} else if (messageType == kIOMessageSystemHasPoweredOn) {
		++gXpWakeCount;
		if (gXpTimer) {
			uint64_t deadline = 0;
			clock_interval_to_deadline(1, kSecondScale, &deadline);
			thread_call_enter_delayed(gXpTimer, deadline);
		}
	}
	return kIOReturnSuccess;
}

static void xpEnsureWakeInterest() {
	if (gXpPmNotifier || !gXpRegSleepWake)
		return;
	gXpPmNotifier = gXpRegSleepWake(xpSleepWakeCallback, nullptr, nullptr);
}

static inline void xpCpuid(uint32_t leaf, uint32_t &eax, uint32_t &ebx, uint32_t &ecx, uint32_t &edx) {
	asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(leaf), "c"(0));
}

static void xpPublishState() {
	auto *root = IORegistryEntry::getRegistryRoot();
	if (!root) return;
	uint32_t profile[8] = {
		1U,
		static_cast<uint32_t>(gXpHwp),
		static_cast<uint32_t>(gXpRoute),
		static_cast<uint32_t>(gXpEpp),
		static_cast<uint32_t>(gXpCstEnabled),
		static_cast<uint32_t>(gXpCstDisabled),
		static_cast<uint32_t>(gXpD3Count),
		gXpFnOffset
	};
	root->setProperty("WEXPowerProfile", profile, static_cast<unsigned>(sizeof(profile)));
}

static void xpWrHwp(uint32_t arg) {
	FunctionCast(xpWrHwp, gXpOrg)(arg);
	if (!gXpHwp) return;
	const int epp = gXpEpp;
	const bool hybrid = (gXpHybridCpu != 0);
	if (!hybrid && (epp < 0 || epp > 255)) return;
	bool isHybridPCore = false;
	uint32_t highestCap = 0;
	if (hybrid && gXpHasLeaf1A) {
		uint32_t a = 0, b = 0, c = 0, d = 0;
		xpCpuid(0x1A, a, b, c, d);
		if (((a >> 24) & 0xFFU) == 0x40U) {
			isHybridPCore = true;
			highestCap = static_cast<uint32_t>(xpRdmsr(XEPM::kMsrHwpCap) & 0xFFULL);
		}
	}
	if (!isHybridPCore && (epp < 0 || epp > 255)) return;
	const uint64_t cur = xpRdmsr(XEPM::kMsrHwpRequest);
	if (!isHybridPCore && (cur & (1ULL << 42))) {
		const uint64_t pkg = xpRdmsr(XEPM::kMsrHwpRequestPkg);
		const uint64_t nextPkg = XEPM::computeHwpRequest(pkg, epp);
		if (nextPkg != pkg)
			xpWrmsr(XEPM::kMsrHwpRequestPkg, nextPkg);
	} else {
		const uint64_t next = XEPM::computeHybridHwpRequest(cur, epp, highestCap, gXpNominalRatio, isHybridPCore);
		if (next != cur)
			xpWrmsr(XEPM::kMsrHwpRequest, next);
	}
}

static int xpSysctlEpp(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req) {
	int val = gXpEpp;
	const int err = sysctl_handle_int(oidp, &val, 0, req);
	if (err || !req->newptr)
		return err;
	if (val < -1 || val > 255)
		return EINVAL;
	gXpEpp = val;
	__atomic_store_n(&gXpProfile, static_cast<int>(XEPM::kProfileCustom), __ATOMIC_RELEASE);
	xpPublishState();
	return 0;
}

static int xpSysctlPl1(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req) {
	xpRefreshRapl();
	int val = gXpPl1Mw;
	const int err = sysctl_handle_int(oidp, &val, 0, req);
	if (err || !req->newptr)
		return err;
	if (val < static_cast<int>(XEPM::kRaplPl1MinMw) || val > static_cast<int>(XEPM::kRaplPl1MaxMw))
		return EINVAL;
	gXpPl1UserSet = true;
	gXpTargetPl1Mw = val;
	__atomic_store_n(&gXpProfile, static_cast<int>(XEPM::kProfileCustom), __ATOMIC_RELEASE);
	return xpApplyPowerLimit(val, -1);
}

static int xpSysctlPl2(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req) {
	xpRefreshRapl();
	int val = gXpPl2Mw;
	const int err = sysctl_handle_int(oidp, &val, 0, req);
	if (err || !req->newptr)
		return err;
	if (val < static_cast<int>(XEPM::kRaplPl2MinMw) || val > static_cast<int>(XEPM::kRaplPl2MaxMw))
		return EINVAL;
	gXpPl1UserSet = true;
	gXpTargetPl2Mw = val;
	__atomic_store_n(&gXpProfile, static_cast<int>(XEPM::kProfileCustom), __ATOMIC_RELEASE);
	return xpApplyPowerLimit(-1, val);
}

static int xpSysctlPolicy(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req) {
	const uint32_t msr = static_cast<uint32_t>(arg2);
	xpRefreshRapl();
	int val = (msr == XEPM::kMsrPp1Policy) ? gXpPp1Policy : gXpPp0Policy;
	const int err = sysctl_handle_int(oidp, &val, 0, req);
	if (err || !req->newptr)
		return err;
	if (XEPM::sanitizePolicyWeight(val) < 0)
		return EINVAL;
	if (!xpWrmsrSafe(msr, static_cast<uint64_t>(val)))
		return ENOTSUP;
	gXpPolicyUserSet = true;
	if (msr == XEPM::kMsrPp1Policy)
		gXpTargetPp1Policy = val;
	else
		gXpTargetPp0Policy = val;
	__atomic_store_n(&gXpProfile, static_cast<int>(XEPM::kProfileCustom), __ATOMIC_RELEASE);
	xpRefreshRapl();
	return 0;
}

static int xpSysctlGpuMinMhz(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
	int val = __atomic_load_n(&gXpGpuMinMhz, __ATOMIC_RELAXED);
	int err = sysctl_handle_int(nullptr, &val, 0, req);
	if (err || !req->newptr)
		return err;
	if (!XEPM::isValidGpuMinMhz(val))
		return EINVAL;
	__atomic_store_n(&gXpGpuMinMhz, val, __ATOMIC_RELEASE);
	__atomic_store_n(&gXpProfile, static_cast<int>(XEPM::kProfileCustom), __ATOMIC_RELEASE);
	SYSLOG("xepm", "gpu_min_mhz updated to %d MHz", val);
	return 0;
}

static int xpSysctlGpuMaxMhz(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
	int val = __atomic_load_n(&gXpGpuMaxMhz, __ATOMIC_RELAXED);
	int err = sysctl_handle_int(nullptr, &val, 0, req);
	if (err || !req->newptr)
		return err;
	if (!XEPM::isValidGpuMinMhz(val))
		return EINVAL;
	__atomic_store_n(&gXpGpuMaxMhz, val, __ATOMIC_RELEASE);
	__atomic_store_n(&gXpProfile, static_cast<int>(XEPM::kProfileCustom), __ATOMIC_RELEASE);
	SYSLOG("xepm", "gpu_max_mhz updated to %d MHz", val);
	return 0;
}

/**
 * Applies a validated preset (`XEPM::kProfile*`) to the global knobs and, when
 * `applyHardware` is true, pushes PL1 and power-plane weights to the MSRs.
 */
static XEPM::PowerProfileSpec xpApplyProfilePreset(int val, bool applyHardware) {
	auto spec = XEPM::resolvePowerProfile(val, gXpTdpMw);
	spec.pl1Mw = XEPM::capPl1Mw(spec.pl1Mw, gXpBootPl1Mw);
	gXpEpp = spec.epp;
	__atomic_store_n(&gXpGpuMinMhz, spec.gpuMinMhz, __ATOMIC_RELEASE);
	__atomic_store_n(&gXpGpuMaxMhz, spec.gpuMaxMhz, __ATOMIC_RELEASE);
	gXpPl1UserSet = (val != XEPM::kProfileBalanced) || gXpBootPl1Mw > 0;
	gXpTargetPl1Mw = spec.pl1Mw;
	gXpPolicyUserSet = (val != XEPM::kProfileBalanced);
	gXpTargetPp0Policy = spec.pp0Policy;
	gXpTargetPp1Policy = spec.pp1Policy;
	if (applyHardware && gXpRaplUnitShift) {
		(void)xpApplyPowerLimit(spec.pl1Mw, -1);
		(void)xpWrmsrSafe(XEPM::kMsrPp0Policy, static_cast<uint64_t>(spec.pp0Policy));
		(void)xpWrmsrSafe(XEPM::kMsrPp1Policy, static_cast<uint64_t>(spec.pp1Policy));
		xpRefreshRapl();
	}
	__atomic_store_n(&gXpProfile, val, __ATOMIC_RELEASE);
	return spec;
}

static int xpSysctlProfile(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
	int val = __atomic_load_n(&gXpProfile, __ATOMIC_RELAXED);
	int err = sysctl_handle_int(nullptr, &val, 0, req);
	if (err || !req->newptr)
		return err;
	if (!XEPM::isValidPowerProfile(val))
		return EINVAL;
	const auto spec = xpApplyProfilePreset(val, true);
	xpPublishState();
	SYSLOG("xepm", "profile=%d applied (pl1=%d mW pp0=%d pp1=%d epp=%d gpu=%d..%d MHz)",
	       val, spec.pl1Mw, spec.pp0Policy, spec.pp1Policy, spec.epp, spec.gpuMinMhz, spec.gpuMaxMhz);
	return 0;
}

static int xpSysctlFenceKick(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
	int val = __atomic_load_n(&gXpFenceKick, __ATOMIC_RELAXED);
	int err = sysctl_handle_int(nullptr, &val, 0, req);
	if (err || !req->newptr)
		return err;
	if (val != 0 && val != 1)
		return EINVAL;
	__atomic_store_n(&gXpFenceKick, val, __ATOMIC_RELEASE);
	SYSLOG("xepm", "fence_kick updated to %d", val);
	return 0;
}

static void xpTuneCStates() {
	if (!gXpCStateTablePtr || !gXpMwaitEdx) return;
	if (!__atomic_load_n(&gXpCstActive, __ATOMIC_RELAXED)) return;
	XEPM::CStateEntry *tbl = *gXpCStateTablePtr;
	if (!tbl) return;
	if (gXpCStateOrigCount == 0) {
		size_t n = 0;
		for (; n < 16; ++n) {
			if (!XEPM::isKnownXcpmCStateId(tbl[n].id)) {
				n = 0;
				break;
			}
			gXpCStateOrig[n] = tbl[n];
			if (tbl[n].id == 100 && tbl[n].hint == 0x00) {
				++n;
				break;
			}
		}
		gXpCStateOrigCount = n;
	}
	XEPM::CStateTuneResult res {};
	if (MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) == KERN_SUCCESS) {
		res = XEPM::tuneCStateTable(tbl, 16, gXpMwaitEdx);
		MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
	}
	if (res.valid) {
		gXpCstEnabled += static_cast<int>(res.enabled);
		gXpCstDisabled += static_cast<int>(res.disabled);
		gXpCstThrAdj += static_cast<int>(res.thresholdAdjusted);
		SYSLOG("xepm", "cstate table tuned: +%u enabled, -%u disabled, %u threshold-adj (mwait=0x%08x)",
		       res.enabled, res.disabled, res.thresholdAdjusted, gXpMwaitEdx);
	}
}

static int xpSysctlCst(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
	int val = __atomic_load_n(&gXpCstActive, __ATOMIC_RELAXED);
	int err = sysctl_handle_int(nullptr, &val, 0, req);
	if (err || !req->newptr)
		return err;
	if (val != 0 && val != 1)
		return EINVAL;
	if (!gXpCStateTablePtr || !*gXpCStateTablePtr || gXpCStateOrigCount == 0)
		return ENOTSUP;
	XEPM::CStateEntry *tbl = *gXpCStateTablePtr;
	if (val == 0) {
		if (MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) == KERN_SUCCESS) {
			for (size_t i = 0; i < gXpCStateOrigCount; ++i)
				tbl[i] = gXpCStateOrig[i];
			MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
		}
		__atomic_store_n(&gXpCstActive, 0, __ATOMIC_RELEASE);
		SYSLOG("xepm", "cstate table restored to original XCPM entries (%zu rows)", gXpCStateOrigCount);
	} else {
		__atomic_store_n(&gXpCstActive, 1, __ATOMIC_RELEASE);
		xpTuneCStates();
	}
	return 0;
}

static int xpSysctlSensors(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
	XEPM::SensorSnapshot snap {};
	snap.version = 1U;
	if (gXpHybridCpu)
		snap.flags |= XEPM::kSensorHybridCpu;
	snap.tjMaxC = 100;
	uint64_t val = 0;
	if (xpRdmsrSafe(XEPM::kMsrTemperatureTarget, val))
		snap.tjMaxC = XEPM::decodeTjMaxC(val);
	if (xpRdmsrSafe(XEPM::kMsrPackageThermStatus, val) &&
	    XEPM::decodeThermalTempC(val, snap.tjMaxC, snap.pkgTempC))
		snap.flags |= XEPM::kSensorPkgTempValid;
	if (xpRdmsrSafe(XEPM::kMsrThermStatus, val) &&
	    XEPM::decodeThermalTempC(val, snap.tjMaxC, snap.coreTempC))
		snap.flags |= XEPM::kSensorCoreTempValid;
	if (xpRdmsrSafe(XEPM::kMsrRaplPowerUnit, val)) {
		const uint32_t eShift = XEPM::raplEnergyUnitShift(val);
		if (eShift) {
			snap.energyUnitShift = eShift;
			uint64_t pkgE = 0, iaE = 0, gtE = 0;
			if (xpRdmsrSafe(XEPM::kMsrPkgEnergyStatus, pkgE)) {
				snap.pkgEnergyRaw = static_cast<uint32_t>(pkgE & 0xFFFFFFFFULL);
				snap.flags |= XEPM::kSensorRaplValid;
			}
			if (xpRdmsrSafe(XEPM::kMsrPp0EnergyStatus, iaE))
				snap.iaEnergyRaw = static_cast<uint32_t>(iaE & 0xFFFFFFFFULL);
			if (xpRdmsrSafe(XEPM::kMsrPp1EnergyStatus, gtE))
				snap.gtEnergyRaw = static_cast<uint32_t>(gtE & 0xFFFFFFFFULL);
		}
	}
	snap.gtFreqMhz = __atomic_load_n(&gXpGtFreqMhz, __ATOMIC_RELAXED);
	snap.gtActualMhz = __atomic_load_n(&gXpGtActualMhz, __ATOMIC_RELAXED);
	if (snap.gtActualMhz)
		snap.flags |= XEPM::kSensorGtActualValid;
	if (gXpHasLeaf1A) {
		uint32_t a = 0, b = 0, c = 0, d = 0;
		xpCpuid(0x1A, a, b, c, d);
		snap.cpuCoreType = (a >> 24) & 0xFFU;
	}
	uint64_t abstime = 0, ns = 0;
	clock_get_uptime(&abstime);
	absolutetime_to_nanoseconds(abstime, &ns);
	snap.timestampNs = ns;
	return SYSCTL_OUT(req, &snap, sizeof(snap));
}

static void xpSleepDriverlessPci() {
	OSDictionary *matching = IOService::serviceMatching("IOPCIDevice");
	if (!matching) return;
	OSIterator *iter = IOService::getMatchingServices(matching);
	matching->release();
	if (!iter) return;

	int d3Count = 0;
	while (OSObject *obj = iter->getNextObject()) {
		auto *dev = OSDynamicCast(IOPCIDevice, obj);
		if (!dev) continue;
		const uint16_t vendor = dev->configRead16(0x00);
		const uint16_t device = dev->configRead16(0x02);
		if (!XEPM::isDriverlessTglD3Device(vendor, device))
			continue;
		// Its BAR carries the RAPL mirror; D3hot would unmap it.
		if (gXpMchSource == XEPM::kMchSourceThermal && device == 0x9A03)
			continue;
		if (dev->getClient() != nullptr || dev->isOpen())
			continue;
		uint8_t pmOff = 0;
		if (!dev->findPCICapability(0x01, &pmOff) || pmOff < 0x40 || pmOff > 0xF8)
			continue;
		const uint16_t pmcsr = dev->configRead16(pmOff + 4);
		if ((pmcsr & 3U) != 3U)
			dev->configWrite16(pmOff + 4, static_cast<uint16_t>((pmcsr & ~3U) | 3U));
		if ((dev->configRead16(pmOff + 4) & 3U) == 3U)
			++d3Count;
	}
	iter->release();
	gXpD3Count = d3Count;
	SYSLOG("xepm", "driverless TGL PCI D3hot confirmed on %d device(s)", d3Count);
}

static void xpApply(thread_call_param_t, thread_call_param_t) {
	if (gXpRoute && gXpHwpCap && !gXpHwp && ((xpRdmsr(XEPM::kMsrPmEnable) & 1ULL) != 0))
		gXpHwp = 1;
	xpTuneCStates();
	xpInitRapl();
	xpSleepDriverlessPci();
	if (gXpPerfBootArg && gXpPass == 0 && (!gXpPl1UserSet || gXpBootPl1Mw > 0) && !gXpPolicyUserSet &&
	    __atomic_load_n(&gXpProfile, __ATOMIC_RELAXED) == XEPM::kProfileBalanced)
		(void)xpApplyProfilePreset(XEPM::kProfilePerformance, false);
	xpSelectNominalTdp();
	xpAutoApplyRapl();
	xpEnsureWakeInterest();
	xpPublishState();
	if (gXpPass == 0 && gXpTimer) {
		gXpPass = 1;
		uint64_t deadline = 0;
		clock_interval_to_deadline(40, kSecondScale, &deadline);
		thread_call_enter_delayed(gXpTimer, deadline);
	}
}

} // namespace

SYSCTL_NODE(_debug, OID_AUTO, xepm, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "WhateverXe G4 power profile");
SYSCTL_INT(_debug_xepm, OID_AUTO, hwp, CTLFLAG_RD | CTLFLAG_LOCKED, &gXpHwp, 0, "HWP hook active");
SYSCTL_PROC(_debug_xepm, OID_AUTO, epp, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, &gXpEpp, 0, xpSysctlEpp, "I", "HWP EPP override (-1=stock, 0..255)");
SYSCTL_INT(_debug_xepm, OID_AUTO, cst_on, CTLFLAG_RD | CTLFLAG_LOCKED, &gXpCstEnabled, 0, "XCPM C-states enabled");
SYSCTL_INT(_debug_xepm, OID_AUTO, cst_off, CTLFLAG_RD | CTLFLAG_LOCKED, &gXpCstDisabled, 0, "XCPM C-states disabled");
SYSCTL_INT(_debug_xepm, OID_AUTO, d3, CTLFLAG_RD | CTLFLAG_LOCKED, &gXpD3Count, 0, "Driverless TGL PCI devices in D3hot");
SYSCTL_INT(_debug_xepm, OID_AUTO, route, CTLFLAG_RD | CTLFLAG_LOCKED, &gXpRoute, 0, "HWP write hook installed");
SYSCTL_PROC(_debug_xepm, OID_AUTO, pl1_mw, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xpSysctlPl1, "I", "RAPL PL1 sustained limit in mW (8000..28000)");
SYSCTL_PROC(_debug_xepm, OID_AUTO, pl2_mw, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xpSysctlPl2, "I", "RAPL PL2 turbo limit in mW (12000..35000)");
SYSCTL_INT(_debug_xepm, OID_AUTO, rapl_flags, CTLFLAG_RD | CTLFLAG_LOCKED, &gXpRaplFlags, 0, "RAPL lock/MCHBAR flags (b0=msrLock, b1=mchLock, b2=mchReady)");
SYSCTL_INT(_debug_xepm, OID_AUTO, mch_pl1_mw, CTLFLAG_RD | CTLFLAG_LOCKED, &gXpMchPl1Show, 0, "PL1 in the MCHBAR mirror in mW (0=mirror not reachable, real cap unknown)");
SYSCTL_INT(_debug_xepm, OID_AUTO, psys_mw, CTLFLAG_RD | CTLFLAG_LOCKED, &gXpPsysMw, 0, "Platform PSYS PL1 limit in mW (read-only)");
SYSCTL_PROC(_debug_xepm, OID_AUTO, pp0_policy, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, XEPM::kMsrPp0Policy, xpSysctlPolicy, "I", "CPU PP0 power plane priority (0..31)");
SYSCTL_PROC(_debug_xepm, OID_AUTO, pp1_policy, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, XEPM::kMsrPp1Policy, xpSysctlPolicy, "I", "iGPU PP1 power plane priority (0..31)");
SYSCTL_PROC(_debug_xepm, OID_AUTO, gpu_min_mhz, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xpSysctlGpuMinMhz, "I", "HostRPS active GT floor in MHz (0=stock, 100..1250)");
SYSCTL_PROC(_debug_xepm, OID_AUTO, gpu_max_mhz, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xpSysctlGpuMaxMhz, "I", "HostRPS active GT ceiling in MHz (0=stock RP0, 100..1250)");
SYSCTL_PROC(_debug_xepm, OID_AUTO, profile, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, nullptr, 0, xpSysctlProfile, "I", "Atomic power profile (0=balanced, 1=perf, 2=quiet, 3=gpu, -1=custom)");
SYSCTL_PROC(_debug_xepm, OID_AUTO, fence_kick, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xpSysctlFenceKick, "I", "IOAccelFenceMachine missed flush-notify recheck (0=off, 1=on)");
SYSCTL_INT(_debug_xepm, OID_AUTO, fence_misses, CTLFLAG_RD | CTLFLAG_LOCKED, &gXpFenceMisses, 0, "Flush-notify interrupts with unchanged stamp cache");
SYSCTL_INT(_debug_xepm, OID_AUTO, fence_kicks, CTLFLAG_RD | CTLFLAG_LOCKED, &gXpFenceKicks, 0, "Delayed 200us stamp rechecks that kicked IOAccelFenceMachine");
SYSCTL_PROC(_debug_xepm, OID_AUTO, cst, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xpSysctlCst, "I", "Live C6/C8/C10 table override (1=tuned, 0=original XCPM)");
SYSCTL_INT(_debug_xepm, OID_AUTO, hybrid, CTLFLAG_RD | CTLFLAG_LOCKED, &gXpHybridCpu, 0, "Intel hybrid P/E CPU detected (broad support, untested)");
SYSCTL_PROC(_debug_xepm, OID_AUTO, sensors, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xpSysctlSensors, "S,xepm_sensors", "Non-root thermal and RAPL energy snapshot (56 bytes)");

int xePmGpuMinMhz() {
	return __atomic_load_n(&gXpGpuMinMhz, __ATOMIC_RELAXED);
}

int xePmGpuMaxMhz() {
	return __atomic_load_n(&gXpGpuMaxMhz, __ATOMIC_RELAXED);
}

bool xePmFenceKickEnabled() {
	return __atomic_load_n(&gXpFenceKick, __ATOMIC_RELAXED) != 0;
}

void xePmRecordFenceMiss() {
	__atomic_fetch_add(&gXpFenceMisses, 1, __ATOMIC_RELAXED);
}

void xePmRecordFenceKick() {
	__atomic_fetch_add(&gXpFenceKicks, 1, __ATOMIC_RELAXED);
}

void xePmRecordGtFreqMhz(uint32_t mhz) {
	__atomic_store_n(&gXpGtFreqMhz, mhz, __ATOMIC_RELAXED);
}

void xePmRecordGtActualMhz(uint32_t mhz) {
	if (mhz)
		__atomic_store_n(&gXpGtActualMhz, mhz, __ATOMIC_RELAXED);
}

bool xePmEnabled() {
	if (checkKernelArgument("-wex-no-pmg4"))
		return false;
	if (checkKernelArgument("-wex-pmg4"))
		return true;
	uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
	xpCpuid(0x01, eax, ebx, ecx, edx);
	return XEPM::isTigerLakeCpu(eax);
}

void xePmInstall(KernelPatcher &patcher) {
	if (!xePmEnabled())
		return;

	gXpPerfBootArg = checkKernelArgument("-wex-perf");

	int bootPl1 = 0;
	if (PE_parse_boot_argn("wexpl1", &bootPl1, sizeof(bootPl1)))
		gXpBootPl1Mw = XEPM::bootPl1Mw(bootPl1);
	if (gXpBootPl1Mw > 0) {
		gXpPl1UserSet = true;
		gXpTargetPl1Mw = gXpBootPl1Mw;
	}

	uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
	xpCpuid(0x00, eax, ebx, ecx, edx);
	const uint32_t maxLeaf = eax;
	gXpHasLeaf1A = (maxLeaf >= 0x1A);

	xpCpuid(0x05, eax, ebx, ecx, edx);
	gXpMwaitEdx = edx;

	xpCpuid(0x06, eax, ebx, ecx, edx);
	gXpHwpCap = (eax & (1U << 7)) != 0;

	if (maxLeaf >= 0x07) {
		xpCpuid(0x07, eax, ebx, ecx, edx);
		gXpHybridCpu = ((edx & (1U << 15)) != 0) ? 1 : 0;
	}
	if (gXpHybridCpu && maxLeaf >= 0x16) {
		xpCpuid(0x16, eax, ebx, ecx, edx);
		const uint32_t maxMhz = ebx & 0xFFFFU;
		if (maxMhz >= 1500U && maxMhz <= 7000U)
			gXpNominalRatio = maxMhz / 100U;
	}

	gXpRdmsr64Carefully = reinterpret_cast<Rdmsr64CarefullyFn>(
		patcher.solveSymbol(KernelPatcher::KernelID, "_rdmsr64_carefully"));
	patcher.clearError();
	gXpWrmsrCarefully = reinterpret_cast<WrmsrCarefullyFn>(
		patcher.solveSymbol(KernelPatcher::KernelID, "_wrmsr_carefully"));
	patcher.clearError();
	gXpRegSleepWake = reinterpret_cast<RegSleepWakeFn>(
		patcher.solveSymbol(KernelPatcher::KernelID, "_registerSleepWakeInterest"));
	patcher.clearError();
	gXpAckSleepWake = reinterpret_cast<AckSleepWakeFn>(
		patcher.solveSymbol(KernelPatcher::KernelID, "_acknowledgeSleepWakeNotification"));
	patcher.clearError();

	gXpCStateTablePtr = reinterpret_cast<XEPM::CStateEntry **>(
		patcher.solveSymbol(KernelPatcher::KernelID, "_xcpm_cstate_table"));
	patcher.clearError();

	const auto pstateCtrs = patcher.solveSymbol(KernelPatcher::KernelID, "_xcpm_enable_pstate_ctrs");
	patcher.clearError();

	if (gXpHwpCap && pstateCtrs) {
		const size_t scanBytes = XEPM::kHwpScanEnd + XEPM::kHwpWrOffset + 12U;
		const uint32_t fnOff = XEPM::findHwpWriteFunction(
			reinterpret_cast<const uint8_t *>(pstateCtrs), scanBytes);
		if (fnOff != 0) {
			gXpOrg = patcher.routeFunction(
				pstateCtrs + fnOff,
				reinterpret_cast<mach_vm_address_t>(xpWrHwp),
				true);
			if (gXpOrg && patcher.getError() == KernelPatcher::Error::NoError) {
				gXpRoute = 1;
				gXpFnOffset = fnOff;
				if ((xpRdmsr(XEPM::kMsrPmEnable) & 1ULL) != 0)
					gXpHwp = 1;
			}
			patcher.clearError();
		}
	}

	if (!gXpSysctlRegistered) {
		sysctl_register_oid(&sysctl__debug_xepm);
		sysctl_register_oid(&sysctl__debug_xepm_hwp);
		sysctl_register_oid(&sysctl__debug_xepm_epp);
		sysctl_register_oid(&sysctl__debug_xepm_cst_on);
		sysctl_register_oid(&sysctl__debug_xepm_cst_off);
		sysctl_register_oid(&sysctl__debug_xepm_d3);
		sysctl_register_oid(&sysctl__debug_xepm_route);
		sysctl_register_oid(&sysctl__debug_xepm_pl1_mw);
		sysctl_register_oid(&sysctl__debug_xepm_pl2_mw);
		sysctl_register_oid(&sysctl__debug_xepm_rapl_flags);
		sysctl_register_oid(&sysctl__debug_xepm_mch_pl1_mw);
		sysctl_register_oid(&sysctl__debug_xepm_psys_mw);
		sysctl_register_oid(&sysctl__debug_xepm_pp0_policy);
		sysctl_register_oid(&sysctl__debug_xepm_pp1_policy);
		sysctl_register_oid(&sysctl__debug_xepm_gpu_min_mhz);
		sysctl_register_oid(&sysctl__debug_xepm_gpu_max_mhz);
		sysctl_register_oid(&sysctl__debug_xepm_profile);
		sysctl_register_oid(&sysctl__debug_xepm_fence_kick);
		sysctl_register_oid(&sysctl__debug_xepm_fence_misses);
		sysctl_register_oid(&sysctl__debug_xepm_fence_kicks);
		sysctl_register_oid(&sysctl__debug_xepm_cst);
		sysctl_register_oid(&sysctl__debug_xepm_hybrid);
		sysctl_register_oid(&sysctl__debug_xepm_sensors);
		gXpSysctlRegistered = true;
	}

	xpPublishState();

	if (!gXpTimer)
		gXpTimer = thread_call_allocate(xpApply, nullptr);
	if (gXpTimer) {
		uint64_t deadline = 0;
		clock_interval_to_deadline(20, kSecondScale, &deadline);
		thread_call_enter_delayed(gXpTimer, deadline);
	}

	SYSLOG("xepm", "-wex-pmg4 installed: route=%d hwp=%d fnOff=0x%x cstatePtr=%d mwait=0x%08x",
	       gXpRoute, gXpHwp, gXpFnOffset, gXpCStateTablePtr != nullptr, gXpMwaitEdx);
}
