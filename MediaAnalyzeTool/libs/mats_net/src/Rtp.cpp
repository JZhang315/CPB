#include "mats/net/Rtp.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "mats/core/Bytes.h"
#include "mats/core/Time.h"

namespace mats {
namespace net {

namespace {
constexpr size_t kRecentWindow = 2048;  // extended sequence numbers remembered for duplicate detection
}

bool parseRtpHeader(const uint8_t* d, size_t size, RtpHeader* h) {
  if (!d || size < 12 || !h) return false;
  RtpHeader r;
  r.version = d[0] >> 6;
  if (r.version != 2) return false;
  r.padding = (d[0] & 0x20) != 0;
  r.extension = (d[0] & 0x10) != 0;
  r.csrcCount = d[0] & 0x0F;
  r.marker = (d[1] & 0x80) != 0;
  r.payloadType = d[1] & 0x7F;
  r.sequence = rd16(d + 2);
  r.timestamp = rd32(d + 4);
  r.ssrc = rd32(d + 8);
  size_t pos = 12;
  if (size < pos + size_t(r.csrcCount) * 4) return false;
  for (int i = 0; i < r.csrcCount; ++i) {
    r.csrc[i] = rd32(d + pos);
    pos += 4;
  }
  if (r.extension) {
    if (size < pos + 4) return false;
    r.extensionProfile = rd16(d + pos);
    r.extensionLength = size_t(rd16(d + pos + 2)) * 4;
    pos += 4;
    if (size < pos + r.extensionLength) return false;
    pos += r.extensionLength;
  }
  r.headerLength = pos;
  r.payloadOffset = pos;
  if (r.padding) {
    if (size <= pos) return false;
    r.paddingLength = d[size - 1];
    if (r.paddingLength == 0 || pos + r.paddingLength > size) return false;
  }
  r.payloadLength = size - pos - r.paddingLength;
  *h = r;
  return true;
}

bool looksLikeRtpTs(const uint8_t* d, size_t size) {
  RtpHeader h;
  if (!parseRtpHeader(d, size, &h)) return false;
  if (h.payloadType != 33) return false;
  if (h.payloadLength == 0 || h.payloadLength % 188 != 0) return false;
  return d[h.payloadOffset] == 0x47;
}

uint32_t rtpClockRateForPayloadType(int pt) {
  switch (pt) {
    case 0: case 3: case 4: case 5: case 7: case 8: case 9: case 12: case 13: case 15: case 18: return 8000;
    case 6: return 16000;
    case 10: case 11: return 44100;
    case 14: return 90000;  // MPA
    case 16: return 11025;
    case 17: return 22050;
    case 25: case 26: case 28: case 31: case 32: case 33: case 34: return 90000;
    default: return 90000;
  }
}

// ---------------------------------------------------------------- RtpTracker

RtpTracker::RtpTracker(uint32_t clockRate) : clockRate_(clockRate ? clockRate : 90000), recent_(kRecentWindow, -1) {
  stats_.clockRate = clockRate_;
}

void RtpTracker::reset() {
  RtpStats s;
  s.clockRate = clockRate_;
  stats_ = s;
  haveSsrc_ = false;
  maxSeq_ = 0;
  cycles_ = 0;
  baseSeq_ = 0;
  uniqueReceived_ = 0;
  expectedBeforeResync_ = receivedBeforeResync_ = 0;
  haveTransit_ = false;
  transit_ = 0;
  jitter_ = 0;
  std::fill(recent_.begin(), recent_.end(), int64_t(-1));
  recentPos_ = 0;
}

void RtpTracker::setClockRate(uint32_t clockRate) {
  clockRate_ = clockRate ? clockRate : 90000;
  stats_.clockRate = clockRate_;
  haveTransit_ = false;
  jitter_ = 0;
}

int64_t RtpTracker::highestExtendedSeq() const { return haveSsrc_ ? cycles_ + maxSeq_ : -1; }

void RtpTracker::initSequence(uint16_t seq) {
  baseSeq_ = seq;
  maxSeq_ = seq;
  cycles_ = 0;
  uniqueReceived_ = 0;
  std::fill(recent_.begin(), recent_.end(), int64_t(-1));
  recentPos_ = 0;
  haveTransit_ = false;
}

bool RtpTracker::recentlySeen(int64_t extSeq) const {
  for (int64_t v : recent_)
    if (v == extSeq) return true;
  return false;
}

void RtpTracker::markSeen(int64_t extSeq) {
  recent_[recentPos_] = extSeq;
  recentPos_ = (recentPos_ + 1) % recent_.size();
}

RtpTracker::Result RtpTracker::onPacket(const RtpHeader& h, int64_t arrivalMonoNs) {
  Result r;
  stats_.active = true;
  stats_.payloadType = h.payloadType;
  ++stats_.packets;
  stats_.lastTimestamp = h.timestamp;
  stats_.lastSeq = h.sequence;

  auto closeEpoch = [this]() {
    if (!haveSsrc_) return;
    int64_t epochExpected = (cycles_ + maxSeq_) - baseSeq_ + 1;
    if (epochExpected > 0) expectedBeforeResync_ += uint64_t(epochExpected);
    receivedBeforeResync_ += uniqueReceived_;
  };

  if (!haveSsrc_) {
    haveSsrc_ = true;
    stats_.ssrc = h.ssrc;
    initSequence(h.sequence);
    r.first = true;
  } else if (h.ssrc != stats_.ssrc) {
    closeEpoch();
    stats_.ssrc = h.ssrc;
    ++stats_.ssrcChanges;
    initSequence(h.sequence);
    jitter_ = 0;
    r.first = true;
    r.ssrcChanged = true;
  }

  if (r.first) {
    uniqueReceived_ = 1;
    r.extendedSeq = cycles_ + h.sequence;
    markSeen(r.extendedSeq);
  } else {
    const uint16_t udelta = uint16_t(h.sequence - maxSeq_);
    if (udelta == 0) {
      // Same sequence number as the highest one received: always a duplicate. This must be handled before the
      // in-order / misorder branches - otherwise it would be classified as a 65536 packet gap or a reordered packet.
      ++stats_.duplicates;
      r.duplicate = true;
      r.extendedSeq = cycles_ + h.sequence;
    } else if (udelta < kMaxDropout) {
      // in order, possibly with a gap
      if (h.sequence < maxSeq_) cycles_ += 65536;
      maxSeq_ = h.sequence;
      int64_t ext = cycles_ + h.sequence;
      r.extendedSeq = ext;
      if (udelta > 1) {
        r.lostBefore = uint64_t(udelta - 1);
        ++stats_.lossEvents;
        if (r.lostBefore > stats_.maxBurstLoss) stats_.maxBurstLoss = r.lostBefore;
        stats_.lastLossWallNs = nowWallNs();
      }
      ++uniqueReceived_;
      markSeen(ext);
    } else if (udelta <= 65535 - kMaxMisorder) {
      // large jump: resynchronise (counted as a discontinuity, not as loss)
      closeEpoch();
      ++stats_.sequenceDiscontinuities;
      r.discontinuity = true;
      initSequence(h.sequence);
      uniqueReceived_ = 1;
      r.extendedSeq = cycles_ + h.sequence;
      markSeen(r.extendedSeq);
    } else {
      // sequence behind the highest one: duplicate or reordered
      int64_t ext = cycles_ + h.sequence;
      if (h.sequence > maxSeq_) ext -= 65536;  // belongs to the previous cycle
      r.extendedSeq = ext;
      if (recentlySeen(ext)) {
        ++stats_.duplicates;
        r.duplicate = true;
      } else {
        ++stats_.reordered;
        r.reordered = true;
        ++uniqueReceived_;
        markSeen(ext);
        // arrived before the first packet of this epoch: extend the expected range so it is not counted twice
        if (ext < baseSeq_) baseSeq_ = ext;
      }
    }
  }

  int64_t epochExpected = (cycles_ + maxSeq_) - baseSeq_ + 1;
  stats_.expected = expectedBeforeResync_ + (epochExpected > 0 ? uint64_t(epochExpected) : 0);
  uint64_t uniqueTotal = receivedBeforeResync_ + uniqueReceived_;
  stats_.lost = stats_.expected > uniqueTotal ? stats_.expected - uniqueTotal : 0;

  // RFC 3550 A.8 interarrival jitter (RTP clock units) - duplicates are skipped
  if (!r.duplicate) {
    double arrivalRtp = double(arrivalMonoNs) * double(clockRate_) / 1e9;
    double transit = arrivalRtp - double(h.timestamp);
    if (haveTransit_) {
      double d = std::fabs(transit - transit_);
      jitter_ += (d - jitter_) / 16.0;
      stats_.jitterMs = jitter_ * 1000.0 / double(clockRate_);
      if (stats_.jitterMs > stats_.jitterMaxMs) stats_.jitterMaxMs = stats_.jitterMs;
    }
    transit_ = transit;
    haveTransit_ = true;
  }
  return r;
}

}  // namespace net
}  // namespace mats
