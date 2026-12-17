#pragma once
// DVB subtitles (ETSI EN 300 743): segment parser, epoch / display set tracking and region rendering.
//
// Supported: page composition, region composition, CLUT definition (full range and reduced Y/Cr/Cb/T), object data
// with pixel-coded objects (2/4/8-bit run-length code strings, 2->4 / 2->8 / 4->8 map tables, top/bottom field
// interleave, non-modifying colour), display definition, end of display set, default CLUTs, epoch handling
// (mode change / acquisition point / normal case).
// Partial: character-coded objects (object_coding_method 1) are decoded to text but not rendered; progressive
// pixel blocks (object_coding_method 2, EN 300 743 v1.6) and disparity signalling / alternative CLUT segments are
// parsed structurally (counted) only.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/core/Time.h"

namespace mats {
namespace ts {

struct PesPacket;

constexpr uint8_t kDvbSubSegPageComposition = 0x10;
constexpr uint8_t kDvbSubSegRegionComposition = 0x11;
constexpr uint8_t kDvbSubSegClutDefinition = 0x12;
constexpr uint8_t kDvbSubSegObjectData = 0x13;
constexpr uint8_t kDvbSubSegDisplayDefinition = 0x14;
constexpr uint8_t kDvbSubSegDisparitySignalling = 0x15;
constexpr uint8_t kDvbSubSegAlternativeClut = 0x16;
constexpr uint8_t kDvbSubSegEndOfDisplaySet = 0x80;
constexpr uint8_t kDvbSubSegStuffing = 0xFF;

std::string dvbSubtitleSegmentName(uint8_t segmentType);
std::string dvbSubtitlePageStateName(int pageState);  // 0 normal case, 1 acquisition point, 2 mode change

// subtitling_descriptor (0x59) entry.
struct DvbSubtitlingEntry {
  std::string language;
  uint8_t subtitlingType = 0;
  uint16_t compositionPageId = 0;
  uint16_t ancillaryPageId = 0;
};
std::vector<DvbSubtitlingEntry> parseSubtitlingDescriptor(const uint8_t* payload, size_t size);

// Structural view of one segment (syntax tree / hex view).
struct DvbSubtitleSegmentInfo {
  uint8_t type = 0;
  uint16_t pageId = 0;
  uint16_t length = 0;   // segment_length
  size_t offset = 0;     // offset of the sync byte in the PES payload
  bool valid = true;     // false when truncated / malformed
  Json fields;           // decoded fields
};
// Splits a subtitle PES payload (starting at data_identifier 0x20) into segments and decodes their fields.
Status parseDvbSubtitleSegments(const uint8_t* payload, size_t size, std::vector<DvbSubtitleSegmentInfo>* out);

struct DvbSubtitleRegion {
  int id = 0;
  int x = 0, y = 0;            // position on the display (page composition)
  int width = 0, height = 0;
  int depth = 4;               // region_depth in bits: 2 / 4 / 8
  int clutId = 0;
  int version = 0;
  int compatibilityLevel = 0;  // 2 / 4 / 8 bit
  std::vector<uint8_t> indices;  // CLUT index bitmap width*height
  std::vector<uint8_t> rgba;     // R,G,B,A bytes width*height*4 (straight alpha)
  std::vector<std::string> texts;  // character coded objects (not rendered)
  int objectCount = 0;
  bool hasVisiblePixels() const;
};

struct DvbSubtitlePage {
  bool valid = false;
  uint16_t pageId = 0;
  int version = 0;
  int pageState = 0;          // of the page composition that started this display set
  int timeoutSec = 0;         // page_time_out
  int64_t pts = kInvalidTimestamp;
  int64_t wallNs = 0;
  uint64_t displaySetIndex = 0;
  uint64_t epoch = 0;
  int displayWidth = 720, displayHeight = 576;  // display definition segment (default 720x576)
  bool hasDisplayWindow = false;
  int windowXMin = 0, windowXMax = 0, windowYMin = 0, windowYMax = 0;
  std::vector<DvbSubtitleRegion> regions;
  bool empty() const;  // no region with a visible pixel / text ("clear screen")
  Json toJson(bool withPixels = false) const;
};

struct DvbSubtitleStats {
  uint64_t pesPackets = 0;
  uint64_t invalidDataIdentifier = 0;
  uint64_t segments = 0;
  uint64_t pageCompositions = 0, regionCompositions = 0, clutDefinitions = 0, objectData = 0, displayDefinitions = 0,
           endOfDisplaySets = 0, disparitySignalling = 0, alternativeCluts = 0, stuffing = 0, unknownSegments = 0;
  uint64_t otherPageSegments = 0;     // segments of page ids not selected
  uint64_t syntaxErrors = 0;          // bad sync byte, truncated segments, malformed fields
  uint64_t pixelDecodeErrors = 0;     // run-length strings running past the data / object bounds
  uint64_t missingObjects = 0;        // object references without object data at display time
  uint64_t displaySets = 0;           // emitted pages
  uint64_t epochs = 0;
  uint64_t modeChanges = 0, acquisitionPoints = 0, normalCases = 0;
  uint64_t ignoredBeforeAcquisition = 0;  // normal case display sets before the first acquisition point
  bool acquired = false;
  int compositionPageId = -1;  // page id being decoded
  std::vector<uint16_t> pageIds;  // all page ids seen
  Json toJson() const;
};

struct DvbSubtitleDecoderOptions {
  int compositionPageId = -1;  // -1: first page id carrying a page composition segment
  int ancillaryPageId = -1;    // -1: none
  bool emitOnPesEnd = true;    // emit the display set at the end of the PES when no end_of_display_set came
  bool renderRgba = true;      // fill DvbSubtitleRegion::rgba
};

// Decoder for one subtitle stream (PID + composition page). Thread-safe like TeletextDecoder.
class DvbSubtitleDecoder {
 public:
  using Options = DvbSubtitleDecoderOptions;
  using PageCallback = std::function<void(const DvbSubtitlePage&)>;

  explicit DvbSubtitleDecoder(const Options& options = Options());
  ~DvbSubtitleDecoder();
  DvbSubtitleDecoder(const DvbSubtitleDecoder&) = delete;
  DvbSubtitleDecoder& operator=(const DvbSubtitleDecoder&) = delete;

  void setOptions(const Options& options);  // also resets the decoder state
  Options options() const;
  void setPageCallback(PageCallback cb);
  // Events (category "Subtitle"): epoch start, syntax / pixel errors (throttled).
  void setEventSink(EventSink* sink, const std::string& source = std::string(), int pid = -1);

  // PES payload starting with data_identifier (0x20) and subtitle_stream_id (0x00).
  Status feedPes(const uint8_t* payload, size_t size, int64_t pts = kInvalidTimestamp, int64_t wallNs = nowWallNs());
  Status feedPes(const std::vector<uint8_t>& payload, int64_t pts = kInvalidTimestamp, int64_t wallNs = nowWallNs()) {
    return feedPes(payload.data(), payload.size(), pts, wallNs);
  }
  Status feedPes(const PesPacket& pkt);
  void reset();

  // Last emitted display set.
  bool currentPage(DvbSubtitlePage* out) const;
  DvbSubtitleStats stats() const;
  Json toJson() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ts
}  // namespace mats
