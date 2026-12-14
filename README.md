![XePlus](docs/banner.png)

# XePlus

A fork of [WhateverXe](https://github.com/b00t0x/WhateverXe) (`0.8.7` base, released as **XePlus `0.0.3`**) paired with [XePlus-Graphics](https://github.com/tsuchinaka/XePlus-Graphics) (`0.0.1`), focused on Tiger Lake-U UHD Graphics G4 (`8086:9A78`), power management, stability fixes, and Metal 14 / Vulkan compatibility.

> **AI assistance:** AI wrote a lot of this. The diff was reviewed and the result was checked on real hardware before it was committed. If that ruins your day, the door is right there.

> **Test status:** Everything added in this fork has been verified on an **HP 240 G8** (Core i3-1115G4, UHD G4 `8086:9A78` rev `0x01` B0, 16 GB DDR4, macOS 15.8.3 Sequoia and macOS 26.7.3 Tahoe). Broad support for other Tiger Lake, Alder Lake, and Raptor Lake GPUs/CPUs inherits upstream [b00t0x/WhateverXe](https://github.com/b00t0x/WhateverXe) and adds guarded opt-in hooks, but is **untested** outside the HP 240 G8. The OpenCore kext builds as `XePlus.kext` (`com.tsuchinaka.XePlus`, `0.0.3`), while keeping the `org.b00t0x.AppleIntelTGLCompat` provider ABI (`0.5.0`) so signed Graphics payloads continue working cleanly in AuxKC.

[CHANGELOG](CHANGELOG.md)

## Status (2026-12-13)

### What's Working & What's Not (HP 240 G8 — i3-1115G4 / UHD G4 `8086:9A78`, macOS Tahoe 26.7.3)

| Area | Status | Notes |
| --- | :---: | --- |
| **3D & Metal (`AppleIntelTGLGraphics` + `impostor.dylib`)** | Working | Full Metal/OpenGL acceleration, per-GPU Metal device naming, parallel PSO compilation, Metal 14+ `attributeStride:` compat, and compute pipeline fixes (#331). |
| **GuC 70 Scheduler & PG (`XeGuC` `-xeguc-modo3`)** | Working | GuC `70.49.5` scheduler 3 running (`erros 0`), SLPC `650–1250 MHz`, `PG_ENABLE=0x1E` (`-xeguc-pg`), and live `debug.xepm.*` / `debug.g15*` telemetry (`XeMenuBar`). |
| **Reset Resilience & Coherency (#309, #321)** | Working | Boot/reset scanout coherency (`TGLCoherencyApplies=1`) and GuC-mode `LNCFCMOCS` record/restore hook (`TGLL3CCResetRouted=Yes`, 0 resets triggered). |
| **Liquid Glass & CoreAnimation (`CAFilter`)** | Working | Desktop compositing stable; `CoreAnimation` `CARenderer`, `CIColorInvert`, and `CAFilter` `colorMatrix` pass on the current boot (pre-patch Photopea toolbar icons not yet re-checked on screen). |
| **Power & Thermals (`-wex-pmg4`)** | Working | C6/C8/C10 enabled (C3/C7s disabled), PCI D3hot, and PL1 `35 W` sustained ceiling in `Performance` / `GpuFocus` profiles. |
| **Internal eDP & Audio (`ALC236` `alcid=55`)** | Partial | `1366x768 @ 60 Hz` internal panel and analog audio work; post-S3 eDP backlight PWM restore (`0xC8254`/`0xC8250`) and HDMI/DP audio (`TGLHDMIAudioReady`) added, S3 sleep recovery & external displays pending re-test. |
| **Hardware Video Decode** | Working | VDBox hardware decode active under `XeGuC` (`TGLVDEncReady=Yes`). |
| **Safari / WebKit WebGL On-Screen** | Broken | `WebKit.GPU` renders WebGL into `IOSurface`s (`takeSnapshot` works), but UIProcess (`RemoteLayerBackingStoreProperties::applyBackingStoreToNode`) clears the WebGL `<WKCompositingLayer>` (`_web_clearContents`) every frame, leaving CSS background visible. |
| **Wi-Fi (`Real88WiFi` `RTL8822CE` + `Real88Connect`)** | Working | 5 GHz 802.11ac STA + DHCP + `Real88Connect.app` cached reconnect; `AWDL` / `AirDrop` TX remains incomplete. |
| **Bluetooth (`Real88BT` `0BDA:B00C`)** | Broken | `Real88BT.kext` does not load in kernel on this machine (`Bluetooth Off`, `bluetoothd` fault loop). Keep `bluetoothd` enabled to avoid a `~20 MB/min` `coreaudiod` leak. |
| **Other Intel iGPUs (`9A49`, ADL, RPL)** | Untested | Guarded upstream `WhateverXe` support preserved, not hardware-verified in this fork. |

Live on the HP 240 G8 (TGL-U B0, Tahoe 26.7.3) with XeGuC modo3 and the XePlus-Graphics `mtlcompute` payload:

- **GPU resets no longer degrade the session:** the LNCFCMOCS L3CC table is recorded pre-reset and restored post-reset (#309), including an independent `processGPUReset` route for GuC modes (the CSB12 installer is host-scheduler-gated).
- **Scanout coherency (#321):** PAT2..7 → WT/UC and WB MOCS2..7 → `LE_0_PAGETABLE`, applied at streamer init/wake/reset and accelerator start (opt-out `-wex-no-coherency`); donor values verified live (PAT `[3,0,3,3,3,3,3,3]`, GLOBAL_MOCS matching upstream ADL-U observations).
- **Power:** `PG_ENABLE` programmed at boot (`-xeguc-pg`, `0x1E`) lifting the GT clock ceiling ~100 MHz under load; Performance/GpuFocus may sustain PL1 at 35 W on the known 28 W SKU (lower/unknown TDPs keep safe ceilings); Liquid Glass active-frame floors (650/800 MHz) in the Performance/GpuFocus profiles.
- **Metal device naming:** in-memory patch of the MTL driver's hardcoded `TGL`/`Unknown` strings to per-GPU family/product — the signed bundle on disk is untouched.
- **GuC-mode hardening:** native SafeForceWake capture with a CSB forcewake null-guard fallback, B0 workarounds unlocked under GuC, `GraphicsSchedulerSelect=3` publication under `-xeguc-modo3`.
- **Panel:** post-S3 eDP backlight PWM period/ctl auto-restore in the register-write hook.
- Tests: **246 CPU tests pass** (`python3 tools/test.py`).

## What's different from upstream

All changes are guarded so non-G4 / non-B0 setups keep upstream behavior unless opted in:

- **UHD G4 (`9A78`) caps (verified):** Sets the 6-bank URB layout (`384 KiB` / 6 subslices), patches `fL3CacheSizeInKb` to `2880 KiB` (instead of the 8-bank `3840 KiB`), and reads `GEN6_RP_STATE_CAP` (`0x145998`) to expose the real `100–1250 MHz` clock range. Keep `AAPL,ig-platform-id` at `0x9A490000`.
- **Power profile, live C-state toggle & non-root sensors (`-wex-pmg4`):**
  - *Verified on TGL-U / UHD G4:* Enables C6/C8/C10, disables unsupported C3/C7s (live toggleable via `debug.xepm.cst=0|1`), puts unbound TGL PCI devices (`9A03`, `9A11`) into `D3hot`, auto-applies `PL1` up to silicon TDP (`28 W` on i3-1115G4 when unlocked) plus GPU-favoring power balance (`PP0=4`, `PP1=28`) on boot and wake (preserving custom limits and profiles across S3/S0ix wake; pass `-wex-perf` to boot directly into Performance profile `1` with `EPP=64` and `PP0=8`), and exposes live `sysctl debug.xepm.*` knobs (`profile` `0=balanced/1=perf/2=quiet/3=gpu/-1=custom`, `gpu_min_mhz`, `gpu_max_mhz`, `epp`, `pl1_mw`, `pl2_mw`, `pp0_policy`, `pp1_policy`, `cst`).
  - *Non-root telemetry:* `debug.xepm.sensors` exposes package/core temperatures, RAPL energy counters (Package / CPU / GPU), and both requested (`req`) and actual `RPSTAT1` (`act`) GT MHz without `sudo` (run `python3 tools/xe_sensors.py --watch`).
  - *Broad support (**untested**):* Under `-wex-pmg4`, includes Alder Lake / Raptor Lake host-bridge MCHBAR IDs, driverless PCI `D3hot` IDs, and `CPUID 0x1A` hybrid P-core HWP performance rescaling (`debug.xepm.hybrid`); no-op on uniform Tiger Lake CPUs.
- **Metal/Vulkan completion stall fix (`TGLFenceKick`, `#130`, verified under `-wex-pmg4`):** Hooks `IGHardwareCommandStreamer5::handleFlushNotifyInterruptSecondary` (4 byte-verified sites) and schedules a single 200 µs delayed re-check through Apple's own `IOInterruptEventSource` / `IOWorkLoop` when a flush-notify misses a stamp update, eliminating 100–125 ms `IOAccelFenceMachine` spikes (`debug.xepm.{fence_kick,fence_misses,fence_kicks}`).
- **Metal working-set override (`framebuffer-unifiedmem`, verified):** Optional `DeviceProperties` entry on `IGPU` (e.g. `000000c0` for `3072 MiB`), clamped to `[512 MiB, min(3584 MiB, RAM / 2)]`, raising `"VRAM,totalMB"` and `MTLDevice.recommendedMaxWorkingSetSize`.
- **TGL-B0 RCS & post-wake GSYNC fixes (`#267`, verified on `9A78`, untested on `9A49`):** Enables the 5 Gen12/TGL-B0 workarounds on physical `9A78` and `9A49` rev `0x01` and tracks engine resets so `0xB0A0[2]` is re-applied once after sleep/wake or a GT reset.
- **Safari `WebKit.GPU` allowlist (`#277`, verified):** Allows `CS` (from Graphics `0.4.6`) and `impostor_orig.dylib` (used by the optional Metal 14 / Vulkan shim in [XePlus-Graphics](https://github.com/tsuchinaka/XePlus-Graphics)) inside the `WebKit.GPU` sandbox.
- **Global GPU submit & IRQ hot-path optimizations (verified):**
  - Gates heavy per-submit diagnostic MMIO telemetry (`tglSubmitHistoryRecord` and periodic `tglRPCSPowerObserve` / register sampling) behind opt-in `-wex-diag`, removing ~34 uncached MMIO reads and ~128 `nofault` kernel reads per normal RCS submission while keeping hang-time capture (`tglHangPreStopWake`) and boot receipts intact.
  - Skips redundant per-submit `0xD84`/`0xB0A0` MMIO reads in `TGLGSYNC` once `0xB0A0[2]` is confirmed applied for the current reset generation (re-checks automatically on first submit and after any wake or GT reset).
  - Caches `-wex-tgl-hold-render-wake` at init (removing per-submit boot-arg string parsing), guards `TGLFenceKick` atomic RMWs with acquire loads on the fast path, and isolates read-mostly `kern_xepm` flags from hot IRQ/RPS counters with `alignas(64)`.
- **TGL stability & media teardown fixes (`#213`/`#262`, `#62`/`#137`, `#200`/`#163`):**
  - Skips benign Gen12 CSB12 duplicate same-context completion entries (`#213`/`#262`) instead of triggering a `CSB12-intake error=4` kernel panic while preserving `r103` raw-zero rejection.
  - Adds a bounded 50 ms `TGLContextTeardownBarrier` (`IGHardwareContext::free` / `IGAccelTask::free`, vtable-verified against `IGScheduler5`, opt-out `-wex-no-teardown-drain`) to drain in-flight post-sync writes before freeing GPU contexts (`#62`/`#137`).
  - Disables parallel CCS (`TGLNoCCSReady`, byte-verified `EnableMultiContext` clear) by default on qualified Tiger Lake-LP G4 B0 silicon under `-disablegfxfirmware` (opt-out `-wex-ccs`, opt-in `-wex-noccs` on other GPUs) so Metal compute executes on RCS instead of hitting the Intel TGL PRM Vol 14 dual-context SVSM hang or the shared `GDRST = 0x2` render-domain reset wipe (`#200`/`#163`).
  - Caps `IGScheduler5::checkForProgress` (`TGLProgressWatchReady`) at 200 ms from `IGAccelEventMachine::eventTimeout`, clears latched Gen12 `RESET_CTL` bits after `GDRST`, guards shared render-domain RCS registers across CCS resets, and supports opt-in `-wex-vp9` (`IOGVAXDecode=2`) plus Orion and `V9` in `XeDataPolicy`.
- **Tiger Lake HDMI / DisplayPort audio & GMBUS (`TGLHDMIAudioReady`, `TGLGMBusNakSpinPatch`):**
  - Cuts the `hwDoGMBusRequest` NAK timeout busy-spin back-edges (`75–331 ms` per retry) on Sequoia so unresponsive HDMI DDC probes do not stall `VoodooI2C` (`-wex-hdmi-edid-fallback` opts into a 1080p60 CEA fallback EDID for broken DDC level shifters).
  - Acquires a balanced `AppleIntelPowerWell` PG3 reference, repairs broken TGL BIOS `AUD_FREQ_CNTRL` (`0x9010 -> 0x8010`), runs the Intel HDA `CGCTL` + `0x65F10` wake pulse strictly when PG3 is powered (clearing bit 15 right after reset so S0ix wake stays clean), enables `AppleHDAFunctionGroup` discovery/PCM caps strictly for Intel `0x8086xxxx` codecs alongside analog codecs (`ALC236`), maps `TRANS_DDI_FUNC_CTL` to Combo (`0x04/0x06/0x08`) and Type-C (`0x0A..0x0F`) pins, writes ELD v2, and transmits HDMI CEA-861 or DP SDP Audio InfoFrames (opt-out `-wex-no-hdmi-audio`).

## Install

1. Add **Lilu 1.7.2+**, `XePlus.kext` (after Lilu), [AMFIAnchor](https://github.com/b00t0x/AMFIAnchor/releases/latest), and `AMFIAnchorInjector.kext` to OpenCore. Do not load WhateverGreen or WhateverXe alongside it.
2. Set `csr-active-config` to `03080000` (`0x803`).
3. On Tiger Lake-U/H laptops (`8086:9A78` / `9A49`), **3D acceleration (`-allow3d`), host scheduling (`-disablegfxfirmware`), and the power profile + `TGLFenceKick` (`-wex-pmg4`) are now enabled automatically** (opt-out with `-wex-noaccel`, `-wex-guc`, `-wex-no-pmg4`). Optional `boot-args`:
   ```text
   -wex-tgl-edp-keep
   ```
   Use `-wex-tgl-edp-keep` if the internal eDP panel goes black at boot, `-wex-vp9` if you installed an optional VP9 VA library, `-wex-no-edp` on desktops/mini PCs with no internal panel, or `-allow3d -disablegfxfirmware` if testing Alder Lake-N.
4. Set **DVMT Pre-Allocated** to `96MB` in BIOS. If locked at `60MB`, add `-igfxdvmt` and set `framebuffer-patch-enable = 01000000` and `framebuffer-stolenmem = 0000C003` on `IGPU`.
5. Boot macOS, install the matching [XePlus-Graphics](https://github.com/tsuchinaka/XePlus-Graphics/releases) (`0.0.1`) package, and reboot.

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
