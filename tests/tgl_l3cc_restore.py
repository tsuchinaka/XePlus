#!/usr/bin/env python3
"""Source-contract test for the #309 LNCFCMOCS record/restore port.

No donor binary or GPU is touched: this pins the exact wiring in
kern_xe.cpp (record on first healthy RCS CSB event, restore after the
native reset in wrapTGLCSBReset, opt-out boot-arg, receipts) so the
behavior cannot silently drift. Hardware validation is separate:
post-boot TGLL3CCTable receipt must match the healthy boot values and
TGLL3CCRestores must increment after a GPU reset.
"""
import re
from pathlib import Path

root = Path(__file__).resolve().parents[1]
xe = (root / 'WhateverXe/kern_xe.cpp').read_text()


def body_of(name):
    m = re.search(rf'static (?:void|bool) {name}\b[^{{]*\{{', xe)
    assert m, f'missing {name}'
    depth = 1
    i = m.end()
    while depth:
        if xe[i] == '{':
            depth += 1
        elif xe[i] == '}':
            depth -= 1
        i += 1
    return xe[m.end():i - 1]


record = body_of('tglL3CCRecord')
assert 'io.bar+0xB020+4*i' in record, 'record must read LNCFCMOCS0..31 at 0xB020+4*i'
assert 'i<32' in record, 'record must cover all 32 entries'
assert 'UINT32_MAX' in record, 'record must reject all-ones (not awake) reads'
assert 'tglL3CCRecorded=true' in record
assert 'TGLL3CCRecorded' in record and 'TGLL3CCTable' in record, 'record must publish receipts'

restore = body_of('tglL3CCRestore')
assert 'io.bar+0xB020+4*i)=tglL3CC[i]' in restore, 'restore must write the recorded table back'
assert 'tglL3CCRecorded' in restore, 'restore must no-op until recorded'
assert 'TGLL3CCRestores' in restore, 'restore must publish its counter receipt'

assert '-wex-no-l3cc' in xe, 'opt-out boot-arg missing'

reset = re.search(r'void XE::wrapTGLCSBReset\(void \*streamer\) \{(.*?)\n\}', xe, re.S)
assert reset, 'wrapTGLCSBReset missing'
text = reset.group(1)
org = text.find('orgTGLCSBReset')
rest = text.find('tglL3CCRestore(streamer)')
assert org != -1 and rest != -1 and org < rest, \
    'restore must run AFTER the native reset/register restore'
rec = text.find('tglL3CCRecord(io)')
assert rec != -1 and rec < org, \
    'wrapper must record healthy values BEFORE the native reset (GuC-mode path)'
assert '!tglL3CCRecorded' in text, 'pre-reset record must be one-time'

# GuC modes never install the CSB12 routes (installTGLCSB12 is gated on
# tglHostSchedRequested()), so processGPUReset must also be routed
# independently under the complementary gate, donor-offset qualified.
assert '!tglHostSchedRequested()' in xe, 'GuC-mode reset routing gate missing'
assert 'TGLL3CCResetRouted' in xe, 'GuC-mode reset routing receipt missing'
assert xe.count('processGPUResetEv') >= 2, 'processGPUReset must be routed in both modes'
assert '0x3A396' in xe, 'processGPUReset donor offset qualification missing'

process = re.search(r'void XE::wrapTGLCSBProcess\(void \*streamer,uint32_t flags\) \{(.*?)\n if \(engine\.streamer', xe, re.S)
assert process, 'wrapTGLCSBProcess head missing'
head = process.group(1)
assert 'shouldProcessCSB' in head and 'tglL3CCRecord(io)' in head, \
    'record must be wired into wrapTGLCSBProcess after the CSB guard'
assert 'io.engine==0' in head, 'record must be gated to the RCS engine (0)'

# #321 coherency wiring: applied at init/wake/reset, routed independently
# in GuC modes alongside the reset route, opt-out boot-arg present.
assert 'kern_display13_coherency.hpp' in xe, '#321 header include missing'
assert xe.count('tglCoherencyApply(io)') >= 3, \
    'coherency must apply at init, wake, and reset'
assert 'TGLCoherencyRouted' in xe and 'TGLCoherencyQualified' in xe \
    and 'TGLCoherencyApplies' in xe, 'coherency receipts missing'
assert '-wex-no-coherency' in xe, 'coherency opt-out boot-arg missing'
assert '0x39A78' in xe and '0x3A292' in xe, \
    'init/wake donor offsets must qualify the GuC-mode routes'

# Boot-time apply: streamer Init can predate route installation (and is
# gated off in GuC mode), so coherency must also apply at accelerator
# start, forcewake-guarded via the native SafeForceWake, BAR from owner.
assert 'tglCoherencyApplyBar(that)' in xe, 'accelerator-start coherency apply missing'
assert 'static void tglCoherencyApplyBar(void *owner);' in xe, 'forward declaration missing'
assert 'owner+0x1240' in xe, 'owner BAR derivation missing'
assert 'tglHangPreStopNativeWake(owner,true,7)' in xe, 'native forcewake bracket missing'

# GuC-mode safety: TGLCSBIO must never call through the CSB12-populated
# forcewake pointers when they are unset (installTGLCSB12 is gated off);
# the native SafeForceWake fallback is the established pattern.
assert 'else if (tglHangPreStopNativeWake) tglHangPreStopNativeWake(owner,true,7)' in xe, \
    'acquire() must fall back to native SafeForceWake when CSB wake pointers are unset'
assert 'else if (tglHangPreStopNativeWake) tglHangPreStopNativeWake(owner,false,7)' in xe, \
    'destructor must fall back symmetrically (balanced acquire/release)'

print('tgl_l3cc_restore: PASS')
