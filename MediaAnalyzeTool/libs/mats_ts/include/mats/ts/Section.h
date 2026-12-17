#pragma once
// PSI/SI section reassembly.
#include <cstdint>
#include <functional>
#include <vector>

#include "mats/core/Bytes.h"
#include "mats/core/Time.h"
#include "mats/ts/TsPacket.h"

namespace mats {
namespace ts {

constexpr size_t kMaxSectionSize = 4096;  // private sections (and DVB tables) may be up to 4096 bytes

struct Section {
  uint16_t pid = 0;
  uint8_t tableId = 0;
  bool syntaxIndicator = false;    // section_syntax_indicator
  bool privateIndicator = false;
  uint16_t sectionLength = 0;      // section_length field (bytes after the 3 byte header)
  uint16_t tableIdExtension = 0;   // only valid when syntaxIndicator
  uint8_t version = 0;
  bool currentNext = true;
  uint8_t sectionNumber = 0;
  uint8_t lastSectionNumber = 0;
  bool crcValid = true;            // for long sections (syntax indicator); true for short sections
  std::vector<uint8_t> raw;        // complete section incl. header and CRC
  int64_t arrivalWallNs = 0;
  int64_t streamTimeNs = kInvalidTimestamp;
  int64_t byteOffset = -1;         // offset of the TS packet that completed the section (start packet in startOffset)
  int64_t startOffset = -1;        // offset of the TS packet in which the section started

  size_t totalSize() const { return raw.size(); }
  // payload: for long sections the bytes between the 8 byte header and the CRC, for short ones after 3 bytes.
  ByteView payload() const {
    if (syntaxIndicator) {
      if (raw.size() < 12) return ByteView();
      return ByteView(raw.data() + 8, raw.size() - 12);
    }
    if (raw.size() < 3) return ByteView();
    return ByteView(raw.data() + 3, raw.size() - 3);
  }
  // Parses the header fields from raw (used after raw has been filled).
  bool parseHeader();
};

// Reassembles sections on one PID. Handles pointer_field, multiple sections per packet, sections spanning packets,
// CC breaks (partial section discarded), 0xFF stuffing and both long and short sections.
class SectionReassembler {
 public:
  using Callback = std::function<void(const Section&)>;
  SectionReassembler();
  void setPid(uint16_t pid) { pid_ = pid; }
  void setCallback(Callback cb) { cb_ = std::move(cb); }
  // Feed a parsed TS packet (payload must be present). streamTimeNs/arrivalWallNs are stamped on completed sections.
  void feed(const TsPacket& pkt, int64_t byteOffset, int64_t streamTimeNs, int64_t arrivalWallNs);
  void reset();
  uint64_t sectionCount() const { return sections_; }
  uint64_t discardedCount() const { return discarded_; }
  uint64_t crcErrorCount() const { return crcErrors_; }
  uint64_t oversizeCount() const { return oversize_; }

 private:
  void consume(const uint8_t* data, int size, int64_t byteOffset, int64_t streamTimeNs, int64_t arrivalWallNs);
  void emitIfComplete(int64_t byteOffset, int64_t streamTimeNs, int64_t arrivalWallNs);

  uint16_t pid_ = 0;
  Callback cb_;
  std::vector<uint8_t> buf_;  // partial section
  size_t expected_ = 0;       // total expected size once header (3 bytes) is known; 0 = unknown
  bool inSection_ = false;
  int lastCc_ = -1;
  int64_t startOffset_ = -1;
  uint64_t sections_ = 0, discarded_ = 0, crcErrors_ = 0, oversize_ = 0;
  Section out_;
};

}  // namespace ts
}  // namespace mats
