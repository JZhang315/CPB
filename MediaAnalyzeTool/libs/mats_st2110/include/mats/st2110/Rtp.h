// RTP (RFC 3550) header parsing, RTCP detection and sequence-number tracking.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Json.h"

namespace mats {
namespace st2110 {

struct RtpHeader {
  uint8_t version = 0;
  bool padding = false;
  bool extension = false;
  uint8_t csrcCount = 0;
  bool marker = false;
  uint8_t payloadType = 0;
  uint16_t sequence = 0;
  uint32_t timestamp = 0;
  uint32_t ssrc = 0;
  uint16_t extensionProfile = 0;
  size_t headerSize = 0;     // bytes before the payload (fixed header + CSRCs + extension)
  size_t payloadSize = 0;    // payload bytes (padding removed)
};

// Parses the RTP fixed header (+ CSRC list, header extension, padding). Returns false if this is not valid RTP v2.
bool parseRtp(const uint8_t* data, size_t size, RtpHeader* out);
// Writes a 12-byte RTP header (no CSRC, no extension).
void writeRtpHeader(uint8_t* p, bool marker, uint8_t payloadType, uint16_t sequence, uint32_t timestamp, uint32_t ssrc);

// RTCP compound packet detection (version 2, first packet type 200..207).
bool looksLikeRtcp(const uint8_t* data, size_t size);

struct RtcpInfo {
  uint64_t packets = 0;
  uint64_t senderReports = 0;
  uint64_t receiverReports = 0;
  uint64_t sdes = 0;
  uint64_t bye = 0;
  uint64_t app = 0;
  uint32_t lastSsrc = 0;
  uint64_t lastNtp = 0;          // NTP timestamp from the last SR
  uint32_t lastRtpTimestamp = 0; // RTP timestamp from the last SR
  std::string cname;
  Json toJson() const;
};
// Accumulates one RTCP compound packet into info. Returns false if malformed.
bool parseRtcp(const uint8_t* data, size_t size, RtcpInfo* info);

// Counters exported by SequenceTracker.
struct SeqCounters {
  uint64_t received = 0;       // packets seen (including duplicates)
  uint64_t lost = 0;           // net missing packets (gaps not filled by late packets)
  uint64_t gapEvents = 0;      // number of forward jumps > 1
  uint64_t duplicates = 0;     // packets whose sequence number was already received
  uint64_t reordered = 0;      // late packets that filled an earlier gap
  uint64_t resets = 0;         // large backward jumps treated as a stream restart
  int64_t lastSeq = -1;        // last received raw value
  int64_t highestExtended = -1;
  Json toJson() const;
};

// Tracks a sequence number of `bits` width (16 for RTP, 32 for the RFC 4175/8331 extended sequence number).
// Detection is exact as long as reordering/duplication distance stays within the history window.
class SequenceTracker {
 public:
  enum class Result { First, InOrder, Gap, Duplicate, Late, Reset };
  explicit SequenceTracker(int bits = 16, size_t window = 4096);
  Result add(uint32_t seq);
  // Extended (unwrapped) value of the last added sequence number.
  int64_t lastExtended() const { return lastExtended_; }
  const SeqCounters& counters() const { return c_; }
  void resetCounters();   // clears counters but keeps the sequence state
  void reset();           // full reset
  int64_t lastGapSize() const { return lastGap_; }

 private:
  int bits_;
  uint64_t modulus_;
  std::vector<int64_t> seen_;
  size_t mask_;
  SeqCounters c_;
  int64_t lastExtended_ = -1;
  int64_t lastGap_ = 0;
};

// Signed difference a - b of two `bits`-wide counters.
int64_t seqDiff(uint32_t a, uint32_t b, int bits);

}  // namespace st2110
}  // namespace mats
