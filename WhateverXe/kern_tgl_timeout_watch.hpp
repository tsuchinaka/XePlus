// Bounded observation of the accelerator's per-stamp timeout call.
// It records what the native event machine asked to time out and whether a
// channel was returned. Pure bookkeeping: no MMIO, allocation or driver calls.
#ifndef kern_tgl_timeout_watch_hpp
#define kern_tgl_timeout_watch_hpp

#include <stdint.h>

namespace TGLTimeoutWatch {

constexpr uint32_t Schema = 1;
constexpr uint32_t Slots = 8;

struct Record {
	uint64_t ns;
	int32_t index;
	uint8_t result;
	uint8_t reserved[3];
};

struct State {
	uint32_t count;
	Record last[Slots];
};

inline void note(State &s, uint64_t ns, int32_t index, bool result) {
	const uint32_t c = __atomic_load_n(&s.count, __ATOMIC_RELAXED);
	Record &r = s.last[c % Slots];
	r.ns = ns;
	r.index = index;
	r.result = result ? 1 : 0;
	r.reserved[0] = r.reserved[1] = r.reserved[2] = 0;
	const uint32_t next = c == UINT32_MAX ? c : c + 1;
	__atomic_store_n(&s.count, next, __ATOMIC_RELEASE);
}

// 1 = schema, 2 = count, then ns/{index|result<<32} pairs for each slot.
inline void publish(const State &s, uint64_t *out) {
	out[0] = Schema;
	out[1] = s.count;
	for (uint32_t i = 0; i < Slots; ++i) {
		const Record &r = s.last[i];
		out[2 + i * 2] = r.ns;
		out[3 + i * 2] = static_cast<uint64_t>(static_cast<uint32_t>(r.index)) |
			(static_cast<uint64_t>(r.result) << 32);
	}
}

}  // namespace TGLTimeoutWatch

#endif
