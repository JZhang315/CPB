#include "mats/codec/CodecCommon.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

std::string Rational::toString() const { return strf("%u:%u", num, den); }

Rational reduceRational(uint64_t num, uint64_t den) {
  Rational r;
  if (num == 0 || den == 0) return r;
  uint64_t a = num, b = den;
  while (b) { uint64_t t = a % b; a = b; b = t; }
  num /= a; den /= a;
  while (num > 0xFFFFFFFFull || den > 0xFFFFFFFFull) { num >>= 1; den >>= 1; }
  r.num = uint32_t(num);
  r.den = uint32_t(den);
  return r;
}

const char* colourPrimariesName(int code) {
  switch (code) {
    case 1: return "BT.709";
    case 2: return "Unspecified";
    case 4: return "BT.470 M";
    case 5: return "BT.470 BG";
    case 6: return "SMPTE 170M";
    case 7: return "SMPTE 240M";
    case 8: return "Generic film";
    case 9: return "BT.2020";
    case 10: return "SMPTE ST 428-1 (XYZ)";
    case 11: return "SMPTE RP 431-2 (DCI-P3)";
    case 12: return "SMPTE EG 432-1 (Display P3)";
    case 22: return "EBU Tech 3213-E";
    default: return "Reserved";
  }
}

const char* transferCharacteristicsName(int code) {
  switch (code) {
    case 1: return "BT.709";
    case 2: return "Unspecified";
    case 4: return "Gamma 2.2 (BT.470 M)";
    case 5: return "Gamma 2.8 (BT.470 BG)";
    case 6: return "SMPTE 170M";
    case 7: return "SMPTE 240M";
    case 8: return "Linear";
    case 9: return "Log 100:1";
    case 10: return "Log 316:1";
    case 11: return "IEC 61966-2-4 (xvYCC)";
    case 12: return "BT.1361";
    case 13: return "IEC 61966-2-1 (sRGB)";
    case 14: return "BT.2020 10 bit";
    case 15: return "BT.2020 12 bit";
    case 16: return "SMPTE ST 2084 (PQ)";
    case 17: return "SMPTE ST 428-1";
    case 18: return "ARIB STD-B67 (HLG)";
    default: return "Reserved";
  }
}

const char* matrixCoefficientsName(int code) {
  switch (code) {
    case 0: return "Identity (RGB/GBR)";
    case 1: return "BT.709";
    case 2: return "Unspecified";
    case 4: return "FCC";
    case 5: return "BT.470 BG";
    case 6: return "SMPTE 170M";
    case 7: return "SMPTE 240M";
    case 8: return "YCgCo";
    case 9: return "BT.2020 NCL";
    case 10: return "BT.2020 CL";
    case 11: return "SMPTE ST 2085 (Y'D'zD'x)";
    case 12: return "Chromaticity derived NCL";
    case 13: return "Chromaticity derived CL";
    case 14: return "ICtCp";
    default: return "Reserved";
  }
}

const char* videoFormatName(int code) {
  switch (code) {
    case 0: return "Component";
    case 1: return "PAL";
    case 2: return "NTSC";
    case 3: return "SECAM";
    case 4: return "MAC";
    case 5: return "Unspecified";
    default: return "Reserved";
  }
}

const char* chromaFormatName(int idc) {
  switch (idc) {
    case 0: return "4:0:0";
    case 1: return "4:2:0";
    case 2: return "4:2:2";
    case 3: return "4:4:4";
    default: return "unknown";
  }
}

const char* chromaSampleLocName(int type) {
  switch (type) {
    case 0: return "Left (MPEG-2 style)";
    case 1: return "Center (MPEG-1 style)";
    case 2: return "Top-left";
    case 3: return "Top";
    case 4: return "Bottom-left";
    case 5: return "Bottom";
    default: return "Unknown";
  }
}

bool aspectRatioIdcToSar(int idc, Rational* sar) {
  static const uint16_t kTable[17][2] = {{0, 0},   {1, 1},   {12, 11}, {10, 11}, {16, 11},  {40, 33},
                                          {24, 11}, {20, 11}, {32, 11}, {80, 33}, {18, 11},  {15, 11},
                                          {64, 33}, {160, 99}, {4, 3},  {3, 2},   {2, 1}};
  if (idc <= 0 || idc > 16) return false;
  if (sar) { sar->num = kTable[idc][0]; sar->den = kTable[idc][1]; }
  return true;
}

const char* aspectRatioIdcName(int idc) {
  switch (idc) {
    case 0: return "Unspecified";
    case 255: return "Extended_SAR";
    default: {
      static thread_local char buf[32];
      Rational r;
      if (aspectRatioIdcToSar(idc, &r)) {
        std::snprintf(buf, sizeof(buf), "%u:%u", r.num, r.den);
        return buf;
      }
      return "Reserved";
    }
  }
}

Json ColourDescription::toJson() const {
  Json j = Json::object();
  j.set("colour_description_present", present);
  j.set("colour_primaries", Json(strf("%d (%s)", primaries, colourPrimariesName(primaries))));
  j.set("transfer_characteristics", Json(strf("%d (%s)", transfer, transferCharacteristicsName(transfer))));
  j.set("matrix_coefficients", Json(strf("%d (%s)", matrix, matrixCoefficientsName(matrix))));
  if (fullRangeKnown) j.set("full_range", fullRange);
  return j;
}

std::string ColourDescription::summary() const {
  std::string s = strf("%s / %s / %s", colourPrimariesName(primaries), transferCharacteristicsName(transfer),
                       matrixCoefficientsName(matrix));
  if (fullRangeKnown) s += fullRange ? ", full range" : ", limited range";
  return s;
}

uint64_t HrdParameters::bitRateBps(size_t i) const {
  if (i >= cpb.size()) return 0;
  return (uint64_t(cpb[i].bitRateValueMinus1) + 1) << (6 + bitRateScale);
}
uint64_t HrdParameters::cpbSizeBits(size_t i) const {
  if (i >= cpb.size()) return 0;
  return (uint64_t(cpb[i].cpbSizeValueMinus1) + 1) << (4 + cpbSizeScale);
}
bool HrdParameters::isCbr(size_t i) const { return i < cpb.size() && cpb[i].cbrFlag; }

Json HrdParameters::toJson() const {
  Json j = Json::object();
  j.set("cpb_cnt", cpbCnt);
  j.set("bit_rate_scale", bitRateScale);
  j.set("cpb_size_scale", cpbSizeScale);
  Json arr = Json::array();
  for (size_t i = 0; i < cpb.size(); ++i) {
    Json c = Json::object();
    c.set("bit_rate_value_minus1", Json(double(cpb[i].bitRateValueMinus1)));
    c.set("cpb_size_value_minus1", Json(double(cpb[i].cpbSizeValueMinus1)));
    c.set("cbr_flag", cpb[i].cbrFlag);
    c.set("bit_rate_kbps", Json(double(bitRateBps(i)) / 1000.0));
    c.set("cpb_size_kbit", Json(double(cpbSizeBits(i)) / 1000.0));
    arr.push_back(c);
  }
  j.set("cpb", arr);
  j.set("initial_cpb_removal_delay_length_minus1", initialCpbRemovalDelayLengthMinus1);
  j.set("cpb_removal_delay_length_minus1", auCpbRemovalDelayLengthMinus1);
  j.set("dpb_output_delay_length_minus1", dpbOutputDelayLengthMinus1);
  j.set("time_offset_length", timeOffsetLength);
  return j;
}

Json MasteringDisplayColourVolume::toJson() const {
  Json j = Json::object();
  static const char* kNames[3] = {"display_primaries_0", "display_primaries_1", "display_primaries_2"};
  for (int i = 0; i < 3; ++i) {
    j.set(kNames[i], Json(strf("x=%.5f y=%.5f", primariesX[i] / 50000.0, primariesY[i] / 50000.0)));
  }
  j.set("white_point", Json(strf("x=%.5f y=%.5f", whitePointX / 50000.0, whitePointY / 50000.0)));
  j.set("max_display_mastering_luminance_cd_m2", maxLuminanceCdm2());
  j.set("min_display_mastering_luminance_cd_m2", minLuminanceCdm2());
  return j;
}

std::string MasteringDisplayColourVolume::summary() const {
  return strf("P0(%.3f,%.3f) P1(%.3f,%.3f) P2(%.3f,%.3f) WP(%.4f,%.4f) L(%.4g,%.4g) cd/m2", primariesX[0] / 50000.0,
              primariesY[0] / 50000.0, primariesX[1] / 50000.0, primariesY[1] / 50000.0, primariesX[2] / 50000.0,
              primariesY[2] / 50000.0, whitePointX / 50000.0, whitePointY / 50000.0, maxLuminanceCdm2(),
              minLuminanceCdm2());
}

Json ContentLightLevel::toJson() const {
  Json j = Json::object();
  j.set("max_content_light_level", int(maxContentLightLevel));
  j.set("max_pic_average_light_level", int(maxPicAverageLightLevel));
  return j;
}

std::string EncoderInfo::option(const std::string& key, const std::string& def) const {
  for (const auto& kv : options)
    if (kv.first == key) return kv.second;
  return def;
}
bool EncoderInfo::hasOption(const std::string& key) const {
  for (const auto& kv : options)
    if (kv.first == key) return true;
  return false;
}

Json EncoderInfo::toJson() const {
  Json j = Json::object();
  j.set("name", name);
  j.set("version", version);
  j.set("text", text);
  Json o = Json::object();
  for (const auto& kv : options) o.set(kv.first, kv.second);
  j.set("options", o);
  return j;
}

std::string printableText(const uint8_t* data, size_t size, size_t maxLen) {
  std::string s;
  for (size_t i = 0; i < size && s.size() < maxLen; ++i) {
    uint8_t c = data[i];
    if (c == 0) break;
    s.push_back((c >= 0x20 && c < 0x7f) ? char(c) : '.');
  }
  return s;
}

EncoderInfo parseEncoderInfoText(const std::string& textIn) {
  EncoderInfo info;
  info.text = textIn;
  if (textIn.empty()) return info;
  info.present = true;
  std::string text = textIn;
  // Known encoder names
  size_t optPos = text.find("options:");
  std::string head = optPos == std::string::npos ? text : text.substr(0, optPos);
  // x264: "x264 - core 164 r3108 31e19f9 - H.264/MPEG-4 AVC codec - ..."
  // x265: "x265 (build 199) - 3.5+1-f0c1022b6:[Linux][GCC 13.2.0][64 bit] 8bit+10bit+12bit - H.265/HEVC codec - ..."
  // SVT-AV1: "SVT-AV1 v1.8.0 ..." ; Lavc: "Lavc60.3.100 libx264"
  struct Known { const char* key; const char* name; };
  static const Known kKnown[] = {{"x264", "x264"}, {"x265", "x265"}, {"SVT-AV1", "SVT-AV1"}, {"libaom", "libaom"},
                                 {"aomenc", "libaom"}, {"rav1e", "rav1e"}, {"Lavc", "Lavc"}, {"kvazaar", "kvazaar"},
                                 {"uvg266", "uvg266"}, {"VVenC", "VVenC"}, {"vvenc", "VVenC"}, {"NVENC", "NVENC"},
                                 {"Elecard", "Elecard"}, {"MainConcept", "MainConcept"}, {"Ateme", "Ateme"}};
  for (const auto& k : kKnown) {
    if (head.find(k.key) != std::string::npos) {
      info.name = k.name;
      break;
    }
  }
  // version: text between first " - " and the next " - " (x264/x265) or after name
  std::vector<std::string> parts = split(head, '-', false);
  if ((info.name == "x264" || info.name == "x265") && head.find(" - ") != std::string::npos) {
    size_t p1 = head.find(" - ");
    size_t p2 = head.find(" - ", p1 + 3);
    std::string v = head.substr(p1 + 3, p2 == std::string::npos ? std::string::npos : p2 - p1 - 3);
    info.version = trim(v);
    if (info.name == "x265") {
      size_t b = head.find("(build");
      size_t e = b == std::string::npos ? std::string::npos : head.find(')', b);
      if (b != std::string::npos && e != std::string::npos) info.version += " " + head.substr(b, e - b + 1);
    }
  } else if (!info.name.empty()) {
    size_t p = head.find(info.name == "Lavc" ? "Lavc" : info.name);
    if (p != std::string::npos) {
      std::string rest = trim(head.substr(p + (info.name == "Lavc" ? 4 : info.name.size())));
      size_t sp = rest.find(' ');
      info.version = sp == std::string::npos ? rest : rest.substr(0, sp);
    }
  }
  if (optPos != std::string::npos) {
    std::string opts = text.substr(optPos + 8);
    // tokens separated by spaces; "key=value" or "flag" / "no-flag"
    size_t i = 0;
    while (i < opts.size()) {
      while (i < opts.size() && opts[i] == ' ') ++i;
      size_t j = i;
      while (j < opts.size() && opts[j] != ' ') ++j;
      if (j > i) {
        std::string tok = opts.substr(i, j - i);
        size_t eq = tok.find('=');
        if (eq != std::string::npos && eq > 0) {
          info.options.emplace_back(tok.substr(0, eq), tok.substr(eq + 1));
        } else if (startsWith(tok, "no-") && tok.size() > 3) {
          info.options.emplace_back(tok.substr(3), "0");
        } else if (!tok.empty()) {
          info.options.emplace_back(tok, "1");
        }
      }
      i = j;
    }
  }
  return info;
}

Json T35UserData::toJson() const {
  Json j = Json::object();
  j.set("itu_t_t35_country_code", countryCode);
  if (countryCodeExtension >= 0) j.set("itu_t_t35_country_code_extension_byte", countryCodeExtension);
  if (providerCode >= 0) j.set("itu_t_t35_provider_code", providerCode);
  if (providerOrientedCode) j.set("provider_oriented_code", Json(double(providerOrientedCode)));
  j.set("kind", kind);
  if (hasCcData) {
    j.set("cc_count", ccCount);
    j.set("cc608_pairs", cc608Count);
    j.set("cc708_pairs", cc708Count);
  }
  if (hdr10Plus) j.set("hdr10plus", true);
  if (dolbyVisionRpu) j.set("dolby_vision", true);
  return j;
}

bool parseAtscA53CcData(const uint8_t* d, size_t size, T35UserData* out) {
  // user_identifier (4 bytes "GA94") + user_data_type_code
  if (size < 5) return false;
  if (!(d[0] == 'G' && d[1] == 'A' && d[2] == '9' && d[3] == '4')) return false;
  int typeCode = d[4];
  if (typeCode == 0x03) {
    out->kind = "ATSC A/53 CEA-708";
    if (size < 7) return true;
    bool processEmData = (d[5] & 0x80) != 0;
    bool processCcData = (d[5] & 0x40) != 0;
    int ccCount = d[5] & 0x1f;
    (void)processEmData;
    size_t pos = 7;  // skip em_data
    out->ccCount = ccCount;
    out->hasCcData = processCcData && ccCount > 0;
    for (int i = 0; i < ccCount && pos + 3 <= size; ++i, pos += 3) {
      bool valid = (d[pos] & 0x04) != 0;
      int ccType = d[pos] & 0x03;
      if (!valid) continue;
      if (ccType <= 1) ++out->cc608Count;
      else ++out->cc708Count;
    }
    return true;
  }
  if (typeCode == 0x06) {
    out->kind = "ATSC A/53 bar data";
    return true;
  }
  out->kind = strf("ATSC A/53 user_data_type_code 0x%02X", typeCode);
  return true;
}

T35UserData parseT35UserData(const uint8_t* d, size_t size) {
  T35UserData t;
  if (!d || size < 1) return t;
  t.present = true;
  size_t pos = 0;
  t.countryCode = d[pos++];
  if (t.countryCode == 0xFF) {
    if (pos >= size) return t;
    t.countryCodeExtension = d[pos++];
  }
  t.kind = "unknown";
  if (pos + 2 <= size) {
    int provider = (d[pos] << 8) | d[pos + 1];
    if (t.countryCode == 0xB5) {  // USA
      t.providerCode = provider;
      pos += 2;
      if (provider == 0x0031) {  // ATSC
        if (pos + 4 <= size) {
          t.providerOrientedCode = (uint32_t(d[pos]) << 24) | (uint32_t(d[pos + 1]) << 16) | (uint32_t(d[pos + 2]) << 8) | d[pos + 3];
        }
        if (!parseAtscA53CcData(d + pos, size - pos, &t)) t.kind = "ATSC (provider 0x0031)";
      } else if (provider == 0x003C) {  // SMPTE
        // ST 2094-40: provider_oriented_code 0x0001, application_identifier 4, application_version
        if (pos + 2 <= size) {
          t.providerOrientedCode = (uint32_t(d[pos]) << 8) | d[pos + 1];
          int appId = pos + 2 < size ? d[pos + 2] : -1;
          if (t.providerOrientedCode == 0x0001 && appId == 4) {
            t.kind = "SMPTE ST 2094-40 (HDR10+)";
            t.hdr10Plus = true;
          } else {
            t.kind = strf("SMPTE (provider 0x003C) application %d", appId);
          }
        } else {
          t.kind = "SMPTE (provider 0x003C)";
        }
      } else if (provider == 0x003B) {  // Dolby
        t.kind = "SMPTE ST 2094-10 (Dolby Vision)";
        t.dolbyVisionRpu = true;
      } else if (provider == 0x0029 || provider == 0x0049) {
        t.kind = "US provider 0x" + strf("%04X", provider);
        parseAtscA53CcData(d + pos, size - pos, &t);
      } else {
        t.kind = strf("US provider 0x%04X", provider);
        // Some encoders put GA94 directly after the provider code
        parseAtscA53CcData(d + pos, size - pos, &t);
      }
    } else if (t.countryCode == 0x26) {  // China (AVS etc)
      t.providerCode = provider;
      t.kind = strf("China provider 0x%04X", provider);
    } else if (t.countryCode == 0xA1 || t.countryCode == 0x7B) {
      // Some DVB regions: provider code then GA94 style data
      t.providerCode = provider;
      pos += 2;
      t.kind = strf("country 0x%02X provider 0x%04X", t.countryCode, provider);
      parseAtscA53CcData(d + pos, size - pos, &t);
    } else {
      t.providerCode = provider;
      t.kind = strf("country 0x%02X provider 0x%04X", t.countryCode, provider);
    }
  }
  return t;
}

std::string avcLevelString(int levelIdc, bool constraintSet3) {
  if (levelIdc == 11 && constraintSet3) return "1b";
  if (levelIdc == 9) return "1b";
  return strf("%d.%d", levelIdc / 10, levelIdc % 10);
}

std::string hevcLevelString(int levelIdc) {
  if (levelIdc <= 0) return "unknown";
  int major = levelIdc / 30;
  int minor = (levelIdc % 30) / 3;
  return strf("%d.%d", major, minor);
}

void jsonSet(Json& obj, const char* key, int64_t value) { obj.set(key, Json(double(value))); }
void jsonSet(Json& obj, const char* key, double value) { obj.set(key, Json(value)); }
void jsonSet(Json& obj, const char* key, bool value) { obj.set(key, Json(value)); }
void jsonSet(Json& obj, const char* key, const std::string& value) { obj.set(key, Json(value)); }
void jsonSet(Json& obj, const char* key, const char* value) { obj.set(key, Json(value)); }

std::string fpsString(double fps) {
  if (fps <= 0) return "unknown";
  double r = std::round(fps);
  if (std::fabs(fps - r) < 1e-6) return strf("%.0f", r);
  std::string s = strf("%.3f", fps);
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s;
}

}  // namespace codec
}  // namespace mats
