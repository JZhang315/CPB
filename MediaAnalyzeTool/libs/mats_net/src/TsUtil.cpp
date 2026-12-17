#include "TsUtil.h"

namespace mats {
namespace net {
namespace detail {

int detectTsPacketSize(const uint8_t* data, size_t size, size_t* syncOffset) {
  static const int kSizes[] = {188, 192, 204};
  for (int ps : kSizes) {
    size_t limit = size_t(ps) < size ? size_t(ps) : size;
    for (size_t off = 0; off < limit; ++off) {
      if (data[off] != kTsSyncByte) continue;
      int matches = 0;
      size_t pos = off;
      bool ok = true;
      while (pos < size && matches < 8) {
        if (data[pos] != kTsSyncByte) {
          ok = false;
          break;
        }
        ++matches;
        pos += size_t(ps);
      }
      // 192-byte packets start with a 4 byte timestamp: sync byte sits at offset 4 of each packet.
      if (ok && matches >= 2) {
        if (syncOffset) *syncOffset = off;
        return ps;
      }
    }
  }
  return 0;
}

bool extractPcr(const uint8_t* p, int packetSize, int* pid, int64_t* pcr) {
  if (packetSize < 188 || p[0] != kTsSyncByte) return false;
  int afc = (p[3] >> 4) & 3;
  if (!(afc & 2)) return false;
  int afLen = p[4];
  if (afLen < 7 || 5 + afLen > 188) return false;
  if (!(p[5] & 0x10)) return false;  // PCR_flag
  const uint8_t* b = p + 6;
  int64_t base = (int64_t(b[0]) << 25) | (int64_t(b[1]) << 17) | (int64_t(b[2]) << 9) | (int64_t(b[3]) << 1) |
                 (int64_t(b[4]) >> 7);
  int64_t ext = (int64_t(b[4] & 1) << 8) | int64_t(b[5]);
  if (pid) *pid = ((p[1] & 0x1F) << 8) | p[2];
  if (pcr) *pcr = base * 300 + ext;
  return true;
}

int tsPacketSizeForLength(size_t size) {
  if (size == 0) return 0;
  if (size % 188 == 0) return 188;
  if (size % 204 == 0) return 204;
  if (size % 192 == 0) return 192;
  return 0;
}

ContentHint hintForPayload(const uint8_t* data, size_t size) {
  int ps = tsPacketSizeForLength(size);
  if (ps == 0 || size < size_t(ps)) return ContentHint::Unknown;
  size_t off = ps == 192 ? 4 : 0;
  if (data[off] != kTsSyncByte) {
    if (ps == 192 && data[0] == kTsSyncByte) off = 0;  // 192 with trailing timestamp
    else return ContentHint::Unknown;
  }
  if (size >= size_t(ps) * 2 && data[off + size_t(ps)] != kTsSyncByte) return ContentHint::Unknown;
  return ContentHint::TS;
}

}  // namespace detail
}  // namespace net
}  // namespace mats
