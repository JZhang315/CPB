#pragma once
#include <string>

#include "mats/core/Bytes.h"
#include "mats/core/Json.h"
#include "mats/core/StringUtil.h"
#include "mats/ts/Descriptor.h"

namespace mats {
namespace ts {
namespace detail {

inline std::string hex8(uint32_t v) { return strf("0x%02X", v & 0xFF); }
inline std::string hex16(uint32_t v) { return strf("0x%04X", v & 0xFFFF); }
inline std::string hex32(uint32_t v) { return strf("0x%08X", v); }
inline std::string dvbText(const uint8_t* p, size_t n) { return dvbTextToUtf8(p, n); }
inline std::string dvbText(ByteView v) { return dvbTextToUtf8(v.data, v.size); }
inline std::string ascii(const uint8_t* p, size_t n) {
  std::string s;
  for (size_t i = 0; i < n; ++i) s.push_back((p[i] >= 0x20 && p[i] < 0x7F) ? char(p[i]) : '.');
  return s;
}
inline std::string fourccString(uint32_t v) {
  std::string s;
  for (int sh = 24; sh >= 0; sh -= 8) {
    uint8_t c = uint8_t(v >> sh);
    s.push_back((c >= 0x20 && c < 0x7F) ? char(c) : '.');
  }
  return s;
}
inline void putHexRaw(Json& f, ByteView v) { f["raw"] = toHex(v.data, v.size); }

// Decoder entry points implemented in DescriptorMpeg.cpp / DescriptorDvb.cpp / DescriptorAtsc.cpp.
// Each returns true when the tag is handled (info.known set). `valid` is cleared on malformed payloads.
bool decodeMpegDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info);
bool decodeDvbDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info);
bool decodeDvbExtensionDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info);
bool decodeAtscDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info);
bool decodeScteDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info);
bool decodeDvbPrivateDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info);

const char* mpegDescriptorName(uint8_t tag);
const char* mpegExtensionDescriptorName(uint8_t extTag);
const char* dvbDescriptorName(uint8_t tag);
const char* dvbExtensionDescriptorName(uint8_t extTag);
const char* atscDescriptorName(uint8_t tag);
const char* scteDescriptorName(uint8_t tag);
const char* dvbPrivateDescriptorName(uint32_t pds, uint8_t tag);

}  // namespace detail
}  // namespace ts
}  // namespace mats
