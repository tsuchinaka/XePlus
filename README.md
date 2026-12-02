# XePlus

*Fork of [WhateverXe](https://github.com/b00t0x/WhateverXe) focused on Tiger Lake-U UHD Graphics G4 (`8086:9A78`) stability, power tuning, and Metal 14 / Vulkan compatibility.*

[日本語](README_ja.md)

> [!WARNING]
> **Fork scope notice:** **XePlus** ([`tsuchinaka/XePlus`](https://github.com/tsuchinaka/XePlus), based on upstream [`b00t0x/WhateverXe`](https://github.com/b00t0x/WhateverXe) `0.8.7`) and all of its fork-specific additions have **only been tested on an Intel Tiger Lake-U UHD Graphics G4 (`8086:9A78`, rev `0x01` B0 stepping, Core i3-1115G4) in an HP 240 G8** running macOS 15.8.3 Sequoia. Other laptops, iGPU SKUs, steppings, and macOS versions have not been tested on this fork — use upstream [`b00t0x/WhateverXe`](https://github.com/b00t0x/WhateverXe) if you are on different hardware.
>
> *Note: The compiled kext retains the `WhateverXe.kext` bundle name and `org.b00t0x.WhateverXe` identifier for drop-in compatibility with OpenCore, AuxKC, and `WhateverXe-Graphics`.*

WhateverXe is a Lilu plugin, derived from WhateverGreen, that adapts Apple graphics drivers for selected Intel Xe-LP integrated GPUs.
Use matching builds of [XePlus](https://github.com/tsuchinaka/XePlus) and [XePlus-Graphics](https://github.com/tsuchinaka/XePlus-Graphics) (upstream releases: [b00t0x/WhateverXe](https://github.com/b00t0x/WhateverXe/releases), [b00t0x/WhateverXe-Graphics](https://github.com/b00t0x/WhateverXe-Graphics/releases)). See [CHANGELOG](CHANGELOG.md) for upstream release notes.

## Fork changes & findings (HP 240 G8 — Tiger Lake UHD Graphics G4 `8086:9A78` rev `0x01`)

All additions below sit on top of upstream `0.8.7` (`9092eb4`) and are strictly guarded so non-G4 / non-B0 targets keep upstream behavior intact:

1. **UHD G4 (`8086:9A78`) hardware resource caps (`TGLURBBankTopologyReady`, `TGLG4L3CacheSizeReady`, `TGLG4FreqCapsReady`):**
   - Applies the 6-bank URB (`384 KiB` / 6 native subslices) layout for G4 even if fuse readout returns zero.
   - Patches `initHardwareCaps()` (`0x2A752`) to publish **`2880 KiB`** L3 cache (`6 × 480 KiB`) instead of the donor's hardcoded 8-bank `3840 KiB`.
   - Reads hardware `GEN6_RP_STATE_CAP` (`0x145998`) at boot and patches `getGPUInfo()` (`0x286DE`) to publish real RPn/RP0 frequency limits (**`100–1250 MHz`** on this chip instead of `450–1000 MHz`), exporting `WEXG4CompilerCaps` and `WEXG4FreqCaps`.
   - Keeps the framebuffer `AAPL,ig-platform-id` at **`0x9A490000`** (do not switch to `0x9A780000`, which has no validated donor framebuffer table).

2. **Opt-in Tiger Lake-U / UHD G4 power profile (`-wex-pmg4`):**
   - Clean-room implementation inspired by `#227` (XE-PM), tuned for a 15–28 W shared CPU+iGPU TDP package.
   - Validates `*_xcpm_cstate_table` against `CPUID.05h.EDX`: enables C6/C8/C10 (mobile thresholds) and disables unsupported C3 (`0x10`) / C7s (`0x33`).
   - Transitions driverless Tiger Lake auxiliary PCI functions (`0x9A03` TCPU/DPTF, `0x9A11` GNA0, etc., verified unbound via `getClient() == nullptr && !isOpen()`) to `D3hot` to unblock deeper package C-states.
   - Auto-applies safe RAPL/MCHBAR `PL1` (up to silicon `MSR_PKG_POWER_INFO` TDP, `28000 mW` on i3-1115G4 when unlocked) and GPU-favoring power-plane balance (`PP0 = 4`, `PP1 = 28`) on boot and sleep/wake (`kIOMessageSystemHasPoweredOn`), while keeping EPP at stock (`-1`) by default and exposing live `sysctl debug.xepm.{hwp,epp,cst_on,cst_off,d3,route,pl1_mw,pl2_mw,pp0_policy,pp1_policy,psys_mw,rapl_flags}` + `WEXPowerProfile` / `WEXRaplState` in IORegistry.

3. **Opt-in `framebuffer-unifiedmem` Metal working-set override (`TGLUnifiedMemReady`, `WEXUnifiedMemMB`):**
   - Reads optional `framebuffer-unifiedmem` (`Data`, little-endian uint32 bytes) on `IGPU` under `DeviceProperties > Add` (e.g., `000000c0` = `3072 MiB` on 16 GB RAM), sanitized to `[512 MiB, min(3584 MiB, RAM / 2)]` at 1 MiB alignment.
   - Patches `AppleIntelFramebufferController::getUnifiedMemorySize()` (`0x4315A`) so `"VRAM,totalMB"` and Metal's `MTLDevice.recommendedMaxWorkingSetSize` report the configured working-set budget while `maxBufferLength` stays at `2048 MB`.

4. **Tiger Lake-U B0 stepping (`8086:9A78` & `8086:9A49`, rev `0x01`) RCS stability & post-wake GSYNC fixes (`TGLG4B0WorkaroundsReady`, `#267`):**
   - Enables the 5 byte-qualified Gen12 / TGL-B0 workarounds already present in `WhateverXe` exclusively for physical TGL-B0 (`XELP::isTGLB0Silicon`: `8086:9A78` and `8086:9A49`, rev `0x01`, without override) under `-disablegfxfirmware` on Sequoia and Tahoe (while keeping `tglTahoeDisabledTrials = 31` untouched for all other GPUs):
     - `TGLGSYNCDisable` (`SCRATCH_LNCF2[2]` = `0xB0A0[2]`, Intel TGL PRM Vol. 14 UP3/UP4 p. 43: B0 multicontext-preemption hang) — extended via `TGLGSYNC::needsInitialize()` + `tglCSBEngines[0].resets` tracking so `0xB0A0[2]` is re-applied once on the first quiesced RCS submission after every sleep/wake or GT reset (`#267`, `Signature 803`, `IPEHR = 0x61040001`).
     - `TGLSameTailRestore` (`context+0xC9`: forces `ForceRestore` on equal-TAIL active-item resubmission).
     - `TGLContextCacheIndirect` (`Wa_18022495364`: `INDIRECT_CTX` instruction/state cache invalidation at `0x20D8`).
     - `TGLRPCSFullSlice` (`0x7C313` → `0x80041000`: `ENABLE | S_CNT_ENABLE | 1 slice` instead of `0x80000000`).
     - `TGLCompletionConstAlternative` (`0x84EA4` / `0x84F95`: Vol. 14 constant-cache flush on outer RCS completion stamp).
   - Fixed a reproducible 11× `.gpuRestart` storm (`Signature 801`, `HEAD == TAIL`, `MI_MODE = 0`, `INSTDONE = 0xffdffffe`, `RCS_RESET_CTRL = 1`) and `WindowServer` watchdog freeze triggered by `Icon Composer`, as well as login / post-wake hangs tracked in `#267`.

5. **Safari `WebKit.GPU` Metal driver sandbox policy fix (`#277`):**
   - Adds `"CS"` (from `WhateverXe-Graphics 0.4.6`) and `"impostor_orig.dylib"` (re-export target for the optional Metal 14+ / Vulkan compatibility shim in [`tsuchinaka/XePlus-Graphics`](https://github.com/tsuchinaka/XePlus-Graphics)) to `XeDataPolicy::clientForFile` for `AppleIntelTGLGraphicsMTLDriver.bundle/Contents/MacOS/`.

### Live findings on HP 240 G8 (`i3-1115G4`, `8086:9A78` rev `0x01`, 16 GB DDR4-2667, macOS 15.8.3)

| Area | Measured result |
| --- | --- |
| Display | Internal 1366×768 @ 60 Hz 30-bit eDP online with `AAPL,ig-platform-id = 0x9A490000` and `-wex-tgl-edp-keep` |
| Metal compute & 3D | `48 EU / 336 threads / 6 L3 banks` reach `libigc-tgl` natively; 1080p 25-tap shader **286.1 FPS** pure 3D / **280.7–284.2 FPS** mixed 3D+2CPU at 950–1000 MHz (`0.379 ms` CB avg); FP32 FMA **537.1 GFLOPS** (84.8% theoretical 48-EU peak); 21.72 GB/s private buffer bandwidth; 120 dual-queue concurrent CBs in **20.3 ms** (`0` `.gpuRestart`) |
| Vulkan / MoltenVK (`extras/mtl-compat`) | End-to-end Vulkan 1.2.280 draw verified without `DYLD_INSERT_LIBRARIES`; **404k–452k draws/s** (`+8.2%` with `MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1`, `+12.0%` with `PREFILL=2 + SYNC_SUBMIT=1 + ARGBUF=1`) |
| Metal working set | `recommendedMaxWorkingSetSize = 3072 MB` (`framebuffer-unifiedmem = 000000c0`), `maxBufferLength = 2048 MB`, `gartSizeBytes = 7.0 GB` |
| TGL-B0 stability telemetry | `TGLGSYNCLive`: `0xB0A0` `0x0 → 0x4` (`guardFails = 0` over 53,619 submits); `TGLSameTailLive`: `3,319 / 3,319` equal-TAIL restores forced (`rejected = 0`); `TGLRPCSPowerLive`: `61 / 61` at `0x80041000`; `0` `.gpuRestart` under `Icon Composer` |
| VideoToolbox HW (`0.8.7` + `0.4.6`) | H.264 1080p HW encode **47.8 FPS** (LowLat I/P) / **57.0 FPS** (frame reordering); H.264 1080p HW decode **308–667 FPS**; HEVC HW decode `True` |
| Power (`-wex-pmg4`) | Auto-applied `pl1_mw = 28000`, `pp0_policy = 4`, `pp1_policy = 28`, `psys_mw = 0`; GT RC6 ~94–100% idle; Core C3 `0.00%`, Core C7 ~41–44%, `9A03`/`9A11` in `D3hot`, **`5.28 W`** package idle; `debug.xepm.hwp = 1`, `route = 1` (`+0x1140`) |
| Confirmed non-bugs / out of scope | Stage thread caps `546 / 336 / 546 / 336` are Gen12 LP hardware limits; `"Intel(R) TGL Unknown"` in Metal is cosmetic; GuC stays disabled (`-disablegfxfirmware`); dotted cursor (`#256`) is untouched |

## Compatibility

| macOS | Required version |
| --- | --- |
| Big Sur | 11.7.11 |
| Monterey | 12.7.6 |
| Ventura | 13.7.8 |
| Sonoma | 14.8.9 |
| Sequoia | 15.8.x |
| Tahoe | 26.7 or newer |

Sequoia and Tahoe accept compatible updates within their OS family. Future Apple changes may require an update to WEX or Graphics.

### Tested on hardware

- Tiger Lake-U: 48- and 80-EU configurations.
- Alder Lake-N: 16- and 24-EU configurations.
- Twin Lake: 32-EU configurations.
- Alder Lake-H: 96-EU configurations, including single-channel operation.
- Alder Lake-S: UHD Graphics 770.
- Raptor Lake-U: 48-EU configurations.

See [tested features and known issues](#tested-features-and-known-issues) for OS coverage and display configurations. PCI IDs are listed in [device selection](docs/device-selection.md).

### Expected to work, not yet tested on hardware

- Other supported Tiger Lake-U/H35 configurations, including 96 EU, and Tiger Lake-H45.
- Other supported Alder Lake-N / Twin Lake configurations.
- Other supported Alder Lake-H/P/U and Raptor Lake-H/P/U configurations.
- Other supported Alder Lake-S/HX and Raptor Lake-S/HX configurations.
- Internal eDP on Alder Lake-N / Twin Lake and Alder Lake-H/P/U / Raptor Lake-H/P/U is implemented but has not been tested on hardware. Brightness supports PCH PWM and standard VESA AUX; panel-specific OLED/Intel HDR brightness remains unqualified.

### Further implementation required

- Rocket Lake-S: display control requires additional support.

### No support planned

- Xe-LPG, including Meteor Lake integrated graphics.
- Xe2 and later graphics architectures.

## Installation

1. Add Lilu 1.7.2 or later and `WhateverXe.kext` from the **RELEASE** ZIP to OpenCore, with WEX after Lilu. Install [AMFIAnchor](https://github.com/b00t0x/AMFIAnchor/releases/latest) and [`AMFIAnchorInjector.kext`](https://github.com/b00t0x/AMFIAnchor/tree/main/Injectors) as described in the [OpenCore instructions](https://github.com/b00t0x/AMFIAnchor/blob/main/README.md#install-with-opencore).
2. Set `csr-active-config=03080000` (`0x803`) and apply the [configuration](#configuration).
3. Boot the target macOS, install the latest [WhateverXe Graphics pkg](https://github.com/b00t0x/WhateverXe-Graphics/releases), then restart. [Package installation and removal](https://github.com/b00t0x/WhateverXe-Graphics#install).

If upgrading from AMFIPass 1.4.1 Mod, remove its OpenCore entry. Keep AMFI enabled. WhateverGreen and WhateverXe must not be enabled together. `amfi=0x80` and `ipc_control_port_options=0` are unnecessary.

Graphics installs under `/Library` and rebuilds AuxKC without patching System files or snapshots. Restore an old Xe System patch before installing. If you use [OCLP](https://github.com/dortania/OpenCore-Legacy-Patcher) for other root patches, load OCLP's AMFIPass after AMFIAnchor and its injector.

## Configuration

### Required boot arguments

Add to OpenCore's `boot-args`:

```text
-allow3d -disablegfxfirmware
```

### DVMT

Set **DVMT Pre-Allocated to 96MB** in BIOS/UEFI where possible.
If it is fixed at **60MB**, also add `-igfxdvmt` and set these iGPU properties under `DeviceProperties > Add` (usually `PciRoot(0x0)/Pci(0x2,0x0)`):

| Property | Type | Value (hex) |
| --- | --- | --- |
| `framebuffer-patch-enable` | Data | `01000000` |
| `framebuffer-stolenmem` | Data | `0000C003` |

These settings are unnecessary at 96MB and do not increase firmware-allocated memory.

### Other settings

- On a Tiger Lake machine with no internal eDP panel connected, add `-wex-no-edp` to skip polling the absent panel during startup. Use this only when the internal panel is physically absent or disconnected. External DP/HDMI outputs remain available.
- On a Tiger Lake laptop whose internal eDP panel goes dark as macOS takes over from the boot screen, try `-wex-tgl-edp-keep`. It can keep the working firmware display mode at startup, including its lower color depth. Remove the argument to let macOS select the depth normally.
- Add `SSDT-PNLF` for internal-display brightness control.
- GPU selection is automatic; a `device-id` override is normally unnecessary.
- Alder Lake-N / Twin Lake and Alder Lake-H/P/U / Raptor Lake-H/P/U select tiling automatically. Do not use `-yTileDisable`; `AAPL,GfxYTile` is unnecessary.

## Tested features and known issues

The common regression checks cover Metal, OpenGL, OpenCL, hardware H.264 encode/decode and HEVC decode. The table summarizes OS coverage and configuration-specific display features.

| Configuration | Verified coverage |
| --- | --- |
| Tiger Lake mini PCs | Big Sur–Tahoe: 80 EU, two 1080p60 displays, display off/on, Safari video and Widevine |
| Tiger Lake laptops | Big Sur–Tahoe: 48 EU, internal eDP and brightness, HDMI/USB-C, up to three displays and display off/on |
| Alder Lake-N mini PCs | Big Sur–Tahoe: 16/24 EU, two 1080p60 HDMI displays and display off/on |
| Alder Lake-N / Twin Lake laptops | MicroPC 2 and MiniBook X N100 on Big Sur/Tahoe: MIPI DSI, brightness, rotation, display off/on and HDMI/USB-C coexistence. MicroPC 2: HiDPI and up to three displays; MiniBook X N100: optional 60 Hz |
| Raptor Lake-U laptop | MiniBook X U300 on Big Sur/Tahoe: internal MIPI DSI, brightness, rotation, HiDPI and up to two USB-C displays. Internal panel: 50 Hz; optional 60 Hz also tested on Big Sur |
| Alder Lake-H | Big Sur–Tahoe: 96 EU, three displays using HDMI and a DP-to-HDMI adapter. Single-channel `4626` graphics acceleration checked on Big Sur |
| Alder Lake-S | Big Sur–Tahoe: UHD 770, HDMI/DP/USB-C and up to three displays; Safari video, with Widevine checked on Big Sur/Tahoe |

MIPI DSI support is **experimental**, limited to the tested GPD MicroPC 2 and CHUWI MiniBook X N100/U300 panels. Do not expect it to work on other devices.

System sleep/wake support is **experimental**. Tested configurations are MiniBook X N100/U300 (MIPI DSI) on Big Sur and Tahoe with model-specific ACPI settings, using the internal display alone or up to two external displays. Other models, OS versions and prolonged DarkWake cycles remain unverified.

### Known issues and limits

- DisplayPort reconnection can cause black screens or freezes. Tiger Lake USB-C reconnection is also unreliable; Alder Lake-S DP output/reconnection can be slow.
- Some image-conversion operations can crash applications.
- Some compute and simultaneous video workloads can still hang the GPU.
- Low-latency hardware H.264 encoding can drop frames on Big Sur.
- On the tested Alder Lake-H system, low-latency hardware H.264 session creation fails on Big Sur through Tahoe.
- Safari video may occasionally drop frames. FairPlay-protected playback is unsupported.
- Up to three displays are supported. Resolutions beyond the tested configurations remain unverified.
- Some connector layouts and backlight methods, MST and Thunderbolt-managed outputs are unsupported.

### Roadmap

- Complete DisplayPort, USB-C and internal-display support on Alder Lake-N / Twin Lake and Alder Lake-H/P/U / Raptor Lake-H/P/U.
- Improve display reconnection reliability and extend system sleep/wake coverage.

## Build and test

Requires macOS, Xcode command-line tools, Python 3.9+, MacKernelSDK and Lilu 1.7.2 development headers/library. Place `MacKernelSDK/` and `Lilu.kext/` in the repository root, or pass `--sdk` and `--lilu`.

```sh
python3 tools/build.py --release
python3 tools/test.py
```

Output is under `build/`. AppleIntelTGLCompat is built here and distributed through Graphics. Optional exact-donor tests accept `--donor` and `--accelerator` paths.

## License and credits

WhateverXe retains WhateverGreen's copyright notices and BSD-3-Clause license.
See [LICENSE.txt](LICENSE.txt). Lilu and MacKernelSDK are separate dependencies.

Thanks to [JulioNectar/XPS13Plus](https://github.com/JulioNectar/Hackintosh-XPS13Plus-IrisXe-Tahoe) for sharing its Xe graphics work. Its compiler adapter and LLVM bridge informed the OS-native AIR conversion used in WhateverXe Graphics.

Internal-panel work also draws on [WhateverXe-RaptorLakeP](https://github.com/samranahmad09/WhateverXe-RaptorLakeP), [X1Carbon-G11](https://github.com/dssoftx/Hackintosh-X1Carbon-G11-IrisXe-Tahoe), XPS13Plus and the [Linux i915 display sources](https://github.com/torvalds/linux/tree/v6.12/drivers/gpu/drm/i915/display) for hardware behavior and implementation comparisons.

eDP boot-handoff and startup corrections also reference the reports and patches from [ann0see](https://github.com/ann0see/WhateverXe/tree/522c0a1bd60b9beac66e00dfd7414823680639dd), [belugaa-01](https://github.com/belugaa-01/WhateverXe-Patched), [Thatisjigen](https://github.com/Thatisjigen/WhateverXe), and [zsz-of](https://github.com/zsz-of/WhateverXe).

The optional MiniBook X 60 Hz panel timing also draws on the [minibookx-ctl display guide](https://github.com/ishad0w/minibookx-ctl/blob/main/docs/guide/display.md).

Display wake rearming and GGTT restoration were informed by [jkbuha/WhateverXe](https://github.com/jkbuha/WhateverXe). The AUX brightness investigation also referenced [JulioNectar](https://github.com/JulioNectar/Hackintosh-XPS13Plus-IrisXe-Tahoe); the VESA implementation uses protocol facts from Linux DRM, without copying NootedGreen code.
