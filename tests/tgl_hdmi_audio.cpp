#include "kern_tgl_hdmi_audio_model.hpp"
#include <cassert>
#include <cstdint>
#include <cstring>

using namespace TGLHDMIAudioModel;

int main() {
	// 1. Intel display codec vendor vs analog Realtek ALC236.
	assert(isIntelCodecVendor(0x80862812U));
	assert(isIntelCodecVendor(0x8086281CU));
	assert(!isIntelCodecVendor(0x10EC0236U));
	assert(!isIntelCodecVendor(0U));

	// 2. PG3 power-well check (bits 5:4 must both be 1; 0xffffffff rejected).
	assert(pg3Powered(0x0000003FU));
	assert(pg3Powered(0x00000030U));
	assert(!pg3Powered(0x00000003U));
	assert(!pg3Powered(0x00000020U));
	assert(!pg3Powered(0x00000010U));
	assert(!pg3Powered(0xFFFFFFFFU));

	// 3. AUD_FREQ_CNTRL repair (broken TGL BIOS 0x9010 -> 0x8010; others preserved).
	assert(repairAudFreqCntrl(0x9010U) == 0x8010U);
	assert(repairAudFreqCntrl(0x8010U) == 0x8010U);
	assert(repairAudFreqCntrl(0x0010U) == 0x0010U);

	// 4. TRANS_DDI_FUNC_CTL -> TGL codec pin mapping + HDMI/DP mode detection.
	assert(pinForTransDdi(0x00000000U) == 0U);                 // disabled
	assert(pinForTransDdi(0x80000000U) == 0U);                 // port select 0 invalid
	assert(pinForTransDdi(0x88000000U) == 0x04U);              // DDI A (sel=1)
	assert(pinForTransDdi(0x90000000U) == 0x06U);              // DDI B (sel=2, Combo HDMI)
	assert(pinForTransDdi(0x98000000U) == 0x08U);              // DDI C (sel=3, Combo HDMI)
	assert(pinForTransDdi(0xA0000000U) == 0x0AU);              // TC1 (sel=4)
	assert(pinForTransDdi(0xB8000000U) == 0x0DU);              // TC4 (sel=7)
	assert(pinForTransDdi(0xC8000000U) == 0x0FU);              // TC6 (sel=9)
	assert(pinForTransDdi(0xD0000000U) == 0U);                 // sel=10 out of range

	assert(isHdmiTransMode(0x90000000U));                      // mode 0 = HDMI
	assert(!isHdmiTransMode(0x92000000U));                     // mode 2 = DP SST
	assert(!isHdmiTransMode(0x93000000U));                     // mode 3 = DP MST

	// 5. CEA-861 EDID audio flag detection + ELD v2 builder (HDMI and DP).
	uint8_t edid[256] {};
	// Manufacturer / product bytes
	edid[8] = 0x1EU; edid[9] = 0x6DU; edid[10] = 0x01U; edid[11] = 0x02U;
	// Monitor name descriptor (0xFC) at byte 54: "HP HDMI   \n"
	edid[54 + 3] = 0xFCU;
	std::memcpy(edid + 54 + 5, "HP HDMI   \n", 11);
	// CEA-861 v3 block at offset 128
	uint8_t *cea = edid + 128;
	cea[0] = 0x02U;
	cea[1] = 0x03U;
	cea[3] = 0x40U; // Basic audio bit
	// Data block 1: Audio Data Block (tag 1, len 3): LPCM 2ch 48kHz 16/24-bit
	cea[4] = (1U << 5) | 3U;
	cea[5] = 0x09U; cea[6] = 0x07U; cea[7] = 0x07U;
	// Data block 2: Speaker Allocation (tag 4, len 3): FL/FR (0x01)
	cea[8] = (4U << 5) | 3U;
	cea[9] = 0x01U; cea[10] = 0x00U; cea[11] = 0x00U;
	// Data block 3: HDMI VSDB (tag 3, len 5): IEEE 00-0C-03
	cea[12] = (3U << 5) | 5U;
	cea[13] = 0x03U; cea[14] = 0x0CU; cea[15] = 0x00U; cea[16] = 0x10U; cea[17] = 0x00U;
	cea[2] = 18U; // DTD start offset

	assert(parseCeaAudioFlags(cea, 128U) == 3U);

	uint8_t eld[84] {};
	uint32_t sads = 0;
	const uint32_t hdmiLen = buildEld(edid, sizeof(edid), true, eld, sizeof(eld), sads);
	assert(sads == 1U);
	assert(hdmiLen == 32U); // 20 + 7 ("HP HDMI") + 3 (1 SAD) = 30 -> aligned to 32
	assert(eld[0] == (2U << 3)); // ELD v2
	assert(eld[2] == 7U);        // (30 - 4 + 3) / 4 = 7 dwords
	assert(eld[4] == ((3U << 5) | 7U)); // CEA rev 3, MNL = 7
	assert(eld[5] == ((1U << 4) | (0U << 2))); // 1 SAD, connType = HDMI (0)
	assert(eld[7] == 0x01U);     // Speaker allocation FL/FR
	assert(eld[16] == 0x1EU && eld[19] == 0x02U);
	assert(std::memcmp(eld + 20, "HP HDMI", 7) == 0);
	assert(eld[27] == 0x09U && eld[28] == 0x07U && eld[29] == 0x07U);

	const uint32_t dpLen = buildEld(edid, sizeof(edid), false, eld, sizeof(eld), sads);
	assert(dpLen == 32U && sads == 1U);
	assert(eld[5] == ((1U << 4) | (1U << 2))); // 1 SAD, connType = DisplayPort (1)

	// 6. Audio InfoFrame: HDMI CEA-861 checksum + DP SDP layout.
	uint8_t info[14] {};
	uint32_t infoLen = 0;
	buildAudioInfoFrame(true, 2U, info, infoLen);
	assert(infoLen == 14U);
	assert(info[0] == 0x84U && info[1] == 0x01U && info[2] == 0x0AU && info[4] == 1U);
	uint32_t sum = 0;
	for (uint32_t i = 0; i < 14U; ++i) sum += info[i];
	assert((sum & 0xFFU) == 0U); // Valid CEA-861 checksum

	buildAudioInfoFrame(false, 2U, info, infoLen);
	assert(infoLen == 11U);
	assert(info[0] == 0x84U && info[1] == 0x1BU && info[2] == 0x44U && info[3] == 1U);

	// 7. Basic-audio CEA fallback SAD when no explicit Short Audio Descriptors exist.
	uint8_t basicAudioEdid[256] {};
	basicAudioEdid[128] = 0x02U;
	basicAudioEdid[130] = 4U;     // DTD offset = 4 (no CEA data blocks)
	basicAudioEdid[131] = 0x40U;  // Basic Audio supported
	sads = 0;
	const uint32_t basicLen = buildEld(basicAudioEdid, sizeof(basicAudioEdid), true, eld, sizeof(eld), sads);
	assert(basicLen == 24U && sads == 1U);
	assert(eld[20] == 0x09U && eld[21] == 0x07U && eld[22] == 0x07U);

	// Non-audio CEA without Basic Audio bit or SADs still returns 0.
	basicAudioEdid[131] = 0x00U;
	assert(buildEld(basicAudioEdid, sizeof(basicAudioEdid), true, eld, sizeof(eld), sads) == 0U);

	// 8. Intel vs foreign (e.g. ALC236) HDAConfigDefault CodecID filter.
	assert(shouldStripCodecConfigId(0x10EC0236U, 0x80862812U));
	assert(!shouldStripCodecConfigId(0x80862812U, 0x80862812U));
	assert(!shouldStripCodecConfigId(0U, 0x80862812U));

	// Issue #296: TCSEL (PCI cfg 0x44 bits 2:0) set to 7 preserving upper 5 bits.
	assert(patchTcsel(0x00U) == 0x07U);
	assert(patchTcsel(0xA0U) == 0xA7U);
	assert(patchTcsel(0xA5U) == 0xA7U);
	assert(patchTcsel(0xF7U) == 0xF7U);
	return 0;
}
