#pragma once
// MPEG/DVB/ATSC/SCTE descriptor parsing and decoding into display trees.
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Bytes.h"
#include "mats/core/Json.h"

namespace mats {
namespace ts {

// Table family the descriptor loop belongs to; it decides how 0x80..0xFE (private / user) tags are interpreted.
enum class TableContext { Mpeg, Dvb, Atsc, Scte, Isdb };

struct DescriptorContext {
  TableContext table = TableContext::Mpeg;
  uint32_t privateDataSpecifier = 0;  // last private_data_specifier_descriptor (0x5F) seen in this/outer loop
  uint8_t streamType = 0;             // PMT ES loop stream_type (0 when not in an ES loop)
  uint32_t registration = 0;          // registration descriptor format identifier seen in the same loop (0 if none)
};

struct Descriptor {
  uint8_t tag = 0;
  uint8_t extTag = 0;  // descriptor_tag_extension for 0x3F (MPEG) / 0x7F (DVB); 0 otherwise
  ByteView raw;        // whole descriptor including tag and length
  ByteView payload() const { return raw.size >= 2 ? raw.sub(2) : ByteView(); }
  uint8_t length() const { return raw.size >= 2 ? raw[1] : 0; }
};

// Splits a descriptor loop. Truncated trailing descriptors are dropped.
std::vector<Descriptor> parseDescriptors(const uint8_t* data, size_t size);
inline std::vector<Descriptor> parseDescriptors(ByteView v) { return parseDescriptors(v.data, v.size); }
const Descriptor* findDescriptor(const std::vector<Descriptor>& list, uint8_t tag, uint8_t extTag = 0xFF);
// Scans a loop for a private_data_specifier_descriptor and returns its value (0 if none).
uint32_t privateDataSpecifierOf(const std::vector<Descriptor>& list);
uint32_t registrationOf(const std::vector<Descriptor>& list);

struct DescriptorInfo {
  uint8_t tag = 0;
  uint8_t extTag = 0;
  std::string name;     // e.g. "service_descriptor"; "unknown"/"private"/"user_defined" when not known
  std::string summary;  // short one-line human text (may be empty)
  Json fields;          // decoded fields (object); always contains "raw" hex for unknown descriptors
  bool known = false;   // true when a dedicated decoder was applied
  bool valid = true;    // false when the payload was too short / malformed for the decoder

  Json toJson() const;  // {tag, extTag?, name, summary?, fields}
};

// Human readable descriptor name for a tag in the given context.
std::string descriptorName(uint8_t tag, uint8_t extTag, const DescriptorContext& ctx);
DescriptorInfo decodeDescriptor(const Descriptor& d, const DescriptorContext& ctx);
// Decodes a whole loop (handles private_data_specifier scoping inside the loop) to a Json array.
Json descriptorsToJson(const std::vector<Descriptor>& list, DescriptorContext ctx);
Json descriptorsToJson(const uint8_t* data, size_t size, DescriptorContext ctx);

// Name helpers shared by tables and descriptors.
std::string serviceTypeName(uint8_t serviceType);       // EN 300 468 table 87
std::string runningStatusName(uint8_t rs);
std::string linkageTypeName(uint8_t lt);
std::string contentNibbleName(uint8_t nibble1, uint8_t nibble2);
std::string componentName(uint8_t streamContent, uint8_t streamContentExt, uint8_t componentType);
std::string caSystemName(uint16_t caSystemId);
std::string teletextTypeName(uint8_t t);
std::string audioTypeName(uint8_t t);  // ISO 639 descriptor audio_type
std::string mpegVideoFormatName(uint8_t frameRateCode);
std::string countryCodeString(const uint8_t* p);  // 3 ASCII chars
std::string languageCodeString(const uint8_t* p);  // 3 ASCII chars
std::string bcdString(const uint8_t* p, size_t nBytes);  // "12345678" from BCD nibbles

}  // namespace ts
}  // namespace mats
