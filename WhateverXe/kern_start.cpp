//
//  kern_start.cpp
//  XePlus
//
//  Copyright © 2017 vit9696. All rights reserved.
//

#include <Headers/plugin_start.hpp>
#include <Headers/kern_api.hpp>

#include "kern_host.hpp"
#include "kern_graphics_activation.hpp"
#include "kern_tgl_hdmi_audio.hpp"

static XeHost host;

static const char *bootargOff[] {
	"-wexoff"
};

static const char *bootargDebug[] {
	"-wexdbg"
};

static const char *bootargBeta[] {
	"-wexbeta"
};

PluginConfiguration ADDPR(config) {
	xStringify(PRODUCT_NAME),
	parseModuleVersion(xStringify(MODULE_VERSION)),
	LiluAPI::AllowNormal | LiluAPI::AllowInstallerRecovery | LiluAPI::AllowSafeMode,
	bootargOff,
	arrsize(bootargOff),
	bootargDebug,
	arrsize(bootargDebug),
	bootargBeta,
	arrsize(bootargBeta),
	KernelVersion::BigSur,
	KernelVersion::Tahoe,
	[]() {
		// lilu_os_log does not appear on the -v console. printf does.
		printf("XePlus: kext init\n");
		host.init();
		TGLHDMIAudio::init();
		WEXGraphicsActivation::publish();
	}
};

// Match Xcode's kext lifecycle. The kernel runs C++ initializers; libkmod
// forwards the start/stop callbacks through _realmain and _antimain.
extern "C" {
extern kern_return_t _start(kmod_info_t *, void *);
extern kern_return_t _stop(kmod_info_t *, void *);
extern kern_return_t XePlus_kern_start(kmod_info_t *, void *);
extern kern_return_t XePlus_kern_stop(kmod_info_t *, void *);
__attribute__((visibility("default"))) KMOD_EXPLICIT_DECL(com.tsuchinaka.XePlus, "0.0.3", _start, _stop)
__attribute__((visibility("hidden"))) kmod_start_func_t *_realmain = XePlus_kern_start;
__attribute__((visibility("hidden"))) kmod_stop_func_t *_antimain = XePlus_kern_stop;
__attribute__((visibility("hidden"))) int _kext_apple_cc = __APPLE_CC__;
}
