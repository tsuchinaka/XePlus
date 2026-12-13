// Clean-room Tiger Lake (Gen12) HDMI/DP Display Audio support for AppleHDA.
// BSD-3-Clause.
//
// Brings up the Intel Tiger Lake Display Audio codec (0x80862812 at HDA addr 2)
// safely alongside analog codecs (such as Realtek ALC236 at HDA addr 0):
//  1. Acquires one balanced PG3 reference through AppleIntelPowerWell (never
//     writing PWR_WELL_CTL2 behind Apple's power-well bookkeeping).
//  2. Repairs broken TGL BIOS AUD_FREQ_CNTRL (0x9010 -> 0x8010), sets
//     AUDIO_PIN_BUF_CTL bit 31, clears HDEF CGCTL MISCBDCGE during CRST, and
//     pulses HSW_AUD_CHICKENBIT bit 15 strictly when PG3 is verified powered
//     (clearing bit 15 immediately after reset so S0ix sleep/wake stays clean).
//  3. Enables AppleHDAFunctionGroup discovery and generic widget PCM caps
//     strictly for Intel 0x8086xxxx codecs (leaving analog codecs untouched).
//  4. Maps Gen12 TRANS_DDI_FUNC_CTL to the true TGL codec pin (Combo A/B/C +
//     TC1..TC6), writes ELD v2 with HDMI or DP connection type, and binds the
//     active converter/pin with the matching HDMI CEA-861 or DP SDP InfoFrame.

#include "kern_tgl_hdmi_audio.hpp"
#include "kern_tgl_hdmi_audio_model.hpp"

#include <Headers/kern_api.hpp>
#include <Headers/kern_mach.hpp>
#include <Headers/kern_util.hpp>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <IOKit/pci/IOPCIDevice.h>

namespace {

using namespace TGLHDMIAudioModel;

static const char *kHdaControllerPaths[] {
	"/System/Library/Extensions/AppleHDA.kext/Contents/PlugIns/AppleHDAController.kext/Contents/MacOS/AppleHDAController"
};
static const char *kHdaMainPaths[] {
	"/System/Library/Extensions/AppleHDA.kext/Contents/MacOS/AppleHDA"
};

static KernelPatcher::KextInfo kHdaKexts[] {
	{ "com.apple.driver.AppleHDAController", kHdaControllerPaths, arrsize(kHdaControllerPaths), {true}, {}, KernelPatcher::KextInfo::Unloaded },
	{ "com.apple.driver.AppleHDA",           kHdaMainPaths,       arrsize(kHdaMainPaths),       {true}, {}, KernelPatcher::KextInfo::Unloaded }
};

static bool gActive {};
static IOPCIDevice *gGpu {};
static bool gPg3Held {};
static bool gControllerReady {};
static bool gMainReady {};
static bool gFbReady {};

static mach_vm_address_t gOrgSetupRes {};
static mach_vm_address_t gOrgPowerInit {};
static mach_vm_address_t gEnablePG {};
static mach_vm_address_t gFbGetDDC {};
static mach_vm_address_t gFbSetAudioProps {};
static mach_vm_address_t gExecCmdFn {};
static mach_vm_address_t gOrgResetCtrl {};
static mach_vm_address_t gOrgEdidValid {};
static mach_vm_address_t gOrgFbEvent {};
static mach_vm_address_t gOrgCGStart {};
static mach_vm_address_t gOrgEngPStart {};
static mach_vm_address_t gOrgCanDiscover {};
static mach_vm_address_t gOrgConstructDiscover {};

// Static telemetry and small buffers (keeps kernel stack frames tiny).
static uint32_t gResetRec[9] {};      // {calls, wakes, pwrCtl2, freqBefore, freqAfter, pinBuf, chickBefore, chickAfter, waitMs}
static uint32_t gPg3Rec[5] {};        // {pwrBefore, pwrAfter, freqBefore, freqAfter, pinBufAfter}
static uint32_t gCodecTable[6 + 24 * 4] {};
static bool     gCodecProbed {};
static uint64_t gDiscoverRec[8] {};
static uint64_t gCvtRec[1 + 8 * 3] {};
static uint32_t gPathRec[11] {};
static uint32_t gAllPinsRec[7] {};
static uint32_t gPinRec[7] {};
static uint32_t gEldRec[8] {};
static uint32_t gRouteRec[13] {};
static uint32_t gResetPub[9] {};
static uint32_t gAllPinsPub[7] {};
static uint32_t gPinPub[7] {};
static uint32_t gEldPub[8] {};
static uint32_t gRoutePub[13] {};
static uint64_t gDiscoverPub[8] {};
static bool     gHasResetPub {};
static bool     gHasAllPinsPub {};
static bool     gHasPinPub {};
static bool     gHasEldPub {};
static bool     gHasRoutePub {};
static bool     gHasDiscoverPub {};

static IOLock *gAudioLock {};
static IOMemoryMap *gBar0Map {};
static volatile uint8_t *gBar0Base {};

static uint8_t  gPipeEdid[4][256] {};
static uint32_t gPipeEdidLen[4] {};
static uint32_t gPipeEldHash[4] {};
static uint8_t  gPinHdmiMode[16] {};
static uint8_t  gEdidCopy[256] {};
static uint32_t gEdidLen {};
static bool     gLastHdmiMode {true};

static void publishBytes(const char *key, const void *bytes, unsigned length) {
	if (auto root = IORegistryEntry::getRegistryRoot())
		root->setProperty(key, const_cast<void *>(bytes), length);
}

template <typename T, size_t N>
static void publishIfChanged(const char *key, const T (&cur)[N], T (&prev)[N], bool &sent) {
	if (!sent || memcmp(cur, prev, sizeof(cur)) != 0) {
		memcpy(prev, cur, sizeof(cur));
		sent = true;
		publishBytes(key, cur, static_cast<unsigned>(sizeof(cur)));
	}
}

static uint32_t fnv1a32(const uint8_t *buf, uint32_t len) {
	uint32_t h = 2166136261U;
	for (uint32_t i = 0; i < len; ++i) {
		h ^= buf[i];
		h *= 16777619U;
	}
	return h;
}

static void publishBool(const char *key, bool value) {
	if (auto root = IORegistryEntry::getRegistryRoot())
		root->setProperty(key, value);
}

static uint32_t readPropU32(IOService *svc, const char *key, uint32_t fallback = 0) {
	if (!svc) return fallback;
	if (auto num = OSDynamicCast(OSNumber, svc->getProperty(key)))
		return num->unsigned32BitValue();
	return fallback;
}

static bool isClass(IOService *svc, const char *name) {
	return svc && svc->getMetaClass() && !strcmp(svc->getMetaClass()->getClassName(), name);
}

static IOPCIDevice *gpuOf(IOService *fb) {
	for (IOService *p = fb; p; p = p->getProvider()) {
		if (auto pci = OSDynamicCast(IOPCIDevice, p)) return pci;
	}
	return gGpu;
}

static volatile uint8_t *gpuMmioBase(IOPCIDevice *pci) {
	auto cached = __atomic_load_n(&gBar0Base, __ATOMIC_ACQUIRE);
	if (cached) return cached;
	IOPCIDevice *dev = pci ? pci : gGpu;
	if (!dev || !gAudioLock) return nullptr;
	IOLockLock(gAudioLock);
	cached = gBar0Base;
	if (!cached) {
		if (auto map = dev->mapDeviceMemoryWithRegister(0x10U, kIOMapInhibitCache)) {
			if (map->getLength() >= 0x70000U && map->getVirtualAddress()) {
				gBar0Map = map;
				cached = reinterpret_cast<volatile uint8_t *>(map->getVirtualAddress());
				__atomic_store_n(&gBar0Base, cached, __ATOMIC_RELEASE);
			} else {
				map->release();
			}
		}
	}
	IOLockUnlock(gAudioLock);
	return cached;
}

static bool readPipeAndDdi(IOService *fb, uint32_t &outPipe, uint32_t &outDdi) {
	if (!fb) return false;
	auto pipeData = OSDynamicCast(OSData, fb->getProperty("AAPL,DisplayPipe"));
	if (!pipeData || pipeData->getLength() < 4U) return false;
	uint32_t pipe = 0;
	memcpy(&pipe, pipeData->getBytesNoCopy(), 4U);
	if (pipe > 3U) return false;
	auto b = gpuMmioBase(gpuOf(fb));
	if (!b) return false;
	outPipe = pipe;
	outDdi = *reinterpret_cast<volatile uint32_t *>(b + kRegTransDdiBase + kRegTransDdiStride * pipe);
	return true;
}

// Find ONLY the Intel Display Audio IOHDACodecDevice child (never Realtek/analog).
static IOService *findIntelCodecDevice(IOService *controller, uint32_t &outCad) {
	if (!controller) return nullptr;
	IOService *found = nullptr;
	if (auto it = controller->getChildIterator(gIOServicePlane)) {
		while (auto obj = it->getNextObject()) {
			auto svc = OSDynamicCast(IOService, obj);
			if (!isClass(svc, "IOHDACodecDevice")) continue;
			const uint32_t vendor = readPropU32(svc, "IOHDACodecVendorID", 0);
			const uint32_t cad = readPropU32(svc, "IOHDACodecAddress", 0xFFU);
			if (isIntelCodecVendor(vendor) || (vendor == 0 && cad == 2U)) {
				outCad = cad & 0xFU;
				found = svc;
				break;
			}
		}
		it->release();
	}
	return found;
}

static bool codecCommand(uint32_t nid, uint32_t verb, uint32_t payload, uint32_t &resp) {
	resp = 0xFFFFFFFFU;
	if (!gExecCmdFn) return false;
	IOService *controller = nullptr;
	if (auto match = IOService::serviceMatching("AppleHDAController")) {
		if (auto it = IOService::getMatchingServices(match)) {
			controller = OSDynamicCast(IOService, it->getNextObject());
			if (controller) controller->retain();
			it->release();
		}
		match->release();
	}
	if (!controller) return false;
	bool ok = false;
	uint32_t cad = 2U;
	if (auto device = findIntelCodecDevice(controller, cad)) {
		using ExecFn = IOReturn (*)(IOService *, IOService *, uint32_t, uint32_t *);
		const uint32_t cmd = (cad << 28) | ((nid & 0xFFU) << 20) | ((verb & 0xFFFU) << 8) | (payload & 0xFFU);
		ok = reinterpret_cast<ExecFn>(gExecCmdFn)(controller, device, cmd, &resp) == kIOReturnSuccess;
	}
	controller->release();
	return ok;
}

static bool codecGet(uint32_t nid, uint32_t verb, uint32_t payload, uint32_t &resp) {
	return codecCommand(nid, verb, payload, resp);
}

static bool codecSet(uint32_t nid, uint32_t verb, uint32_t payload) {
	switch (verb) {
		case 0x701U: case 0x707U: case 0x3B0U: case 0x72DU:
		case 0x734U: case 0x730U: case 0x731U: case 0x732U: case 0x781U:
			break;
		default:
			return false;
	}
	uint32_t ignored = 0;
	return codecCommand(nid, verb, payload, ignored);
}

// ---- 1. Safe display-audio prep around AppleHDAController::resetAudioController ----

static void repairFreqAndPinBuf(volatile uint8_t *base, uint32_t &freqBefore, uint32_t &freqAfter, uint32_t &pinBufAfter) {
	auto freqReg = reinterpret_cast<volatile uint32_t *>(base + kRegAudFreqCntrl);
	freqBefore = *freqReg;
	const uint32_t repaired = repairAudFreqCntrl(freqBefore);
	if (repaired != freqBefore) *freqReg = repaired;
	freqAfter = *freqReg;

	auto pinBufReg = reinterpret_cast<volatile uint32_t *>(base + kRegAudioPinBufCtl);
	const uint32_t pb = *pinBufReg;
	if (pb != 0xFFFFFFFFU && !(pb & 0x80000000U)) *pinBufReg = pb | 0x80000000U;
	pinBufAfter = *pinBufReg;
}

static IOReturn wrapResetAudioController(void *self, bool arg1, bool arg2) {
	gResetRec[0]++;
	volatile uint8_t *base = nullptr;
	IOPCIDevice *hdef = self ? OSDynamicCast(IOPCIDevice, static_cast<IOService *>(self)->getProvider()) : nullptr;
	bool woke = false;
	bool clearedMiscBdcge = false;
	uint32_t savedCgctl = 0;
	uint32_t chickOrig = 0;

	if (gActive && (base = gpuMmioBase(gGpu)) != nullptr) {
		uint32_t pwr2 = *reinterpret_cast<volatile uint32_t *>(base + kRegPwrWellCtl2);
		// If AppleHDAController raced slightly ahead of AppleIntelPowerWell::init,
		// wait bounded up to 1500 ms for the framebuffer's PG3 reference to come up.
		uint32_t waitedMs = 0;
		while (!pg3Powered(pwr2) && !__atomic_load_n(&gPg3Held, __ATOMIC_ACQUIRE) && waitedMs < 1500U) {
			IOSleep(10);
			waitedMs += 10U;
			pwr2 = *reinterpret_cast<volatile uint32_t *>(base + kRegPwrWellCtl2);
		}
		gResetRec[8] = waitedMs;
		gResetRec[2] = pwr2;
		// Only wake the display codec when PG3 is verified powered ON;
		// waking while PG3 is off creates an unresponsive codec husk.
		if (pg3Powered(pwr2)) {
			repairFreqAndPinBuf(base, gResetRec[3], gResetRec[4], gResetRec[5]);
			if (hdef) {
				// Issue #296: set HDEF TCSEL (PCI cfg 0x44 bits 2:0) = 7 before
				// AppleHDAController reset so codec 2 enumerates cleanly.
				const uint8_t tcsel = hdef->configRead8(kPciRegTcsel);
				if (tcsel != 0xFFU && (tcsel & kTcselMask) != kTcselMask)
					hdef->configWrite8(kPciRegTcsel, patchTcsel(tcsel));
				savedCgctl = hdef->configRead32(kPciRegCgctl);
				if (savedCgctl != 0xFFFFFFFFU && (savedCgctl & kCgctlMiscBdcge)) {
					hdef->configWrite32(kPciRegCgctl, savedCgctl & ~kCgctlMiscBdcge);
					clearedMiscBdcge = true;
				}
			}
			auto chickReg = reinterpret_cast<volatile uint32_t *>(base + kRegAudChickenBit);
			chickOrig = *chickReg;
			gResetRec[6] = chickOrig;
			if (chickOrig != 0xFFFFFFFFU) {
				*chickReg = chickOrig & ~(1U << 15);
				IODelay(1000);
				*chickReg = (*chickReg) | (1U << 15);
				IODelay(1000);
				woke = true;
				gResetRec[1]++;
			}
		}
	}

	const IOReturn ret = FunctionCast(wrapResetAudioController, gOrgResetCtrl)(self, arg1, arg2);

	if (woke && base) {
		// Always clear bit 15 after controller reset so S0ix sleep/wake is unaffected.
		auto chickReg = reinterpret_cast<volatile uint32_t *>(base + kRegAudChickenBit);
		*chickReg = (*chickReg) & ~(1U << 15);
		gResetRec[7] = *chickReg;
	}
	if (clearedMiscBdcge && hdef) {
		hdef->configWrite32(kPciRegCgctl, savedCgctl);
	}
	publishIfChanged("TGLHDMIAudioReset", gResetRec, gResetPub, gHasResetPub);
	return ret;
}

// ---- 2. Framebuffer external display audio flag ----

static void cacheEdidForFb(IOService *fb, const uint8_t *baseBlock, const uint8_t *extBlock) {
	if (!extBlock || !gAudioLock) return;
	uint8_t combined[256] {};
	if (baseBlock) memcpy(combined, baseBlock, 128U);
	memcpy(combined + 128U, extBlock, 128U);
	uint32_t pipe = UINT32_MAX;
	if (fb) {
		if (auto pipeData = OSDynamicCast(OSData, fb->getProperty("AAPL,DisplayPipe"))) {
			if (pipeData->getLength() >= 4U) {
				uint32_t p = 0;
				memcpy(&p, pipeData->getBytesNoCopy(), 4U);
				if (p <= 3U) pipe = p;
			}
		}
	}
	IOLockLock(gAudioLock);
	memcpy(gEdidCopy, combined, 256U);
	gEdidLen = 256U;
	if (pipe <= 3U) {
		memcpy(gPipeEdid[pipe], combined, 256U);
		gPipeEdidLen[pipe] = 256U;
	}
	IOLockUnlock(gAudioLock);
}

static uint64_t wrapSetupDisplayResources(void *fb) {
	const uint64_t r = FunctionCast(wrapSetupDisplayResources, gOrgSetupRes)(fb);
	auto obj = static_cast<OSObject *>(fb);
	if (!gActive || !fb || obj->getMetaClass()->getClassSize() < 0x4A10U) return r;
	auto p = static_cast<uint8_t *>(fb);
	const bool isExternal = p[0x1E2] != 0;
	if (isExternal && gFbGetDDC) {
		const int32_t entry = *reinterpret_cast<int32_t *>(p + 0x3FD8);
		void *path = *reinterpret_cast<void **>(p + (entry == -1 ? 0x49F0 : 0x4A08));
		if (path) {
			uint8_t baseBlk[128] {};
			uint8_t extBlk[128] {};
			uint64_t extLen = sizeof(extBlk);
			using DDCFn = uint32_t (*)(void *, uint32_t, uint8_t *, uint64_t *, uint32_t, void *);
			auto getDDC = reinterpret_cast<DDCFn>(gFbGetDDC);
			if (getDDC(fb, 2U, extBlk, &extLen, 0U, path) == 0U && extLen >= 128U) {
				const uint32_t flags = parseCeaAudioFlags(extBlk, static_cast<uint32_t>(extLen));
				// Accept CEA basic audio (bit 0) for both HDMI and DisplayPort sinks.
				if (flags & 1U) p[0x424C] = 1;
				if (p[0x424C]) {
					uint64_t baseLen = sizeof(baseBlk);
					const bool haveBase = getDDC(fb, 0U, baseBlk, &baseLen, 0U, path) == 0U && baseLen >= 128U;
					cacheEdidForFb(static_cast<IOService *>(fb), haveBase ? baseBlk : nullptr, extBlk);
				}
			}
		}
	}
	if (isExternal && p[0x424C] && gFbSetAudioProps) {
		reinterpret_cast<uint64_t (*)(void *)>(gFbSetAudioProps)(fb);
	}
	return r;
}

// ---- 3. Intel codec widget probe, discovery, and converter PCM caps ----

static void probeIntelCodec() {
	if (gCodecProbed) return;
	gCodecProbed = true;
	if (!gExecCmdFn) { gCodecTable[0] = 2; return; }
	codecGet(0U, 0xF00U, 0x04U, gCodecTable[2]);
	if (!codecGet(1U, 0xF00U, 0x04U, gCodecTable[3]) || gCodecTable[3] == 0xFFFFFFFFU) {
		gCodecTable[0] = 3;
		publishBytes("TGLHDMIAudioCodec", gCodecTable, sizeof(gCodecTable));
		return;
	}
	codecGet(2U, 0xF81U, 0U, gCodecTable[4]);
	const uint32_t start = (gCodecTable[3] >> 16) & 0xFFU;
	const uint32_t count = gCodecTable[3] & 0xFFU;
	for (uint32_t i = 0; i < count && i < 24U; ++i) {
		const uint32_t nid = start + i;
		uint32_t *e = gCodecTable + 6U + i * 4U;
		e[0] = nid;
		codecGet(nid, 0xF00U, 0x09U, e[1]);
		if (((e[1] >> 20) & 0xFU) == 4U) {
			codecGet(nid, 0xF1CU, 0U, e[2]);
			codecGet(nid, 0xF00U, 0x0CU, e[3]);
		}
	}
	gCodecTable[0] = 1;
	publishBytes("TGLHDMIAudioCodec", gCodecTable, sizeof(gCodecTable));
}

constexpr size_t kFgSlotVendor    = 0x158U;
constexpr size_t kFgSlotGetWidget = 0x218U;
constexpr size_t kFgSlotCanDisc   = 0x230U;
constexpr size_t kFgSlotBuildDisc = 0x238U;

static uint32_t fgVendorId(void *fg) {
	auto vt = *reinterpret_cast<uintptr_t **>(fg);
	return reinterpret_cast<uint32_t (*)(void *)>(vt[kFgSlotVendor / 8U])(fg);
}

static void populateConverterCaps(void *fg) {
	if (gCvtRec[0] || gCodecTable[0] != 1U) return;
	auto vt = *reinterpret_cast<uintptr_t **>(fg);
	auto getWidget = reinterpret_cast<uint8_t *(*)(void *, uint16_t)>(vt[kFgSlotGetWidget / 8U]);
	uint32_t n = 0;
	for (uint32_t i = 0; i < 24U && n < 8U; ++i) {
		const uint32_t *e = gCodecTable + 6U + i * 4U;
		if (!e[0] || e[1] == 0xFFFFFFFFU || ((e[1] >> 20) & 0xFU) != 0U) continue;
		auto w = getWidget(fg, static_cast<uint16_t>(e[0]));
		if (!w || *reinterpret_cast<uint32_t *>(w + 0x20) != 0U) continue;
		uint32_t pcm = 0, fmts = 0;
		if (!codecGet(e[0], 0xF00U, 0x0AU, pcm) || !codecGet(e[0], 0xF00U, 0x0BU, fmts) ||
		    !pcm || pcm == 0xFFFFFFFFU) continue;
		uint64_t *r = gCvtRec + 1U + n * 3U;
		r[0] = e[0] | (static_cast<uint64_t>(*reinterpret_cast<uint32_t *>(w + 0x28)) << 8) |
		       (static_cast<uint64_t>(*reinterpret_cast<uint32_t *>(w + 0x64)) << 40);
		*reinterpret_cast<uint32_t *>(w + 0x64) = 0xFFFFFFFFU;
		*reinterpret_cast<uint32_t *>(w + 0x28) = pcm;
		*reinterpret_cast<uint32_t *>(w + 0x2C) = fmts;
		r[1] = pcm;
		r[2] = fmts;
		++n;
	}
	gCvtRec[0] = n ? n : UINT64_MAX;
}

static bool wrapCanDiscover(void *fg) {
	bool r = FunctionCast(wrapCanDiscover, gOrgCanDiscover)(fg);
	const uint32_t vendor = fgVendorId(fg);
	if (gActive && isIntelCodecVendor(vendor)) {
		probeIntelCodec();
		populateConverterCaps(fg);
		if (!r) { r = true; gDiscoverRec[7]++; }
	}
	gDiscoverRec[1]++;
	gDiscoverRec[2] = vendor;
	gDiscoverRec[3] = r;
	publishIfChanged("TGLHDMIAudioDiscover", gDiscoverRec, gDiscoverPub, gHasDiscoverPub);
	return r;
}

static OSArray *buildTglPathMap() {
	if (gCodecTable[0] != 1U) return nullptr;
	uint32_t cvts[8] {}, pins[16] {};
	uint32_t ncvt = 0, npin = 0;
	for (uint32_t i = 0; i < 24U; ++i) {
		const uint32_t *e = gCodecTable + 6U + i * 4U;
		if (!e[0] || e[1] == 0xFFFFFFFFU) continue;
		const uint32_t type = (e[1] >> 20) & 0xFU;
		const uint32_t digital = (e[1] >> 9) & 1U;
		if (type == 0U && digital && ncvt < 8U) cvts[ncvt++] = e[0];
		if (type == 4U && digital && npin < 16U) pins[npin++] = e[0];
	}
	if (!ncvt || !npin) return nullptr;

	uint32_t order[16] {};
	uint32_t n = 0;
	auto addPin = [&](uint32_t pin) {
		for (uint32_t i = 0; i < n; ++i) if (order[i] == pin) return;
		for (uint32_t i = 0; i < npin; ++i) if (pins[i] == pin && n < 16U) { order[n++] = pin; return; }
	};

	// 1. Framebuffer-advertised pins first.
	if (auto match = IOService::serviceMatching("AppleIntelFramebuffer")) {
		if (auto it = IOService::getMatchingServices(match)) {
			while (auto obj = it->getNextObject()) {
				if (auto fb = OSDynamicCast(IOService, obj)) {
					if (auto d = OSDynamicCast(OSData, fb->getProperty("audio-codec-info"))) {
						if (d->getLength() >= 3U) {
							auto b = static_cast<const uint8_t *>(d->getBytesNoCopy());
							if (b[2]) addPin(b[2]);
						}
					}
				}
			}
			it->release();
		}
		match->release();
	}
	// 2. Native Tiger Lake Combo HDMI pins (DDI B=0x06, C=0x08) and Type-C pins (0x0A..0x0D).
	addPin(0x06U);
	addPin(0x08U);
	for (uint32_t p = 0x0AU; p <= 0x0DU; ++p) addPin(p);
	for (uint32_t i = 0; i < npin; ++i) addPin(pins[i]);

	const uint32_t pairs = n < ncvt ? n : ncvt;
	auto paths = OSArray::withCapacity(pairs);
	if (!paths) return nullptr;

	auto makeNode = [](uint32_t nid) -> OSDictionary * {
		auto d = OSDictionary::withCapacity(5);
		if (!d) return nullptr;
		auto put = [&](const char *k, uint32_t v) {
			if (auto num = OSNumber::withNumber(v, 32)) { d->setObject(k, num); num->release(); }
		};
		put("NodeID", nid);
		put("MinimumSampleRate", 32000U);
		put("MaximumSampleRate", 192000U);
		put("MinimumBitDepth", 16U);
		put("MaximumBitDepth", 24U);
		return d;
	};

	for (uint32_t i = 0; i < pairs; ++i) {
		auto path = OSArray::withCapacity(2);
		auto alt = OSArray::withCapacity(1);
		auto set = OSArray::withCapacity(1);
		auto pin = makeNode(order[i]);
		auto cvt = makeNode(cvts[i]);
		if (path && alt && set && pin && cvt) {
			path->setObject(pin);
			path->setObject(cvt);
			alt->setObject(path);
			set->setObject(alt);
			paths->setObject(set);
			if (i < 4U) {
				gPathRec[3U + i * 2U] = order[i];
				gPathRec[4U + i * 2U] = cvts[i];
			}
		}
		OSSafeReleaseNULL(path);
		OSSafeReleaseNULL(alt);
		OSSafeReleaseNULL(set);
		OSSafeReleaseNULL(pin);
		OSSafeReleaseNULL(cvt);
	}
	gPathRec[2] = paths->getCount();
	if (!paths->getCount()) OSSafeReleaseNULL(paths);
	return paths;
}

static uint32_t wrapConstructDiscover(void *fg, OSArray **out) {
	auto r = FunctionCast(wrapConstructDiscover, gOrgConstructDiscover)(fg, out);
	if (gActive && r != kIOReturnSuccess && out && isIntelCodecVendor(fgVendorId(fg))) {
		gPathRec[1] = r;
		if (auto built = buildTglPathMap()) {
			OSSafeReleaseNULL(*out);
			*out = built;
			r = kIOReturnSuccess;
			gPathRec[0] = 1U;
		}
		publishBytes("TGLHDMIAudioPathMap", gPathRec, sizeof(gPathRec));
	}
	gDiscoverRec[4]++;
	gDiscoverRec[5] = r;
	gDiscoverRec[6] = (out && *out) ? (*out)->getCount() : UINT64_MAX;
	publishIfChanged("TGLHDMIAudioDiscover", gDiscoverRec, gDiscoverPub, gHasDiscoverPub);
	return r;
}

static bool patchVtableSlot(uintptr_t slot, uintptr_t expected, uintptr_t replacement) {
	if (*reinterpret_cast<uintptr_t *>(slot) != expected) { gDiscoverRec[0] = 3; return false; }
	if (MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) != KERN_SUCCESS) { gDiscoverRec[0] = 4; return false; }
	lilu_os_memcpy(reinterpret_cast<void *>(slot), &replacement, sizeof(replacement));
	MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
	if (*reinterpret_cast<uintptr_t *>(slot) != replacement) { gDiscoverRec[0] = 4; return false; }
	return true;
}

static void installDiscoveryHooks(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	if (gOrgCanDiscover) return;
	auto solve = [&](const char *sym) {
		auto a = patcher.solveSymbol<mach_vm_address_t>(index, sym, address, size);
		patcher.clearError();
		return a;
	};
	const auto vtable = solve("__ZTV21AppleHDAFunctionGroup");
	const auto can = solve("__ZN21AppleHDAFunctionGroup34pathMapCanBeConstructedByDiscoveryEv");
	const auto construct = solve("__ZN21AppleHDAFunctionGroup27constructPathMapByDiscoveryEPP7OSArray");
	if (!vtable || !can || !construct) {
		gDiscoverRec[0] = 2;
		publishBytes("TGLHDMIAudioDiscover", gDiscoverRec, sizeof(gDiscoverRec));
		return;
	}
	const uintptr_t base = static_cast<uintptr_t>(vtable) + 0x10U;
	if (*reinterpret_cast<uintptr_t *>(base + kFgSlotCanDisc) != can ||
	    *reinterpret_cast<uintptr_t *>(base + kFgSlotBuildDisc) != construct) {
		gDiscoverRec[0] = 3;
		publishBytes("TGLHDMIAudioDiscover", gDiscoverRec, sizeof(gDiscoverRec));
		return;
	}
	gOrgCanDiscover = can;
	gOrgConstructDiscover = construct;
	if (patchVtableSlot(base + kFgSlotBuildDisc, construct, reinterpret_cast<uintptr_t>(wrapConstructDiscover)) &&
	    patchVtableSlot(base + kFgSlotCanDisc, can, reinterpret_cast<uintptr_t>(wrapCanDiscover))) {
		gDiscoverRec[0] = 1;
	}
	publishBytes("TGLHDMIAudioDiscover", gDiscoverRec, sizeof(gDiscoverRec));
}

// ---- 4. Enable all pins on Intel codec & strip foreign ALC layout configs ----

static void stripForeignEntryFrom(IOService *target, uint32_t intelVendor) {
	if (!target) return;
	bool stripped = false;
	if (auto arr = OSDynamicCast(OSArray, target->getProperty("HDAConfigDefault"))) {
		auto kept = OSArray::withCapacity(arr->getCount());
		if (kept) {
			for (unsigned i = 0; i < arr->getCount(); ++i) {
				auto dict = OSDynamicCast(OSDictionary, arr->getObject(i));
				if (!dict) continue;
				const auto cid = OSDynamicCast(OSNumber, dict->getObject("CodecID"));
				const uint32_t entryId = cid ? cid->unsigned32BitValue() : 0U;
				if (shouldStripCodecConfigId(entryId, intelVendor)) {
					stripped = true;
					continue;
				}
				kept->setObject(dict);
			}
			if (stripped) {
				if (kept->getCount() > 0)
					target->setProperty("HDAConfigDefault", kept);
				else
					target->removeProperty("HDAConfigDefault");
			}
			kept->release();
		}
	} else if (auto dict = OSDynamicCast(OSDictionary, target->getProperty("HDAConfigDefault"))) {
		const auto cid = OSDynamicCast(OSNumber, dict->getObject("CodecID"));
		const uint32_t entryId = cid ? cid->unsigned32BitValue() : 0U;
		if (shouldStripCodecConfigId(entryId, intelVendor)) {
			target->removeProperty("HDAConfigDefault");
			stripped = true;
		}
	}
	if ((stripped || !target->getProperty("HDAConfigDefault")) &&
	    target->getProperty("alc-pinconfig-status")) {
		target->removeProperty("alc-pinconfig-status");
		stripped = true;
	}
	if (stripped) gAllPinsRec[6]++;
}

static bool wrapCGStart(void *self, IOService *provider) {
	IOService *intelDevice = nullptr;
	uint32_t intelVendor = 0;
	if (gActive && gExecCmdFn) {
		IOService *device = provider;
		for (int depth = 0; device && depth < 5; ++depth, device = device->getProvider()) {
			if (isClass(device, "IOHDACodecDevice")) break;
		}
		if (isClass(device, "IOHDACodecDevice")) {
			const uint32_t vendor = readPropU32(device, "IOHDACodecVendorID", 0);
			const uint32_t cad = readPropU32(device, "IOHDACodecAddress", 0xFFU);
			IOService *controller = device->getProvider();
			if (controller && cad <= 0xEU && isIntelCodecVendor(vendor)) {
				intelDevice = device;
				intelVendor = vendor;
				// Prevent analog-codec AppleALC HDAConfigDefault/alc-pinconfig-status
				// (e.g. ALC236 LayoutID) from poisoning the Intel Display Audio codec.
				stripForeignEntryFrom(static_cast<IOService *>(self), vendor);
				stripForeignEntryFrom(provider, vendor);
				stripForeignEntryFrom(device, vendor);

				gAllPinsRec[0]++;
				using ExecFn = IOReturn (*)(IOService *, IOService *, uint32_t, uint32_t *);
				auto exec = reinterpret_cast<ExecFn>(gExecCmdFn);
				auto cmd = [&](uint32_t nid, uint32_t verb, uint32_t payload, uint32_t *resp) -> IOReturn {
					return exec(controller, device, (cad << 28) | ((nid & 0xFFU) << 20) | ((verb & 0xFFFU) << 8) | (payload & 0xFFU), resp);
				};
				uint32_t before = 0xFFFFFFFFU;
				if (cmd(0x02U, 0xF81U, 0U, &before) != kIOReturnSuccess || before == 0xFFFFFFFFU) {
					gAllPinsRec[1] = 5;
				} else {
					gAllPinsRec[2] = before;
					if (before & 1U) {
						gAllPinsRec[1] = 2;
					} else {
						uint32_t ignored = 0;
						gAllPinsRec[3] = static_cast<uint32_t>(cmd(0x02U, 0x781U, (before | 1U) & 0xFFU, &ignored));
						gAllPinsRec[1] = 1;
					}
					uint32_t after = 0xFFFFFFFFU, sub = 0xFFFFFFFFU;
					cmd(0x02U, 0xF81U, 0U, &after);
					cmd(0x01U, 0xF00U, 0x04U, &sub);
					gAllPinsRec[4] = after;
					gAllPinsRec[5] = sub;
				}
			}
		}
	}
	const bool ok = FunctionCast(wrapCGStart, gOrgCGStart)(self, provider);
	if (intelDevice) {
		stripForeignEntryFrom(static_cast<IOService *>(self), intelVendor);
		stripForeignEntryFrom(provider, intelVendor);
		publishIfChanged("TGLHDMIAudioAllPins", gAllPinsRec, gAllPinsPub, gHasAllPinsPub);
	}
	return ok;
}

static bool allPinsReady() {
	return gAllPinsRec[1] == 1U || gAllPinsRec[1] == 2U;
}

static void reassertAllPins() {
	if (!allPinsReady()) return;
	uint32_t v = 0;
	if (!codecGet(0x02U, 0xF81U, 0U, v) || v == 0xFFFFFFFFU) return;
	if (!(v & 1U)) codecSet(0x02U, 0x781U, (v | 1U) & 0xFFU);
}

// ---- 5/6. DDI -> codec pin mapping & ELD v2 programming ----

static void updatePinAndModeFromDdi(IOService *fb) {
	if (!fb || !allPinsReady()) return;
	auto info = OSDynamicCast(OSData, fb->getProperty("audio-codec-info"));
	if (!info || info->getLength() < 4U) return;
	uint8_t aci[4] {};
	memcpy(aci, info->getBytesNoCopy(), 4U);
	if (!aci[0]) return;

	uint32_t pipe = 0, ddi = 0;
	if (!readPipeAndDdi(fb, pipe, ddi)) return;
	gPinRec[0]++;
	gPinRec[2] = pipe;
	gPinRec[3] = ddi;
	const uint8_t pin = pinForTransDdi(ddi);
	if (pin) {
		const bool hdmi = isHdmiTransMode(ddi);
		__atomic_store_n(&gLastHdmiMode, hdmi, __ATOMIC_RELEASE);
		__atomic_store_n(&gPinHdmiMode[pin & 0xFU], hdmi ? 1U : 2U, __ATOMIC_RELEASE);
		gPinRec[4] = ((ddi >> 27) & 0xFU) - 1U;
		gPinRec[5] = pin;
		gPinRec[6] = aci[2];
		if (aci[2] != pin) {
			aci[2] = pin;
			fb->setProperty("audio-codec-info", aci, 4U);
			gPinRec[1]++;
		}
	}
	publishIfChanged("TGLHDMIAudioPin", gPinRec, gPinPub, gHasPinPub);
}

static void clearPipeEldState(IOService *fb) {
	uint32_t pipe = 0, ddi = 0;
	if (!readPipeAndDdi(fb, pipe, ddi)) return;
	if (auto b = gpuMmioBase(gpuOf(fb))) {
		const uint32_t eldVld = 1U << (4U * pipe);
		auto &vld = *reinterpret_cast<volatile uint32_t *>(b + kRegAudPinEldCpVld);
		if (vld & eldVld) vld &= ~eldVld;
		gEldRec[3] = vld;
	}
	if (gAudioLock) {
		IOLockLock(gAudioLock);
		gPipeEdidLen[pipe] = 0;
		gPipeEldHash[pipe] = 0;
		IOLockUnlock(gAudioLock);
	}
	publishIfChanged("TGLHDMIAudioEld", gEldRec, gEldPub, gHasEldPub);
}

static void programEldIfNeeded(IOService *fb) {
	uint32_t pipe = 0, ddi = 0;
	if (!readPipeAndDdi(fb, pipe, ddi)) return;
	if (!pinForTransDdi(ddi)) return;
	const bool hdmi = isHdmiTransMode(ddi);

	uint8_t edidBuf[256] {};
	uint32_t edidLen = 0;
	if (gAudioLock) {
		IOLockLock(gAudioLock);
		if (gPipeEdidLen[pipe] >= 256U) {
			memcpy(edidBuf, gPipeEdid[pipe], 256U);
			edidLen = gPipeEdidLen[pipe];
		} else if (gEdidLen >= 256U) {
			memcpy(edidBuf, gEdidCopy, 256U);
			edidLen = gEdidLen;
		}
		IOLockUnlock(gAudioLock);
	}
	if (edidLen < 256U) return;

	uint8_t eld[84] {};
	uint32_t sads = 0;
	const uint32_t len = buildEld(edidBuf, edidLen, hdmi, eld, sizeof(eld), sads);
	gEldRec[2] = len;
	gEldRec[5] = sads;
	gEldRec[6] = hdmi ? 0U : 1U;
	gEldRec[7] = edidLen;
	if (!len) {
		publishIfChanged("TGLHDMIAudioEld", gEldRec, gEldPub, gHasEldPub);
		return;
	}

	auto b = gpuMmioBase(gpuOf(fb));
	if (!b) return;
	auto reg = [&](uint32_t o) -> volatile uint32_t & {
		return *reinterpret_cast<volatile uint32_t *>(b + o);
	};
	const uint32_t eldHash = fnv1a32(eld, len);
	const uint32_t eldVld = 1U << (4U * pipe);
	const uint32_t vld = reg(kRegAudPinEldCpVld);
	gEldRec[3] = vld;

	const bool alreadyValid = (vld & eldVld) != 0 && gPipeEldHash[pipe] == eldHash;
	if (!alreadyValid) {
		if (vld & eldVld) reg(kRegAudPinEldCpVld) &= ~eldVld;
		// Reset ELD write pointer in AUD_DIP_ELD_CTRL_ST for this transcoder pipe.
		reg(kRegAudDipEldBase + kRegAudPipeStride * pipe) &= ~(0x1FU << 5);
		for (uint32_t i = 0; i < len / 4U; ++i) {
			uint32_t d = 0;
			memcpy(&d, eld + i * 4U, 4U);
			reg(kRegAudEdidBase + kRegAudPipeStride * pipe) = d;
		}
		reg(kRegAudPinEldCpVld) |= eldVld;
		gPipeEldHash[pipe] = eldHash;
		gEldRec[0]++;
		gEldRec[1] = pipe;
	}
	gEldRec[4] = reg(kRegAudPinEldCpVld);
	publishIfChanged("TGLHDMIAudioEld", gEldRec, gEldPub, gHasEldPub);
}

static bool wrapEdidIsValidForAudio(void *self, OSData *edid, int arg) {
	const bool r = FunctionCast(wrapEdidIsValidForAudio, gOrgEdidValid)(self, edid, arg);
	if (gActive && edid && gAudioLock) {
		const unsigned len = edid->getLength();
		auto bytes = static_cast<const uint8_t *>(edid->getBytesNoCopy());
		if (bytes && len >= 256U) {
			IOLockLock(gAudioLock);
			memcpy(gEdidCopy, bytes, 256U);
			gEdidLen = 256U;
			IOLockUnlock(gAudioLock);
		} else if (bytes && len >= 128U && bytes[0] == 0x02U) {
			IOLockLock(gAudioLock);
			memcpy(gEdidCopy + 128U, bytes, 128U);
			gEdidLen = 256U;
			IOLockUnlock(gAudioLock);
		}
	}
	return r;
}

static IOReturn wrapFramebufferEventHandler(void *self, void *ref, IOService *fb, int event, void *info) {
	if (gActive) {
		if (event == 1) {
			clearPipeEldState(fb);
		} else {
			if (event == 2) reassertAllPins();
			updatePinAndModeFromDdi(fb);
			if (event == 2) programEldIfNeeded(fb);
		}
	}
	const IOReturn ret = FunctionCast(wrapFramebufferEventHandler, gOrgFbEvent)(self, ref, fb, event, info);
	if (gActive && event == 2) programEldIfNeeded(fb);
	return ret;
}

// ---- 7. Stream binding & HDMI/DP Audio InfoFrame at playback start ----

static bool engineBelongsToIntelCodec(void *engine) {
	auto svc = static_cast<IOService *>(engine);
	for (int depth = 0; svc && depth < 8; ++depth, svc = svc->getProvider()) {
		if (isClass(svc, "IOHDACodecDevice")) {
			return isIntelCodecVendor(readPropU32(svc, "IOHDACodecVendorID", 0));
		}
	}
	return false;
}

static void bindStreamingPin() {
	gRouteRec[0]++;
	uint32_t cvt = 0;
	for (auto c : kTglConverters) {
		uint32_t sc = 0;
		if (codecGet(c, 0xF06U, 0U, sc) && ((sc >> 4) & 0xFU)) { cvt = c; break; }
	}
	if (!cvt) {
		gRouteRec[7] = 2;
		publishBytes("TGLHDMIAudioRoute", gRouteRec, sizeof(gRouteRec));
		return;
	}
	uint32_t pin = 0;
	for (auto p : kTglPortPins) {
		uint32_t sense = 0;
		if (codecGet(p, 0xF09U, 0U, sense) && (sense >> 31) && ((sense >> 30) & 1U)) { pin = p; break; }
	}
	if (!pin) {
		gRouteRec[1] = 0;
		gRouteRec[2] = cvt;
		gRouteRec[7] = 3;
		publishBytes("TGLHDMIAudioRoute", gRouteRec, sizeof(gRouteRec));
		return;
	}
	uint32_t len = 0, list = 0, idx = 0xFFU;
	codecGet(pin, 0xF00U, 0x0EU, len);
	codecGet(pin, 0xF02U, 0U, list);
	for (uint32_t i = 0; i < 4U && i < (len & 0x7FU); ++i) {
		if (((list >> (8U * i)) & 0xFFU) == cvt) { idx = i; break; }
	}
	gRouteRec[1] = pin;
	gRouteRec[2] = cvt;
	gRouteRec[3] = idx;
	if (idx == 0xFFU) {
		gRouteRec[7] = 4;
		publishBytes("TGLHDMIAudioRoute", gRouteRec, sizeof(gRouteRec));
		return;
	}
	uint32_t ctl = 0;
	codecGet(pin, 0xF07U, 0U, ctl);
	gRouteRec[4] = ctl;
	codecSet(pin, 0x701U, idx);
	codecSet(pin, 0x707U, (ctl | 0x40U) & 0xFFU);
	codecGet(pin, 0xF07U, 0U, gRouteRec[5]);
	codecGet(pin, 0xF01U, 0U, gRouteRec[6]);

	uint32_t fmt = 0;
	codecGet(cvt, 0xA00U, 0U, fmt);
	const uint8_t chans = static_cast<uint8_t>((fmt & 0xFU) + 1U);
	codecGet(pin, 0xBA0U, 0U, gRouteRec[8]);
	codecSet(pin, 0x3B0U, 0x00U); // Unmute output amp (both channels, 0 dB)
	codecGet(pin, 0xBA0U, 0U, gRouteRec[9]);
	codecSet(cvt, 0x72DU, static_cast<uint32_t>(chans - 1U));
	codecGet(cvt, 0xF2DU, 0U, gRouteRec[10]);
	for (uint32_t ch = 0; ch < chans && ch < 8U; ++ch)
		codecSet(pin, 0x734U, (ch << 4) | ch);

	uint8_t infoFrame[14] {};
	uint32_t infoLen = 0;
	const uint8_t pinMode = __atomic_load_n(&gPinHdmiMode[pin & 0xFU], __ATOMIC_ACQUIRE);
	const bool hdmiMode = pinMode ? (pinMode == 1U) : __atomic_load_n(&gLastHdmiMode, __ATOMIC_ACQUIRE);
	buildAudioInfoFrame(hdmiMode, chans, infoFrame, infoLen);
	codecSet(pin, 0x730U, 0x00U);
	codecSet(pin, 0x732U, 0x00U);
	codecSet(pin, 0x730U, 0x00U);
	for (uint32_t i = 0; i < infoLen; ++i) codecSet(pin, 0x731U, infoFrame[i]);
	codecSet(pin, 0x730U, 0x00U);
	codecSet(pin, 0x732U, 0xC0U); // Transmit every frame
	codecGet(pin, 0xF32U, 0U, gRouteRec[11]);
	gRouteRec[12] = chans;
	gRouteRec[7] = 1;
	publishIfChanged("TGLHDMIAudioRoute", gRouteRec, gRoutePub, gHasRoutePub);
}

static uint32_t wrapPerformAudioEngineStart(void *self) {
	const uint32_t r = FunctionCast(wrapPerformAudioEngineStart, gOrgEngPStart)(self);
	if (gActive && r == 0U && engineBelongsToIntelCodec(self)) {
		reassertAllPins();
		bindStreamingPin();
	}
	return r;
}

// ---- Lilu kext load callback for AppleHDAController and AppleHDA ----

static void processHdaKext(void *, KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	if (!gActive) return;

	if (index == kHdaKexts[0].loadIndex && !gControllerReady) {
		gExecCmdFn = patcher.solveSymbol<mach_vm_address_t>(
			index, "__ZN18AppleHDAController19executeCodecCommandEP16IOHDACodecDevicejPj", address, size);
		patcher.clearError();
		KernelPatcher::RouteRequest routes[] {
			{ "__ZN18AppleHDAController20resetAudioControllerEbb", wrapResetAudioController, gOrgResetCtrl },
			{ "__ZN18AppleHDAController23framebufferEventHandlerEPvP13IOFramebufferiS0_", wrapFramebufferEventHandler, gOrgFbEvent },
			{ "__ZN18AppleHDAController19edidIsValidForAudioEP6OSDatai", wrapEdidIsValidForAudio, gOrgEdidValid }
		};
		gControllerReady = gExecCmdFn != 0 && patcher.routeMultiple(index, routes, arrsize(routes), address, size);
		patcher.clearError();
		publishBool("TGLHDMIAudioControllerReady", gControllerReady);
		publishBool("TGLHDMIAudioReady", gControllerReady && gMainReady && gFbReady);
		return;
	}

	if (index == kHdaKexts[1].loadIndex && !gMainReady) {
		installDiscoveryHooks(patcher, index, address, size);
		KernelPatcher::RouteRequest routes[] {
			{ "__ZN20AppleHDACodecGeneric5startEP9IOService", wrapCGStart, gOrgCGStart },
			{ "__ZN14AppleHDAEngine23performAudioEngineStartEv", wrapPerformAudioEngineStart, gOrgEngPStart }
		};
		gMainReady = gDiscoverRec[0] == 1 && patcher.routeMultiple(index, routes, arrsize(routes), address, size);
		patcher.clearError();
		publishBool("TGLHDMIAudioMainReady", gMainReady);
		publishBool("TGLHDMIAudioReady", gControllerReady && gMainReady && gFbReady);
	}
}

} // namespace

void TGLHDMIAudio::init() {
	if (checkKernelArgument("-wex-no-hdmi-audio")) return;
	if (!gAudioLock) gAudioLock = IOLockAlloc();
	lilu.onKextLoadForce(kHdaKexts, arrsize(kHdaKexts), processHdaKext, nullptr);
}

void TGLHDMIAudio::configure(IOPCIDevice *gpu, const XELP::Profile &profile) {
	if (checkKernelArgument("-wex-no-hdmi-audio")) return;
	if (!gpu || !profile.displayAdmitted() || profile.family != XELP::Family::TigerLake) return;
	if (!gGpu) {
		gpu->retain();
		gGpu = gpu;
	}
	gActive = true;
}

static void acquirePg3FromPowerWell(void *power, void *controller, mach_vm_address_t enablePG) {
	if (!gActive || __atomic_load_n(&gPg3Held, __ATOMIC_ACQUIRE) || !power || !enablePG) return;
	auto ctl = reinterpret_cast<uint8_t *>(controller);
	auto access = ctl ? *reinterpret_cast<uint8_t **>(ctl + 0xC40) : nullptr;
	auto mmio = access ? *reinterpret_cast<volatile uint8_t **>(access + 0x50) : nullptr;
	if (mmio) gPg3Rec[0] = *reinterpret_cast<volatile uint32_t *>(mmio + kRegPwrWellCtl2);
	// Hold one balanced PG3 reference through Apple's own AppleIntelPowerWell
	// refcount so Display Audio stays powered across HDA controller enumeration
	// and restorePowerWellsState automatically restores PG3 after sleep/wake.
	reinterpret_cast<void (*)(void *, uint32_t)>(enablePG)(power, 3U);
	if (mmio) {
		gPg3Rec[1] = *reinterpret_cast<volatile uint32_t *>(mmio + kRegPwrWellCtl2);
		repairFreqAndPinBuf(mmio, gPg3Rec[2], gPg3Rec[3], gPg3Rec[4]);
	}
	__atomic_store_n(&gPg3Held, true, __ATOMIC_RELEASE);
	publishBool("TGLHDMIAudioPG3Held", true);
	publishBytes("TGLHDMIAudioPG3State", gPg3Rec, sizeof(gPg3Rec));
}

static void wrapPowerWellInit(void *power, void *controller) {
	FunctionCast(wrapPowerWellInit, gOrgPowerInit)(power, controller);
	acquirePg3FromPowerWell(power, controller, gEnablePG);
}

bool TGLHDMIAudio::processFramebuffer(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	if (!gActive || gFbReady) return gFbReady;
	gFbGetDDC = patcher.solveSymbol<mach_vm_address_t>(
		index, "__ZN21AppleIntelFramebuffer13fbGetDDCBlockEjPhPyjP21AppleIntelDisplayPath", address, size);
	patcher.clearError();
	gFbSetAudioProps = patcher.solveSymbol<mach_vm_address_t>(
		index, "__ZN21AppleIntelFramebuffer18setAudioPropertiesEv", address, size);
	patcher.clearError();
	gEnablePG = patcher.solveSymbol<mach_vm_address_t>(
		index, "__ZN19AppleIntelPowerWell17enablePowerWellPGEj", address, size);
	patcher.clearError();
	if (!gFbGetDDC) return false;
	KernelPatcher::RouteRequest routes[] {
		{ "__ZN21AppleIntelFramebuffer21setupDisplayResourcesEv", wrapSetupDisplayResources, gOrgSetupRes },
		{ "__ZN19AppleIntelPowerWell4initEP31AppleIntelFramebufferController", wrapPowerWellInit, gOrgPowerInit }
	};
	gFbReady = patcher.routeMultiple(index, routes, arrsize(routes), address, size);
	patcher.clearError();
	publishBool("TGLHDMIAudioFBReady", gFbReady);
	publishBool("TGLHDMIAudioReady", gControllerReady && gMainReady && gFbReady);
	return gFbReady;
}

void TGLHDMIAudio::onFramebufferStarted(IOService *controller, mach_vm_address_t enablePG, mach_vm_address_t /*disablePG*/) {
	if (!gActive || __atomic_load_n(&gPg3Held, __ATOMIC_ACQUIRE) || !controller || !enablePG) return;
	auto ctl = reinterpret_cast<uint8_t *>(controller);
	auto power = *reinterpret_cast<void **>(ctl + 0xC8);
	acquirePg3FromPowerWell(power, controller, enablePG);
}
