// Clean-room Tiger Lake (Gen12) Display Audio hardware and protocol helpers.
// BSD-3-Clause. No IOKit or Lilu dependencies so host unit tests run directly.
#ifndef KERN_TGL_HDMI_AUDIO_MODEL_HPP
#define KERN_TGL_HDMI_AUDIO_MODEL_HPP

#include <stdint.h>
#include <string.h>

namespace TGLHDMIAudioModel {

// Gen12 Display Audio MMIO offsets (Intel TGL PRM).
constexpr uint32_t kRegPwrWellCtl2     = 0x45404U;
constexpr uint32_t kRegAudioPinBufCtl  = 0x48414U;
constexpr uint32_t kRegTransDdiBase    = 0x60400U;
constexpr uint32_t kRegTransDdiStride  = 0x1000U;
constexpr uint32_t kRegAudEdidBase     = 0x65050U;
constexpr uint32_t kRegAudDipEldBase   = 0x650B4U;
constexpr uint32_t kRegAudPipeStride   = 0x100U;
constexpr uint32_t kRegAudPinEldCpVld  = 0x650C0U;
constexpr uint32_t kRegAudFreqCntrl    = 0x65900U;
constexpr uint32_t kRegAudChickenBit   = 0x65F10U;

// HDEF PCI config register 0x44 (TCSEL) bits 2:0 = Traffic Class Select (7 = TC7,
// matching AppleGFXHDA; fixes codec 2 garbage ID enumeration on TGL, issue #296).
constexpr uint8_t  kPciRegTcsel        = 0x44U;
constexpr uint8_t  kTcselMask          = 0x07U;

constexpr uint8_t patchTcsel(uint8_t current) {
	return static_cast<uint8_t>((current & ~kTcselMask) | kTcselMask);
}

// HDEF PCI config register 0x48 (CGCTL) bit 6 = MISCBDCGE.
constexpr uint8_t  kPciRegCgctl        = 0x48U;
constexpr uint32_t kCgctlMiscBdcge     = 1U << 6;

// Tiger Lake AUD_FREQ_CNTRL (0x65900):
// 0x8010 = 8T (bit 15) | PULLCLKS=0 (bits 14:11) | BCLK_96M (bit 4)
// 0x9010 = broken BIOS value with PULLCLKS=2 (bit 12 set).
constexpr uint32_t kAudFreqGen12Good   = 0x8010U;
constexpr uint32_t kAudFreqTglBroken   = 0x9010U;

// Tiger Lake display codec (0x80862812) digital pins and converters.
// DDI A=0x04, B=0x06, C=0x08, TC1..TC6=0x0A..0x0F.
constexpr uint8_t kTglPortPins[9] {
	0x04U, 0x06U, 0x08U, 0x0AU, 0x0BU, 0x0CU, 0x0DU, 0x0EU, 0x0FU
};
constexpr uint8_t kTglConverters[4] { 0x03U, 0x05U, 0x07U, 0x09U };

constexpr bool isIntelCodecVendor(uint32_t vendorId) {
	return (vendorId >> 16) == 0x8086U;
}

// PG3 request (bit 5) and PG3 state (bit 4) in PWR_WELL_CTL2 (0x45404).
constexpr bool pg3Powered(uint32_t pwrWellCtl2) {
	return pwrWellCtl2 != 0xffffffffU && ((pwrWellCtl2 & 0x30U) == 0x30U);
}

// Repair known-broken Tiger Lake BIOS AUD_FREQ_CNTRL (0x9010 -> 0x8010).
constexpr uint32_t repairAudFreqCntrl(uint32_t raw) {
	return raw == kAudFreqTglBroken ? kAudFreqGen12Good : raw;
}

// Map Gen12 TRANS_DDI_FUNC_CTL (0x60400 + 0x1000*pipe) to TGL codec pin NID.
// Bit 31 = function enable; bits [30:27] = port select (1..9 -> DDI A..TC6).
constexpr uint8_t pinForTransDdi(uint32_t transDdiFuncCtl) {
	if ((transDdiFuncCtl & 0x80000000U) == 0) return 0;
	const uint32_t sel = (transDdiFuncCtl >> 27) & 0xFU;
	if (sel == 0 || sel > 9U) return 0;
	return kTglPortPins[sel - 1U];
}

// Gen12 TRANS_DDI_FUNC_CTL bits [26:24]: 0 = HDMI, 1 = DVI, 2 = DP SST, 3 = DP MST.
constexpr bool isHdmiTransMode(uint32_t transDdiFuncCtl) {
	return ((transDdiFuncCtl >> 24) & 0x7U) == 0U;
}

// Inspect a 128-byte CEA-861 EDID extension block.
// Returns bit 0 = CEA basic audio supported, bit 1 = HDMI VSDB (00-0C-03) present.
inline uint32_t parseCeaAudioFlags(const uint8_t *ext, uint32_t length) {
	if (!ext || length < 128U || ext[0] != 0x02U || ext[1] < 3U) return 0;
	uint32_t flags = (ext[3] & 0x40U) ? 1U : 0U;
	const uint32_t dtd = ext[2] <= 127U ? ext[2] : 127U;
	for (uint32_t i = 4U; i < dtd && i < 127U;) {
		const uint32_t tag = ext[i] >> 5;
		const uint32_t len = ext[i] & 0x1FU;
		if (i + 1U + len > 127U) break;
		if (tag == 3U && len >= 3U &&
		    ext[i + 1U] == 0x03U && ext[i + 2U] == 0x0CU && ext[i + 3U] == 0x00U) {
			flags |= 2U;
		}
		i += 1U + len;
	}
	return flags;
}

// Build a standards-compliant HDA ELD v2 payload from a 256-byte EDID (base + CEA).
// Returns 4-byte aligned length in bytes (0 if no CEA Short Audio Descriptors found).
inline uint32_t buildEld(const uint8_t *edid, uint32_t edidLen, bool hdmiMode,
                         uint8_t *out, uint32_t cap, uint32_t &sadCount) {
	sadCount = 0;
	if (!edid || !out || edidLen < 256U || cap < 84U) return 0;
	const uint8_t *cea = edid + 128U;
	if (cea[0] != 0x02U) return 0;
	memset(out, 0, cap);

	// Extract optional monitor name (EDID descriptor tag 0xFC, up to 13 ASCII chars).
	uint8_t name[16] {};
	uint32_t mnl = 0;
	for (uint32_t d = 0; d < 4U; ++d) {
		const uint8_t *desc = edid + 54U + d * 18U;
		if (desc[0] == 0 && desc[1] == 0 && desc[3] == 0xFCU) {
			for (uint32_t i = 0; i < 13U && mnl < 16U; ++i) {
				const uint8_t ch = desc[5U + i];
				if (ch == '\n' || ch == 0) break;
				name[mnl++] = ch;
			}
			while (mnl > 0 && name[mnl - 1U] == ' ') --mnl;
			break;
		}
	}

	// Collect CEA Short Audio Descriptors (tag 1) and Speaker Allocation (tag 4).
	uint8_t sads[30] {};
	uint8_t speakerAlloc = 0;
	const uint32_t dtd = cea[2] <= 127U ? cea[2] : 127U;
	for (uint32_t i = 4U; dtd > 4U && i < dtd && i < 127U;) {
		const uint32_t tag = cea[i] >> 5;
		const uint32_t len = cea[i] & 0x1FU;
		if (i + 1U + len > 127U) break;
		if (tag == 1U) {
			for (uint32_t k = 0; k + 2U < len && sadCount < 10U; k += 3U) {
				memcpy(sads + sadCount * 3U, cea + i + 1U + k, 3U);
				++sadCount;
			}
		} else if (tag == 4U && len >= 1U) {
			speakerAlloc = cea[i + 1U];
		}
		i += 1U + len;
	}
	if (sadCount == 0 && (cea[3] & 0x40U) != 0U) {
		// Sink advertises CEA Basic Audio without explicit Short Audio Descriptors:
		// synthesize a standard 2ch LPCM 32/44.1/48 kHz (16/20/24-bit) SAD so ELD stays valid.
		sads[0] = 0x09U;
		sads[1] = 0x07U;
		sads[2] = 0x07U;
		if (speakerAlloc == 0U) speakerAlloc = 0x01U;
		sadCount = 1U;
	}
	if (sadCount == 0) return 0;

	const uint32_t maxSads = (cap > 20U + mnl) ? ((cap - 20U - mnl) / 3U) : 0U;
	if (sadCount > maxSads) sadCount = maxSads;
	if (sadCount == 0 && (cea[3] & 0x40U) != 0U) {
		// Sink advertises CEA Basic Audio without explicit Short Audio Descriptors:
		// synthesize a standard 2ch LPCM 32/44.1/48 kHz (16/20/24-bit) SAD so ELD stays valid.
		sads[0] = 0x09U;
		sads[1] = 0x07U;
		sads[2] = 0x07U;
		if (speakerAlloc == 0U) speakerAlloc = 0x01U;
		sadCount = 1U;
	}
	if (sadCount == 0) return 0;

	// HDA ELD v2 header (Intel HDA spec 7.3.3.36).
	out[0] = static_cast<uint8_t>(2U << 3); // ELD_Ver = 2
	out[4] = static_cast<uint8_t>((static_cast<uint32_t>(cea[1] & 0x7U) << 5) | (mnl & 0x1FU));
	const uint32_t connType = hdmiMode ? 0U : 1U; // 0 = HDMI, 1 = DisplayPort
	out[5] = static_cast<uint8_t>((sadCount << 4) | (connType << 2));
	out[7] = speakerAlloc;
	out[16] = edid[8];
	out[17] = edid[9];
	out[18] = edid[10];
	out[19] = edid[11];
	if (mnl > 0) memcpy(out + 20U, name, mnl);
	const uint32_t rawLen = 20U + mnl + sadCount * 3U;
	memcpy(out + 20U + mnl, sads, sadCount * 3U);
	out[2] = static_cast<uint8_t>((rawLen - 4U + 3U) / 4U); // Baseline_ELD_Len in dwords
	return (rawLen + 3U) & ~3U;
}

inline bool shouldStripCodecConfigId(uint32_t entryCodecId, uint32_t deviceVendorId) {
	return entryCodecId != 0U && deviceVendorId != 0U && entryCodecId != deviceVendorId;
}

// Build CEA-861 Audio InfoFrame for HDMI (14 bytes with checksum) or
// DisplayPort Audio InfoFrame SDP (11 bytes).
inline void buildAudioInfoFrame(bool hdmiMode, uint8_t channels, uint8_t out[14], uint32_t &outLen) {
	memset(out, 0, 14U);
	const uint8_t cc = (channels > 0 && channels <= 8U) ? static_cast<uint8_t>(channels - 1U) : 1U;
	if (hdmiMode) {
		out[0] = 0x84U; // InfoFrame type = Audio
		out[1] = 0x01U; // Version 1
		out[2] = 0x0AU; // Length = 10 payload bytes
		out[4] = cc;    // CT=0 (refer to stream header), CC=channels-1
		uint32_t sum = 0;
		for (uint32_t i = 0; i < 14U; ++i) sum += out[i];
		out[3] = static_cast<uint8_t>((0x100U - (sum & 0xFFU)) & 0xFFU);
		outLen = 14U;
	} else {
		out[0] = 0x84U; // DP SDP Audio InfoFrame type
		out[1] = 0x1BU; // DP SDP payload length field
		out[2] = 0x44U; // SDP version (0x11 << 2)
		out[3] = cc;    // CC = channels-1
		outLen = 11U;
	}
}

} // namespace TGLHDMIAudioModel

#endif // KERN_TGL_HDMI_AUDIO_MODEL_HPP
