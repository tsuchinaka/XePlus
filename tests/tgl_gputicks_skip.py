#!/usr/bin/env python3
"""Source-contract test for -wex-skip-gputicks (TGL-H GT1 GPU_TICKS 0x2910).

Pins the opt-in workaround wiring: the boot argument sets tglSkipGPUTicks and
publishes WhateverXeSkipGPUTicks, and wrapTGLRegisterRead returns 0 for
0x2910 before any combo-clock translation or native ReadRegister32 call while
the flag is enabled. Hardware validation is separate: affected TGL-H GT1
systems should boot without the Machine Check/freeze and report
WhateverXeSkipGPUTicks=Yes; default off stays unchanged.
"""
import json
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
assert 'tglSkipGPUTicks=checkKernelArgument("-wex-skip-gputicks");' in head, \
    'boot argument must set tglSkipGPUTicks after selectProfile'
assert 'IORegistryEntry::getRegistryRoot()->setProperty("WhateverXeSkipGPUTicks",tglSkipGPUTicks);' in head, \
    'WhateverXeSkipGPUTicks receipt missing'
assert head.index('selectProfile(XELP::deviceProfile(physicalGPU));') < \
    head.index('tglSkipGPUTicks=checkKernelArgument("-wex-skip-gputicks");') < \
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

print('tgl_gputicks_skip: PASS')
