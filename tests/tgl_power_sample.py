#!/usr/bin/env python3
"""Contract check: TGLPowerSample serves continuous XeMenuBar GPU TOP polling.

The sampler reads only the always-accessible mirror regs (no forcewake/MMIO
writes). Its diagnostic read cap must not stop interactive RC6/busy polling
after the old 512 samples (~17 minutes at 2 s); keep the monotonic counter and
the safe register list intact.
"""
from pathlib import Path
root = Path(__file__).resolve().parents[1]
source = (root / 'WhateverXe/kern_xe.cpp').read_text()
start = source.index('bool tglPowerSerialize(')
end = source.index('// r133:', start)
fn = source[start:end]
assert 'q[11]<512' not in fn, 'old 512-read cap returned'
assert 'q[11]<0x7FFFFFFFU' in fn, 'continuous polling cap missing'
assert 'q[11]=__atomic_fetch_add(&reads,1U,__ATOMIC_RELAXED)' in fn
assert 'static uint32_t reads=0;' in fn
assert 'const uint32_t regs[] {0x1381b4,0x138108,0x145960,0x145948};' in fn
assert 'q[1]=1;' in fn
print('PASS continuous TGLPowerSample cap and safe mirror register contract')
