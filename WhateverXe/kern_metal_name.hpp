// SPDX-License-Identifier: BSD-3-Clause
// Pure-CPU contract for patching AppleIntelTGLGraphicsMTLDriver's hardcoded
// "TGL" / "Unknown" and "Uxxx" CFConstantString device-name fields in memory
// via Lilu UserPatcher without modifying the signed GPUBundle on disk.
#ifndef KERN_METAL_NAME_HPP
#define KERN_METAL_NAME_HPP

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "kern_xelp_platform.hpp"

namespace MetalNamePatch {

static constexpr const char *DriverPath =
    "/Library/GPUBundles/AppleIntelTGLGraphicsMTLDriver.bundle/Contents/MacOS/AppleIntelTGLGraphicsMTLDriver";

// Verified identical across all Big Sur..Tahoe XePlus-Graphics Metal payloads.
static constexpr uint64_t CfStringFlags   = 0x7c8ULL;
static constexpr uint64_t OffsetCstrTgl   = 0xa2e34ULL;
static constexpr uint64_t OffsetCstrUnk   = 0xa2e38ULL;
static constexpr uint64_t OffsetCstrUxxx  = 0xa2e1aULL;
static constexpr size_t   MaxFamilyLen    = 3;
static constexpr size_t   MaxProductLen   = 7;
static constexpr size_t   MaxUxxxLen      = 4;

static inline void writeLE64(uint8_t *dst, uint64_t v) {
    for (size_t i = 0; i < 8; ++i)
        dst[i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFU);
}

static inline void makeCfTail(uint8_t out[24], uint64_t cstrOffset, uint64_t length) {
    writeLE64(out + 0, CfStringFlags);
    writeLE64(out + 8, cstrOffset);
    writeLE64(out + 16, length);
}

struct PatchBuffers {
    uint8_t findTglUnk[12] { 'T','G','L',0,'U','n','k','n','o','w','n',0 };
    uint8_t replTglUnk[12] { 'T','G','L',0,'U','n','k','n','o','w','n',0 };

    uint8_t findCfTgl[24] {};
    uint8_t replCfTgl[24] {};

    uint8_t findCfUnk[24] {};
    uint8_t replCfUnk[24] {};

    uint8_t findUxxx[23] {
        'I','r','i','s','(','T','M',')',' ','G','r','a','p','h','i','c','s',0,
        'U','x','x','x',0
    };
    uint8_t replUxxx[23] {
        'I','r','i','s','(','T','M',')',' ','G','r','a','p','h','i','c','s',0,
        'U','x','x','x',0
    };

    uint8_t findCfUxxx[24] {};
    uint8_t replCfUxxx[24] {};

    bool configured {false};

    void resetToIdentity() {
        memcpy(replTglUnk, findTglUnk, sizeof(findTglUnk));
        makeCfTail(findCfTgl, OffsetCstrTgl, 3);
        makeCfTail(replCfTgl, OffsetCstrTgl, 3);
        makeCfTail(findCfUnk, OffsetCstrUnk, 7);
        makeCfTail(replCfUnk, OffsetCstrUnk, 7);
        memcpy(replUxxx, findUxxx, sizeof(findUxxx));
        makeCfTail(findCfUxxx, OffsetCstrUxxx, 4);
        makeCfTail(replCfUxxx, OffsetCstrUxxx, 4);
        configured = false;
    }

    bool configure(const XELP::Profile &profile) {
        resetToIdentity();
        const char *fam = XELP::metalFamily(profile);
        const char *prod = XELP::metalProduct(profile);
        if (!fam || !prod)
            return false;

        const size_t famLen = strlen(fam);
        const size_t prodLen = strlen(prod);
        if (famLen == 0 || famLen > MaxFamilyLen || prodLen == 0 || prodLen > MaxProductLen)
            return false;

        memset(replTglUnk, 0, sizeof(replTglUnk));
        memcpy(replTglUnk, fam, famLen);
        memcpy(replTglUnk + 4, prod, prodLen);
        makeCfTail(replCfTgl, OffsetCstrTgl, famLen);
        makeCfTail(replCfUnk, OffsetCstrUnk, prodLen);

        // 0x9A40 / 0x9A49 take the "Iris(TM) Graphics" + "Uxxx" branch in MTLIGAccelDevice.
        if (prodLen <= MaxUxxxLen) {
            memset(replUxxx + 18, 0, 5);
            memcpy(replUxxx + 18, prod, prodLen);
            makeCfTail(replCfUxxx, OffsetCstrUxxx, prodLen);
        }

        configured = true;
        return true;
    }
};

} // namespace MetalNamePatch

namespace XeMetalName {
void init();
bool configure(const XELP::Profile &profile);
uint32_t registrationError();
}

#endif // KERN_METAL_NAME_HPP
