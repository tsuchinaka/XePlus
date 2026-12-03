// CPU-only tests: clang++ -std=c++17 -fsanitize=address,undefined tests/tgl_context_teardown.cpp
#include "../WhateverXe/kern_tgl_context_teardown.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

namespace {

alignas(16) uint8_t mockSched[0x200];
alignas(16) uintptr_t mockVtbl[64];
alignas(16) uint8_t mockCtx[0x100];
alignas(16) uint8_t mockTask[0x100];

int ctxPolls = 0, taskPolls = 0;
int ctxIdleAt = 0, taskIdleAt = 0;

bool mockIsContextIdle(void *s, void *c) {
	assert(s == mockSched && c == mockCtx);
	return ++ctxPolls >= ctxIdleAt;
}

bool mockIsGpuIdle(void *s) {
	assert(s == mockSched);
	return ++taskPolls >= taskIdleAt;
}

} // namespace

int main() {
	memset(mockSched, 0, sizeof(mockSched));
	memset(mockVtbl, 0, sizeof(mockVtbl));
	*reinterpret_cast<uintptr_t **>(mockSched) = mockVtbl;
	mockVtbl[TGLContextTeardown::kIsGpuIdleSlot] = reinterpret_cast<uintptr_t>(&mockIsGpuIdle);
	mockVtbl[TGLContextTeardown::kIsContextIdleSlot] = reinterpret_cast<uintptr_t>(&mockIsContextIdle);

	TGLContextTeardown::Counters c {};

	// Null safety
	TGLContextTeardown::drainContext(nullptr, mockSched, c);
	TGLContextTeardown::drainContext(mockCtx, nullptr, c);
	TGLContextTeardown::drainTask(nullptr, mockSched, c);
	TGLContextTeardown::drainTask(mockTask, nullptr, c);
	assert(c.contextFrees == 0 && c.taskFrees == 0);

	// Already idle fast path (0 delays)
	ctxPolls = 0; ctxIdleAt = 1;
	TGLContextTeardown::drainContext(mockCtx, mockSched, c);
	assert(c.contextFrees == 1 && c.contextWaits == 0 && c.contextDrained == 0 && ctxPolls == 1);

	// Busy context drains after 3 polls
	ctxPolls = 0; ctxIdleAt = 4;
	TGLContextTeardown::drainContext(mockCtx, mockSched, c);
	assert(c.contextFrees == 2 && c.contextWaits == 1 && c.contextDrained == 1 && ctxPolls == 4);

	// Already idle GPU fast path
	taskPolls = 0; taskIdleAt = 1;
	TGLContextTeardown::drainTask(mockTask, mockSched, c);
	assert(c.taskFrees == 1 && c.taskWaits == 0 && c.taskDrained == 0 && taskPolls == 1);

	// Busy GPU drains after 4 polls
	taskPolls = 0; taskIdleAt = 5;
	TGLContextTeardown::drainTask(mockTask, mockSched, c);
	assert(c.taskFrees == 2 && c.taskWaits == 1 && c.taskDrained == 1 && taskPolls == 5);

	puts("tgl_context_teardown: PASS");
	return 0;
}
