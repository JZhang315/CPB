// RFC 3550 RTP header parsing and receiver statistics (sequence tracking, loss, jitter).
#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

#include "mats/net/QosStats.h"

namespace mats {
namespace net {

struct RtpHeader {
  int version = 0;
  bool padding = false;
  bool extension = false;
  int csrcCount = 0;
  bool marker = false;
  int payloadType = 0;
  uint16_t sequence = 0;
  uint32_t timestamp = 0;
  uint32_t ssrc = 0;
  uint32_t csrc[15] = {0};
  uint16_t extensionProfile = 0;
  size_t extensionLength = 0;  // bytes of extension data (without the 4 byte extension header)
  size_t headerLength = 0;     // fixed header + CSRCs + extension
  size_t paddingLength = 0;
  size_t payloadOffset = 0;    // == headerLength
  size_t payloadLength = 0;    // packet size - header - padding
};

// Parses an RTP packet; returns false on malformed input (version != 2, truncated header/extension/padding).
bool parseRtpHeader(const uint8_t* data, size_t size, RtpHeader* header);
// Heuristic used for auto-detection on UDP: RTP v2, PT 33 (MP2T), payload a multiple of 188 bytes.
bool looksLikeRtpTs(const uint8_t* data, size_t size);
// Payload type 33 is MP2T (RFC 3551). Returns the RTP clock rate for well known static types; 90000 otherwise.
uint32_t rtpClockRateForPayloadType(int payloadType);

// Sequence/jitter tracker per RFC 3550 appendix A.1 / A.8. Feed every received packet in arrival order.
// Classification of a packet relative to the highest sequence number seen so far (udelta = seq - maxSeq mod 2^16):
//   udelta == 0                 duplicate of the highest packet (never counted as loss or reorder)
//   0 < udelta < kMaxDropout    in order; udelta - 1 packets are counted as lost (lostBefore)
//   udelta > 65535-kMaxMisorder late packet: duplicate when already seen, else reordered (reduces "lost")
//   otherwise                   large jump: resynchronisation (sequenceDiscontinuities), not loss
class RtpTracker {
 public:
  struct Result {
    bool first = false;           // first packet of a (new) SSRC
    bool duplicate = false;
    bool reordered = false;       // older than the highest sequence seen but not yet counted as received
    bool discontinuity = false;   // big jump -> resynchronised
    bool ssrcChanged = false;
    uint64_t lostBefore = 0;      // gap (in packets) detected right before this packet
    int64_t extendedSeq = -1;     // cycles + sequence
  };

  explicit RtpTracker(uint32_t clockRate = 90000);
  Result onPacket(const RtpHeader& h, int64_t arrivalMonoNs);
  const RtpStats& stats() const { return stats_; }
  RtpStats& stats() { return stats_; }
  void reset();
  // RTP clock used for the jitter computation (e.g. from rtpClockRateForPayloadType()); resets the jitter state.
  void setClockRate(uint32_t clockRate);
  uint32_t clockRate() const { return clockRate_; }
  // Extended highest sequence received so far (-1 before the first packet).
  int64_t highestExtendedSeq() const;

  static constexpr int kMaxDropout = 3000;
  static constexpr int kMaxMisorder = 100;

 private:
  void initSequence(uint16_t seq);
  bool recentlySeen(int64_t extSeq) const;
  void markSeen(int64_t extSeq);

  RtpStats stats_;
  bool haveSsrc_ = false;
  uint32_t clockRate_;
  uint16_t maxSeq_ = 0;
  int64_t cycles_ = 0;
  int64_t baseSeq_ = 0;
  uint64_t uniqueReceived_ = 0;          // unique packets in the current sequence epoch
  uint64_t expectedBeforeResync_ = 0;    // expected packets of previous epochs (SSRC change / resync)
  uint64_t receivedBeforeResync_ = 0;    // unique packets of previous epochs
  // jitter state
  bool haveTransit_ = false;
  double transit_ = 0;
  double jitter_ = 0;  // in RTP clock units
  // recent extended sequence numbers (ring) for duplicate detection
  std::vector<int64_t> recent_;
  size_t recentPos_ = 0;
};

}  // namespace net
}  // namespace mats
