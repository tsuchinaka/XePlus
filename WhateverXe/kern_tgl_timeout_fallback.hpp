// Bounded fallback for IGAccelEventMachine::eventTimeout.
// TGL's override scans active streamer contexts and returns NULL when all rings
// are disabled/idle, which leaves IOAccelEventMachineFast2::finishEvent retrying
// waitForStamp forever (commandQueueStop holds the terminate lock). After two
// consecutive NULL results for the same stamp index within WindowNs, hand the
// lookup to IOAccelEventMachineFast2::eventTimeout, whose channel-list scan can
// still return the waiting FIFO channel. No allocation, MMIO or I/O here.
//
// The driver itself waits about 5 s per attempt, and polls several stuck indexes
// in turn, so repeats for one index arrive 5.4-6.4 s apart on hardware. The
// window must sit well above that period or the streak never reaches two.
#ifndef kern_tgl_timeout_fallback_hpp
#define kern_tgl_timeout_fallback_hpp
#include <stdint.h>

namespace TGLTimeoutFallback {

constexpr uint32_t Schema = 2;
constexpr uint32_t PublishedWords = 7;
constexpr uint32_t Slots = 128;
constexpr uint64_t WindowNs = 20000000000ULL;

struct State {
	uint64_t lastNullNs[Slots] {};
	uint32_t consecutive[Slots] {};
	uint32_t calls {}, nulls {}, eligible {}, channels {};
	uint32_t expired {};    // repeats that came too late to count
	uint64_t longestGapNs {}; // longest repeat interval still inside the window
};

inline void saturatingIncrement(uint32_t &value) {
	uint32_t cur = __atomic_load_n(&value, __ATOMIC_RELAXED);
	while (cur != UINT32_MAX &&
	       !__atomic_compare_exchange_n(&value, &cur, cur + 1, false,
	                                    __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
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
	const bool ordered = last && ns >= last;
	if (!ordered || ns - last > WindowNs) {
		if (ordered && s.consecutive[index]) saturatingIncrement(s.expired);
		s.consecutive[index] = 1;
	} else {
		if (s.consecutive[index] && ns - last > __atomic_load_n(&s.longestGapNs, __ATOMIC_RELAXED))
			__atomic_store_n(&s.longestGapNs, ns - last, __ATOMIC_RELAXED);
		if (s.consecutive[index] != UINT32_MAX) ++s.consecutive[index];
	}
	s.lastNullNs[index] = ns;
	if (s.consecutive[index] < 2) return false;
	saturatingIncrement(s.eligible);
	return true;
}

inline void recordChannel(State &s) {
	saturatingIncrement(s.channels);
}

// schema, calls, nulls, eligible, channels, expired, longest gap in ns
// (atomic reads for concurrent publish)
inline void publish(const State &s, uint64_t *out) {
	out[0] = Schema;
	out[1] = __atomic_load_n(&s.calls, __ATOMIC_RELAXED);
	out[2] = __atomic_load_n(&s.nulls, __ATOMIC_RELAXED);
	out[3] = __atomic_load_n(&s.eligible, __ATOMIC_RELAXED);
	out[4] = __atomic_load_n(&s.channels, __ATOMIC_RELAXED);
	out[5] = __atomic_load_n(&s.expired, __ATOMIC_RELAXED);
	out[6] = __atomic_load_n(&s.longestGapNs, __ATOMIC_RELAXED);
}

}  // namespace TGLTimeoutFallback
#endif
