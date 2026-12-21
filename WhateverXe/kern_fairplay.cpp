// FairPlay software key path for Intel iGPU-only systems (local patch port).
// See kern_fairplay.hpp for the reason and the switches.
#include "kern_fairplay.hpp"
#include <Headers/kern_api.hpp>
#include <Headers/kern_patcher.hpp>
#include <Headers/kern_user.hpp>
#include <Headers/kern_util.hpp>
#include <IOKit/IORegistryEntry.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <sys/sysctl.h>
#include <sys/vnode.h>

namespace {
mach_vm_address_t orgCsValidatePage {};
unsigned int patchedPages {};

SYSCTL_UINT(_debug, OID_AUTO, wexgvapatched, CTLFLAG_RD | CTLFLAG_LOCKED, &patchedPages, 0, "");

// void cs_validate_page(vnode_t, memory_object_t, memory_object_offset_t, const void *, int *, int *, int *)
void wrapCsValidatePage(vnode *vp, void *pager, uint64_t pageOffset, const void *data, int *validated, int *tainted,
	int *nx) {
	FunctionCast(wrapCsValidatePage, orgCsValidatePage)(vp, pager, pageOffset, data, validated, tainted, nx);
	if (!vp || !data) return;
	// Cheap byte check first: almost every page in the system ends here.
	const bool hasVpa = lilu_os_memmem(data, PAGE_SIZE, XeFairPlay::BoardIdOriginal, sizeof(XeFairPlay::BoardIdOriginal)) != nullptr;
	const bool hasKe1 = lilu_os_memmem(data, PAGE_SIZE, XeFairPlay::GvaKe1Original, sizeof(XeFairPlay::GvaKe1Original)) != nullptr;
	if (!hasVpa && !hasKe1) return;
	char path[PATH_MAX];
	int length = PATH_MAX;
	if (vn_getpath(vp, path, &length) != 0 || !UserPatcher::matchSharedCachePath(path)) return;
	bool patched = false;
	if (hasVpa && KernelPatcher::findAndReplace(const_cast<void *>(data), PAGE_SIZE, XeFairPlay::BoardIdOriginal,
			sizeof(XeFairPlay::BoardIdOriginal), XeFairPlay::BoardIdPatched, sizeof(XeFairPlay::BoardIdPatched)))
		patched = true;
	if (hasKe1 && KernelPatcher::findAndReplace(const_cast<void *>(data), PAGE_SIZE, XeFairPlay::GvaKe1Original,
			sizeof(XeFairPlay::GvaKe1Original), XeFairPlay::GvaKe1Patched, sizeof(XeFairPlay::GvaKe1Patched)))
		patched = true;
	if (patched)
		__atomic_add_fetch(&patchedPages, 1, __ATOMIC_RELAXED);
}

void install(KernelPatcher &patcher) {
	auto root = IORegistryEntry::fromPath("/", gIODTPlane);
	if (!root) {
		SYSLOG("fairplay", "no device-tree root, hwgva-id not set");
		return;
	}
	root->setProperty("hwgva-id", const_cast<char *>(XeFairPlay::HwGvaId), sizeof(XeFairPlay::HwGvaId));
	root->release();
	KernelPatcher::RouteRequest request {"_cs_validate_page", wrapCsValidatePage, orgCsValidatePage};
	if (!patcher.routeMultipleLong(KernelPatcher::KernelID, &request, 1)) {
		SYSLOG("fairplay", "failed to route cs_validate_page (%d)", patcher.getError());
		patcher.clearError();
		return;
	}
	sysctl_register_oid(&sysctl__debug_wexgvapatched);
	DBGLOG("fairplay", "AppleGVA board-id lookup -> hwgva-id %s", XeFairPlay::HwGvaId);
}
} // namespace

void XeFairPlay::init() {
	if (!wanted(checkKernelArgument("-disablegfxfirmware"), checkKernelArgument("-wexhwgvaid"),
			checkKernelArgument("-wexnohwgvaid")))
		return;
	lilu.onPatcherLoadForce([](void *, KernelPatcher &patcher) { install(patcher); });
}
