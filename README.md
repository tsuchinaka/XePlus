> [!WARNING]
> **Deprecated:** This repository is deprecated and no longer maintained. Please support the **XeGfx** repository instead: https://github.com/rodgod-rr/XeGfx-intel-drivers

![XePlus](docs/banner.png)

# XePlus

[![Donate with Airtm](https://img.shields.io/badge/Donate-Airtm-0A66FF?style=for-the-badge)](https://airtm.me/tsuchinaka)

A fork of [WhateverXe](https://github.com/b00t0x/WhateverXe) (`0.9.0` base, released as **XePlus `0.0.6`**) paired with [XePlus-Graphics](https://github.com/tsuchinaka/XePlus-Graphics) (`0.0.6`), focused on Tiger Lake-U UHD Graphics G4 (`8086:9A78`), power management, stability fixes, and Metal 14 / Vulkan compatibility.

> **AI assistance:** AI wrote a lot of this. The diff was reviewed and the result was checked on real hardware before it was committed. If that ruins your day, the door is right there.

> **Test status:** Everything added in this fork has been verified on an **HP 240 G8** (Core i3-1115G4, UHD G4 `8086:9A78` rev `0x01` B0, 16 GB DDR4, macOS 15.8.3 Sequoia and macOS 26.7.3 Tahoe). Broad support for other Tiger Lake, Alder Lake, and Raptor Lake GPUs/CPUs inherits upstream [b00t0x/WhateverXe](https://github.com/b00t0x/WhateverXe) and adds guarded opt-in hooks, but is **untested** outside the HP 240 G8. The OpenCore kext builds as `XePlus.kext` (`com.tsuchinaka.XePlus`, `0.0.6`), while keeping the `org.b00t0x.AppleIntelTGLCompat` provider ABI (`0.5.0`) so signed Graphics payloads continue working cleanly in AuxKC.

[CHANGELOG](CHANGELOG.md)

## Status (2026-12-14)

### What's Working & What's Not (HP 240 G8 — i3-1115G4 / UHD G4 `8086:9A78`, macOS Tahoe 26.7.3)

| Area | Status | Notes |
| --- | :---: | --- |
| **3D & Metal (`AppleIntelTGLGraphics` + `impostor.dylib`)** | Working | Full Metal/OpenGL acceleration, per-GPU Metal device naming, parallel PSO compilation, Metal 14+ `attributeStride:` compat, and compute pipeline fixes (#331). |
| **GuC 70 Scheduler & PG (`XeGuC` `-xeguc-modo3`)** | Working | GuC `70.49.5` scheduler 3 running (`erros 0`), SLPC on-demand `RPn–RP0` (`100–1250 MHz`), `PG_ENABLE=0x1F` (`-xeguc-pg`), and live `debug.xepm.*` / `debug.g15*` telemetry (`XeMenuBar`). |
| **Reset Resilience & Coherency (#309, #321)** | Working | Boot/reset scanout coherency (`TGLCoherencyApplies=1`) and GuC-mode `LNCFCMOCS` record/restore hook (`TGLL3CCResetRouted=Yes`, 0 resets triggered). |
| **Liquid Glass & CoreAnimation (`CAFilter`)** | Working | Desktop compositing stable; `CoreAnimation` `CARenderer`, `CIColorInvert`, and `CAFilter` `colorMatrix` pass on the current boot (pre-patch Photopea toolbar icons not yet re-checked on screen). |
| **Power & Thermals (`-wex-pmg4`)** | Working | C6/C8/C10 enabled (C3/C7s disabled), PCI D3hot, sustained PL1 capped at package TDP (`28 W` on the i3-1115G4), and on-demand GPU frequency scaling (SLPC `RPn–RP0`, RC6 gating to 0 MHz when idle) with no fixed active-frame floors. |
| **Internal eDP & Audio (`ALC236` `alcid=55`)** | Partial | `1366x768 @ 60 Hz` internal panel and analog audio work; post-S3 eDP backlight PWM restore (`0xC8254`/`0xC8250`) and HDMI/DP audio (`TGLHDMIAudioReady`) added, S3 sleep recovery & external displays pending re-test. |
| **Hardware Video Decode** | Working | H.264/HEVC VDBox decode active under `XeGuC` (`TGLVDEncReady=Yes`); VP9 hardware decode works on Tahoe with XePlus-Graphics 0.0.2 and `-wex-vp9` (`VTIsHardwareDecodeSupported(VP9)=true`). |
| **Safari / WebKit WebGL On-Screen** | Working* | Requires Safari's **GPU Process: DOM Rendering** feature flag (`defaults write com.apple.Safari WebKitExperimentalUseGPUProcessForDOMRenderingEnabled -bool true`, then restart Safari). WebKit 21624.5.1.11.3's default in-process DOM backing store skips delegated WebGL layer display, leaving the canvas with only its CSS background. |
| **Other Intel iGPUs (`9A49`, ADL, RPL)** | Untested | Guarded upstream `WhateverXe` support preserved, not hardware-verified in this fork. |

> \* **Safari WebGL:** enable **Develop → Feature Flags → GPU Process: DOM Rendering** (or run the `defaults write` command above) and restart Safari. Without it, WebGL layers render off-screen (`takeSnapshot` works) but stay blank/grey on screen on this WebKit build.

### Recent fixes (2026-12-14)

Live on the HP 240 G8 (TGL-U B0, Tahoe 26.7.3) with XeGuC modo3 and the XePlus-Graphics 0.0.2 payload:

| Area | Fix | Receipts / notes |
| --- | --- | --- |
| **Reset resilience (#309)** | LNCFCMOCS L3CC table recorded pre-reset, restored post-reset; independent `processGPUReset` route for GuC modes (CSB12 installer is host-scheduler-gated) | `TGLL3CCResetRouted`, `TGLL3CCRecorded/Table/Restores` |
| **Scanout coherency (#321)** | PAT2..7 → WT/UC and WB MOCS2..7 → `LE_0_PAGETABLE` at init/wake/reset/accelerator-start (opt-out `-wex-no-coherency`); donor values verified live (PAT `[3,0,3,3,3,3,3,3]`) | `TGLCoherencyRouted/Qualified/Applies` |
| **Power** | `PG_ENABLE` at boot (`-xeguc-pg`, `0x1E`) lifting the GT clock ceiling ~100 MHz; sustained PL1 capped at package TDP in every profile (`28 W` on the i3-1115G4; manual sysctl ceiling 35 W); on-demand GPU scaling with no active-frame floors | `debug.g15pg_info`, `debug.xepm.*` |
| **Metal naming** | In-memory patch of the MTL driver `TGL`/`Unknown` strings to per-GPU family/product (signed bundle untouched) | `XePlusMetalFamily/Product` |
| **GuC hardening** | Native SafeForceWake capture + CSB forcewake null-guard fallback; B0 workarounds unlocked under GuC; `GraphicsSchedulerSelect=3` publication under `-xeguc-modo3` | `G15Sched4`, `TGLG4B0WorkaroundsReady` |
| **Panel** | Post-S3 eDP backlight PWM period/ctl auto-restore in the register-write hook; Tiger Lake eDP training rates from the panel DPCD link-rate table, with qualified rates/capabilities preserved across AUX failures and refreshes (`WhateverXe 0.9.0`) | — |
| **Hang diagnostics & recovery** | Bounded per-stamp timeout witness (`TGLTimeoutWatchStatus`/`TGLTimeoutWatchReady`), base channel-list fallback after repeated NULL TGL event timeouts (`TGLTimeoutFallbackReady`/`TGLTimeoutFallbackStatus`), and first-capture preservation across repeated hang signatures (`TGLHangStormStatus`) | — |
| **Tests** | **258 CPU tests pass** (`python3 tools/test.py`) | — |

## What's different from upstream

All changes are guarded so non-G4 / non-B0 setups keep upstream behavior unless opted in:

### Core features

| Feature | Details | Condition |
| --- | --- | --- |
| **UHD G4 (`9A78`) caps** | 6-bank URB layout (`384 KiB` / 6 subslices); `fL3CacheSizeInKb` patched to `2880 KiB` (instead of the 8-bank `3840 KiB`); `GEN6_RP_STATE_CAP` (`0x145998`) read for the real `100–1250 MHz` clock range. Keep `AAPL,ig-platform-id` at `0x9A490000`. | Verified |
| **Power profile & sensors** | C6/C8/C10 enabled, C3/C7s disabled (live toggle `debug.xepm.cst=0\|1`); unbound TGL PCI devices (`9A03`, `9A11`) into `D3hot`; sustained PL1 capped at package TDP in every profile (`28 W` on i3-1115G4; manual sysctl ceiling `35 W`) with PP policy (auto `PP0=4`/`PP1=28`, preserved across S3/S0ix wake); GPU frequency stays on-demand (SLPC/XeGuC `RPn–RP0`, no active-frame floors); live `debug.xepm.*` knobs: `profile` (`0`=balanced/`1`=perf/`2`=quiet/`3`=gpu/`-1`=custom), `gpu_min_mhz`, `gpu_max_mhz`, `epp`, `pl1_mw`, `pl2_mw`, `pp0_policy`, `pp1_policy`, `cst`. Non-root `debug.xepm.sensors`: package/core temps, RAPL counters (Package/CPU/GPU), requested (`req`) + actual `RPSTAT1` (`act`) GT MHz — `python3 tools/xe_sensors.py --watch`. Broad (untested): ADL/RPL MCHBAR IDs, driverless-PCI `D3hot` IDs, hybrid P-core HWP rescaling (`debug.xepm.hybrid`); no-op on uniform Tiger Lake. | `-wex-pmg4` (auto on TGL; `-wex-perf` boots Performance `PP0=8`/`EPP=64`; opt-out `-wex-no-pmg4`) |
| **Metal/Vulkan completion stall fix (`TGLFenceKick`, `#130`)** | Hooks `IGHardwareCommandStreamer5::handleFlushNotifyInterruptSecondary` (4 byte-verified sites); single 200 µs delayed re-check via native `IOInterruptEventSource`/`IOWorkLoop` on missed stamp update — eliminates 100–125 ms `IOAccelFenceMachine` spikes (`debug.xepm.{fence_kick,fence_misses,fence_kicks}`). | Verified under `-wex-pmg4` |
| **Metal working-set override** | Optional `framebuffer-unifiedmem` DeviceProperties entry on `IGPU` (e.g. `000000c0` for `3072 MiB`), clamped to `[512 MiB, min(3584 MiB, RAM / 2)]`; raises `"VRAM,totalMB"` and `MTLDevice.recommendedMaxWorkingSetSize`. | Opt-in property (verified) |
| **TGL-B0 RCS & post-wake GSYNC fixes (`#267`)** | 5 Gen12/TGL-B0 workarounds enabled on physical `9A78` and `9A49` rev `0x01`; engine-reset tracking re-applies `0xB0A0[2]` once after sleep/wake or GT reset. | Verified on `9A78`, untested on `9A49` |
| **Tiger Lake eDP (`WhateverXe 0.9.0`)** | Selects and programs eDP training rates from the panel's DPCD link-rate table, retains qualified rates and capabilities across AUX failures and refreshes, leaves an already-matching firmware link unreset under `-wex-tgl-edp-keep`, retries transient DP equalization AUX reads, requires receiver interlane alignment before training completes, and falls back to eDP profile zero after a complete VBT identity lookup miss. | Default on Tiger Lake eDP |
| **Generic GPU bundle access (`#277`)** | Any validly code-signed process (all Safari/WebKit helpers, Chromium/Electron GPU helpers and other signed Metal clients) may read and map the fixed Tiger Lake MTL/VA driver images under `/Library/GPUBundles`, with no identity or path allowlist. Unsigned/invalid signatures remain denied; `XeCompilerAdapter` and `MTLCompilerService` keep their exact-path contract. | Verified |

### Stability & hot-path fixes

| Area | Fix | Condition |
| --- | --- | --- |
| **Submit/IRQ hot path** | Diagnostic MMIO telemetry (`tglSubmitHistoryRecord`, periodic `tglRPCSPowerObserve`) gated behind `-wex-diag` — removes ~34 uncached MMIO + ~128 `nofault` reads per RCS submission (hang capture `tglHangPreStopWake` and boot receipts intact). GSYNC skips redundant `0xD84`/`0xB0A0` reads once applied per reset generation. `-wex-tgl-hold-render-wake` cached at init; `TGLFenceKick` RMWs acquire-guarded; `kern_xepm` flags `alignas(64)`-isolated from hot counters. | Verified |
| **CSB12 duplicates (`#213`/`#262`)** | Benign Gen12 duplicate same-context completions skipped instead of `CSB12-intake error=4` panic (`r103` raw-zero rejection preserved). | Default |
| **Context teardown (`#62`/`#137`)** | Bounded 50 ms `TGLContextTeardownBarrier` (`IGHardwareContext::free` / `IGAccelTask::free`, vtable-verified vs `IGScheduler5`) drains in-flight post-sync writes before freeing contexts. | Opt-out `-wex-no-teardown-drain` |
| **No-CCS compute (`#200`/`#163`)** | Parallel CCS disabled by default on qualified Tiger Lake-LP G4 B0 under `-disablegfxfirmware` (byte-verified `EnableMultiContext` clear): Metal compute runs on RCS, avoiding the dual-context SVSM hang and shared `GDRST=0x2` render-domain wipe. | Opt-out `-wex-ccs`; opt-in `-wex-noccs` on other GPUs |
| **Event progress cap (`#200`/`#163`)** | `IGScheduler5::checkForProgress` (`TGLProgressWatchReady`) capped at 200 ms from `IGAccelEventMachine::eventTimeout`; latched Gen12 `RESET_CTL` bits cleared after `GDRST`; shared render-domain RCS registers guarded across CCS resets. | Default |
| **VA admission** | Opt-in `-wex-vp9` publishes `IOGVAXDecode=2`, `IOGVAVP9Decode=2`, and `IOGVAVP9DecodeCapabilities` (profiles 0 and 2); Orion and `V9` in `XeDataPolicy`. Pair with XePlus-Graphics `0.0.2` for hardware VP9 decode on Tahoe. | `-wex-vp9` |
| **HDMI/DP audio & GMBUS** | `hwDoGMBusRequest` NAK busy-spin cut (75–331 ms retries) on Sequoia (`-wex-hdmi-edid-fallback` = 1080p60 CEA fallback EDID for broken DDC shifters); balanced `AppleIntelPowerWell` PG3 reference held; BIOS `AUD_FREQ_CNTRL` repair (`0x9010 -> 0x8010`); HDA `CGCTL` + `0x65F10` wake pulse only when PG3 powered (bit 15 cleared after reset, S0ix-safe); codec discovery strictly Intel `0x8086xxxx` alongside `ALC236`; `TRANS_DDI_FUNC_CTL` Combo/Type-C pin map; ELD v2 + HDMI CEA-861 / DP SDP infoframes. | Opt-out `-wex-no-hdmi-audio`; receipt `TGLHDMIAudioReady` |

## Install

1. Add **Lilu 1.7.2+**, `XePlus.kext` (after Lilu), [AMFIAnchor](https://github.com/b00t0x/AMFIAnchor/releases/latest), and `AMFIAnchorInjector.kext` to OpenCore. Do not load WhateverGreen or WhateverXe alongside it.
2. Set `csr-active-config` to `03080000` (`0x803`).
3. Boot-args (the first row is auto-enabled on TGL-U/H laptops — opt out with `-wex-noaccel`, `-wex-guc`, `-wex-no-pmg4`):

   | Boot-arg | Effect |
   | --- | --- |
   | `-allow3d -disablegfxfirmware -wex-pmg4` | **Auto-enabled on TGL-U/H:** 3D acceleration, host scheduling, power profile + `TGLFenceKick` |
   | `-wex-tgl-edp-keep` | Internal eDP panel goes black at boot → keep the firmware link |
   | `-wex-read-gputicks` | Turns off the automatic `GPU_TICKS` (`0x2910`) skip on Tiger Lake-H GT1 (`9A60`/`9A68`/`9A70`), where that read freezes the boot (`WhateverXeSkipGPUTicks=Yes` when skipping; `-wex-skip-gputicks` forces it on other devices) |
   | `-wex-trace-accel-mmio` | Freeze while the accelerator starts → prints each framebuffer register before it is first touched; photograph the last lines |
   | `-wex-vp9` | Hardware VP9 decode with XePlus-Graphics `0.0.2` on Tahoe → publish `IOGVAXDecode=2` and VP9 decode capabilities |
   | `wexpl1=<8..28>` | Sustained package power cap in watts, kept across sleep and power profiles. On the HP 240 G8, caps below 15 W hold; higher values do not raise power |
   | `-wex-no-edp` | Desktops/mini PCs with no internal panel |
   | `-allow3d -disablegfxfirmware` | Testing Alder Lake-N |
   | `-igfxdvmt` (+ `framebuffer-patch-enable = 01000000`, `framebuffer-stolenmem = 0000C003` on `IGPU`) | DVMT locked at `60MB` instead of `96MB` (step 4) |

4. Set **DVMT Pre-Allocated** to `96MB` in BIOS. If locked at `60MB`, use the `-igfxdvmt` row above.
5. Boot macOS, install the matching [XePlus-Graphics](https://github.com/tsuchinaka/XePlus-Graphics/releases) (`0.0.6`) package, and reboot.

Supported macOS versions follow upstream `0.9.0`: Big Sur (`11.7.11`), Monterey (`12.7.6`), Ventura (`13.7.8`), Sonoma (`14.8.9`), Sequoia (`15.8.x`), and Tahoe (`26.7+`). See [docs/device-selection.md](docs/device-selection.md) for PCI IDs.

## Build & test

Needs macOS, Xcode CLT, Python 3.9+, `MacKernelSDK/`, and `Lilu.kext/` in the repo root (or pass `--sdk` / `--lilu`).

```sh
python3 tools/build.py --release
python3 tools/test.py
```

The release kext is written to `build/`.

## License & credits

BSD-3-Clause ([LICENSE.txt](LICENSE.txt)). Upstream work by [b00t0x/WhateverXe](https://github.com/b00t0x/WhateverXe), derived from WhateverGreen, with upstream contributions and references from JulioNectar, samranahmad09, dssoftx, ann0see, belugaa-01, Thatisjigen, zsz-of, jkbuha, and Linux `i915`.
