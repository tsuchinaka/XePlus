#include "kern_tgl_mmio_trace.hpp"
#include <assert.h>
#include <stdio.h>
using namespace TGLMMIOTrace;
int main() {
	static State s {};
	assert(!firstTouch(s, 0x2910, false)); // silent until armed
	arm(s);
	assert(firstTouch(s, 0x2910, false));
	assert(!firstTouch(s, 0x2910, false));
	assert(firstTouch(s, 0x2910, true)); // a write is a separate event
	assert(firstTouch(s, 0, false));
	uint32_t printed = 3;
	for (uint32_t r = 4; r < 0x4000; r += 4) printed += firstTouch(s, r, false);
	assert(printed == MaxLines);
	assert(!firstTouch(s, 0x145960, false)); // bounded
	puts("tgl_mmio_trace: PASS");
}
