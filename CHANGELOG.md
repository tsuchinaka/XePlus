# Changelog

## Unreleased

### Added

- Opt-in `-wex-skip-gputicks` workaround for Tiger Lake-H GT1 (`9A60`/`9A68`/`9A70`): `wrapTGLRegisterRead` returns `0` for the framebuffer `GPU_TICKS` (`0x2910`) read that machine-checks some TGL-H GT1 parts during boot; publishes `WhateverXeSkipGPUTicks` (`#15`, upstream `#11`). Default off; the donor treats `0` as "no sample".

### Fixed

- Force FairPlay's software key path on Intel iGPU systems (`-wexhwgvaid`, auto with `-disablegfxfirmware`): publish an unlisted `hwgva-id` (`Mac-0000000000000000`) on the device-tree root and rewrite AppleGVA's `board-id\0hw.model` lookup in shared-cache pages through a `_cs_validate_page` route. AppleGVA then logs `KE not supported` and CoreMedia DRM uses software key exchange instead of failing with `ME not loaded` / `flow_KE1 getParam 7` / `-15842`; hardware video decode stays on. Opt out with `-wexnohwgvaid`; `sysctl debug.wexgvapatched` counts patched pages (port of WhateverXe #48 / iqsanfm's hwgva-id patch).
- Avoid the #356 termination deadlock when Tiger Lake's TGL `IGAccelEventMachine::eventTimeout` returns NULL with every ring disabled/idle: after two consecutive NULL results for the same stamp index within 5 s, retry the lookup with `IOAccelEventMachineFast2::eventTimeout`'s native channel-list scan so a pending FIFO channel can still be restarted instead of `commandQueueStop` spinning under the terminate lock (`TGLTimeoutFallbackStatus`).
- Replace the `com.apple.WebKit.GPU`/Orion identity allowlist in `XeDataPolicy` with a generic valid-code-signature rule for the fixed Tiger Lake MTL/VA GPU bundle images. All Safari/WebKit processes and Chromium/Electron GPU helpers can read and map the drivers without per-app admission; unsigned or invalidly signed processes remain rejected and `MTLCompilerService` keeps its exact-path exception.
- Lift the `TGLPowerSample` diagnostic read cap from 512 samples per boot to `0x7FFFFFFF` so XeMenuBar's GPU TOP card and continuous RC6/busy polling keep working past the first few minutes. The sampler still reads only the always-accessible mirror registers and keeps its monotonic read counter.
- Remove fixed GPU frequency floors and caps from XePlus power profiles (650/800 MHz active-frame floors and the 750 MHz Quiet cap); GPU frequency is left on-demand between hardware RPn and RP0, with RC6 gating to 0 MHz at idle.

## 0.0.4

Update XePlus to 0.0.4 (based on WhateverXe 0.9.0) and update XePlus-Graphics to 0.0.2.

> **Hardware test warning:** This release has only been tested on an **HP 240 G8** with an **Intel Core i3-1115G4** and **Intel UHD Graphics G4 (`8086:9A78`)**. Other GPUs, CPUs, laptops, and configurations are untested; use at your own risk.

### Highlights

- **Hardware VP9 decode on Tahoe:** with XePlus-Graphics 0.0.2 and `-wex-vp9`, VideoToolbox now matches and decodes VP9 in hardware on Tiger Lake alongside the existing H.264/HEVC path.
- **WhateverXe 0.9.0 Tiger Lake display fixes:** eDP link training now selects rates from the panel DPCD table and preserves qualified rates and capabilities across AUX failures and refreshes.
- **Reset resilience and hang diagnostics:** LNCFCMOCS L3CC restore and scanout coherency across GPU resets, plus a bounded timeout witness and storm capture that preserve onset evidence.
- **Power and GuC scheduler 3:** sustained PL1 is capped at package TDP in every profile, Turbo-like active-frame GPU floors are available in Performance/GpuFocus, and XePlus coordinates with `-xeguc-modo3`.

### Added

- Add hardware VP9 decode support on Tahoe with XePlus-Graphics 0.0.2: `-wex-vp9` now publishes `IOGVAVP9Decode` and `IOGVAVP9DecodeCapabilities` (profiles 0 and 2) alongside `IOGVAXDecode=2`, which VideoToolbox matching and AppleGVA use to expose and create VP9 sessions. The paired Graphics adapter routes VP9 to Tahoe's system Ice Lake VA driver with Gen12 HCP command conversion while keeping the original Tiger Lake VA driver for H.264/HEVC.
- Add opt-in `-wex-hevc-enc` IORegistry admission (`IOGVAHEVCEncode=2`, `IOGVACodec=Gen11`) for paired userland HEVC encoders.
- Add opt-in `-wex-tglva-pitch-fix` sanitizer for the doubled `SurfacePitch` sideband in `IGAccelVideoContext::patch_codechal_command_buffer` media surface-state entries, with donor-byte qualification (`WEXTGLVAPitchFixReady`/`Hits`).
- Add opt-in Tiger Lake eDP recovery controls: `-wex-edp-fix-training` (DDI/PG power-domain and link-training repair), `-wex-edp-wake-cycle` / `-wex-edp-full-cycle` (wake cycle replay), and `-wex-edp-optional-rate` for panels that report no maximum link rate and expose optional rates. Enable the ICL-to-TGL CFGCR address fix on eDP-only systems and tear down sleep-time DDI/transcoder state before a mode set.
- Apply the Tiger Lake GT, VDBox0, and engine workarounds required by the hardware at accelerator start (`TGLGTWorkaroundsReady`: DFR disable `Wa_14011059788`, VDBox0 IECP clock-gate disable `Wa_14011060649`, and global masked RCS/sampler/row-engine workarounds before the first context restore), with opt-out `-wex-tgl-no-gt-wa`. Add opt-in `-wex-tgl-perctx-preempt` and `-wex-tgl-no-posh-cg` context toggles.
- Patch the Metal driver's `TGL`/`Unknown` device-name strings in memory to the per-GPU family/product (`XePlusMetalFamily`, `XePlusMetalProduct`); the signed bundle on disk is unchanged.

### Fixed

- Port the Tiger Lake fixes from WhateverXe 0.9.0: select and program eDP training rates from the panel's DPCD link-rate table, preserve qualified rates and capabilities across AUX failures and refreshes, keep an already-matching firmware eDP link unreset with `-wex-tgl-edp-keep`, retry transient DP equalization AUX reads, require receiver interlane alignment before training completes, and fall back to eDP profile zero after a complete VBT identity lookup miss. Alder Lake/Raptor Lake USB-C Alt Mode and Display13-only changes from 0.9.0 are not ported.
- Record and restore the LNCFCMOCS L3CC table across GPU resets (`TGLL3CCRecorded/Table/Restores`), routed independently in GuC modes (opt-out `-wex-no-l3cc`).
- Apply Tiger Lake scanout coherency (`#321`): program PAT2..7 to WT/UC and route write-back MOCS2..7 through the page-table PAT at init, wake, reset, and accelerator start (`TGLCoherencyApplies`; opt-out `-wex-no-coherency`).
- Recognize `-xeguc-modo3` as GuC scheduling in XePlus, unlock Tiger Lake B0 workarounds under firmware-kept scheduling, publish `GraphicsSchedulerSelect=3`, capture native SafeForceWake under GuC scheduler 3, and fall back to it when the host-scheduler CSB12 installers are not active.
- Restore the eDP backlight PWM period and enable registers after PCH reset on wake when the period reads back zero.
- Allocate the AppleIntelTGLCompat DSB buffer write-combined, flush the GGTT TLB after queued framebuffer writes, and cache the admitted controller.
- Cap sustained PL1 at package TDP in every power profile (28 W on the i3-1115G4; the manual sysctl ceiling remains 35 W), and keep 650/800 MHz active-frame GPU floors in Performance and GpuFocus profiles.
- Keep immutable framebuffer patch tables in static storage (`#334`), keeping the DEBUG installer frame inside its kernel stack budget.
- Preserve the first detailed hang capture during a repeated signature storm (`TGLHangStormStatus`) instead of overwriting the onset snapshot.
- Record and publish the accelerator's per-stamp timeout call (`TGLTimeoutWatchStatus`, `TGLTimeoutWatchReady`) on qualified donor bounds without changing the native channel return. Route `IGAccelEventMachine::eventTimeout` with a long jump compatible with XeGuC, keep it quiet until accelerator start returns, and allow opt-out with `-wex-tgl-no-timeout-watch`.

### Compatibility

- Pair with XePlus-Graphics 0.0.2 (or newer). Hardware VP9 decode on Tahoe requires XePlus-Graphics 0.0.2 and boot-arg `-wex-vp9`.
- macOS support follows WhateverXe 0.9.0: Big Sur (`11.7.11`), Monterey (`12.7.6`), Ventura (`13.7.8`), Sonoma (`14.8.9`), Sequoia (`15.8.x`), and Tahoe (`26.7+`).

## 0.0.3

Update XePlus to 0.0.3 and keep XePlus-Graphics at 0.0.1.

### Fixed

- Decode Tiger Lake RP1/RPe efficient base frequency from `GEN10_FREQ_INFO_REC` (`0x145EF0[15:8]`) with `GEN6_RP_STATE_CAP` fallback, reporting the real hardware base clock (`350 MHz` on `9A78` instead of `400 MHz`).
- Expand the Tiger Lake indirect-context workaround batch to 12 masked `MI_LOAD_REGISTER_IMM` entries matching Linux `i915` / `xe` Gen12 RCS workarounds (`0x7018`, `0x7300`, `0x5584`, `0x2580`, `0x2248`, `0xE48C`, `0xE4F4` bit 8, `0x2050`, `0x20EC` bit 1, `0xE18C`).
- Preserve effective RCS priority accounting on `IGScheduler5` priority rebind timeouts (`TGLPriorityBindingReady`, `#319`, informed by upstream WhateverXe).
- Redirect the unbalanced `gatherKeyRingData(CCS0)` ForceWake tail to the clean epilogue on qualified Tiger Lake binaries (`TGLHangWakeFixReady`, `#298`, informed by upstream WhateverXe), preventing ForceWake domain-4 underflow after GPU resets.
- Mirror `wrapTGLCSBInit` deferred wake ordering in `wrapTGLCSBWake` (`#299`) while preserving conservative CSB pointer reset masking.
- Set HDEF PCI config `TCSEL=7` (`0x44[2:0]`) before `AppleHDAController` reset (`#296`), fixing Intel Tiger Lake HDMI codec 2 enumeration.
- Scale backlight PWM duty writes (`0xC8258`) to the live hardware period (`0xC8254`) when it differs from the controller target (`#325`), fixing cold-boot brightness caps without altering period registers.
- Add surface-state no-AUX fast path in `wrapTGLSurfaceAux` (`#301`) for qualified Tiger Lake GT2/G4 targets.
- Admit VCS2-only Tiger Lake GT1 SKUs (`media mask 0x04`, `#317`) in `decodeSmallGT` while preserving desktop Alder Lake-S VCS0 requirements.

### Added

- Opt-in `-wex-tgl-no-posh` (`#267`, ported from NootedGreen / WhateverXe): clears the POSH flag before safe-image restore and sanitizes `CTX_CTRL` / `POSH_LRCA` with exact donor-byte qualification (`TGLNoPOSHReady` / `TGLNoPOSHLive`), addressing intermittent RCS idle-with-pending-stamps hangs (`sig 801`) on Big Sur through Tahoe.
- Opt-in `-wex-vbt-conflict-first` (`#326`): keeps the first DDI record on duplicate non-identical VBT entries instead of discarding the entire VBT.
- Read-only `DERRMR` (`0x44050`) capture in `tglExecutionRegs` hang snapshots (`#320`).

## 0.0.2

Update XePlus to 0.0.2 and keep XePlus-Graphics at 0.0.1.

### Fixed

- Enable `NoCCS` (`EnableMultiContext = 0`, `TGLNoCCSReady`) by default on qualified Tiger Lake-LP G4 B0 silicon (`8086:9A78` rev `0x01`) under `-disablegfxfirmware` (opt-out `-wex-ccs`, opt-in `-wex-noccs` on other GPUs). Routes Metal compute to RCS instead of running CCS in parallel, eliminating both the Intel TGL PRM Vol 14 `"SVSM: Dual Context - Invalidate hang"` and the fatal shared `GDRST = 0x2` render-domain reset wipe where a CCS reset zeroed RCS `0x2080` (`HWS_PGA`) and `0x229c` (`RCS_GFX_MODE`) and froze `WindowServer` until a 120 s `watchdogd` panic.
- Bound `IGScheduler5::checkForProgress` (`TGLProgressWatchReady`) to 200 ms when entered from `IGAccelEventMachine::eventTimeout`, preventing the native 25,000-iteration loop from holding the command gate until a watchdog panic.
- Replay the donor one-shot completion stamp on successful RCS (`engine 0`) and Blit (`engine 2`) resets without copying the unbounded retry jump at `0x4cab8`.
- Stop allocating `OSNumber` properties via `setProperty` inside the `tglHostPMNotify` power timer callback (preventing `logd` / `OSUnserializeXML` heap corruption) and never write `GEN9_PG_ENABLE` (`0xA210`) from `pmNotify`; expose read-only power mirrors on demand via `TGLHostPowerRegs`.
- Keep `TGLGSYNC` (`0xB0A0[2]`) writes strictly scoped to `needsInitialize` (boot and reset generations) without forcing live-submit MMIO writes on `WriteInhibited` samples.
- Avoid querying `executableVnode` in `XeDataAccess` for Apple platform `com.apple.WebKit.GPU` binaries while keeping non-platform Orion WebKit GPU processes admitted.
- Add HBR3 rate 30 (`#289`) in Type-C display guards.

### Added

- Decode real actual GT frequency from mirrored `RPSTAT1` (`0x1381b4`, `[19:11] * 50 / 3`) in `debug.xepm.sensors` (`gtActualMhz`, `kSensorGtActualValid`) and `tools/xe_sensors.py` (`act` alongside `req`).
- Admit Orion (`com.kagi.kagimacOS` and Orion's bundled `WebKit.GPU` service) and the optional `V9` VP9 library inside `XeDataPolicy`, plus opt-in `-wex-vp9` (`IOGVAXDecode=2`, `TGLVP9DecodeReady`, `#295a`).
- Enable read-only `TGLHangDetail0` failure-path capture on Sequoia in addition to Tahoe.

## 0.0.1

Initial XePlus release (based on WhateverXe 0.8.7). Use with XePlus-Graphics 0.0.1.

### Added

- Renamed the OpenCore plugin bundle to `XePlus.kext` (`com.tsuchinaka.XePlus`, `0.0.1`) while preserving the `org.b00t0x.AppleIntelTGLCompat` provider ABI (`0.5.0`) for AuxKC payloads.
- Tiger Lake-U UHD G4 (`8086:9A78`) caps: 6-bank URB (`384 KiB`), `2880 KiB` L3 cache, and real hardware `GEN6_RP_STATE_CAP` (`100-1250 MHz`).
- Opt-in power profile (`-wex-pmg4`), live C-state toggle (`debug.xepm.cst`), non-root telemetry (`debug.xepm.sensors` + `tools/xe_sensors.py`), dynamic GT floor (`debug.xepm.gpu_min_mhz`), and `TGLFenceKick` completion stall fix (`#130`).
- Optional `framebuffer-unifiedmem` working-set override for Metal.
- TGL stability fixes: CSB12 benign same-context repeat skip (`#213`/`#262`), bounded 50 ms `TGLContextTeardownBarrier` (`#62`/`#137`, opt-out `-wex-no-teardown-drain`), opt-in `-wex-noccs` (`#200`/`#163`), post-wake GSYNC re-apply (`#267`), and Safari `WebKit.GPU` allowlist (`#277`).
- Global submit and IRQ hot-path optimizations: opt-in `-wex-diag` for per-submit diagnostic MMIO telemetry, `TGLGSYNC` steady-state fast path, cached `-wex-tgl-hold-render-wake`, and `alignas(64)` counter isolation in `kern_xepm`.

## 0.8.7

Use with WhateverXe Graphics 0.4.6.

### Added

- Add `-wex-no-edp` for Tiger Lake systems without an internal eDP panel, avoiding AUX requests to the absent panel.

### Fixed

- Correct depth readback from heap-backed textures.
- Fix missing texture-copy results when rendering and copying within the same command buffer.
- Prevent a work-queue kernel panic while dependent GPU work is still making progress.
- Fix native low-latency hardware H.264 encoding on the tested Tiger Lake system on Monterey through Tahoe.

Low-latency H.264 session creation on the tested Alder Lake-H system still fails on Big Sur through Tahoe. Big Sur frame drops and GPU hangs during some video workloads remain unresolved.

## 0.8.6

Use with WhateverXe Graphics 0.4.5.

### Added

- On Tiger Lake laptops whose internal eDP display goes dark when macOS takes over from the boot screen, `-wex-tgl-edp-keep` lets you try keeping the firmware display mode. This can retain a lower color depth.

### Fixed

- Fix a timeout when re-establishing the internal eDP link after display sleep.
- Fix incorrect color-depth signaling when macOS reuses an existing eDP or DisplayPort link.
- Fix an unnecessary delay during DisplayPort link training on displays that advertise extended receiver capabilities.
- Fix a hardware video processing stall that could occur if interrupt retry setup failed at startup.

## 0.8.5

Update WhateverXe to 0.8.5 and keep WhateverXe Graphics at 0.4.5.

### Fixed

- Fix an issue in WhateverXe 0.8.4 that prevented Safari from loading a library required for hardware video decoding with WhateverXe Graphics 0.4.5.
- Fix a startup issue on some laptops where the internal display stayed black or graphics acceleration was unavailable after the firmware handed over the display.

## 0.8.4

Update WhateverXe and [WhateverXe Graphics](https://github.com/b00t0x/WhateverXe-Graphics/releases) together.

### Fixed

- Fix an issue on some laptops where the internal display worked but Metal and hardware video acceleration were unavailable.
- Fix a framebuffer allocation failure that could leave the display blank at startup when the image ends partway through a memory page, as on some 2880×1800 panels.
- Fix display startup on supported Alder Lake and Raptor Lake systems where an unused USB-C display port could block the boot display.
- Fix an eDP handoff failure where the panel could keep display stream compression enabled when switching to an uncompressed link.
- Prevent a kernel panic when the driver cannot identify a video engine interrupt in time.

## 0.8.3

### Added

- Add experimental VESA AUX brightness control for internal eDP on Alder Lake and Raptor Lake. Hardware validation on internal panels is pending.

### Fixed

- Improve experimental internal eDP support on Alder Lake and Raptor Lake at startup and after display sleep.
- Fix a GPU recovery failure that could stall a normal restart after a graphics hang.

## 0.8.2

Update WhateverXe and [WhateverXe Graphics](https://github.com/b00t0x/WhateverXe-Graphics/releases) together.

### Fixed

- Fix a regression introduced in 0.8.1 that could leave displays black after macOS starts.

### Added in 0.8.1

- Add experimental 10-bit framebuffer support for the supported MIPI DSI panels.

### Fixes from 0.8.1

- Preserve firmware display output when only one of the two graphics components is installed.
- Correct missing or duplicate display wake notifications after system sleep.
- Fix graphics memory mapping at buffer boundaries.

## 0.8.0

Use the latest [WhateverXe Graphics](https://github.com/b00t0x/WhateverXe-Graphics/releases) package with this update.

### Added

- Add Raptor Lake-U graphics support.
- Add experimental system sleep/wake support, tested on MIPI DSI laptop configurations with Big Sur and Tahoe and model-specific ACPI settings.
- Add an optional 60 Hz mode for matching MIPI DSI panels in MiniBook X N100 and U300.

### Fixed

- Fix a regression introduced in 0.7.0 that disabled graphics acceleration on some supported Tiger Lake configurations.
- Fix restart and shutdown with the supported MIPI DSI panels, and accelerated startup with USB-C displays already connected.
- Fix rotated MIPI DSI display-mode selection and improve display restoration after sleep.
- Improve compatibility with supported macOS updates when kernel or system-driver code placement changes.

## 0.7.0

Use the latest [WhateverXe Graphics](https://github.com/b00t0x/WhateverXe-Graphics/releases) package with this update.

### Added

- Add USB-C DisplayPort Alt Mode output on Alder Lake-class GPUs, including multi-display startup and reconnection.
- Add experimental MIPI DSI display support with graphics acceleration, brightness control, display off/on, rotation, HiDPI and external-display coexistence. Tested on GPD MicroPC 2 and CHUWI MiniBook X N100 only; do not expect it to work on other devices. System sleep/wake remains unsupported.

### Fixed

- Fix graphics initialization and acceleration on additional supported Tiger Lake and Alder/Raptor Lake GPU variants, including single-channel configurations.
- Fix graphics initialization on compatible Sequoia and Tahoe updates without requiring an exact OS build match.
- Fix display freezes during cursor resizing and improve multi-display startup and display off/on with MIPI DSI panels.
- Fix system power-off hangs with a USB-C display connected on Alder Lake-class GPUs.

## 0.6.1

Use the latest [WhateverXe Graphics](https://github.com/b00t0x/WhateverXe-Graphics/releases) package.

### Added

- Add experimental internal display (eDP) and brightness support for Alder Lake-N / Twin Lake and Alder Lake-H/P/U / Raptor Lake-H/P/U GPUs. Not yet tested on hardware.

### Fixed

- Fix DEBUG boot freezes and restart loops caused by excessive kernel stack usage.

## 0.6.0

Use the latest [WhateverXe Graphics](https://github.com/b00t0x/WhateverXe-Graphics/releases) package.

### Added

- Add Alder Lake-H/P/U and Raptor Lake-H/P/U GPU support with automatic resource detection and VBT-selected fixed HDMI routes.
- Add experimental fixed TC DisplayPort output with matching AUX wiring; Alder Lake-H has been tested through a DP-to-HDMI adapter.
- Support startup with multiple fixed TC displays, including supported firmware-scaled boot displays.

### Fixed

- Improve display clock ownership, output shutdown and reuse across the shared external-display paths.
- Stop display teardown and reuse when required shutdown steps fail.
- [WhateverXe Graphics 0.3.0](https://github.com/b00t0x/WhateverXe-Graphics/releases) fixes shader compilation failures on Sonoma–Tahoe by expanding supported AIR inputs.

Alder Lake-H hardware checks cover Big Sur–Tahoe. Other newly accepted mobile configurations remain untested. Internal panels and Type-C-managed output on the newly supported mobile GPUs still need implementation; existing DisplayPort reconnection and Sequoia App Store video hangs remain unresolved. See the [README](https://github.com/b00t0x/WhateverXe#tested-features-and-known-issues) for coverage and limits.

## 0.5.0

The newly added GPUs require [WhateverXe Graphics 0.2.0](https://github.com/b00t0x/WhateverXe-Graphics/releases). Its rendering fixes also benefit previously supported GPUs; updating both components is recommended.

### Added

- Add Alder Lake-S graphics acceleration and HDMI/DisplayPort output, including compatible USB-C wiring and up to three displays.
- Accept Tiger Lake-H45, Alder Lake-HX and Raptor Lake-S/HX using shared support. These configurations still need hardware testing.
- Use firmware information to configure more display layouts automatically.

### Fixed

- Avoid some startup panics caused by display hardware not being ready.
- Restore Safari graphics-driver access regardless of where macOS installs Safari updates.
- [WhateverXe Graphics 0.2.0](https://github.com/b00t0x/WhateverXe-Graphics/releases) fixes observed Chrome drawing failures and rendering errors on smaller integrated GPUs.

DisplayPort/USB-C reconnection can still freeze the computer. See the [README](https://github.com/b00t0x/WhateverXe#tested-features-and-known-issues) for tested configurations and other known issues.

## 0.4.0

Add experimental Tiger Lake laptop display support and automatic Display 13 tiling selection.

- Read connector routing from structurally valid firmware VBT tables even when their checksum is stale, while retaining bounds and connector checks.
- Add Tiger Lake internal eDP output with EDID-derived color depth, firmware-derived panel setup and brightness control with SSDT-PNLF.
- Add firmware-selected Tiger Lake USB-C DisplayPort Alt Mode output, including PHY, AUX and lane assignment handling.
- Keep eDP scrambler settings synchronized with the panel during link training to restore normal output after display sleep.
- Remove the `-wex-nopanel` boot argument: it is no longer needed because internal displays are detected automatically on laptops and mini PCs.
- Select Y-tiled scanout automatically on the supported Display 13 backend, removing the OpenCore `AAPL,GfxYTile` requirement.

Laptop display and brightness checks cover Big Sur through Tahoe. HDMI and both tested USB-C ports passed reconnection checks on Tahoe; Tiger Lake and Alder Lake-N mini PCs passed Big Sur/Tahoe regression checks. Automatic Display 13 Y tiling was verified on Alder Lake-N with Big Sur and Tahoe.

This update does not require updating or reinstalling the WhateverXe Graphics package. Fixed DisplayPort reconnection remains a known issue, and system sleep is not validated; see the [README](https://github.com/b00t0x/WhateverXe#tested-features-and-known-issues) for coverage and limitations.

## 0.3.0

Xe-LP graphics compatibility for the configurations described in the [README](https://github.com/b00t0x/WhateverXe#compatibility).

- One WEX binary supports Big Sur through Tahoe on the implemented Tiger Lake and Alder Lake-N / Twin Lake backends.
- Graphics installation uses the signed [WhateverXe Graphics pkg](https://github.com/b00t0x/WhateverXe-Graphics/releases), with no Xe System-volume patch or OCLP dependency.
- Includes cross-version OS/driver ABI adaptations, OpenCL compatibility and late semaphore mapping invalidation fixes.
- Supports signed Data graphics bundles with Mod AMFIPass, without `amfi=0x80` or `ipc_control_port_options=0`.
- Preserve debug information in the bundled dSYM before stripping the kext.
- Tiger Lake and Alder Lake-N have completed the six-OS functional checks described in the README. Known issues and hardware coverage limits still apply.

## 0.2.3

Fix DisplayPort startup and hotplug issues.

- Fix a kernel panic when booting with only DisplayPort connected.
- Fix DisplayPort detection when first connected after an HDMI-only boot.

The text-rendering fix is provided separately by the Xe root patch in [OpenCore Legacy Patcher 3.0.0-rc.3+m.2](https://github.com/b00t0x/OpenCore-Legacy-Patcher/releases/tag/3.0.0-rc.3%2Bm.2).

## 0.2.2

Xe-LP graphics compatibility for the configurations described in the [README](https://github.com/b00t0x/WhateverXe#compatibility).
