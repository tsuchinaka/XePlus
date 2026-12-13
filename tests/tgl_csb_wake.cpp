// CPU-only tests for CSB12 deferred wake ordering (keeping conservative pointerResetWrite mask).
#include "kern_tgl_csb.hpp"
#include <array>
#include <cassert>
#include <cstdio>

using namespace TGLCSB;

struct MaskedPtrModel {
    uint32_t reg {};
    void writeMasked(uint32_t word) {
        const uint32_t mask = (word >> 16) & 0xFFFFU;
        const uint32_t val = word & 0xFFFFU;
        reg = (reg & ~mask) | (val & mask);
    }
    uint32_t hwspWritePtr() const { return (reg >> 12) & 0xFU; }
    uint32_t readPtr() const { return (reg >> 8) & 0xFU; }
    uint32_t reservedNibble() const { return (reg >> 4) & 0xFU; }
    uint32_t mmioWritePtr() const { return reg & 0xFU; }
};

struct WakeIO {
    std::array<uint64_t, Capacity> slots {};
    uint32_t tail {0};
    MaskedPtrModel ptr;
    unsigned mmioResets {}, forceWakes {}, flushes {};

    void writeTail(uint32_t n) { tail = n; }
    void writeEntry(uint32_t i, uint64_t v) { slots.at(i) = v; }
    void flushEntriesAndTail() { ++flushes; }
    void resetPointers(uint32_t n) {
        ++forceWakes;
        ++mmioResets;
        ptr.writeMasked(pointerResetWrite(n));
    }
};

int main() {
    // 1. Conservative pointerResetWrite preserves bits 15:12 and reserved bits 7:4.
    assert(pointerResetWrite(ResetIndex) == 0x0F0F0B0BU);
    {
        MaskedPtrModel m;
        m.reg = 0x000073A3U;
        m.writeMasked(pointerResetWrite(ResetIndex));
        assert(m.hwspWritePtr() == 7 && m.readPtr() == 11 && m.reservedNibble() == 0xA && m.mmioWritePtr() == 11);
    }

    // 2. prepareDeferredWake resets CPU HWSP tail/entries/head and sets hardwareReady=false
    //    WITHOUT acquiring ForceWake or issuing MMIO CSB_PTR writes.
    {
        State state {4, Error::Unavailable};
        WakeIO io;
        io.slots.fill(0x1122334455667788ULL);
        io.tail = 4;
        io.ptr.reg = 0x00005424U;
        uint32_t nativeHead = 4;
        bool hardwareReady = true;

        prepareDeferredWake(state, io, nativeHead, hardwareReady);
        assert(!hardwareReady && !shouldProcessCSB(hardwareReady));
        assert(state.head == ResetIndex && state.error == Error::None && nativeHead == ResetIndex);
        assert(io.tail == ResetIndex && io.flushes == 1);
        assert(io.mmioResets == 0 && io.forceWakes == 0);
        assert(io.ptr.reg == 0x00005424U);
        for (uint64_t v : io.slots) assert(v == Sentinel);

        // First post-wake submission runs initialize(), resetting read+MMIO pointers to 11.
        initialize(state, io);
        __atomic_store_n(&hardwareReady, true, __ATOMIC_RELEASE);
        assert(shouldProcessCSB(hardwareReady));
        assert(io.mmioResets == 2 && io.forceWakes == 2);
        assert(io.ptr.hwspWritePtr() == 5 && io.ptr.readPtr() == ResetIndex &&
               io.ptr.reservedNibble() == 0x2U && io.ptr.mmioWritePtr() == ResetIndex);
    }

    puts("PASS TGLCSB deferred wake ordering (conservative pointerResetWrite 0x0F0F0B0B).");
    return 0;
}
