#!/usr/bin/env python3
"""Source-contract test for -wex-skip-gputicks (TGL-H GT1 GPU_TICKS 0x2910).

Pins the workaround wiring: Tiger Lake-H GT1 or the boot argument sets
tglSkipGPUTicks, -wex-read-gputicks turns the automatic part off, and it
publishes WhateverXeSkipGPUTicks, and wrapTGLRegisterRead returns 0 for
0x2910 before any combo-clock translation or native ReadRegister32 call while
the flag is enabled. Hardware validation is separate: affected TGL-H GT1
systems should boot without the Machine Check/freeze and report
WhateverXeSkipGPUTicks=Yes; every other device keeps the native read.
"""
import json
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
xe = (root / 'WhateverXe/kern_xe.cpp').read_text()
hpp = (root / 'WhateverXe/kern_xe.hpp').read_text()

assert 'bool tglSkipGPUTicks {false};' in hpp, 'flag member missing from kern_xe.hpp'

names = json.loads((root / 'tests/fixtures/boot_argument_names.json').read_text())
assert '-wex-skip-gputicks' in names and names['-wex-skip-gputicks'] == [], \
    'boot-argument fixture must register -wex-skip-gputicks'

process = xe.index('void XE::processKernel(')
head = xe[process:xe.index('const auto physicalEntry=XELP::deviceEntry', process)]
assert 'selectProfile(XELP::deviceProfile(physicalGPU));' in head, 'processKernel head changed'
setup = '''tglSkipGPUTicks=checkKernelArgument("-wex-skip-gputicks") ||
		(XELP::hangsOnGPUTicks(xeProfile.identity) && !checkKernelArgument("-wex-read-gputicks"));'''
assert setup in head, 'boot argument or TGL-H GT1 must set tglSkipGPUTicks after selectProfile'
assert '-wex-read-gputicks' in names and '-wex-trace-accel-mmio' in names
assert 'IORegistryEntry::getRegistryRoot()->setProperty("WhateverXeSkipGPUTicks",tglSkipGPUTicks);' in head, \
    'WhateverXeSkipGPUTicks receipt missing'
assert head.index('selectProfile(XELP::deviceProfile(physicalGPU));') < \
    head.index(setup) < \
    head.index('WhateverXeSkipGPUTicks'), 'flag setup must precede MMIO/bootstrap'

read = xe.index('uint32_t XE::wrapTGLRegisterRead(void *access, unsigned long reg) {')
body = xe[read:xe.index('uint32_t XE::wrapTGLGMBus(', read)]
guard = 'if(reg==0x2910 && callbackXE->tglSkipGPUTicks)return 0;'
assert guard in body, '0x2910 skip guard missing'
first_code = body[body.index('{') + 1:].lstrip()
assert first_code.startswith(guard), 'skip guard must run before translation/tracing/native read'
assert body.index(guard) < body.index('comboClockAccess(access)') < body.index('orgTGLRegisterRead'), \
    'skip guard must precede combo-clock translation and the native read'
assert '-wex-skip-gputicks' not in body, 'flag must be latched once at processKernel'

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 't.cpp'
    src.write_text('''#include <stdint.h>
#include <assert.h>
#include <initializer_list>
#include "kern_xelp_devices.hpp"
int main() {
  for (uint32_t d : {0x9A60u, 0x9A68u, 0x9A70u}) assert(XELP::hangsOnGPUTicks(d << 16 | 0x8086));
  for (uint32_t d : {0x9A78u, 0x9A49u, 0x9A40u, 0x46A6u, 0x4680u, 0x1234u}) assert(!XELP::hangsOnGPUTicks(d << 16 | 0x8086));
  assert(!XELP::hangsOnGPUTicks(0x9A6810DE));
}
''')
    subprocess.run(['xcrun', 'clang++', '-std=c++17', '-I' + str(root / 'WhateverXe'), str(src), '-o', tmp + '/t'], check=True)
    subprocess.run([tmp + '/t'], check=True)

print('tgl_gputicks_skip: PASS')
