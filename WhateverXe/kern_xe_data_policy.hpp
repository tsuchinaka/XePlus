// Copyright (c) 2026 b00t0x. BSD-3-Clause.
#pragma once
#include <string.h>

namespace XeDataPolicy {
enum class Client { None, Compiler, GPU };
// Every process with a valid kernel code signature may read and map the fixed
// GPU driver images below. This is deliberately identity- and path-agnostic so
// all Safari/WebKit helpers, Chromium/Electron GPU helpers and other signed
// clients work without an app allowlist. Unsigned or invalidly signed clients
// remain rejected; compiler-adapter access still has its exact-path contract.
inline bool gpuClient(bool valid) { return valid; }
inline bool service(const char *path, Client client = Client::Compiler) {
    // Compiler access keeps its original exact-path contract. WebKit has no
    // path-based fallback: even a familiar location must pass signature checks.
    return client == Client::Compiler && path && !strcmp(path,
        "/System/Library/Frameworks/Metal.framework/Versions/A/"
        "XPCServices/MTLCompilerService.xpc/Contents/MacOS/MTLCompilerService");
}
inline const char *stripDataPrefix(const char *path) {
    constexpr const char data[] = "/System/Volumes/Data";
    return !strncmp(path, data, sizeof(data)-1) ? path + sizeof(data)-1 : path;
}
inline bool fileAfterBundles(const char *path, bool executable) {
    if (!executable && (!strcmp(path, "XeCompilerAdapter.bundle") ||
        !strcmp(path, "XeCompilerAdapter.bundle/Contents") ||
        !strcmp(path, "XeCompilerAdapter.bundle/Contents/MacOS"))) return true;
    constexpr const char dir[] = "XeCompilerAdapter.bundle/Contents/";
    if (strncmp(path, dir, sizeof(dir)-1)) return false;
    path += sizeof(dir)-1;
    if (!strcmp(path, "MacOS/adapter.dylib") || !strcmp(path, "MacOS/adapter_orig.dylib") ||
        !strcmp(path, "MacOS/libigc-tgl.dylib")) return true;
    return !executable && (!strcmp(path, "MacOS/runtime.igc64.bc") || !strcmp(path, "Info.plist"));
}
inline bool file(const char *path, bool executable) {
    if (!path) return false;
    // vn_getpath may expose the Data mount rather than its firmlink.
    path = stripDataPrefix(path);
    constexpr const char bundles[] = "/Library/GPUBundles/";
    if (strncmp(path, bundles, sizeof(bundles)-1)) return false;
    return fileAfterBundles(path + sizeof(bundles)-1, executable);
}
inline Client clientForFile(const char *path, bool executable) {
    if (!path) return Client::None;
    path = stripDataPrefix(path);
    constexpr const char bundles[] = "/Library/GPUBundles/";
    if (strncmp(path, bundles, sizeof(bundles)-1)) return Client::None;
    path += sizeof(bundles)-1;
    if (fileAfterBundles(path, executable)) return Client::Compiler;
    // Allow both reads and executable maps of the fixed GPU driver images.
    constexpr const char va[] = "AppleIntelTGLGraphicsVADriver.bundle/Contents/MacOS/";
    if (!strncmp(path, va, sizeof(va)-1)) {
        path += sizeof(va)-1;
        return !strcmp(path, "AppleIntelTGLGraphicsVADriver") || !strcmp(path, "TGLVA") ||
            !strcmp(path, "P") || !strcmp(path, "V9") ?
            Client::GPU : Client::None;
    }
    constexpr const char metal[] = "AppleIntelTGLGraphicsMTLDriver.bundle/Contents/MacOS/";
    if (strncmp(path, metal, sizeof(metal)-1)) return Client::None;
    path += sizeof(metal)-1;
    return !strcmp(path, "AppleIntelTGLGraphicsMTLDriver") || !strcmp(path, "descriptor.dylib") ||
        !strcmp(path, "impostor.dylib") || !strcmp(path, "impostor_orig.dylib") ||
        !strcmp(path, "libigdmd.dylib") || !strcmp(path, "CS") ? Client::GPU : Client::None;
}
inline bool readOnly(int mode) { return mode == 1; } // FREAD, no create/truncate/write flags.
inline bool executeOnly(int prot, int flags) {
    return (prot == 4 || prot == 5) && (flags & 3) == 2; // RX/X, MAP_PRIVATE.
}
}
