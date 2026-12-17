#include "mats/ts/TsPacket.h"

#include <cstring>

namespace mats {
namespace ts {

bool parseTsPacket(const uint8_t* d, TsPacket* p, int packetSize) {
  p->raw = d;
  p->packetSize = packetSize;
  p->syncOk = d[0] == kTsSyncByte;
  p->tei = (d[1] & 0x80) != 0;
  p->pusi = (d[1] & 0x40) != 0;
  p->priority = (d[1] & 0x20) != 0;
  p->pid = uint16_t(((d[1] & 0x1F) << 8) | d[2]);
  p->scrambling = uint8_t((d[3] >> 6) & 3);
  p->afc = uint8_t((d[3] >> 4) & 3);
  p->cc = uint8_t(d[3] & 0x0F);
  p->af = TsAdaptationField();
  p->payload = nullptr;
  p->payloadSize = 0;
  if (!p->syncOk) return false;
  int pos = 4;
  if (p->afc & 2) {
    int afLen = d[4];
    p->af.present = true;
    p->af.length = uint8_t(afLen);
    pos = 5;
    if (afLen > 183 || (p->afc == 2 && afLen != 183)) {
      // malformed; MPEG says afc==2 => length 183. Be lenient: clamp.
      if (afLen > 183) return false;
    }
    if (afLen > 0) {
      uint8_t flags = d[5];
      p->af.discontinuity = (flags & 0x80) != 0;
      p->af.randomAccess = (flags & 0x40) != 0;
      p->af.esPriority = (flags & 0x20) != 0;
      p->af.hasPcr = (flags & 0x10) != 0;
      p->af.hasOpcr = (flags & 0x08) != 0;
      p->af.hasSplicing = (flags & 0x04) != 0;
      p->af.hasPrivateData = (flags & 0x02) != 0;
      p->af.hasExtension = (flags & 0x01) != 0;
      int q = 6;
      const int end = 5 + afLen;
      if (p->af.hasPcr) {
        if (q + 6 > end) return false;
        int64_t base = (int64_t(d[q]) << 25) | (int64_t(d[q + 1]) << 17) | (int64_t(d[q + 2]) << 9) |
                       (int64_t(d[q + 3]) << 1) | (d[q + 4] >> 7);
        int ext = ((d[q + 4] & 1) << 8) | d[q + 5];
        p->af.pcr = base * 300 + ext;
        q += 6;
      }
      if (p->af.hasOpcr) {
        if (q + 6 > end) return false;
        int64_t base = (int64_t(d[q]) << 25) | (int64_t(d[q + 1]) << 17) | (int64_t(d[q + 2]) << 9) |
                       (int64_t(d[q + 3]) << 1) | (d[q + 4] >> 7);
        int ext = ((d[q + 4] & 1) << 8) | d[q + 5];
        p->af.opcr = base * 300 + ext;
        q += 6;
      }
      if (p->af.hasSplicing) {
        if (q + 1 > end) return false;
        p->af.spliceCountdown = int(int8_t(d[q]));
        q += 1;
      }
      if (p->af.hasPrivateData) {
        if (q + 1 > end) return false;
        int n = d[q];
        q += 1;
        if (q + n > end) return false;
        p->af.privateData = ByteView(d + q, size_t(n));
        q += n;
      }
      if (p->af.hasExtension) {
        if (q + 2 > end) return false;
        int extLen = d[q];
        int extEnd = q + 1 + extLen;
        if (extEnd > end) return false;
        uint8_t f = d[q + 1];
        int r = q + 2;
        if (f & 0x80) {  // ltw
          if (r + 2 > extEnd) return false;
          p->af.ltwValid = (d[r] & 0x80) != 0;
          p->af.ltwOffset = uint16_t(((d[r] & 0x7F) << 8) | d[r + 1]);
          r += 2;
        }
        if (f & 0x40) {  // piecewise rate
          if (r + 3 > extEnd) return false;
          p->af.piecewiseRateValid = true;
          p->af.piecewiseRate = ((uint32_t(d[r]) & 0x3F) << 16) | (uint32_t(d[r + 1]) << 8) | d[r + 2];
          r += 3;
        }
        if (f & 0x20) {  // seamless splice
          if (r + 5 > extEnd) return false;
          p->af.seamlessSpliceValid = true;
          p->af.spliceType = uint8_t(d[r] >> 4);
          int64_t dts = (int64_t(d[r] & 0x0E) << 29) | (int64_t(d[r + 1]) << 22) | (int64_t(d[r + 2] & 0xFE) << 14) |
                        (int64_t(d[r + 3]) << 7) | (d[r + 4] >> 1);
          p->af.dtsNextAu = dts;
          r += 5;
        }
      }
    }
    pos = 5 + afLen;
  }
  if (p->afc & 1) {
    if (pos > kTsPacketSize) return false;
    p->payload = d + pos;
    p->payloadSize = kTsPacketSize - pos;
  }
  return true;
}

// ---------------------------------------------------------------------------------------------- TsSync

bool TsSync::tryAcquire(size_t pos, int* size, int* offsetToSync) const {
  // Returns true if `acquireCount` consecutive sync bytes with a candidate packet size are found starting at pos.
  // offsetToSync tells how many bytes precede the first sync byte (4 for 192 when pos points to the timestamp).
  const size_t avail = buf_.size() - pos;
  const int need = opt_.acquireCount;
  auto check = [&](int sz) {
    if (avail < size_t(sz) * size_t(need - 1) + 1) return false;
    for (int k = 0; k < need; ++k)
      if (buf_[pos + size_t(k) * size_t(sz)] != kTsSyncByte) return false;
    return true;
  };
  if (buf_[pos] != kTsSyncByte) return false;
  if (opt_.forcedPacketSize) {
    if (!check(opt_.forcedPacketSize)) return false;
    *size = opt_.forcedPacketSize;
    *offsetToSync = 0;
    return true;
  }
  // Prefer 188, then 204, then 192 (sync byte at pos; for 192 we align on the sync byte and treat the preceding
  // 4 bytes as the prefix).
  if (check(kTsPacketSize)) {
    // 188 might also be 204/192 by coincidence; a 188 chain beats others.
    *size = kTsPacketSize;
    *offsetToSync = 0;
    return true;
  }
  if (check(kTsPacketSize204)) {
    *size = kTsPacketSize204;
    *offsetToSync = 0;
    return true;
  }
  if (check(kTsPacketSize192)) {
    *size = kTsPacketSize192;
    *offsetToSync = 0;
    return true;
  }
  return false;
}

void TsSync::compact() {
  if (rd_ == 0) return;
  if (rd_ >= buf_.size() && buf_.size() > 4096) {
    size_t keep = 4;
    size_t drop = buf_.size() - keep;
    buf_.erase(buf_.begin(), buf_.begin() + std::ptrdiff_t(drop));
    bufBase_ += int64_t(drop);
    rd_ -= drop;
    return;
  }
  if (rd_ > buf_.size() / 2 || buf_.size() > 65536) {
    // keep 4 bytes before the read position so a 192-byte packet prefix stays addressable
    size_t keep = rd_ >= 4 ? rd_ - 4 : 0;
    buf_.erase(buf_.begin(), buf_.begin() + std::ptrdiff_t(keep));
    bufBase_ += int64_t(keep);
    rd_ -= keep;
  }
}

void TsSync::feed(const uint8_t* data, size_t size) {
  if (!size) return;
  bytesIn_ += int64_t(size);
  buf_.insert(buf_.end(), data, data + size);
  for (;;) {
    if (!synced_) {
      // need at least acquireCount packets of the largest candidate size to decide
      const size_t needMin = size_t(opt_.forcedPacketSize ? opt_.forcedPacketSize : kTsPacketSize204) *
                                 size_t(opt_.acquireCount - 1) + 1;
      bool found = false;
      while (rd_ < buf_.size()) {
        if (buf_.size() - rd_ < needMin) break;  // wait for more data
        int sz = 0, off = 0;
        if (tryAcquire(rd_, &sz, &off)) {
          found = true;
          packetSize_ = sz;
          syncOffset_ = off;
          break;
        }
        ++rd_;
        ++skippedBytes_;
        ++skipSinceLoss_;
      }
      if (!found) break;
      synced_ = true;
      consecutiveBad_ = 0;
      if (sink_) sink_->onSyncAcquired(bufBase_ + int64_t(rd_), packetSize_, skipSinceLoss_);
      skipSinceLoss_ = 0;
    }
    // synced: emit whole packets
    const size_t ps = size_t(packetSize_);
    while (buf_.size() - rd_ >= ps) {
      const uint8_t* pkt = buf_.data() + rd_;
      bool ok = pkt[0] == kTsSyncByte;
      if (!ok) {
        ++syncByteErrors_;
        ++consecutiveBad_;
        if (consecutiveBad_ >= opt_.lossCount) {
          // sync loss: re-search from the first bad packet position
          synced_ = false;
          ++syncLossCount_;
          size_t firstBad = rd_ - ps * size_t(consecutiveBad_ - 1);
          if (sink_) sink_->onSyncLost(bufBase_ + int64_t(firstBad));
          // previous (consecutiveBad_-1) packets were already delivered flagged; restart search after first bad
          rd_ = firstBad + 1;
          skippedBytes_ += 1;
          skipSinceLoss_ = 1;
          consecutiveBad_ = 0;
          break;
        }
      } else {
        consecutiveBad_ = 0;
      }
      const uint8_t* prefix = nullptr;
      const uint8_t* sync = pkt;
      if (packetSize_ == kTsPacketSize192) {
        // we align on the sync byte; the 4 byte timestamp is in front of it (belongs to this packet in M2TS)
        if (rd_ >= 4) prefix = pkt - 4;
      }
      if (sink_) sink_->onTsPacket(sync, packetSize_, prefix, bufBase_ + int64_t(rd_), ok);
      ++packetsOut_;
      rd_ += ps;
    }
    if (synced_) break;  // not enough data for another packet
    // else loop again to re-acquire with the remaining data
    if (rd_ >= buf_.size()) break;
  }
  compact();
}

void TsSync::flush() {
  rd_ = buf_.size();
  compact();
}

void TsSync::reset() {
  buf_.clear();
  rd_ = 0;
  bufBase_ = 0;
  synced_ = false;
  packetSize_ = 0;
  syncOffset_ = 0;
  consecutiveBad_ = 0;
  bytesIn_ = 0;
  packetsOut_ = 0;
  skippedBytes_ = 0;
  skipSinceLoss_ = 0;
  syncLossCount_ = 0;
  syncByteErrors_ = 0;
}

}  // namespace ts
}  // namespace mats
