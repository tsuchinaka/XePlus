#include "kern_tgl_timeout_watch.hpp"
#include <cassert>

using namespace TGLTimeoutWatch;

int main() {
	State s {};
	// Ring order follows call order; the count tracks every call.
	for (uint32_t i = 0; i < Slots * 2 + 1; ++i)
		note(s, 1000 + i, static_cast<int32_t>(i), (i & 1) == 0);
	assert(s.count == Slots * 2 + 1);
	assert(s.last[0].ns == 1016 && s.last[0].index == 16 && s.last[0].result == 1);
	assert(s.last[1].ns == 1009 && s.last[1].index == 9 && s.last[1].result == 0);
	// A null result and a negative index are recorded, not dropped.
	note(s, 77, -1, false);
	assert(s.count == Slots * 2 + 2);
	const uint32_t at = (s.count - 1) % Slots;
	assert(static_cast<int32_t>(s.last[at].index) == -1 && s.last[at].result == 0 && s.last[at].ns == 77);
	// Publishing keeps the schema, the count and the encoded index/result.
	uint64_t out[2 + Slots * 2] {};
	publish(s, out);
	assert(out[0] == Schema && out[1] == s.count);
	assert(out[3] == (static_cast<uint64_t>(static_cast<uint32_t>(s.last[0].index)) |
	                  (static_cast<uint64_t>(s.last[0].result) << 32)));
	// Saturation must not wrap the count back to zero.
	State full {};
	full.count = UINT32_MAX;
	note(full, 1, 2, true);
	assert(full.count == UINT32_MAX);
	return 0;
}
