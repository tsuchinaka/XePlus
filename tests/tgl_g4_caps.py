#!/usr/bin/env python3
"""G4 compiler caps, L3 cache size, and RP frequency caps are not the 9A49 donor SKU.

Oracle is the TGL PRM Vol4 shape: 48 EU, 3 DSS, 6 native subslices, 6 L3 banks
(2880 KiB L3 cache at 480 KiB/bank, 384 KiB URB) and hardware GEN6_RP_STATE_CAP
(0x145998) RP0/RPn MHz bounds plus GEN10_FREQ_INFO_REC (0x145ef0) RPe. A failed readout must not turn that into zero
banks, and the framebuffer must keep advertising platform 9A490000, which is
the ID lighting this panel. This does not compile a pixel shader or execute IGC;
TGLURBBankTopologyReady, TGLG4L3CacheSizeReady and TGLG4FreqCapsReady are the
runtime properties set after each guarded patch is installed.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "WhateverXe/kern_xe.cpp").read_text()
HEADER = (ROOT / "WhateverXe/kern_xelp_gt_resources.hpp").read_text()

assert "const uint32_t platform = 0x9A490000" not in SOURCE
assert "XELP::tglFramebufferPlatformID(xeProfile.gt)" in SOURCE
assert "WEXG4CompilerCaps" in SOURCE
assert "WEXG4FreqCaps" in SOURCE
assert "TGLURBBankTopologyReady" in SOURCE
assert "TGLG4L3CacheSizeReady" in SOURCE
assert "TGLG4FreqCapsReady" in SOURCE
assert "tglGT2Detected && !g4URB" in SOURCE
assert "g4URB ? urbReplaceG4" in SOURCE
assert "XELP::decodeRPCaps(io.read(0x145998), io.read(0x145EF0), tglG4RPCaps)" in SOURCE
assert "XELP::isTGLB0Silicon(xeProfile.identity,xeProfile.revision,xeProfile.overridden())" in SOURCE
assert "TGLG4B0WorkaroundsReady" in SOURCE
assert "TGLGSYNC::needsInitialize(" in SOURCE
assert "TGLGSYNC::needsRetentionSample(" in SOURCE
# A 256-submit sample lets 255 exec lists out after RC6 clears bit 2.
assert "gsyncSeq & 255" not in SOURCE
for token in ("eus = 48", "dss = 3", "nativeSubslices = 6", "l3Banks = 6",
              "urbKiB = 384", "l3CacheKiB = 2880",
              "platformID = 0x9A780000", "donorPlatformID = 0x9A490000"):
    assert token in HEADER, token

if len(sys.argv) > 1:
    donor = Path(sys.argv[1]).read_bytes()
    assert donor[0x2A752:0x2A75C] == bytes([0xC7,0x83,0x60,0x11,0x00,0x00,0x00,0x0F,0x00,0x00])
    assert donor[0x286DE:0x286E8] == bytes([0x48,0xB8,0xE8,0x03,0x00,0x00,0xC2,0x01,0x00,0x00])
    assert donor[0x3A7B6:0x3A7D0] == bytes([0x41,0x80,0xBD,0xC9,0,0,0,0,0x74,0x10,0x41,0xC6,0x85,0xC9,0,0,0,0,0x89,0xC8,0x83,0xC8,0x04,0x89,0x45,0xC0])
    assert donor[0x7C313:0x7C31E] == bytes([0x41,0xC7,0x87,0x0C,0x11,0,0,0,0,0,0x80])
    assert donor[0x84EA4:0x84EAE] == bytes([0x48,0xB8,0x04,0x00,0x00,0x7A,0x98,0x44,0x10,0x01])
    assert donor[0x84F95:0x84F9F] == bytes([0x48,0xB8,0x04,0x00,0x00,0x7A,0x18,0x05,0x00,0x01])

code = r"""
#include "kern_xelp_platform.hpp"
#include <cassert>
#include <cstring>
#include <initializer_list>
#include <sys/mman.h>

int main() {
 static_assert(XELP::G4Caps::eus == 48);
 static_assert(XELP::G4Caps::dss == 3);
 static_assert(XELP::G4Caps::nativeSubslices == 6);
 static_assert(XELP::G4Caps::l3Banks == 6);
 static_assert(XELP::G4Caps::urbKiB == 384);
 static_assert(XELP::G4Caps::l3CacheKiB == 2880);
 static_assert(XELP::G4Caps::l3Banks != 8);
 assert(XELP::tglFramebufferPlatformID(XELP::GT::TGLG4) == 0x9A490000u);
 assert(XELP::tglFramebufferPlatformID(XELP::GT::TGLGT2) == 0x9A490000u);
 assert(XELP::tglFramebufferPlatformID(XELP::GT::TGLGT1) == 0x9A490000u);
 assert(XELP::tglFramebufferPlatformID(XELP::GT::ADLSSmall) == 0x9A490000u);
 assert(XELP::identify(0x9A788086u, 3).gt == XELP::GT::TGLG4);

 // Verify RP decoding against live 9A78 hardware: STATE_CAP 0x00020819 gives
 // RPn/RP0, GEN10_FREQ_INFO_REC 0x19000700 bits[15:8]=7 gives RPe 350 MHz
 // (the STATE_CAP byte alone would misreport 400 MHz).
 XELP::RPCaps rp{};
 assert(XELP::decodeRPCaps(0x00020819u, 0x19000700u, rp));
 assert(rp.minMHz == 100 && rp.baseMHz == 350 && rp.maxMHz == 1250 && rp.raw == 0x00020819u);
 // Missing/out-of-range freqInfo keeps the legacy STATE_CAP byte fallback.
 assert(XELP::decodeRPCaps(0x00020819u, rp) && rp.baseMHz == 400);
 assert(XELP::decodeRPCaps(0x00020819u, 0xFFFFFFFFu, rp) && rp.baseMHz == 400);
 assert(XELP::decodeRPCaps(0x00020819u, 0x0000FF00u, rp) && rp.baseMHz == 400);
 assert(XELP::decodeRPCaps(0x00020019u, rp) && rp.minMHz == 100 && rp.baseMHz == 0 && rp.maxMHz == 1250);
 for (uint32_t bad : {0u, UINT32_MAX, 0x00000819u, 0x001A0819u, 0x00020856u, 0x00040219u, 0x00021A19u})
  assert(!XELP::decodeRPCaps(bad, rp));

 // CPU-execute the exact L3 cache store replacement (movl $2880, 0x1160(%rbx)).
 auto page = static_cast<uint8_t *>(mmap(nullptr, 4096, PROT_READ|PROT_WRITE|PROT_EXEC, MAP_PRIVATE|MAP_ANON, -1, 0));
 assert(page != MAP_FAILED);
 memset(page, 0xCC, 4096);
 const uint8_t l3Prog[] {
  0x53, 0x48, 0x89, 0xFB, // push rbx; mov rbx, rdi
  0xC7, 0x83, 0x60, 0x11, 0x00, 0x00,
  static_cast<uint8_t>(XELP::G4Caps::l3CacheKiB & 0xFFU),
  static_cast<uint8_t>((XELP::G4Caps::l3CacheKiB >> 8) & 0xFFU), 0x00, 0x00,
  0x5B, 0xC3 // pop rbx; ret
 };
 memcpy(page, l3Prog, sizeof(l3Prog));
 uint8_t state[0x1200];
 memset(state, 0xA5, sizeof(state));
 reinterpret_cast<void (*)(void *)>(page)(state);
 uint32_t l3 = 0;
 memcpy(&l3, state + 0x1160, 4);
 assert(l3 == 2880u);
 for (unsigned i = 0; i < sizeof(state); ++i)
  if (i < 0x1160 || i >= 0x1164) assert(state[i] == 0xA5);

 // CPU-execute the exact frequency movabsq + store replacement (hwInfo+0x40/+0x44).
 assert(XELP::decodeRPCaps(0x00020819u, rp));
 memset(page, 0xCC, 4096);
 const uint8_t freqProg[] {
  0x48, 0xB8,
  static_cast<uint8_t>(rp.maxMHz & 0xFFU), static_cast<uint8_t>((rp.maxMHz >> 8) & 0xFFU), 0x00, 0x00,
  static_cast<uint8_t>(rp.minMHz & 0xFFU), static_cast<uint8_t>((rp.minMHz >> 8) & 0xFFU), 0x00, 0x00,
  0x48, 0x89, 0x87, 0x50, 0x11, 0x00, 0x00, // movq %rax, 0x1150(%rdi)
  0xC3
 };
 memcpy(page, freqProg, sizeof(freqProg));
 memset(state, 0xA5, sizeof(state));
 reinterpret_cast<void (*)(void *)>(page)(state);
 uint32_t maxF = 0, minF = 0;
 memcpy(&maxF, state + 0x1150, 4);
 memcpy(&minF, state + 0x1154, 4);
 assert(maxF == 1250u && minF == 100u);
 for (unsigned i = 0; i < sizeof(state); ++i)
  if (i < 0x1150 || i >= 0x1158) assert(state[i] == 0xA5);

 // Sanitize optional framebuffer-unifiedmem working-set budget.
 constexpr uint64_t GiB = 1024ULL * 1024ULL * 1024ULL;
 assert(XELP::sanitizeUnifiedMemSize(0, 16 * GiB, 0) == 0);
 assert(XELP::sanitizeUnifiedMemSize(0x60000001u, 16 * GiB, 0) == 0); // unaligned
 assert(XELP::sanitizeUnifiedMemSize(0x10000000u, 16 * GiB, 0) == 0x20000000u); // clamped to 512 MiB
 assert(XELP::sanitizeUnifiedMemSize(0xC0000000u, 16 * GiB, 0) == 0xC0000000u); // 3072 MiB on 16 GiB RAM
 assert(XELP::sanitizeUnifiedMemSize(0xF0000000u, 16 * GiB, 0) == 0xE0000000u); // clamped to 3584 MiB
 assert(XELP::sanitizeUnifiedMemSize(0xC0000000u,  4 * GiB, 0) == 0x80000000u); // clamped to RAM/2 (2048 MiB)
 assert(XELP::sanitizeUnifiedMemSize(0xC0000000u, 512ULL * 1024ULL * 1024ULL, 0) == 0); // < 1 GiB RAM -> fallback

 // CPU-execute getUnifiedMemorySize() 0x4315A replacement (movl $0xC0000000, %eax; 6x nop; ret).
 uint8_t umProg[] = {
  0xB8, 0x00, 0x00, 0x00, 0xC0,
  0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
  0xC3
 };
 memcpy(page, umProg, sizeof(umProg));
 const uint64_t umRes = reinterpret_cast<uint64_t (*)()>(page)();
 assert(umRes == 0x00000000C0000000ULL && (umRes >> 20) == 3072ULL);

 // Physical TGL-U B0 stepping (8086:9A78 G4 and 8086:9A49 GT2, rev 1, non-overridden).
 assert(XELP::isTGLG4B0Silicon(0x9A788086u, 1, false));
 assert(!XELP::isTGLG4B0Silicon(0x9A788086u, 1, true));
 assert(!XELP::isTGLG4B0Silicon(0x9A788086u, 0, false));
 assert(!XELP::isTGLG4B0Silicon(0x9A788086u, 3, false));
 assert(!XELP::isTGLG4B0Silicon(0x9A498086u, 1, false));
 assert(XELP::isTGLB0Silicon(0x9A788086u, 1, false));
 assert(XELP::isTGLB0Silicon(0x9A498086u, 1, false));
 assert(!XELP::isTGLB0Silicon(0x9A498086u, 1, true));
 assert(!XELP::isTGLB0Silicon(0x9A498086u, 0, false));
 assert(!XELP::isTGLB0Silicon(0x46A38086u, 1, false));

 munmap(page, 4096);
 return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="tgl-g4-caps-") as tmp:
    path = Path(tmp) / "test.cpp"
    path.write_text(code)
    exe = Path(tmp) / "test"
    subprocess.run(["clang++", "-arch", "x86_64", "-std=c++17", "-O1", "-fsanitize=address,undefined",
                    "-I" + str(ROOT / "WhateverXe"), str(path), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
if len(sys.argv) > 2:
    fb = Path(sys.argv[2]).read_bytes()
    um_orig = bytes([0x48, 0x69, 0xC0, 0xC0, 0x01, 0x00, 0x00, 0x8B, 0x44, 0x01, 0x1C])
    assert fb[0x4315A:0x4315A + len(um_orig)] == um_orig, "TGLFramebuffer 0x4315A getUnifiedMemorySize mismatch"
print("PASS G4 caps (48 EU / 3 DSS / 6 banks / 2880 KiB L3 / RP freq caps / unifiedmem) and platform 9A490000")
