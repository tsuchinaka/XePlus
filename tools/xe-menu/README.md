# XeMenuBar (personal tool)

> **Standalone repository:** `XeMenuBar` now lives in its own repository at **[tsuchinaka/XeMenuBar](https://github.com/tsuchinaka/XeMenuBar)**. Updates are synced here alongside `XePlus`.

Menu-bar monitor and live power-profile switcher for XePlus on Tiger Lake G4.
Shows CPU %, RAM, package/core temperatures, RAPL watts, requested vs actual GT
clock, live 4-stop `debug.xepm.profile` slider (`Quiet`, `Balanced`, `GPU Focus`,
`Performance` via `CTLFLAG_ANYBODY`, with admin elevation fallback on older
kexts and optional apply-on-launch persistence), the loaded XePlus version with
its readiness flags, the Metal device, and the Vulkan API version enumerated
from the first MoltenVK found on the system (`XE_VULKAN_LIB` overrides the search).

Data sources: Mach CPU/RAM counters, the non-root `debug.xepm.sensors`
sysctl snapshot, IORegistry properties, `MTLCreateSystemDefaultDevice()`, and
`vkEnumerateInstanceVersion` through a dlopened MoltenVK. Refresh is every
2 seconds. The Metal probe only enumerates the device; it never compiles a
shader.

Build and run:

```sh
swift build -c release
mkdir -p XeMenuBar.app/Contents/MacOS
cp .build/release/XeMenuBar XeMenuBar.app/Contents/MacOS/
codesign -f -s - XeMenuBar.app
open XeMenuBar.app
```

This is a personal utility for the XePlus machine, not part of the kext or
the signed Graphics payloads.
