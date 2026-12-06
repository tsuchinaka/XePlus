// Clean-room Tiger Lake (Gen12) HDMI/DP Display Audio support for AppleHDA.
// BSD-3-Clause.
#ifndef KERN_TGL_HDMI_AUDIO_HPP
#define KERN_TGL_HDMI_AUDIO_HPP

#include <Headers/kern_patcher.hpp>
#include "kern_xelp_platform.hpp"

class IOPCIDevice;
class IOService;

namespace TGLHDMIAudio {

// Register AppleHDAController and AppleHDA load callbacks with Lilu.
void init();

// Record Tiger Lake admission and GPU device from early firmware capture (no MMIO).
void configure(IOPCIDevice *gpu, const XELP::Profile &profile);

// Install framebuffer-side external display audio flag hook on AppleIntelTGLGraphicsFramebuffer.
bool processFramebuffer(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size);

// Acquire balanced PG3 audio power-well reference via AppleIntelPowerWell after FB start.
void onFramebufferStarted(IOService *controller, mach_vm_address_t enablePG, mach_vm_address_t disablePG);

} // namespace TGLHDMIAudio

#endif // KERN_TGL_HDMI_AUDIO_HPP
