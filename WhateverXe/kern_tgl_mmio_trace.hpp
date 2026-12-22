// First-touch policy for -wex-trace-accel-mmio: which framebuffer register
// accesses are worth one console line while the accelerator starts. A hard
// freeze leaves no panic and loses the registry, so the last line on screen is
// the only record. Pure policy: no allocation, MMIO, locks or virtual calls.
#ifndef kern_tgl_mmio_trace_hpp
#define kern_tgl_mmio_trace_hpp

#include <stdint.h>

namespace TGLMMIOTrace {

constexpr uint32_t Slots = 1024; // power of two, at least twice MaxLines
constexpr uint32_t MaxLines = 400;

struct State {
	uint32_t armed {};
	uint32_t lines {};
	uint32_t seen[Slots] {}; // (reg << 1 | write) + 1; 0 is a free slot
};

inline void arm(State &s) { __atomic_store_n(&s.armed, 1U, __ATOMIC_RELEASE); }

// True once for each register and direction, up to MaxLines. Callers may race.
inline bool firstTouch(State &s, uint32_t reg, bool write) {
	if (!__atomic_load_n(&s.armed, __ATOMIC_ACQUIRE)) return false;
	if (__atomic_load_n(&s.lines, __ATOMIC_RELAXED) >= MaxLines) return false;
	const uint32_t key = ((reg << 1) | (write ? 1U : 0U)) + 1U;
	if (!key) return false;
	uint32_t slot = (key * 2654435761U) >> 22;
	for (uint32_t i = 0; i < Slots; ++i, slot = (slot + 1) & (Slots - 1)) {
		uint32_t expected = 0;
		if (__atomic_compare_exchange_n(&s.seen[slot], &expected, key, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
			return __atomic_fetch_add(&s.lines, 1U, __ATOMIC_RELAXED) < MaxLines;
		if (expected == key) return false;
	}
	return false;
}

} // namespace TGLMMIOTrace
#endif
