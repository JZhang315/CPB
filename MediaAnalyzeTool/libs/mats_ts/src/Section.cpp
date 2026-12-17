#include "mats/ts/Section.h"

#include <cstring>

#include "mats/core/Crc32.h"

namespace mats {
namespace ts {

bool Section::parseHeader() {
  if (raw.size() < 3) return false;
  tableId = raw[0];
  syntaxIndicator = (raw[1] & 0x80) != 0;
  privateIndicator = (raw[1] & 0x40) != 0;
  sectionLength = uint16_t(((raw[1] & 0x0F) << 8) | raw[2]);
  if (syntaxIndicator) {
    if (raw.size() < 12) return false;
    tableIdExtension = rd16(raw.data() + 3);
    version = uint8_t((raw[5] >> 1) & 0x1F);
    currentNext = (raw[5] & 1) != 0;
    sectionNumber = raw[6];
    lastSectionNumber = raw[7];
  } else {
    tableIdExtension = 0;
    version = 0;
    currentNext = true;
    sectionNumber = 0;
    lastSectionNumber = 0;
  }
  return true;
}

SectionReassembler::SectionReassembler() { buf_.reserve(kMaxSectionSize + 3); }

void SectionReassembler::reset() {
  buf_.clear();
  expected_ = 0;
  inSection_ = false;
  lastCc_ = -1;
  startOffset_ = -1;
}

void SectionReassembler::emitIfComplete(int64_t byteOffset, int64_t streamTimeNs, int64_t arrivalWallNs) {
  if (!inSection_ || expected_ == 0 || buf_.size() < expected_) return;
  out_.pid = pid_;
  out_.raw.assign(buf_.begin(), buf_.begin() + std::ptrdiff_t(expected_));
  out_.arrivalWallNs = arrivalWallNs;
  out_.streamTimeNs = streamTimeNs;
  out_.byteOffset = byteOffset;
  out_.startOffset = startOffset_;
  if (out_.parseHeader()) {
    if (out_.syntaxIndicator) {
      out_.crcValid = verifySectionCrc(out_.raw.data(), out_.raw.size());
      if (!out_.crcValid) ++crcErrors_;
    } else {
      out_.crcValid = true;
    }
    ++sections_;
    if (cb_) cb_(out_);
  }
  buf_.clear();
  expected_ = 0;
  inSection_ = false;
}

void SectionReassembler::consume(const uint8_t* data, int size, int64_t byteOffset, int64_t streamTimeNs,
                                 int64_t arrivalWallNs) {
  int pos = 0;
  while (pos < size) {
    if (!inSection_) {
      if (data[pos] == 0xFF) return;  // stuffing to end of packet
      inSection_ = true;
      buf_.clear();
      expected_ = 0;
      startOffset_ = byteOffset;
    }
    if (expected_ == 0) {
      // need 3 header bytes
      int need = 3 - int(buf_.size());
      int take = need < (size - pos) ? need : (size - pos);
      buf_.insert(buf_.end(), data + pos, data + pos + take);
      pos += take;
      if (buf_.size() < 3) return;
      size_t len = size_t(((buf_[1] & 0x0F) << 8) | buf_[2]);
      expected_ = 3 + len;
      if (expected_ > kMaxSectionSize + 3 || (((buf_[1] & 0x80) != 0) && len < 9)) {
        // invalid: long section must hold at least 5 header bytes + CRC
        ++oversize_;
        ++discarded_;
        buf_.clear();
        expected_ = 0;
        inSection_ = false;
        return;  // rest of packet is garbage
      }
    }
    size_t remaining = expected_ - buf_.size();
    int take = int(remaining) < (size - pos) ? int(remaining) : (size - pos);
    buf_.insert(buf_.end(), data + pos, data + pos + take);
    pos += take;
    if (buf_.size() >= expected_) emitIfComplete(byteOffset, streamTimeNs, arrivalWallNs);
  }
}

void SectionReassembler::feed(const TsPacket& pkt, int64_t byteOffset, int64_t streamTimeNs, int64_t arrivalWallNs) {
  if (!pkt.hasPayload() || pkt.payloadSize <= 0) return;
  // continuity check: a CC break discards a partial section
  if (lastCc_ >= 0) {
    int expectCc = (lastCc_ + 1) & 0x0F;
    if (pkt.cc != expectCc && !pkt.af.discontinuity) {
      if (pkt.cc == lastCc_) {
        // duplicate packet: ignore
        return;
      }
      if (inSection_) {
        ++discarded_;
        buf_.clear();
        expected_ = 0;
        inSection_ = false;
      }
    }
  }
  lastCc_ = pkt.cc;
  const uint8_t* d = pkt.payload;
  int n = pkt.payloadSize;
  if (pkt.pusi) {
    int pointer = d[0];
    if (pointer + 1 > n) {
      ++discarded_;
      buf_.clear();
      expected_ = 0;
      inSection_ = false;
      return;
    }
    // bytes before the pointer complete a pending section
    if (pointer > 0 && inSection_) consume(d + 1, pointer, byteOffset, streamTimeNs, arrivalWallNs);
    if (inSection_) {
      // pending section did not complete: discard
      ++discarded_;
      buf_.clear();
      expected_ = 0;
      inSection_ = false;
    }
    consume(d + 1 + pointer, n - 1 - pointer, byteOffset, streamTimeNs, arrivalWallNs);
  } else {
    if (!inSection_) return;  // continuation of something we never started
    consume(d, n, byteOffset, streamTimeNs, arrivalWallNs);
  }
}

}  // namespace ts
}  // namespace mats
