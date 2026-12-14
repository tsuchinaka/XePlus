#!/usr/bin/env python3
"""Source contract for the framebuffer installer's immutable patch tables.

WhateverXe #334 (1984aa9) keeps those tables in static storage so the DEBUG
frame of processKextFull stays inside its kernel stack budget. Patch bytes
are unchanged. The AUX-gate pattern is rewritten on every call, and the combo
PLL address table selects a slot at runtime, so both stay automatic. This
check does not execute the installer or qualify hardware.
"""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
xe = (root / 'WhateverXe/kern_xe.cpp').read_text()
sig = 'bool XE::processKextFull(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {'
start = xe.find(sig)
assert start >= 0, 'processKextFull missing'
brace = xe.find('{', start)
depth = 0
end = None
for i in range(brace, len(xe)):
    if xe[i] == '{':
        depth += 1
    elif xe[i] == '}':
        depth -= 1
        if depth == 0:
            end = i + 1
            break
assert end, 'processKextFull has no closing brace'
body = xe[start:end]

required = [
    'static const uintptr_t offsets[] {0x4667C,0x467B0,0x4691E};',
    'static const uint64_t before[] {0x164000,0x164080,0x164200,0x164004,0x164084,0x164204};',
    'static const uint32_t ends[] {0x5CAB6,0x5CAF5,0x5D0C9,0x5D108};',
    'static const uint8_t expected[] {0x8B,0x70,0x14,0x89,0xB3,0xE8,0x0D,0x00,0x00};',
    'static const uint8_t expected[] {0xBE,0x00,0x20,0x04,0x00,0xE8,0x3D,0x2A,0x00,0x00,0x0F,0xBA,0xE0,0x1A};',
    'static const uint8_t entry[]={0x55,0x48,0x89,0xE5,0x41,0x56,0x53,0x49,0x89,0xFE};',
    'static const uint8_t call[] = {0xe8,0x9e,0xf3,0xff,0xff,0x84,0xc0,0x74,0x3d};',
    'static const uint32_t offsets[] {0x1CC72,0x1CEB0,0x1D2B6};',
    'static const uint8_t entries[3][16] {{0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec}',
    'static const uint8_t site[] {0x8D,0x34,0x85,0x40,0x61,0x04,0x00,0x48,0x8B,0x07,0xFF,0x90,0x30,0x01,0x00,0x00};',
    'static const uint8_t entry[] {0x55,0x48,0x89,0xE5,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x49,0x89,0xD7};',
    'static const uint8_t prefix[]={0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53};',
    'static const uint8_t hotplugModeCall[] {0x49,0x8b,0x07,0x4c,0x89,0xff,0x89,0xde,0xff,0x90,0x38,0x01,0x00,0x00};',
    'static const uint32_t fiaSites[]={0x5FD28,0x5FDF4,0x5FEE5,0x6000B,0x600CF};',
    'static const uint8_t laneGetEntry[] {0x55,0x48,0x89,0xe5,0x41,0x56,0x53,0x48,0xff,0x5,0x56,0x28,0x8,0x0,0x48,0xff,0x5,0x47,0x28,0x8,0x0,0x48,0x8b,0x87};',
    'static const uint8_t laneSetEntry[] {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x48,0xff,0x5,0x8e,0x27,0x8,0x0,0x48,0xff,0x5,0x27,0x27,0x8};',
    'static const uint8_t adlsClockOnFind[]=',
    'static const uint8_t adlsClockOnReplace[]=',
    'static const uint8_t adlsClockSelectCPLLFind[]=',
    'static const uint8_t adlsClockSelectCPLLReplace[]=',
    'static const uint8_t adlsClockSelectCFind[]=',
    'static const uint8_t adlsClockSelectCReplace[]=',
    'static const uint8_t adlsClockSelectFind[]=',
    'static const uint8_t adlsClockSelectReplace[]=',
    'static const uint8_t adlsClockOffFind[]=',
    'static const uint8_t adlsClockOffReplace[]=',
    'static const uint8_t adlsClockBusFind[]=',
    'static const uint8_t adlsClockBusReplace[]=',
    'static const uint8_t entry[]={0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53};',
    'static const Site sites[]=',
    'static const uint8_t pgentry[]=',
]
assert len(required) == 31
for item in required:
    assert item in body, item

write = [ln for ln in body.splitlines() if 'uint8_t write[] {0xbe,0x30,0x20,0x16,0x00' in ln]
assert len(write) == 1 and 'static' not in write[0], 'AUX-gate pattern must stay per-call'
assert 'memcpy(write+1,&reg,sizeof(reg));' in body
after = [ln for ln in body.splitlines() if 'const uint64_t after[]' in ln]
assert len(after) == 1 and 'static' not in after[0], 'runtime PLL table must stay automatic'
assert 'adlsDisplaySelected?0x164294ULL' in body

print('kext_full_static_tables: PASS')
