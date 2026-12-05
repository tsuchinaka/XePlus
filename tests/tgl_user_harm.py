"""XePlus must not add a live register store or a registry allocation on these paths."""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
source = (root / "WhateverXe/kern_xe.cpp").read_text()

def function(name, needle):
    start = source.index(needle)
    # Take the following brace block. Nested braces stay inside.
    open_at = source.index("{", start)
    depth = 0
    for i in range(open_at, len(source)):
        depth += source[i] == "{"
        depth -= source[i] == "}"
        if depth == 0:
            return source[start:i + 1]
    raise SystemExit(f"unclosed {name}")

notify = function("tglHostPMNotify", "uint32_t tglHostPMNotify(")
if "setProperty(" in notify:
    sys.exit("tglHostPMNotify still publishes registry objects from the power callback")
if "0xA210" not in notify or "0x1381A8" not in notify:
    sys.exit("tglHostPMNotify dropped the read-only power mirrors")
if re.search(r"base\+0xA210\)\s*=", notify) or "PG_ENABLE=" in notify:
    sys.exit("tglHostPMNotify writes PG_ENABLE")

submit = function("wrapTGLHostSubmit", "void XE::wrapTGLHostSubmit(")
if "WriteInhibited && tglGSYNCReady" in submit:
    sys.exit("submit still forces a GSYNC write after WriteInhibited")
if submit.count("TGLGSYNC::apply(") != 1:
    sys.exit(f"submit apply count {submit.count('TGLGSYNC::apply(')} != 1")
if "needsInitialize" not in submit:
    sys.exit("submit lost the reset-generation GSYNC initialize")

install = function("xelpInstallHostRPS", "bool XE::xelpInstallHostRPS(")
if "TGLHostPowerRegs" not in install or "tglHostPowerRegsSerialize" not in install:
    sys.exit("host RPS route does not publish the on-demand power serializer")

header = (root / "WhateverXe/kern_tgl_recovery.hpp").read_text()
for banned in ("0xB0A0", "0xA210", "submitExecList", "PG_ENABLE"):
    if banned in header:
        sys.exit(f"recovery header contains {banned}")
if header.count("0x180") != 1:
    sys.exit("recovery added another scheduler resume")
body = header[header.index("inline Result resetAndResume"):]
if "rcsLostStamp" not in body:
    sys.exit("RCS recovery dropped the donor stamp")
if "RcsExecListStatus" in header or "noActiveElement" in header:
    sys.exit("recovery header still contains Gen9 exec-list status bitmasks")
if "oneShotResume" in header:
    sys.exit("recovery kept the extra scheduler resume")

process = function("wrapTGLCSBProcess", "void XE::wrapTGLCSBProcess(")
for banned in ("tglCSBExecListInactive", "promoteLostIdle", "dropLostIdleRepeat", "submitExecList", "oneShotResume", "field<Resume>"):
    if banned in process:
        sys.exit(f"CSB process path contains {banned}")

extras = function("tglInstallStabilityAndFencePatches", "static void tglInstallStabilityAndFencePatches(")
if "autoNoCCS" not in extras or "-wex-noccs" not in extras or "-wex-ccs" not in extras:
    sys.exit("NoCCS patch must support autoNoCCS, -wex-noccs, and -wex-ccs opt-out")

print("ok")
