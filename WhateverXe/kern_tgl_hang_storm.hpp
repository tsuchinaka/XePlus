// Bounded storm accounting for repeated hang captures with the same signature.
// A storm repeats the same IPEHR/INSTDONE pair while Apple's restart path keeps
// skipping (no channel associated with the stamp). The first capture of a storm
// is the only one that can name the onset workload, so later repeats must not
// overwrite it. Pure policy: no allocation, MMIO, locks or virtual calls.
#ifndef kern_tgl_hang_storm_hpp
#define kern_tgl_hang_storm_hpp

#include <stdint.h>

namespace TGLHangStorm {

constexpr uint32_t Schema = 1;
// A repeat inside this window is the same storm. Apple's storm cycles on this
// machine were 8-14 minutes apart, so a short window would file each cycle as a
// fresh onset. A longer gap starts a new storm.
constexpr uint64_t RepeatWindowNs = 30ULL * 60 * 1000 * 1000 * 1000;

enum class Action : uint8_t { Record, Repeat };

struct State {
	uint64_t signature {};
	uint64_t firstNs {};
	uint64_t lastNs {};
	uint32_t count {};
	uint32_t repeats {};
};

// An unknown record (no IPEHR and no INSTDONE) must never match another one.
inline uint64_t signature(uint32_t ipehr, uint32_t instdone, uint32_t hwId, uint32_t ctxId) {
	if (!ipehr && !instdone) return 0;
	uint64_t h = 0x9e3779b97f4a7c15ULL;
	h ^= (static_cast<uint64_t>(ipehr) << 32) | instdone;
	h *= 0x100000001b3ULL;
	h ^= (static_cast<uint64_t>(hwId) << 32) | ctxId;
	return h ? h : 1;
}

// Record: capture the detailed snapshot. Repeat: count it, keep the onset
// capture. A backwards clock never replaces the onset evidence.
inline Action next(State &s, uint64_t sig, uint64_t nowNs) {
	if (!sig) {
		s = State {};
		return Action::Record;
	}
	if (!s.count || s.signature != sig) {
		s.signature = sig;
		s.firstNs = nowNs;
		s.lastNs = nowNs;
		s.count = 1;
		s.repeats = 0;
		return Action::Record;
	}
	if (s.count != UINT32_MAX) ++s.count;
	if (s.repeats != UINT32_MAX) ++s.repeats;
	if (nowNs >= s.lastNs) {
		const uint64_t gap = nowNs - s.lastNs;
		s.lastNs = nowNs;
		if (gap < RepeatWindowNs) return Action::Repeat;
		// Same signature after the quiet window is a new storm: keep the new
		// capture as its onset, but retain the accumulated repeat count.
		s.firstNs = nowNs;
		s.count = 1;
		s.repeats = 0;
		return Action::Record;
	}
	return Action::Repeat;
}

}  // namespace TGLHangStorm

#endif
