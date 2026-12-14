#!/usr/bin/env python3
"""Source contract: eventTimeout must not take the IORegistry lock.

The 22:50 boot stalled in the kernel with the witness that called
setProperty on the event-machine stack. The native return is unchanged.
This check does not execute the accelerator.
"""
import re
from pathlib import Path

xe = (Path(__file__).resolve().parents[1] / 'WhateverXe/kern_xe.cpp').read_text()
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
assert 'thread_call_enter(tglTimeoutPublishCall)' in body
assert 'org(machine,index)' in body
assert 'return result' in body
install = xe[xe.find('void tglInstallProgressWatch'):xe.find('void tglInstallProgressWatch') + 2500]
assert 'thread_call_allocate(tglTimeoutPublish,nullptr)' in install
assert install.find('routeMultiple') < install.find('thread_call_allocate(tglTimeoutPublish')
print('tgl_timeout_watch: PASS')
