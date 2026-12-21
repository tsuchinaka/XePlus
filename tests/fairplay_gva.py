#!/usr/bin/env python3
"""FairPlay software key path: switch policy and the AppleGVA string patch layout."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / 'WhateverXe/kern_fairplay.cpp').read_text()
host = (root / 'WhateverXe/kern_host.cpp').read_text()

# Installed once from host init, only through the policy, and only on a
# patcher-load callback (the device tree and kernel symbols exist by then).
assert host.count('XeFairPlay::init();') == 1
assert '#include "kern_fairplay.hpp"' in host
init = source[source.index('void XeFairPlay::init()'):]
assert 'checkKernelArgument("-disablegfxfirmware")' in init
assert 'checkKernelArgument("-wexhwgvaid")' in init and 'checkKernelArgument("-wexnohwgvaid")' in init
assert 'onPatcherLoadForce' in init
# Only shared-cache pages are rewritten, after the original validation ran.
wrap = source[source.index('void wrapCsValidatePage'):source.index('void install')]
assert wrap.index('FunctionCast(') < wrap.index('findAndReplace')
assert 'matchSharedCachePath' in wrap

test = r'''
#include <cassert>
#include <cstring>
#include "kern_fairplay.hpp"
int main() {
  using namespace XeFairPlay;
  // policy: firmware off -> on; explicit on/off switches; off wins
  assert(!wanted(false, false, false));
  assert(wanted(true, false, false));
  assert(wanted(false, true, false));
  assert(!wanted(true, false, true));
  assert(!wanted(true, true, true));
  // layout: same size, both NUL separated, only the targeted field differs
  assert(sizeof(BoardIdOriginal) == sizeof(BoardIdPatched));
  assert(!memcmp(BoardIdOriginal, "uneCameraNR\0board-id\0hw.model", sizeof(BoardIdOriginal)));
  assert(!memcmp(BoardIdPatched, "uneCameraNR\0hwgva-id\0hw.model", sizeof(BoardIdPatched)));
  assert(sizeof(GvaKe1Original) == sizeof(GvaKe1Patched));
  assert(!memcmp(GvaKe1Original, "tance = %p\n\0ke1\0GVA error:", sizeof(GvaKe1Original)));
  assert(!memcmp(GvaKe1Patched, "tance = %p\n\0ke0\0GVA error:", sizeof(GvaKe1Patched)));
  // the injected id is a well-formed but unlisted board-id
  assert(strlen(HwGvaId) == 20 && !strncmp(HwGvaId, "Mac-", 4));
  assert(strcmp(HwGvaId, "Mac-5F9802EFE386AA28") != 0);
  return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='xeplus-fairplay-') as d:
    p = Path(d)
    (p / 'test.cpp').write_text(test)
    subprocess.run(['clang++', '-std=c++17', '-fsanitize=address,undefined', '-I' + str(root / 'WhateverXe'),
                    str(p / 'test.cpp'), '-o', str(p / 'test')], check=True)
    subprocess.run([str(p / 'test')], check=True)
print('fairplay_gva: ok')
