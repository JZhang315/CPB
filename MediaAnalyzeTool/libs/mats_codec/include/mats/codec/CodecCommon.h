#pragma once
// Types and helpers shared by all mats_codec parsers (colour description names, HRD, encoder
// signature parsing, CEA-708 detection, small Json helpers).
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "mats/core/Json.h"

namespace mats {
namespace codec {

// Ordered human readable name/value list (used for "encoder parameters" views).
using NameValueList = std::vector<std::pair<std::string, std::string>>;

struct Rational {
  uint32_t num = 0;
  uint32_t den = 0;
  bool valid() const { return num != 0 && den != 0; }
  double toDouble() const { return den ? double(num) / double(den) : 0.0; }
  std::string toString() const;  // "16:9"
};

// Reduces a fraction (0:0 stays 0:0).
Rational reduceRational(uint64_t num, uint64_t den);

// ISO/IEC 23001-8 / H.273 code point names. Return "Unspecified"/"Reserved" for unknown values.
const char* colourPrimariesName(int code);           // 1 -> "BT.709", 9 -> "BT.2020", ...
const char* transferCharacteristicsName(int code);   // 1 -> "BT.709", 16 -> "SMPTE ST 2084 (PQ)", 18 -> "ARIB STD-B67 (HLG)"...
const char* matrixCoefficientsName(int code);        // 1 -> "BT.709", 9 -> "BT.2020 NCL", ...
const char* videoFormatName(int code);               // 0 Component, 1 PAL, 2 NTSC, 3 SECAM, 4 MAC, 5 Unspecified
const char* chromaFormatName(int chromaFormatIdc);   // 0 "4:0:0", 1 "4:2:0", 2 "4:2:2", 3 "4:4:4"
const char* chromaSampleLocName(int type);           // H.264/HEVC chroma_sample_loc_type 0..5
// H.264/HEVC aspect_ratio_idc table (Table E-1). Returns false for 0 (unspecified) and reserved values;
// 255 (Extended_SAR) must be handled by the caller.
bool aspectRatioIdcToSar(int idc, Rational* sar);
const char* aspectRatioIdcName(int idc);

// Video signal type / colour description (VUI video_signal_type, AV1 color_config, MPEG-2 sequence_display_extension).
struct ColourDescription {
  bool present = false;      // colour_description_present_flag
  int primaries = 2;         // 2 = unspecified
  int transfer = 2;
  int matrix = 2;
  bool fullRange = false;    // video_full_range_flag / color_range
  bool fullRangeKnown = false;
  Json toJson() const;
  std::string summary() const;  // "BT.709 / BT.709 / BT.709, limited range"
};

// Generic HRD description (H.264 E.1.2 hrd_parameters(), HEVC E.2.2 sub_layer_hrd_parameters()).
struct HrdCpb {
  uint32_t bitRateValueMinus1 = 0;
  uint32_t cpbSizeValueMinus1 = 0;
  uint32_t cpbSizeDuValueMinus1 = 0;   // HEVC sub-pic only
  uint32_t bitRateDuValueMinus1 = 0;   // HEVC sub-pic only
  bool cbrFlag = false;
};
struct HrdParameters {
  bool present = false;
  int cpbCnt = 0;                          // cpb_cnt_minus1 + 1
  int bitRateScale = 0;
  int cpbSizeScale = 0;
  int cpbSizeDuScale = 0;                  // HEVC
  int initialCpbRemovalDelayLengthMinus1 = 23;
  int auCpbRemovalDelayLengthMinus1 = 23;  // cpb_removal_delay_length_minus1
  int dpbOutputDelayLengthMinus1 = 23;
  int timeOffsetLength = 24;               // H.264 only
  std::vector<HrdCpb> cpb;
  // derived (first CPB): bits per second / bits
  uint64_t bitRateBps(size_t cpbIndex = 0) const;
  uint64_t cpbSizeBits(size_t cpbIndex = 0) const;
  bool isCbr(size_t cpbIndex = 0) const;
  Json toJson() const;
};

// Mastering display colour volume SEI (H.264 D.2.29 / HEVC D.2.28 / AV1 metadata HDR_MDCV).
struct MasteringDisplayColourVolume {
  bool present = false;
  uint16_t primariesX[3] = {0, 0, 0};  // in 0.00002 units (AV1: 0.5^16 units; converted by parser)
  uint16_t primariesY[3] = {0, 0, 0};
  uint16_t whitePointX = 0;
  uint16_t whitePointY = 0;
  uint32_t maxLuminance = 0;           // 0.0001 cd/m2 units
  uint32_t minLuminance = 0;           // 0.0001 cd/m2 units
  double maxLuminanceCdm2() const { return maxLuminance / 10000.0; }
  double minLuminanceCdm2() const { return minLuminance / 10000.0; }
  Json toJson() const;
  std::string summary() const;  // "G(0.265,0.690) B(0.150,0.060) R(0.680,0.320) WP(0.3127,0.3290) L(1000,0.005)"
};
struct ContentLightLevel {
  bool present = false;
  uint16_t maxContentLightLevel = 0;      // cd/m2
  uint16_t maxPicAverageLightLevel = 0;   // cd/m2
  Json toJson() const;
};

// Encoder signature parsed from user_data_unregistered SEI (x264 / x265 / others) or AV1 metadata text.
struct EncoderInfo {
  bool present = false;
  std::string name;        // "x264", "x265", "SVT-AV1", "Lavc", ... ("" when unknown)
  std::string version;     // "core 164 r3108 31e19f9", "3.5+1-f0c1022b6"
  std::string text;        // full text as found (printable chars only)
  NameValueList options;   // parsed "key=value" or bare flags ("wpp" -> ("wpp","1"), "no-sao" -> ("sao","0"))
  std::string option(const std::string& key, const std::string& def = "") const;
  bool hasOption(const std::string& key) const;
  Json toJson() const;
};
// Parses the text of an x264/x265 style info SEI: "<name> (...) - core/... - options: a=b c=d".
// Works for any printable text; name/version/options stay empty when the pattern is not recognised.
EncoderInfo parseEncoderInfoText(const std::string& text);
// Converts bytes to printable text (non printable -> '.'), stopping at the first NUL.
std::string printableText(const uint8_t* data, size_t size, size_t maxLen = 4096);

// ITU-T T.35 user data (user_data_registered_itu_t_t35 SEI, AV1 ITUT_T35 metadata, MPEG-2 user_data).
struct T35UserData {
  bool present = false;
  int countryCode = -1;             // itu_t_t35_country_code (+ extension byte when 0xFF)
  int countryCodeExtension = -1;
  int providerCode = -1;            // itu_t_t35_provider_code (16 bit) when available
  uint32_t providerOrientedCode = 0;  // provider_oriented_code (32 bit) when country 0xB5 (US)
  std::string kind;                 // "ATSC A/53 CEA-708", "ATSC A/53 bar data", "SMPTE ST 2094-10 (Dolby Vision)", "SMPTE ST 2094-40 (HDR10+)", "unknown"
  bool hasCcData = false;           // ATSC A/53 Part 4 cc_data() with cc_count > 0
  int ccCount = 0;                  // number of cc_data pairs (cc_count)
  int cc608Count = 0;               // pairs with cc_type 0/1 (CEA-608 compatibility bytes)
  int cc708Count = 0;               // pairs with cc_type 2/3 (CEA-708 DTVCC)
  bool hdr10Plus = false;           // ST 2094-40 detected (0xB5 / provider 0x003C / oriented 0x0001 app id 4)
  bool dolbyVisionRpu = false;      // ST 2094-10 detected (0xB5 / provider 0x003B)
  Json toJson() const;
};
// Parses the payload of a T.35 message (starting with itu_t_t35_country_code).
T35UserData parseT35UserData(const uint8_t* data, size_t size);
// Parses ATSC A/53 user_data starting at user_identifier ("GA94") - used for MPEG-2 user_data() and T.35.
// Returns true when "GA94" / user_data_type_code 0x03 cc_data is present.
bool parseAtscA53CcData(const uint8_t* data, size_t size, T35UserData* out);

// H.264/HEVC level_idc -> "3.1" style string (general purpose; HEVC uses general_level_idc / 30).
std::string avcLevelString(int levelIdc, bool constraintSet3 = false);
std::string hevcLevelString(int generalLevelIdc);

// Helpers for Json trees.
inline Json jsonBool(bool b) { return Json(b); }
void jsonSet(Json& obj, const char* key, int64_t value);
void jsonSet(Json& obj, const char* key, double value);
void jsonSet(Json& obj, const char* key, bool value);
void jsonSet(Json& obj, const char* key, const std::string& value);
void jsonSet(Json& obj, const char* key, const char* value);
// Formats a number of seconds (frame period) as fps with up to 3 decimals ("25", "29.97", "23.976").
std::string fpsString(double fps);
// Appends a name/value pair.
inline void addParam(NameValueList& list, const std::string& name, const std::string& value) {
  list.emplace_back(name, value);
}

}  // namespace codec
}  // namespace mats
