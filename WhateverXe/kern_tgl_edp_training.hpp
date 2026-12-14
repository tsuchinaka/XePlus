// Opt-in internal eDP training and wake-cycle recovery (-wex-edp-fix-training,
// -wex-edp-wake-cycle, -wex-edp-full-cycle, -wex-edp-optional-rate).
// State is reached through Host pointers populated at the single callsite in
// XE::processNativePanel() / TGLWEGRoutePathObservations.
#ifndef KERN_TGL_EDP_TRAINING_HPP
#define KERN_TGL_EDP_TRAINING_HPP
#include <stdint.h>
#include <stddef.h>
#include <mach/mach_types.h>

class KernelPatcher;
namespace XELP { struct Profile; namespace VBT { struct Ports; } }

namespace TGLEDPTraining {
struct State {
	bool lightUpReady {};
	mach_vm_address_t orgLightUp {};
	mach_vm_address_t panelPowerFunction {};
	bool panelPowerFunctionReady {}, coldCycleDone {};
	bool fullCycle {}; // -wex-edp-full-cycle: also cycle on cold boot with donor T12
	bool trainingFixReady {};
	bool powerDomainReady {};
	uint32_t repairBusy {};
	uint32_t cycleSeq {};
	mach_vm_address_t powerWellEnableAux {}, powerWellDisableAux {};
	mach_vm_address_t powerWellEnableDDI {}, powerWellDisableDDI {};
	mach_vm_address_t powerWellEnableEngine {};
	// Independent opt-in (-wex-edp-wake-cycle): replay on -> doze -> on power cycle on wake.
	mach_vm_address_t orgFramebufferPower {};
	bool wakeCycleReady {}, wakeCycleArmed {}, wakeCycleBusy {};
	uint32_t wakeCycleLast {UINT32_MAX};
	uint32_t wakeCycleCount {};
};

struct Host {
	bool *active {};
	void **observationController {};
	mach_vm_address_t *orgRegisterRead {};
	const XELP::VBT::Ports *ports {};
	mach_vm_address_t adlsLightUp {};
};

bool install(State &state, KernelPatcher &patcher, size_t index,
	mach_vm_address_t address, size_t size, const Host &host);

// Independent opt-in adapter for sinks that advertise MAX_LINK_RATE=0 and optional link rates.
void configureOptionalRate(bool requested, bool *active, void **observationController,
	const XELP::VBT::Ports *ports, const XELP::Profile *profile,
	mach_vm_address_t *orgReadAUX, mach_vm_address_t *orgWriteAUX);
void optionalRateFixRead(void *port, uint32_t address, void *data, uint32_t length);
bool optionalRateTryWrite(void *port, uint32_t address, void *data, uint32_t length, uint32_t &result);
}
#endif
