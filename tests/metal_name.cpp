#include "kern_metal_name.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace XELP;
using namespace MetalNamePatch;

static uint64_t readLE64(const uint8_t *p) {
    uint64_t v = 0;
    for (size_t i = 0; i < 8; ++i)
        v |= uint64_t(p[i]) << (i * 8);
    return v;
}

int main() {
    PatchBuffers buf;
    buf.resetToIdentity();
    assert(!buf.configured);
    assert(memcmp(buf.findTglUnk, buf.replTglUnk, sizeof(buf.findTglUnk)) == 0);
    assert(readLE64(buf.findCfTgl + 16) == 3);
    assert(readLE64(buf.findCfUnk + 16) == 7);
    assert(readLE64(buf.findCfUxxx + 16) == 4);

    // Every catalogued device must configure valid bounded Metal patches.
    for (const auto &entry : DeviceTable) {
        const uint32_t pci = (uint32_t(entry.device) << 16) | 0x8086U;
        const auto p = identify(pci, 1);
        assert(buf.configure(p));
        assert(buf.configured);
        assert(strcmp(reinterpret_cast<const char *>(buf.replTglUnk), entry.metalFamily) == 0);
        assert(strcmp(reinterpret_cast<const char *>(buf.replTglUnk + 4), entry.metalProduct) == 0);
        assert(readLE64(buf.replCfTgl + 16) == strlen(entry.metalFamily));
        assert(readLE64(buf.replCfUnk + 16) == strlen(entry.metalProduct));
    }

    // Specific spot-check: TGL UHD G4 (0x9A78) -> "Intel(R) UHD G4"
    assert(buf.configure(identify(0x9A788086, 1)));
    assert(strcmp(reinterpret_cast<const char *>(buf.replTglUnk), "UHD") == 0);
    assert(strcmp(reinterpret_cast<const char *>(buf.replTglUnk + 4), "G4") == 0);
    assert(readLE64(buf.replCfTgl + 16) == 3);
    assert(readLE64(buf.replCfUnk + 16) == 2);

    // Specific spot-check: TGL Iris Xe G7 (0x9A49) -> "Uxxx" patched to "G7"
    assert(buf.configure(identify(0x9A498086, 1)));
    assert(strcmp(reinterpret_cast<const char *>(buf.replUxxx + 18), "G7") == 0);
    assert(readLE64(buf.replCfUxxx + 16) == 2);

    // Unknown device leaves buffers at identity no-op.
    assert(!buf.configure(identify(0x12348086, 0)));
    assert(!buf.configured);
    assert(memcmp(buf.findTglUnk, buf.replTglUnk, sizeof(buf.findTglUnk)) == 0);

    puts("PASS metal_name: DeviceTable bounds, UHD G4, Iris Xe G7, and unknown fallback");
    return 0;
}
