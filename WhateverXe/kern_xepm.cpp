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
#include <IOKit/IORegistryEntry.h>
#include <IOKit/IOService.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <sys/errno.h>
#include <sys/sysctl.h>

namespace {

int gXpHwp = 0;
int gXpRoute = 0;
int gXpEpp = -1; // -1 = preserve stock XCPM balanced EPP (do not starve UHD G4)
int gXpCstEnabled = 0;
int gXpCstDisabled = 0;
int gXpCstThrAdj = 0;
int gXpD3Count = 0;

uint32_t gXpFnOffset = 0;
uint32_t gXpMwaitEdx = 0;
bool gXpHwpCap = false;
mach_vm_address_t gXpOrg = 0;
XEPM::CStateEntry **gXpCStateTablePtr = nullptr;
thread_call_t gXpTimer = nullptr;
int gXpPass = 0;
bool gXpSysctlRegistered = false;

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
	if (epp < 0 || epp > 255) return;
	const uint64_t cur = xpRdmsr(XEPM::kMsrHwpRequest);
	if (cur & (1ULL << 42)) {
		const uint64_t pkg = xpRdmsr(XEPM::kMsrHwpRequestPkg);
		const uint64_t nextPkg = XEPM::computeHwpRequest(pkg, epp);
		if (nextPkg != pkg)
			xpWrmsr(XEPM::kMsrHwpRequestPkg, nextPkg);
	} else {
		const uint64_t next = XEPM::computeHwpRequest(cur, epp);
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
	xpPublishState();
	return 0;
}

static void xpTuneCStates() {
	if (!gXpCStateTablePtr || !gXpMwaitEdx) return;
	XEPM::CStateEntry *tbl = *gXpCStateTablePtr;
	if (!tbl) return;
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
	xpSleepDriverlessPci();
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

void xePmInstall(KernelPatcher &patcher) {
	if (!checkKernelArgument("-wex-pmg4"))
		return;

	uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
	xpCpuid(0x05, eax, ebx, ecx, edx);
	gXpMwaitEdx = edx;

	xpCpuid(0x06, eax, ebx, ecx, edx);
	gXpHwpCap = (eax & (1U << 7)) != 0;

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
