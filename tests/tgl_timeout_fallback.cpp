#include "kern_tgl_timeout_fallback.hpp"
#include <cassert>

using namespace TGLTimeoutFallback;

int main() {
	State s {};
	// First NULL for an index is only recorded; a channel resets the streak.
	assert(!observe(s, 7, 1000, false));
	assert(s.calls == 1 && s.nulls == 1 && s.eligible == 0);
	assert(!observe(s, 7, 2000, true));
	assert(s.consecutive[7] == 0);
	assert(!observe(s, 7, 3000, false));
	assert(s.consecutive[7] == 1);
	// Second NULL inside WindowNs requests the channel-list fallback.
	assert(observe(s, 7, 4000, false));
	assert(s.consecutive[7] == 2 && s.eligible == 1);
	assert(observe(s, 7, 5000, false));
	assert(s.eligible == 2);
	recordChannel(s);
	assert(s.channels == 1);
	// Outside the window the streak restarts; per-index isolation holds.
	assert(!observe(s, 7, 5000 + WindowNs + 1, false));
	assert(s.consecutive[7] == 1);
	assert(!observe(s, 8, 5001, false));
	assert(s.consecutive[8] == 1);
	// Backwards time cannot create a false consecutive match.
	assert(!observe(s, 8, 4000, false));
	assert(s.consecutive[8] == 1);
	// Negative/out-of-range indexes are counted but never eligible.
	const auto beforeCalls = s.calls;
	assert(!observe(s, -1, 100, false));
	assert(!observe(s, static_cast<int32_t>(Slots), 101, false));
	assert(s.calls == beforeCalls + 2);
	// Intervals measured on an i5-1135G7 (WhateverXe #356): every repeat after
	// the first must be eligible, also while other indexes are polled between.
	State hw {};
	const uint64_t gaps[] {5374000000ULL, 5407000000ULL, 5430000000ULL, 5376000000ULL,
	                       5405000000ULL, 5404000000ULL, 5880000000ULL, 6360000000ULL};
	uint64_t now = 1000000000ULL;
	assert(!observe(hw, 15, now, false));
	uint32_t expected = 0;
	for (auto gap : gaps) {
		observe(hw, 19, now + gap / 2, false);
		now += gap;
		const auto before = hw.eligible;
		assert(observe(hw, 15, now, false));
		assert(hw.eligible == before + 1);
		++expected;
	}
	assert(expected == 8 && hw.consecutive[15] == 9);
	assert(hw.expired == 0 && hw.longestGapNs == 6360000000ULL);
	// A late repeat is counted, not treated as part of the streak.
	assert(!observe(hw, 15, now + WindowNs + 1, false));
	assert(hw.expired == 1 && hw.consecutive[15] == 1);
	// Counters and publication saturate instead of wrapping.
	State full {};
	full.calls = full.nulls = full.eligible = full.channels = UINT32_MAX;
	recordChannel(full);
	assert(full.channels == UINT32_MAX);
	uint64_t out[PublishedWords] {};
	publish(full, out);
	assert(out[0] == Schema && out[1] == UINT32_MAX && out[2] == UINT32_MAX &&
	       out[3] == UINT32_MAX && out[4] == UINT32_MAX);
	return 0;
}
