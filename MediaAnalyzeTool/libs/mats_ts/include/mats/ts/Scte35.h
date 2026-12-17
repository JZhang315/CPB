#pragma once
// SCTE 35 splice_info_section parsing.
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Time.h"
#include "mats/ts/Section.h"

namespace mats {
namespace ts {

struct Scte35SpliceTime {
  bool timeSpecified = false;
  int64_t pts = kInvalidTimestamp;  // 33 bit 90 kHz
};

struct Scte35BreakDuration {
  bool present = false;
  bool autoReturn = false;
  int64_t duration = 0;  // 90 kHz ticks
};

struct Scte35Component {
  uint8_t componentTag = 0;
  Scte35SpliceTime spliceTime;  // splice_insert
  uint32_t utcSpliceTime = 0;   // splice_schedule
};

struct Scte35SpliceInsert {
  uint32_t spliceEventId = 0;
  bool cancel = false;
  bool outOfNetwork = false;
  bool programSplice = false;
  bool durationFlag = false;
  bool spliceImmediate = false;
  bool eventIdCompliance = false;
  Scte35SpliceTime spliceTime;
  std::vector<Scte35Component> components;
  Scte35BreakDuration breakDuration;
  uint16_t uniqueProgramId = 0;
  uint8_t availNum = 0;
  uint8_t availsExpected = 0;
};

struct Scte35ScheduleEvent {
  uint32_t spliceEventId = 0;
  bool cancel = false;
  bool outOfNetwork = false;
  bool programSplice = false;
  bool durationFlag = false;
  uint32_t utcSpliceTime = 0;
  std::vector<Scte35Component> components;
  Scte35BreakDuration breakDuration;
  uint16_t uniqueProgramId = 0;
  uint8_t availNum = 0;
  uint8_t availsExpected = 0;
};

struct Scte35SpliceSchedule {
  std::vector<Scte35ScheduleEvent> events;
};

struct Scte35Segmentation {
  uint32_t eventId = 0;
  bool cancel = false;
  bool eventIdCompliance = false;
  bool programSegmentation = false;
  bool durationFlag = false;
  bool deliveryNotRestricted = false;
  bool webDeliveryAllowed = false;
  bool noRegionalBlackout = false;
  bool archiveAllowed = false;
  uint8_t deviceRestrictions = 0;
  struct Comp {
    uint8_t componentTag = 0;
    int64_t ptsOffset = 0;
  };
  std::vector<Comp> components;
  int64_t duration = 0;  // 90 kHz, 40 bit
  uint8_t upidType = 0;
  std::string upidTypeName;
  std::vector<uint8_t> upid;
  std::string upidText;  // printable form (ascii or hex)
  Json upidDecoded;      // for MID: array of sub UPIDs
  uint8_t typeId = 0;
  std::string typeName;
  uint8_t segmentNum = 0;
  uint8_t segmentsExpected = 0;
  bool hasSubSegments = false;
  uint8_t subSegmentNum = 0;
  uint8_t subSegmentsExpected = 0;
};

struct Scte35Descriptor {
  uint8_t tag = 0;
  std::string name;
  uint32_t identifier = 0;  // normally "CUEI"
  std::vector<uint8_t> raw;  // whole descriptor
  Json fields;
};

struct SpliceInfoSection {
  uint8_t tableId = 0xFC;
  bool sectionSyntaxIndicator = false;
  bool privateIndicator = false;
  uint8_t sapType = 3;
  uint16_t sectionLength = 0;
  uint8_t protocolVersion = 0;
  bool encrypted = false;
  uint8_t encryptionAlgorithm = 0;
  int64_t ptsAdjustment = 0;
  uint8_t cwIndex = 0;
  uint16_t tier = 0xFFF;
  uint16_t spliceCommandLength = 0;
  uint8_t spliceCommandType = 0;
  std::string commandName;
  Scte35SpliceInsert spliceInsert;
  Scte35SpliceSchedule schedule;
  Scte35SpliceTime timeSignal;
  struct PrivateCommand {
    uint32_t identifier = 0;
    std::vector<uint8_t> data;
  } privateCommand;
  std::vector<Scte35Descriptor> descriptors;
  std::vector<Scte35Segmentation> segmentations;
  uint32_t eCrc32 = 0;
  uint32_t crc32 = 0;
  bool crcValid = false;
  bool parsedCommand = true;  // false when encrypted or truncated

  // (splice_time + pts_adjustment) mod 2^33 for splice_insert / time_signal with a specified time; else invalid.
  int64_t effectiveSplicePts() const;
  bool hasSpliceTime() const;
  Json toJson() const;
};

bool parseSpliceInfoSection(const uint8_t* data, size_t size, SpliceInfoSection* out);
bool parseSpliceInfoSection(const Section& s, SpliceInfoSection* out);

std::string scte35CommandName(uint8_t type);
std::string scte35SegmentationTypeName(uint8_t typeId);
std::string scte35UpidTypeName(uint8_t type);
std::string scte35DeviceRestrictionsName(uint8_t v);
std::string scte35DescriptorName(uint8_t tag);
// Standard base64 decoding (used by CLI/tests to decode SCTE-35 sample payloads).
std::vector<uint8_t> base64Decode(const std::string& text);

}  // namespace ts
}  // namespace mats
