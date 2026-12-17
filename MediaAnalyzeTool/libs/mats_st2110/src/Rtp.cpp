#include "mats/st2110/Rtp.h"

#include <algorithm>

#include "mats/core/Bytes.h"

namespace mats {
namespace st2110 {

bool parseRtp(const uint8_t* d, size_t size, RtpHeader* out) {
  if (size < 12) return false;
  RtpHeader h;
  h.version = uint8_t(d[0] >> 6);
  if (h.version != 2) return false;
  h.padding = (d[0] & 0x20) != 0;
  h.extension = (d[0] & 0x10) != 0;
  h.csrcCount = uint8_t(d[0] & 0x0F);
  h.marker = (d[1] & 0x80) != 0;
  h.payloadType = uint8_t(d[1] & 0x7F);
  h.sequence = rd16(d + 2);
  h.timestamp = rd32(d + 4);
  h.ssrc = rd32(d + 8);
  size_t off = 12 + size_t(h.csrcCount) * 4;
  if (off > size) return false;
  if (h.extension) {
    if (off + 4 > size) return false;
    h.extensionProfile = rd16(d + off);
    size_t words = rd16(d + off + 2);
    off += 4 + words * 4;
    if (off > size) return false;
  }
  size_t end = size;
  if (h.padding) {
    uint8_t pad = d[size - 1];
    if (pad == 0 || off + pad > size) return false;
    end -= pad;
  }
  h.headerSize = off;
  h.payloadSize = end - off;
  *out = h;
  return true;
}

void writeRtpHeader(uint8_t* p, bool marker, uint8_t payloadType, uint16_t sequence, uint32_t timestamp, uint32_t ssrc) {
  p[0] = 0x80;
  p[1] = uint8_t((marker ? 0x80 : 0) | (payloadType & 0x7F));
  wr16(p + 2, sequence);
  wr32(p + 4, timestamp);
  wr32(p + 8, ssrc);
}

bool looksLikeRtcp(const uint8_t* d, size_t size) {
  if (size < 8) return false;
  if ((d[0] >> 6) != 2) return false;
  if (d[1] < 200 || d[1] > 207) return false;
  size_t len = (size_t(rd16(d + 2)) + 1) * 4;
  return len <= size;
}

Json RtcpInfo::toJson() const {
  Json j = Json::object();
  j["packets"] = packets;
  j["senderReports"] = senderReports;
  j["receiverReports"] = receiverReports;
  j["sdes"] = sdes;
  j["bye"] = bye;
  j["app"] = app;
  j["ssrc"] = lastSsrc;
  j["cname"] = cname;
  return j;
}

bool parseRtcp(const uint8_t* d, size_t size, RtcpInfo* info) {
  if (!looksLikeRtcp(d, size)) return false;
  ++info->packets;
  size_t off = 0;
  while (off + 4 <= size) {
    const uint8_t* p = d + off;
    if ((p[0] >> 6) != 2) return false;
    size_t len = (size_t(rd16(p + 2)) + 1) * 4;
    if (off + len > size) return false;
    uint8_t pt = p[1];
    switch (pt) {
      case 200:
        ++info->senderReports;
        if (len >= 28) {
          info->lastSsrc = rd32(p + 4);
          info->lastNtp = rd64(p + 8);
          info->lastRtpTimestamp = rd32(p + 16);
        }
        break;
      case 201:
        ++info->receiverReports;
        if (len >= 8) info->lastSsrc = rd32(p + 4);
        break;
      case 202: {
        ++info->sdes;
        // first chunk, look for CNAME (type 1)
        size_t q = 8;
        while (q + 2 <= len && p[q] != 0) {
          uint8_t type = p[q], l = p[q + 1];
          if (q + 2 + l > len) break;
          if (type == 1) info->cname.assign(reinterpret_cast<const char*>(p + q + 2), l);
          q += 2 + size_t(l);
        }
        break;
      }
      case 203: ++info->bye; break;
      case 204: ++info->app; break;
      default: break;
    }
    off += len;
  }
  return true;
}

Json SeqCounters::toJson() const {
  Json j = Json::object();
  j["received"] = received;
  j["lost"] = lost;
  j["gapEvents"] = gapEvents;
  j["duplicates"] = duplicates;
  j["reordered"] = reordered;
  j["resets"] = resets;
  j["lastSeq"] = (long long)lastSeq;
  return j;
}

int64_t seqDiff(uint32_t a, uint32_t b, int bits) {
  if (bits >= 32) return int64_t(int32_t(a - b));
  uint32_t mod = 1u << bits;
  uint32_t d = (a - b) & (mod - 1);
  return d >= mod / 2 ? int64_t(d) - int64_t(mod) : int64_t(d);
}

SequenceTracker::SequenceTracker(int bits, size_t window) : bits_(bits) {
  modulus_ = bits >= 32 ? (uint64_t(1) << 32) : (uint64_t(1) << bits);
  size_t w = 64;
  while (w < window) w <<= 1;
  seen_.assign(w, -1);
  mask_ = w - 1;
}

void SequenceTracker::resetCounters() {
  int64_t last = c_.lastSeq, hi = c_.highestExtended;
  c_ = SeqCounters();
  c_.lastSeq = last;
  c_.highestExtended = hi;
}

void SequenceTracker::reset() {
  c_ = SeqCounters();
  std::fill(seen_.begin(), seen_.end(), int64_t(-1));
  lastExtended_ = -1;
  lastGap_ = 0;
}

SequenceTracker::Result SequenceTracker::add(uint32_t seq) {
  if (bits_ < 32) seq &= uint32_t(modulus_ - 1);
  ++c_.received;
  c_.lastSeq = seq;
  if (c_.highestExtended < 0) {
    c_.highestExtended = int64_t(seq);
    lastExtended_ = c_.highestExtended;
    seen_[size_t(lastExtended_) & mask_] = lastExtended_;
    return Result::First;
  }
  uint32_t highLow = uint32_t(uint64_t(c_.highestExtended) & (modulus_ - 1));
  int64_t delta = seqDiff(seq, highLow, bits_);
  int64_t ext = c_.highestExtended + delta;
  lastExtended_ = ext;
  if (delta > 0) {
    lastGap_ = delta - 1;
    c_.highestExtended = ext;
    seen_[size_t(ext) & mask_] = ext;
    if (delta > 1) {
      ++c_.gapEvents;
      c_.lost += uint64_t(delta - 1);
      return Result::Gap;
    }
    return Result::InOrder;
  }
  if (delta == 0) {
    ++c_.duplicates;
    return Result::Duplicate;
  }
  // older than the highest
  if (ext < 0 || -delta > int64_t(mask_)) {
    // too old to judge: treat as restart
    ++c_.resets;
    c_.highestExtended = int64_t(seq);
    lastExtended_ = c_.highestExtended;
    std::fill(seen_.begin(), seen_.end(), int64_t(-1));
    seen_[size_t(lastExtended_) & mask_] = lastExtended_;
    return Result::Reset;
  }
  int64_t& slot = seen_[size_t(ext) & mask_];
  if (slot == ext) {
    ++c_.duplicates;
    return Result::Duplicate;
  }
  slot = ext;
  ++c_.reordered;
  if (c_.lost > 0) --c_.lost;
  return Result::Late;
}

}  // namespace st2110
}  // namespace mats
