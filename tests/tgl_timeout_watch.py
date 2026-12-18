#!/usr/bin/env python3
"""Source contract: eventTimeout must not take the IORegistry lock.

The 22:50 boot stalled in the kernel with the witness that called
setProperty on the event-machine stack. The native return is unchanged.
This check does not execute the accelerator.
"""
import re
from pathlib import Path

root = Path(__file__).resolve().parents[1]
xe = (root / 'WhateverXe/kern_xe.cpp').read_text()
start = (root / 'WhateverXe/kern_start.cpp').read_text()
m = re.search(r'void \*wrapTGLEventTimeout\(void \*machine,int32_t index\) \{', xe)
assert m, 'wrapTGLEventTimeout missing'
depth = 0
i = xe.find('{', m.start())
body_start = i + 1
for i in range(i, len(xe)):
    if xe[i] == '{':
        depth += 1
    elif xe[i] == '}':
        depth -= 1
        if depth == 0:
            body = xe[body_start:i]
            break
else:
    raise SystemExit('wrapTGLEventTimeout has no closing brace')

assert 'setProperty' not in body, 'eventTimeout must not publish on its own stack'
assert 'tglTimeoutArmed' in body, 'recording must wait until accelerator start returns'
assert 'thread_call_enter(tglTimeoutPublishCall)' in body
assert 'return org(machine,index)' in body
assert 'void *result=org(machine,index)' in body
assert 'tglBaseEventTimeout' in body
assert 'TGLTimeoutFallback::observe' in body
assert 'return result' in body
install = xe[xe.find('void tglInstallProgressWatch'):xe.find('void tglInstallProgressWatch') + 2800]
assert '0x55, 0x48, 0x89, 0xE5' in xe
assert '0x48, 0x83, 0xEC, 0x18' in xe
assert 'size>0x15f22+sizeof(tglEventTimeoutPrologue)' in install
assert '-wex-tgl-no-timeout-watch' in install
assert 'routeMultipleLong(index,timeoutHook,1,address,size)' in install
assert 'routeMultiple(index,timeoutHook' not in install
assert 'thread_call_allocate(tglTimeoutPublish,nullptr)' in install
host = (root / 'WhateverXe/kern_host.cpp').read_text()
assert 'processAccelFamily' in xe
assert 'TGLTimeoutFallbackReady' in xe
assert 'xe.processAccelFamily(patcher,index,address,size)' in host
assert 'if(!accelSeen)processLoadedDependency(patcher,accelFamily)' in host
assert 'printf("XePlus: progress watch' in install
assert 'printf("XePlus: kext init\\n")' in start
print('tgl_timeout_watch: PASS')
