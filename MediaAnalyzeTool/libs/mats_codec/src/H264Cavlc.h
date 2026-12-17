#pragma once
// H.264 slice data bit reader (Exp-Golomb) and CAVLC residual_block_cavlc() parsing (ITU-T H.264 9.2). Internal.
#include <cstddef>
#include <cstdint>
#include <vector>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace mats {
namespace codec {
namespace h264 {

inline int countLeadingZeros32(uint32_t v) {
  if (v == 0) return 32;
#if defined(_MSC_VER)
  unsigned long idx = 0;
  _BitScanReverse(&idx, v);
  return 31 - int(idx);
#else
  return __builtin_clz(v);
#endif
}

// MSB first reader over a zero padded RBSP copy (kPadding bytes after the payload), so peeks never need bounds
// checks. Reads beyond the payload return zero bits; overrun() reports them.
class BitStream {
 public:
  static constexpr size_t kPadding = 16;

  void reset(const uint8_t* rbsp, size_t size) {
    buf_.assign(rbsp, rbsp + size);
    buf_.resize(size + kPadding, 0);
    sizeBits_ = uint64_t(size) * 8;
    pos_ = 0;
  }
  const uint8_t* data() const { return buf_.data(); }
  size_t sizeBytes() const { return buf_.size() - kPadding; }
  uint64_t sizeBits() const { return sizeBits_; }
  uint64_t pos() const { return pos_; }
  void seek(uint64_t bitPos) { pos_ = bitPos; }
  bool overrun() const { return pos_ > sizeBits_; }
  bool byteAligned() const { return (pos_ & 7) == 0; }

  // n in 1..32
  uint32_t peek(int n) const {
    uint64_t byte = pos_ >> 3;
    if (byte + 8 > buf_.size()) return slowPeek(n);
    const uint8_t* p = buf_.data() + byte;
    uint64_t v = (uint64_t(p[0]) << 56) | (uint64_t(p[1]) << 48) | (uint64_t(p[2]) << 40) | (uint64_t(p[3]) << 32) |
                 (uint64_t(p[4]) << 24) | (uint64_t(p[5]) << 16) | (uint64_t(p[6]) << 8) | uint64_t(p[7]);
    v <<= (pos_ & 7);
    return uint32_t(v >> (64 - n));
  }
  void skip(int n) { pos_ += uint64_t(n); }
  uint32_t read(int n) {
    if (n <= 0) return 0;
    uint32_t v = peek(n);
    pos_ += uint64_t(n);
    return v;
  }
  uint32_t bit() { return read(1); }
  // ue(v). Returns UINT32_MAX (and moves to the end) for codes with more than 31 leading zeros.
  uint32_t ue() {
    uint32_t v = peek(32);
    int lz = countLeadingZeros32(v);
    if (lz < 16) {
      // code fits in 32 bits: lz zeros, 1, lz bits
      int len = 2 * lz + 1;
      pos_ += uint64_t(len);
      return (v >> (32 - len)) - 1;
    }
    if (lz >= 32) {
      pos_ = sizeBits_ + 1;
      return UINT32_MAX;
    }
    pos_ += uint64_t(lz) + 1;
    uint64_t suffix = read(lz);
    uint64_t r = (uint64_t(1) << lz) - 1 + suffix;
    return r > 0xFFFFFFFEu ? 0xFFFFFFFEu : uint32_t(r);
  }
  int32_t se() {
    uint32_t k = ue();
    if (k == UINT32_MAX) return 0;
    int64_t v = (int64_t(k) + 1) / 2;
    return int32_t((k & 1) ? v : -v);
  }
  // te(v) with range > 0.
  uint32_t te(uint32_t range) { return range > 1 ? ue() : (bit() ^ 1u); }

 private:
  uint32_t slowPeek(int n) const {
    uint32_t v = 0;
    uint64_t p = pos_;
    for (int i = 0; i < n; ++i, ++p) {
      uint64_t byte = p >> 3;
      uint32_t b = byte < buf_.size() ? (buf_[size_t(byte)] >> (7 - (p & 7))) & 1u : 0u;
      v = (v << 1) | b;
    }
    return v;
  }
  std::vector<uint8_t> buf_;
  uint64_t sizeBits_ = 0;
  uint64_t pos_ = 0;
};

// Two level VLC lookup table.
class VlcTable {
 public:
  struct Code {
    uint32_t code;
    int len;
    int value;
  };
  void build(const std::vector<Code>& codes, int firstBits);
  // Returns the value or -1 for an invalid code.
  int decode(BitStream& bs) const {
    const Entry& e = table_[bs.peek(firstBits_)];
    if (e.len > 0) {
      bs.skip(e.len);
      return e.value;
    }
    if (e.len == 0) return -1;
    bs.skip(firstBits_);
    const Entry& e2 = table_[size_t(e.value) + bs.peek(-e.len)];
    if (e2.len <= 0) return -1;
    bs.skip(e2.len);
    return e2.value;
  }

 private:
  struct Entry {
    int16_t value = -1;
    int8_t len = 0;   // > 0: code length (or remaining length in a sub table); < 0: sub table with -len index bits
  };
  int firstBits_ = 8;
  std::vector<Entry> table_;
};

// Bit counters for the CAVLC residual syntax classes.
struct CavlcResidualBits {
  uint64_t token = 0, map = 0, level = 0;
  uint64_t tokenCount = 0, mapCount = 0, levelCount = 0;
};

// residual_block_cavlc() for one block. nC >= 0: luma style table selection, -1: chroma DC 4:2:0, -2: chroma DC 4:2:2.
// Returns TotalCoeff (0..maxNumCoeff) or -1 on a syntax error. Coefficient values are parsed and discarded.
int readResidualBlockCavlc(BitStream& bs, int nC, int maxNumCoeff, CavlcResidualBits* bits);

// coded_block_pattern me(v) mapping (Table 9-4). chromaArrayType 1/2 use the 48 entry tables, 0/3 the 16 entry ones.
// Returns -1 for an out of range codeNum.
int mapCodedBlockPattern(uint32_t codeNum, bool intra, int chromaArrayType);

}  // namespace h264
}  // namespace codec
}  // namespace mats
