#!/usr/bin/env python3
"""Verify auto-allow3d, auto-host-scheduling, and Tiger Lake CPU PM defaults."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
xe = (root / "WhateverXe/kern_xe.cpp").read_text()
xepm_cpp = (root / "WhateverXe/kern_xepm.cpp").read_text()

for token in (
    "tglAllow3DRequested()",
    "tglHostSchedRequested()",
    "TGLAutoAllow3DReady",
    "TGLAutoHostSchedReady",
    "TGLFBAutoHostSchedReady",
    'checkKernelArgument("-wex-guc")',
):
    assert token in xe, f"missing {token} in kern_xe.cpp"

assert 'checkKernelArgument("-wex-no-pmg4")' in xepm_cpp
assert "XEPM::isTigerLakeCpu" in xepm_cpp

code = r'''
#include "kern_xepm.hpp"
#include <cassert>
#include <cstdio>

int main() {
    // Tiger Lake-U (Family 6, Model 0x8C, stepping 1 -> 0x000806C1)
    assert(XEPM::isTigerLakeCpu(0x000806C1U));
    // Tiger Lake-H (Family 6, Model 0x8D, stepping 1 -> 0x000806D1)
    assert(XEPM::isTigerLakeCpu(0x000806D1U));
    // Ice Lake (0x7E), Alder Lake-P (0x9A), Raptor Lake (0xB7), Coffee Lake (0x9E)
    assert(!XEPM::isTigerLakeCpu(0x000706E5U));
    assert(!XEPM::isTigerLakeCpu(0x000906A3U));
    assert(!XEPM::isTigerLakeCpu(0x000B0671U));
    assert(!XEPM::isTigerLakeCpu(0x000906EAU));
    puts("PASS: tgl_auto_boot_args CPU and patch guards");
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix="wex-auto-boot-") as d:
    cpp = Path(d) / "test.cpp"
    exe = Path(d) / "test"
    cpp.write_text(code)
    subprocess.run(
        ["clang++", "-std=c++17", "-Wall", "-Werror", "-I" + str(root / "WhateverXe"), str(cpp), "-o", str(exe)],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
