// Bounded fallback for IGAccelEventMachine::eventTimeout.
// TGL's override scans active streamer contexts and returns NULL when all rings
// are disabled/idle, which leaves IOAccelEventMachineFast2::finishEvent retrying
// waitForStamp forever (commandQueueStop holds the terminate lock). After two
// consecutive NULL results for the same stamp index within WindowNs, hand the
// lookup to IOAccelEventMachineFast2::eventTimeout, whose channel-list scan can
// still return the waiting FIFO channel. No allocation, MMIO or I/O here.
#ifndef kern_tgl_timeout_fallback_hpp
#define kern_tgl_timeout_fallback_hpp
#include <stdint.h>

namespace TGLTimeoutFallback {

constexpr uint32_t Schema = 1;
constexpr uint32_t Slots = 128;
constexpr uint64_t WindowNs = 5000000000ULL;

struct State {
	uint64_t lastNullNs[Slots] {};
	uint32_t consecutive[Slots] {};
	uint32_t calls {}, nulls {}, eligible {}, channels {};
};

inline void saturatingIncrement(uint32_t &value) {
	if (value != UINT32_MAX) ++value;
}

// Returns true only when the native NULL should be retried with the base
// channel-list lookup. A returned channel resets the per-index streak.
inline bool observe(State &s, int32_t index, uint64_t ns, bool hasChannel) {
	saturatingIncrement(s.calls);
	if (hasChannel) {
		if (index >= 0 && static_cast<uint32_t>(index) < Slots) s.consecutive[index] = 0;
		return false;
	}
	saturatingIncrement(s.nulls);
	if (index < 0 || static_cast<uint32_t>(index) >= Slots) return false;
	const auto last = s.lastNullNs[index];
	if (!last || ns < last || ns - last > WindowNs) s.consecutive[index] = 1;
	else if (s.consecutive[index] != UINT32_MAX) ++s.consecutive[index];
	s.lastNullNs[index] = ns;
	if (s.consecutive[index] < 2) return false;
	saturatingIncrement(s.eligible);
	return true;
}

inline void recordChannel(State &s) {
	saturatingIncrement(s.channels);
}

// schema, calls, nulls, eligible, channels
inline void publish(const State &s, uint64_t *out) {
	out[0] = Schema;
	out[1] = s.calls;
	out[2] = s.nulls;
	out[3] = s.eligible;
	out[4] = s.channels;
}

}  // namespace TGLTimeoutFallback
#endif
