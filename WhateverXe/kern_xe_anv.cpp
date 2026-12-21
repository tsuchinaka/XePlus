// Kernel-side sysctl + IOUserClient backend for native Mesa ANV (XePlus KMD).
// Strictly gated behind -wex-anv (default OFF so normal boots are untouched).
#include "kern_xe_anv.hpp"

#include <sys/sysctl.h>
#include <libkern/libkern.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <pexpert/pexpert.h>

namespace {

int gAnvEnabled = 0;
int gAnvAbiVersion = static_cast<int>(XeAnv::kAbiVersion);
int gAnvInitDone = 0;
int gAnvServiceStarted = 0;
IOService *gAnvOwner = nullptr;
XeAnv::Stats gAnvStats {};

static constexpr uint32_t kClientMaxBos  = 128;
static constexpr uint32_t kClientMaxVmas = 128;

static void ensureInit() {
	if (__atomic_load_n(&gAnvInitDone, __ATOMIC_ACQUIRE))
		return;
	char buf[16] {};
	if (PE_parse_boot_argn("-wex-anv", buf, sizeof(buf)))
		__atomic_store_n(&gAnvEnabled, 1, __ATOMIC_RELEASE);
	__atomic_store_n(&gAnvInitDone, 1, __ATOMIC_RELEASE);
}

static int xeAnvSysctlEnabled(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
	ensureInit();
	int val = __atomic_load_n(&gAnvEnabled, __ATOMIC_RELAXED);
	return SYSCTL_OUT(req, &val, sizeof(val));
}

static int xeAnvSysctlInfo(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
	ensureInit();
	bool ready = (__atomic_load_n(&gAnvEnabled, __ATOMIC_RELAXED) != 0) &&
	             (__atomic_load_n(&gAnvOwner, __ATOMIC_ACQUIRE) != nullptr);
	XeAnv::DeviceInfo info = XeAnv::makeDefaultTglG4Info(ready);
	return SYSCTL_OUT(req, &info, sizeof(info));
}

static int xeAnvSysctlStats(struct sysctl_oid *, void *, int, struct sysctl_req *req) {
	ensureInit();
	XeAnv::Stats snap {};
	snap.gem_creates = __atomic_load_n(&gAnvStats.gem_creates, __ATOMIC_RELAXED);
	snap.gem_closes  = __atomic_load_n(&gAnvStats.gem_closes, __ATOMIC_RELAXED);
	snap.gem_mmaps   = __atomic_load_n(&gAnvStats.gem_mmaps, __ATOMIC_RELAXED);
	snap.vm_binds    = __atomic_load_n(&gAnvStats.vm_binds, __ATOMIC_RELAXED);
	snap.vm_unbinds  = __atomic_load_n(&gAnvStats.vm_unbinds, __ATOMIC_RELAXED);
	snap.execbufs    = __atomic_load_n(&gAnvStats.execbufs, __ATOMIC_RELAXED);
	snap.exec_errors = __atomic_load_n(&gAnvStats.exec_errors, __ATOMIC_RELAXED);
	return SYSCTL_OUT(req, &snap, sizeof(snap));
}

} // namespace

// ---------------- IOUserClient / IOService ----------------
class XeAnvUserClient : public IOUserClient {
	OSDeclareDefaultStructors(XeAnvUserClient)
private:
	struct ClientBo {
		XeAnv::BoSlot slot;
		IOBufferMemoryDescriptor *mem;
		IOMemoryMap *map;
	};
	task_t mOwnerTask {nullptr};
	IOLock *mLock {nullptr};
	uint32_t mNextHandle {1};
	ClientBo *mBos {nullptr};
	XeAnv::VmaSlot *mVmas {nullptr};
	uint64_t mLastFence {0};

	void cleanupAllLocked() {
		if (mBos) {
			for (uint32_t i = 0; i < kClientMaxBos; ++i) {
				if (mBos[i].map) { mBos[i].map->release(); mBos[i].map = nullptr; }
				if (mBos[i].mem) { mBos[i].mem->release(); mBos[i].mem = nullptr; }
				mBos[i].slot.active = 0;
			}
		}
		if (mVmas) {
			for (uint32_t i = 0; i < kClientMaxVmas; ++i)
				mVmas[i].active = 0;
		}
	}

	static IOReturn dispatchDeviceInfo(XeAnvUserClient *, void *, IOExternalMethodArguments *args) {
		if (!args || !args->structureOutput || args->structureOutputSize < sizeof(XeAnv::DeviceInfo))
			return kIOReturnBadArgument;
		bool ready = (__atomic_load_n(&gAnvEnabled, __ATOMIC_RELAXED) != 0) &&
		             (__atomic_load_n(&gAnvOwner, __ATOMIC_ACQUIRE) != nullptr);
		XeAnv::DeviceInfo info = XeAnv::makeDefaultTglG4Info(ready);
		memcpy(args->structureOutput, &info, sizeof(info));
		args->structureOutputSize = sizeof(info);
		return kIOReturnSuccess;
	}

	static IOReturn dispatchGemCreate(XeAnvUserClient *t, void *, IOExternalMethodArguments *args) {
		if (!t || !args || !args->structureInput || args->structureInputSize < sizeof(XeAnv::GemCreateIn) ||
		    !args->structureOutput || args->structureOutputSize < sizeof(XeAnv::GemCreateOut))
			return kIOReturnBadArgument;
		const auto *in = static_cast<const XeAnv::GemCreateIn *>(args->structureInput);
		auto *out = static_cast<XeAnv::GemCreateOut *>(args->structureOutput);
		memset(out, 0, sizeof(*out));
		const uint64_t asz = XeAnv::alignPageUp(in->size);
		if (!asz || asz > (256ULL * 1024ULL * 1024ULL)) {
			out->status = XeAnv::kStatusInvalidArg;
			return kIOReturnBadArgument;
		}
		auto *md = IOBufferMemoryDescriptor::withOptions(kIODirectionInOut | kIOMemoryMapperNone, asz, XeAnv::kPageSize);
		if (!md) {
			out->status = XeAnv::kStatusOutOfMem;
			return kIOReturnNoMemory;
		}
		IOLockLock(t->mLock);
		int slot = -1;
		for (uint32_t i = 0; i < kClientMaxBos; ++i) {
			if (!t->mBos[i].slot.active) { slot = static_cast<int>(i); break; }
		}
		if (slot < 0) {
			IOLockUnlock(t->mLock);
			md->release();
			out->status = XeAnv::kStatusOutOfMem;
			return kIOReturnNoSpace;
		}
		uint32_t h = t->mNextHandle++;
		if (!h) h = t->mNextHandle++;
		t->mBos[slot].slot.handle = h;
		t->mBos[slot].slot.caching = in->caching;
		t->mBos[slot].slot.flags = in->flags;
		t->mBos[slot].slot.active = 1;
		t->mBos[slot].slot.size = asz;
		t->mBos[slot].slot.phys_base = 0;
		t->mBos[slot].mem = md;
		t->mBos[slot].map = nullptr;
		IOLockUnlock(t->mLock);
		__atomic_fetch_add(&gAnvStats.gem_creates, 1ULL, __ATOMIC_RELAXED);
		out->handle = h;
		out->actual_size = asz;
		out->status = XeAnv::kStatusOk;
		return kIOReturnSuccess;
	}

	static IOReturn dispatchGemClose(XeAnvUserClient *t, void *, IOExternalMethodArguments *args) {
		if (!t || !args || !args->structureInput || args->structureInputSize < sizeof(XeAnv::GemCloseIn))
			return kIOReturnBadArgument;
		const auto *in = static_cast<const XeAnv::GemCloseIn *>(args->structureInput);
		IOLockLock(t->mLock);
		for (uint32_t i = 0; i < kClientMaxVmas; ++i)
			if (t->mVmas[i].active && t->mVmas[i].handle == in->handle)
				t->mVmas[i].active = 0;
		for (uint32_t i = 0; i < kClientMaxBos; ++i) {
			if (t->mBos[i].slot.active && t->mBos[i].slot.handle == in->handle) {
				if (t->mBos[i].map) { t->mBos[i].map->release(); t->mBos[i].map = nullptr; }
				if (t->mBos[i].mem) { t->mBos[i].mem->release(); t->mBos[i].mem = nullptr; }
				memset(&t->mBos[i].slot, 0, sizeof(t->mBos[i].slot));
				__atomic_fetch_add(&gAnvStats.gem_closes, 1ULL, __ATOMIC_RELAXED);
				break;
			}
		}
		IOLockUnlock(t->mLock);
		return kIOReturnSuccess;
	}

	static IOReturn dispatchGemMmap(XeAnvUserClient *t, void *, IOExternalMethodArguments *args) {
		if (!t || !args || !args->structureInput || args->structureInputSize < sizeof(XeAnv::GemMmapIn) ||
		    !args->structureOutput || args->structureOutputSize < sizeof(XeAnv::GemMmapOut))
			return kIOReturnBadArgument;
		const auto *in = static_cast<const XeAnv::GemMmapIn *>(args->structureInput);
		auto *out = static_cast<XeAnv::GemMmapOut *>(args->structureOutput);
		memset(out, 0, sizeof(*out));
		IOLockLock(t->mLock);
		IOReturn ret = kIOReturnNotFound;
		for (uint32_t i = 0; i < kClientMaxBos; ++i) {
			if (!t->mBos[i].slot.active || t->mBos[i].slot.handle != in->handle)
				continue;
			if (!t->mBos[i].mem || !t->mOwnerTask ||
			    in->offset > t->mBos[i].slot.size ||
			    in->size > t->mBos[i].slot.size - in->offset) {
				out->status = XeAnv::kStatusBadRange;
				ret = kIOReturnBadArgument;
				break;
			}
			if (t->mBos[i].map) {
				out->user_va = t->mBos[i].map->getAddress();
				out->status = XeAnv::kStatusOk;
				ret = kIOReturnSuccess;
				break;
			}
			auto *map = t->mBos[i].mem->createMappingInTask(t->mOwnerTask, 0, kIOMapAnywhere, in->offset, in->size);
			if (!map) {
				out->status = XeAnv::kStatusOutOfMem;
				ret = kIOReturnNoMemory;
				break;
			}
			t->mBos[i].map = map;
			out->user_va = map->getAddress();
			out->status = XeAnv::kStatusOk;
			__atomic_fetch_add(&gAnvStats.gem_mmaps, 1ULL, __ATOMIC_RELAXED);
			ret = kIOReturnSuccess;
			break;
		}
		IOLockUnlock(t->mLock);
		if (ret == kIOReturnNotFound) out->status = XeAnv::kStatusBadHandle;
		return ret;
	}

	static IOReturn dispatchVmBind(XeAnvUserClient *t, void *, IOExternalMethodArguments *args) {
		if (!t || !args || !args->structureInput || args->structureInputSize < sizeof(XeAnv::VmBindIn) ||
		    !args->structureOutput || args->structureOutputSize < sizeof(XeAnv::VmBindOut))
			return kIOReturnBadArgument;
		const auto *in = static_cast<const XeAnv::VmBindIn *>(args->structureInput);
		auto *out = static_cast<XeAnv::VmBindOut *>(args->structureOutput);
		IOLockLock(t->mLock);
		// Build a compact BoSlot view without putting an array on the kernel stack.
		XeAnv::BoSlot *slots = static_cast<XeAnv::BoSlot *>(IOMalloc(sizeof(XeAnv::BoSlot) * kClientMaxBos));
		if (!slots) {
			IOLockUnlock(t->mLock);
			out->status = XeAnv::kStatusOutOfMem;
			return kIOReturnNoMemory;
		}
		for (uint32_t i = 0; i < kClientMaxBos; ++i)
			slots[i] = t->mBos[i].slot;
		XeAnv::Status st = XeAnv::validateBindRequest(slots, kClientMaxBos, t->mVmas, kClientMaxVmas, *in);
		IOFree(slots, sizeof(XeAnv::BoSlot) * kClientMaxBos);
		if (st == XeAnv::kStatusOk) {
			if (in->op == XeAnv::kVmUnbindAll) {
				for (uint32_t i = 0; i < kClientMaxVmas; ++i)
					if (t->mVmas[i].active && t->mVmas[i].handle == in->handle)
						t->mVmas[i].active = 0;
				__atomic_fetch_add(&gAnvStats.vm_unbinds, 1ULL, __ATOMIC_RELAXED);
			} else if (in->op == XeAnv::kVmUnbind) {
				for (uint32_t i = 0; i < kClientMaxVmas; ++i)
					if (t->mVmas[i].active && t->mVmas[i].gpu_va == in->gpu_va && t->mVmas[i].size == in->size)
						t->mVmas[i].active = 0;
				__atomic_fetch_add(&gAnvStats.vm_unbinds, 1ULL, __ATOMIC_RELAXED);
			} else {
				for (uint32_t i = 0; i < kClientMaxVmas; ++i) {
					if (!t->mVmas[i].active) {
						t->mVmas[i].handle = in->handle;
						t->mVmas[i].pat_index = in->pat_index;
						t->mVmas[i].active = 1;
						t->mVmas[i].gpu_va = in->gpu_va;
						t->mVmas[i].bo_offset = in->bo_offset;
						t->mVmas[i].size = in->size;
						break;
					}
				}
				__atomic_fetch_add(&gAnvStats.vm_binds, 1ULL, __ATOMIC_RELAXED);
			}
		}
		IOLockUnlock(t->mLock);
		out->status = static_cast<uint32_t>(st);
		out->pad = 0;
		return (st == XeAnv::kStatusOk) ? kIOReturnSuccess : kIOReturnBadArgument;
	}

	static IOReturn dispatchExecBuf(XeAnvUserClient *t, void *, IOExternalMethodArguments *args) {
		if (!t || !args || !args->structureInput || args->structureInputSize < sizeof(XeAnv::ExecBufIn) ||
		    !args->structureOutput || args->structureOutputSize < sizeof(XeAnv::ExecBufOut))
			return kIOReturnBadArgument;
		const auto *in = static_cast<const XeAnv::ExecBufIn *>(args->structureInput);
		auto *out = static_cast<XeAnv::ExecBufOut *>(args->structureOutput);
		memset(out, 0, sizeof(*out));
		IOLockLock(t->mLock);
		if (!XeAnv::isRangeMapped(t->mVmas, kClientMaxVmas, in->batch_gpu_va, in->batch_len)) {
			IOLockUnlock(t->mLock);
			__atomic_fetch_add(&gAnvStats.exec_errors, 1ULL, __ATOMIC_RELAXED);
			out->status = XeAnv::kStatusBadRange;
			return kIOReturnBadArgument;
		}
		uint32_t ring[16] {};
		uint32_t ndw = XeAnv::emitBatchSubmission(ring, 16, in->batch_gpu_va, in->fence_gpu_va, in->signal_fence, true);
		if (!ndw) {
			IOLockUnlock(t->mLock);
			__atomic_fetch_add(&gAnvStats.exec_errors, 1ULL, __ATOMIC_RELAXED);
			out->status = XeAnv::kStatusInvalidArg;
			return kIOReturnBadArgument;
		}
		__atomic_fetch_add(&gAnvStats.execbufs, 1ULL, __ATOMIC_RELAXED);
		out->dwords_emitted = ndw;
		out->retired_fence = t->mLastFence;
		// Safe fail-closed status until the live Accelerator RCS ring submit path is attached.
		out->status = XeAnv::kStatusNotReady;
		IOLockUnlock(t->mLock);
		return kIOReturnSuccess;
	}

public:
	bool initWithTask(task_t owningTask, void *securityToken, UInt32 type) override {
		if (!IOUserClient::initWithTask(owningTask, securityToken, type))
			return false;
		mOwnerTask = owningTask;
		mLock = IOLockAlloc();
		mBos = static_cast<ClientBo *>(IOMalloc(sizeof(ClientBo) * kClientMaxBos));
		mVmas = static_cast<XeAnv::VmaSlot *>(IOMalloc(sizeof(XeAnv::VmaSlot) * kClientMaxVmas));
		if (!mLock || !mBos || !mVmas)
			return false;
		memset(mBos, 0, sizeof(ClientBo) * kClientMaxBos);
		memset(mVmas, 0, sizeof(XeAnv::VmaSlot) * kClientMaxVmas);
		return true;
	}

	IOReturn clientClose() override {
		if (mLock) {
			IOLockLock(mLock);
			cleanupAllLocked();
			IOLockUnlock(mLock);
		}
		terminate();
		return kIOReturnSuccess;
	}

	void free() override {
		if (mLock) {
			IOLockLock(mLock);
			cleanupAllLocked();
			IOLockUnlock(mLock);
		}
		if (mBos) { IOFree(mBos, sizeof(ClientBo) * kClientMaxBos); mBos = nullptr; }
		if (mVmas) { IOFree(mVmas, sizeof(XeAnv::VmaSlot) * kClientMaxVmas); mVmas = nullptr; }
		if (mLock) { IOLockFree(mLock); mLock = nullptr; }
		IOUserClient::free();
	}

	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
	                        IOExternalMethodDispatch *, OSObject *, void *) override {
		switch (selector) {
		case XeAnv::kMethodDeviceInfo: return dispatchDeviceInfo(this, nullptr, args);
		case XeAnv::kMethodGemCreate:  return dispatchGemCreate(this, nullptr, args);
		case XeAnv::kMethodGemClose:   return dispatchGemClose(this, nullptr, args);
		case XeAnv::kMethodGemMmap:    return dispatchGemMmap(this, nullptr, args);
		case XeAnv::kMethodVmBind:     return dispatchVmBind(this, nullptr, args);
		case XeAnv::kMethodExecBuf:    return dispatchExecBuf(this, nullptr, args);
		default:                       return kIOReturnUnsupported;
		}
	}
};

OSDefineMetaClassAndStructors(XeAnvUserClient, IOUserClient)

class XeAnvService : public IOService {
	OSDeclareDefaultStructors(XeAnvService)
public:
	IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type,
	                       IOUserClient **handler) override {
		ensureInit();
		if (!__atomic_load_n(&gAnvEnabled, __ATOMIC_RELAXED) || !handler)
			return kIOReturnUnsupported;
		auto *client = new XeAnvUserClient;
		if (!client) return kIOReturnNoMemory;
		if (!client->initWithTask(owningTask, securityID, type) ||
		    !client->attach(this) ||
		    !client->start(this)) {
			client->release();
			return kIOReturnError;
		}
		*handler = client;
		return kIOReturnSuccess;
	}
};

OSDefineMetaClassAndStructors(XeAnvService, IOService)

void xeAnvOnAcceleratorReady(IOService *owner) {
	ensureInit();
	if (!__atomic_load_n(&gAnvEnabled, __ATOMIC_RELAXED))
		return;
	__atomic_store_n(&gAnvOwner, owner, __ATOMIC_RELEASE);
	if (!__sync_bool_compare_and_swap(&gAnvServiceStarted, 0, 1))
		return;
	auto *svc = new XeAnvService;
	if (!svc) return;
	if (!svc->init() || !svc->attach(IOService::getResourceService()) || !svc->start(IOService::getResourceService())) {
		svc->release();
		return;
	}
	svc->registerService();
	IOLog("XePlus: XeAnvService registered (-wex-anv active)\n");
}

SYSCTL_NODE(_debug, OID_AUTO, xeanv, CTLFLAG_RD | CTLFLAG_LOCKED, 0, "XePlus native Vulkan ANV KMD interface");
SYSCTL_PROC(_debug_xeanv, OID_AUTO, enabled, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xeAnvSysctlEnabled, "I", "Native ANV KMD backend enabled (-wex-anv)");
SYSCTL_INT(_debug_xeanv, OID_AUTO, abi_version, CTLFLAG_RD | CTLFLAG_LOCKED, &gAnvAbiVersion, 0, "XeAnv ABI version");
SYSCTL_PROC(_debug_xeanv, OID_AUTO, info, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xeAnvSysctlInfo, "S,xeanv_device_info", "Tiger Lake ANV device capability snapshot");
SYSCTL_PROC(_debug_xeanv, OID_AUTO, stats, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xeAnvSysctlStats, "S,xeanv_stats", "XeAnv counters snapshot");
