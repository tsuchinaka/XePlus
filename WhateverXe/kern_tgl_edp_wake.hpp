#ifndef KERN_TGL_EDP_WAKE_HPP
#define KERN_TGL_EDP_WAKE_HPP

#include <stdint.h>

namespace TGLEDPWake {

// IODetailedTimingInformationV2 layout offsets validated in donor SetupTimings/hwSetMode:
// +0x40 hActive, +0x44 hBlank, +0x50 vActive, +0x54 vBlank, +0x58 vSyncOffset, +0x5C vSyncWidth.
inline bool timingUsable(const uint8_t *t) {
	if (!t) return false;
	const auto hActive = *reinterpret_cast<const uint32_t *>(t + 0x40);
	const auto hBlank  = *reinterpret_cast<const uint32_t *>(t + 0x44);
	const auto vActive = *reinterpret_cast<const uint32_t *>(t + 0x50);
	const auto vBlank  = *reinterpret_cast<const uint32_t *>(t + 0x54);
	return hActive && vActive && (hActive + hBlank) && (vActive + vBlank);
}

// Clamp vertical sync offset/width into the blanking interval when rebuilt from live CRTC state.
inline void clampVerticalSync(uint8_t *t) {
	if (!t) return;
	const auto vBlank = *reinterpret_cast<const uint32_t *>(t + 0x54);
	auto &offset = *reinterpret_cast<uint32_t *>(t + 0x58);
	auto &width  = *reinterpret_cast<uint32_t *>(t + 0x5C);
	if (vBlank < 2U || offset < 1U || width < 1U || offset + width > vBlank) {
		offset = 1U;
		width = vBlank < 5U ? (vBlank > 1U ? vBlank - 1U : 1U) : 4U;
	}
}

inline bool matchesPanelTiming(const void *t, uint32_t activeWidth, uint32_t activeHeight) {
	if (!t || !activeWidth || !activeHeight) return false;
	const auto h = *reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(t) + 0x40);
	const auto v = *reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(t) + 0x50);
	return h == activeWidth && v == activeHeight;
}

// Tear down the pre-sleep internal DDI/transcoder state before a subsequent hwSetMode, or after
// framebuffer disable (handling -wex-tgl-edp-keep boots where GOP retained the cold boot mode).
inline bool shouldResetLinkOnModeSet(uint32_t completedModeSets, bool sawFBDisable,
                                     const void *timing, uint32_t activeWidth, uint32_t activeHeight) {
	if (!completedModeSets && !sawFBDisable) return false;
	return matchesPanelTiming(timing, activeWidth, activeHeight);
}

} // namespace TGLEDPWake

#endif
