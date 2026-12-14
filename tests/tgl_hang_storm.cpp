#include "kern_tgl_hang_storm.hpp"
#include <cassert>

using namespace TGLHangStorm;

int main() {
	// Distinct signatures for distinct register pairs; unknown records never
	// match, including another unknown record.
	assert(signature(0x70000007, 0xffddfffe, 24, 8) != 0);
	assert(signature(0, 0, 24, 8) == 0);
	assert(signature(0x70000007, 0xffddfffe, 24, 8) != signature(0x70000007, 0xffddfffe, 8, 8));
	assert(signature(0x70000007, 0xffddfffe, 24, 8) != signature(0x70000008, 0xffddfffe, 24, 8));

	State s {};
	const uint64_t a = signature(0x70000007, 0xffddfffe, 24, 8);
	const uint64_t b = signature(0x7000000d, 0xffffffff, 24, 8);

	// First observation records.
	assert(next(s, a, 1000) == Action::Record && s.count == 1 && s.firstNs == 1000);
	// A repeat inside the window keeps the onset time and counts.
	assert(next(s, a, 2000) == Action::Repeat && s.count == 2 && s.firstNs == 1000 && s.lastNs == 2000);
	assert(next(s, a, 5000) == Action::Repeat && s.count == 3 && s.firstNs == 1000);
	// A different signature is a new event and captures again.
	assert(next(s, b, 6000) == Action::Record && s.count == 1 && s.firstNs == 6000 && s.repeats == 0);
	// The same signature again after the quiet window starts a new storm.
	assert(next(s, b, 6000 + RepeatWindowNs) == Action::Record && s.count == 1 &&
	       s.firstNs == 6000 + RepeatWindowNs);
	// A backwards clock never replaces the onset evidence.
	assert(next(s, b, 9000) == Action::Repeat && s.firstNs == 6000 + RepeatWindowNs);
	// An unknown record clears state and captures without a signature.
	assert(next(s, 0, 9000) == Action::Record && s.count == 0 && s.signature == 0);
	// Counting saturates instead of wrapping.
	State full {};
	full.signature = a;
	full.count = UINT32_MAX;
	full.repeats = UINT32_MAX;
	full.firstNs = 1;
	full.lastNs = 2;
	assert(next(full, a, 3) == Action::Repeat && full.count == UINT32_MAX && full.repeats == UINT32_MAX);
	return 0;
}
