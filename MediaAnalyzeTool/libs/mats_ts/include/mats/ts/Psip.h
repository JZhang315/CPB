#pragma once
// ATSC A/65 PSIP tables: MGT, TVCT/CVCT, RRT, EIT, ETT, STT, DCCT/DCCSCT (minimal) and the multiple_string_structure.
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/ts/Section.h"

namespace mats {
namespace ts {

// Decodes an ATSC multiple_string_structure. Uncompressed mode 0x00 (Latin-1), mode 0x3F (UTF-16) and the
// 2-byte code-page modes are decoded; huffman compressed segments (compression_type 1/2) yield "<compressed>".
// Returns the first string (all segments concatenated). `consumed` receives the structure length. When `detail`
// is given it receives an array of {language, text}.
std::string atscMultipleString(const uint8_t* data, size_t size, size_t* consumed = nullptr, Json* detail = nullptr);
std::string atscTableIdName(uint8_t tableId);
std::string atscServiceTypeName(uint8_t t);
std::string atscModulationModeName(uint8_t m);
std::string atscTableTypeName(uint16_t tableType);  // MGT table_type
// GPS seconds (since 1980-01-06) -> "YYYY-MM-DD HH:MM:SS" UTC, applying the GPS-UTC offset.
std::string gpsSecondsToString(uint32_t gpsSeconds, int gpsUtcOffset);
int64_t gpsSecondsToUnix(uint32_t gpsSeconds, int gpsUtcOffset);

struct MgtEntry {
  uint16_t tableType = 0;
  uint16_t pid = 0;
  uint8_t version = 0;
  uint32_t numberBytes = 0;
  std::vector<uint8_t> descriptorsRaw;
};
struct MgtTable {
  uint8_t version = 0;
  uint8_t protocolVersion = 0;
  std::vector<MgtEntry> tables;
  std::vector<uint8_t> descriptorsRaw;
  Json toJson() const;
};
bool parseMgt(const Section& s, MgtTable* out);

struct VctChannel {
  std::string shortName;  // UTF-8
  uint16_t majorChannel = 0;
  uint16_t minorChannel = 0;
  uint8_t modulationMode = 0;
  uint32_t carrierFrequency = 0;
  uint16_t channelTsid = 0;
  uint16_t programNumber = 0;
  uint8_t etmLocation = 0;
  bool accessControlled = false;
  bool hidden = false;
  bool pathSelect = false;  // CVCT only
  bool outOfBand = false;   // CVCT only
  bool hideGuide = false;
  uint8_t serviceType = 0;
  uint16_t sourceId = 0;
  std::vector<uint8_t> descriptorsRaw;
};
struct VctTable {
  uint8_t tableId = 0;  // 0xC8 TVCT / 0xC9 CVCT
  uint16_t transportStreamId = 0;
  uint8_t version = 0;
  uint8_t protocolVersion = 0;
  std::vector<VctChannel> channels;
  std::vector<uint8_t> descriptorsRaw;
  Json toJson() const;
};
bool parseVct(const Section& s, VctTable* out);

struct RrtValue {
  std::string abbrev;
  std::string text;
};
struct RrtDimension {
  std::string name;
  bool graduatedScale = false;
  std::vector<RrtValue> values;
};
struct RrtTable {
  uint8_t version = 0;
  uint8_t ratingRegion = 0;
  std::string ratingRegionName;
  std::vector<RrtDimension> dimensions;
  std::vector<uint8_t> descriptorsRaw;
  Json toJson() const;
};
bool parseRrt(const Section& s, RrtTable* out);

struct AtscEvent {
  uint16_t eventId = 0;
  uint32_t startTimeGps = 0;
  std::string startTimeUtc;  // using STT offset if known, else assuming 18 s
  uint8_t etmLocation = 0;
  uint32_t lengthSeconds = 0;
  std::string title;
  std::vector<uint8_t> descriptorsRaw;
};
struct AtscEitTable {
  uint16_t sourceId = 0;
  uint8_t version = 0;
  uint8_t protocolVersion = 0;
  std::vector<AtscEvent> events;
  Json toJson() const;
};
bool parseAtscEit(const Section& s, AtscEitTable* out, int gpsUtcOffset = 18);

struct EttTable {
  uint16_t ettTableIdExtension = 0;
  uint8_t version = 0;
  uint8_t protocolVersion = 0;
  uint32_t etmId = 0;
  uint16_t sourceId = 0;
  uint16_t eventId = 0;  // 0 and isChannelEtm when channel ETM
  bool isChannelEtm = false;
  std::string text;
  Json toJson() const;
};
bool parseEtt(const Section& s, EttTable* out);

struct SttTable {
  uint8_t protocolVersion = 0;
  uint32_t systemTimeGps = 0;
  uint8_t gpsUtcOffset = 0;
  uint16_t daylightSaving = 0;
  std::string utc;
  int64_t unixTime = 0;
  std::vector<uint8_t> descriptorsRaw;
  Json toJson() const;
};
bool parseStt(const Section& s, SttTable* out);

// DCCT (0xD3) / DCCSCT (0xD4): minimal decode to Json (header fields + raw tests/updates).
Json dcctToJson(const Section& s);
Json dccsctToJson(const Section& s);

}  // namespace ts
}  // namespace mats
