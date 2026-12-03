// SPDX-License-Identifier: BSD-3-Clause
// Gen12 context/task teardown drain barrier (WhateverXe #62 / #137).
// Waits (bounded to 50 ms) for in-flight post-sync writes (MI_FLUSH_DW / PIPE_CONTROL)
// to quiesce before IGHardwareContext::free or IGAccelTask::free releases GPU mappings,
// preventing WebRTC/media teardown GPU reset loops.
#ifndef kern_tgl_context_teardown_hpp
#define kern_tgl_context_teardown_hpp

#include <stddef.h>
#include <stdint.h>

#ifdef KERNEL
#include <IOKit/IOLib.h>
#else
#include <chrono>
#include <thread>
inline void tglTeardownDelayUs(unsigned us) {
	std::this_thread::sleep_for(std::chrono::microseconds(us));
}
#endif

namespace TGLContextTeardown {

constexpr size_t kIsGpuIdleSlot     = 0x160 / sizeof(uintptr_t);
constexpr size_t kIsContextIdleSlot = 0x168 / sizeof(uintptr_t);
constexpr unsigned kMaxPolls        = 500;
constexpr unsigned kPollDelayUs     = 100;

struct Counters {
	uint32_t contextFrees {};
	uint32_t contextWaits {};
	uint32_t contextDrained {};
	uint32_t taskFrees {};
	uint32_t taskWaits {};
	uint32_t taskDrained {};
};

inline void delayUs(unsigned us) {
#ifdef KERNEL
	IODelay(us);
#else
	tglTeardownDelayUs(us);
#endif
}

inline void drainContext(void *context, void *scheduler, Counters &counters) {
	if (!context || !scheduler) return;
	__atomic_fetch_add(&counters.contextFrees, 1U, __ATOMIC_RELAXED);
	auto *vtable = *reinterpret_cast<uintptr_t *const *>(scheduler);
	if (!vtable) return;
	auto isIdle = reinterpret_cast<bool (*)(void *, void *)>(vtable[kIsContextIdleSlot]);
	if (!isIdle) return;
	if (!isIdle(scheduler, context)) {
		__atomic_fetch_add(&counters.contextWaits, 1U, __ATOMIC_RELAXED);
		for (unsigned i = 0; i < kMaxPolls; ++i) {
			delayUs(kPollDelayUs);
			if (isIdle(scheduler, context)) {
				__atomic_fetch_add(&counters.contextDrained, 1U, __ATOMIC_RELAXED);
				break;
			}
		}
	}
}

inline void drainTask(void *task, void *scheduler, Counters &counters) {
	if (!task || !scheduler) return;
	__atomic_fetch_add(&counters.taskFrees, 1U, __ATOMIC_RELAXED);
	auto *vtable = *reinterpret_cast<uintptr_t *const *>(scheduler);
	if (!vtable) return;
	auto isGpuIdle = reinterpret_cast<bool (*)(void *)>(vtable[kIsGpuIdleSlot]);
	if (!isGpuIdle) return;
	if (!isGpuIdle(scheduler)) {
		__atomic_fetch_add(&counters.taskWaits, 1U, __ATOMIC_RELAXED);
		for (unsigned i = 0; i < kMaxPolls; ++i) {
			delayUs(kPollDelayUs);
			if (isGpuIdle(scheduler)) {
				__atomic_fetch_add(&counters.taskDrained, 1U, __ATOMIC_RELAXED);
				break;
			}
		}
	}
}

} // namespace TGLContextTeardown

#endif // kern_tgl_context_teardown_hpp
