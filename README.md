![XePlus](docs/banner.png)

# XePlus

A fork of [WhateverXe](https://github.com/b00t0x/WhateverXe) (`0.8.7`) paired with [XePlus-Graphics](https://github.com/tsuchinaka/XePlus-Graphics), focused on Tiger Lake-U UHD Graphics G4 (`8086:9A78`), power management, stability fixes, and Metal 14 / Vulkan compatibility.

> Everything added in this fork has only been tested on an **HP 240 G8** (Core i3-1115G4, UHD G4 `8086:9A78` rev `0x01` B0, 16 GB DDR4, macOS 15.8.3 Sequoia). If you are on different hardware, use upstream [b00t0x/WhateverXe](https://github.com/b00t0x/WhateverXe). The built kext keeps the `WhateverXe.kext` / `org.b00t0x.WhateverXe` name so it drops cleanly into OpenCore and works with upstream Graphics payloads.

[日本語 (upstream)](README_ja.md) · [CHANGELOG](CHANGELOG.md)

## What's different from upstream

All changes are guarded so non-G4 / non-B0 setups keep upstream behavior:

- **UHD G4 (`9A78`) caps:** Sets the 6-bank URB layout (`384 KiB` / 6 subslices), patches `fL3CacheSizeInKb` to `2880 KiB` (instead of the 8-bank `3840 KiB`), and reads `GEN6_RP_STATE_CAP` (`0x145998`) to expose the real `100–1250 MHz` clock range. Keep `AAPL,ig-platform-id` at `0x9A490000`.
- **Power profile (`-wex-pmg4`):** Opt-in boot arg for Tiger Lake-U. Enables C6/C8/C10, disables unsupported C3/C7s, puts unbound TGL PCI devices (`9A03`, `9A11`) into `D3hot`, and auto-applies `PL1` up to silicon TDP (`28 W` on i3-1115G4 when unlocked) plus GPU-favoring power balance (`PP0=4`, `PP1=28`) on boot and wake. Exposes live `sysctl debug.xepm.*` knobs.
- **Metal working-set override (`framebuffer-unifiedmem`):** Optional `DeviceProperties` entry on `IGPU` (e.g. `000000c0` for `3072 MiB`), clamped to `[512 MiB, min(3584 MiB, RAM / 2)]`, raising `"VRAM,totalMB"` and `MTLDevice.recommendedMaxWorkingSetSize`.
- **TGL-B0 RCS & post-wake GSYNC fixes (`#267`):** Enables the 5 Gen12/TGL-B0 workarounds on physical `9A78` and `9A49` rev `0x01` (`TGLGSYNCDisable`, `TGLSameTailRestore`, `TGLContextCacheIndirect`, `TGLRPCSFullSlice`, `TGLCompletionConstAlternative`) and tracks engine resets so `0xB0A0[2]` is re-applied once after sleep/wake or a GT reset.
- **Safari `WebKit.GPU` allowlist (`#277`):** Allows `CS` (from Graphics `0.4.6`) and `impostor_orig.dylib` (used by the optional Metal 14 / Vulkan shim in [XePlus-Graphics](https://github.com/tsuchinaka/XePlus-Graphics)) inside the `WebKit.GPU` sandbox.

## Install

1. Add **Lilu 1.7.2+**, `WhateverXe.kext` (after Lilu), [AMFIAnchor](https://github.com/b00t0x/AMFIAnchor/releases/latest), and `AMFIAnchorInjector.kext` to OpenCore. Do not load WhateverGreen alongside it.
2. Set `csr-active-config` to `03080000` (`0x803`).
3. Add required `boot-args`:
   ```text
   -allow3d -disablegfxfirmware
   ```
   Optional on HP 240 G8 / Tiger Lake laptops: `-wex-tgl-edp-keep` (keeps firmware eDP mode if the internal screen goes black at boot), `-wex-pmg4` (power profile), `-wex-no-edp` (desktops/mini PCs with no internal panel).
4. Set **DVMT Pre-Allocated** to `96MB` in BIOS. If locked at `60MB`, add `-igfxdvmt` and set `framebuffer-patch-enable = 01000000` and `framebuffer-stolenmem = 0000C003` on `IGPU`.
5. Boot macOS, install the matching [WhateverXe-Graphics](https://github.com/b00t0x/WhateverXe-Graphics/releases) / [XePlus-Graphics](https://github.com/tsuchinaka/XePlus-Graphics) package, and reboot.

Supported macOS versions follow upstream `0.8.7`: Big Sur (`11.7.11`), Monterey (`12.7.6`), Ventura (`13.7.8`), Sonoma (`14.8.9`), Sequoia (`15.8.x`), and Tahoe (`26.7+`). See [docs/device-selection.md](docs/device-selection.md) for PCI IDs.

## Build & test

Needs macOS, Xcode CLT, Python 3.9+, `MacKernelSDK/`, and `Lilu.kext/` in the repo root (or pass `--sdk` / `--lilu`).

```sh
python3 tools/build.py --release
python3 tools/test.py
```

The release kext is written to `build/`.

## License & credits

BSD-3-Clause ([LICENSE.txt](LICENSE.txt)). Upstream work by [b00t0x/WhateverXe](https://github.com/b00t0x/WhateverXe), derived from WhateverGreen, with upstream contributions and references from JulioNectar, samranahmad09, dssoftx, ann0see, belugaa-01, Thatisjigen, zsz-of, jkbuha, and Linux `i915`.
