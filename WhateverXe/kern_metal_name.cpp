// SPDX-License-Identifier: BSD-3-Clause
#include "kern_metal_name.hpp"
#include <Headers/kern_api.hpp>
#include <Headers/kern_user.hpp>

namespace XeMetalName {

static MetalNamePatch::PatchBuffers buffers {};
static UserPatcher::ProcInfo procAny {
    nullptr, 0, 1, UserPatcher::ProcInfo::MatchAny
};
static UserPatcher::BinaryModPatch patches[5] {};
static UserPatcher::BinaryModInfo mod {
    MetalNamePatch::DriverPath,
    patches,
    arrsize(patches),
    0, 0, 0, 0
};
static LiluAPI::Error regError {LiluAPI::Error::NoError};

void init() {
    buffers.resetToIdentity();
    patches[0] = { CPU_TYPE_X86_64, 0, buffers.findTglUnk, buffers.replTglUnk,
        sizeof(buffers.findTglUnk), 0, 1, UserPatcher::SegmentTextCstring, 1 };
    patches[1] = { CPU_TYPE_X86_64, 0, buffers.findCfTgl, buffers.replCfTgl,
        sizeof(buffers.findCfTgl), 0, 1, UserPatcher::SegmentDataCfstring, 1 };
    patches[2] = { CPU_TYPE_X86_64, 0, buffers.findCfUnk, buffers.replCfUnk,
        sizeof(buffers.findCfUnk), 0, 1, UserPatcher::SegmentDataCfstring, 1 };
    patches[3] = { CPU_TYPE_X86_64, 0, buffers.findUxxx, buffers.replUxxx,
        sizeof(buffers.findUxxx), 0, 1, UserPatcher::SegmentTextCstring, 1 };
    patches[4] = { CPU_TYPE_X86_64, 0, buffers.findCfUxxx, buffers.replCfUxxx,
        sizeof(buffers.findCfUxxx), 0, 1, UserPatcher::SegmentDataCfstring, 1 };
    regError = lilu.onProcLoad(&procAny, 1, nullptr, nullptr, &mod, 1);
}

bool configure(const XELP::Profile &profile) {
    return buffers.configure(profile);
}

uint32_t registrationError() {
    return static_cast<uint32_t>(regError);
}

} // namespace XeMetalName
