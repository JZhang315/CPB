#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mats {

// MSB-first bit reader with Exp-Golomb support. Reads past the end return 0 and set overrun().
class BitReader {
 public:
  BitReader() = default;
  BitReader(const uint8_t* data, size_t sizeBytes) : data_(data), sizeBits_(sizeBytes * 8) {}
  BitReader(const std::vector<uint8_t>& v) : BitReader(v.data(), v.size()) {}

  void reset(const uint8_t* data, size_t sizeBytes) {
    data_ = data;
    sizeBits_ = sizeBytes * 8;
    pos_ = 0;
    overrun_ = false;
  }

  size_t bitPos() const { return pos_; }
  size_t bytePos() const { return pos_ / 8; }
  size_t sizeBits() const { return sizeBits_; }
  size_t sizeBytes() const { return sizeBits_ / 8; }
  size_t bitsLeft() const { return pos_ < sizeBits_ ? sizeBits_ - pos_ : 0; }
  bool eof() const { return pos_ >= sizeBits_; }
  bool overrun() const { return overrun_; }
  bool isByteAligned() const { return (pos_ & 7) == 0; }
  const uint8_t* data() const { return data_; }
  const uint8_t* currentBytePtr() const { return data_ + bytePos(); }

  bool bit() { return u(1) != 0; }
  bool flag() { return u(1) != 0; }

  // Reads n bits (0..32).
  uint32_t u(int n) {
    if (n <= 0) return 0;
    if (n > 32) n = 32;
    uint32_t v = 0;
    for (int i = 0; i < n; ++i) v = (v << 1) | readBit();
    return v;
  }
  // Reads n bits (0..64).
  uint64_t u64(int n) {
    if (n <= 32) return u(n);
    uint64_t hi = u(n - 32);
    uint64_t lo = u(32);
    return (hi << 32) | lo;
  }
  int32_t i(int n) {  // two's complement signed of n bits
    uint32_t v = u(n);
    if (n > 0 && n < 32 && (v & (1u << (n - 1)))) return int32_t(v) - int32_t(1u << n);
    return int32_t(v);
  }
  uint32_t peek(int n) const {
    BitReader copy = *this;
    return copy.u(n);
  }
  // Unsigned Exp-Golomb ue(v); returns UINT32_MAX on malformed (>32 leading zeros).
  uint32_t ue() {
    int leadingZeros = 0;
    while (readBit() == 0) {
      if (++leadingZeros > 32 || overrun_) {
        overrun_ = true;
        return UINT32_MAX;
      }
    }
    if (leadingZeros == 0) return 0;
    uint64_t v = (uint64_t(1) << leadingZeros) - 1 + u64(leadingZeros);
    return v > UINT32_MAX ? UINT32_MAX : uint32_t(v);
  }
  int32_t se() {
    uint32_t k = ue();
    if (k == UINT32_MAX) return 0;
    int64_t v = (k + 1) / 2;
    return int32_t((k & 1) ? v : -v);
  }
  // Truncated-ue (unary) used in HEVC/VVC for some fields: te(v) when range > 1 -> ue(), else !bit
  uint32_t te(uint32_t maxValue) { return maxValue > 1 ? ue() : (readBit() ? 0u : 1u); }

  void skip(size_t nbits) {
    pos_ += nbits;
    if (pos_ > sizeBits_) {
      pos_ = sizeBits_;
      overrun_ = true;
    }
  }
  void skipBytes(size_t n) { skip(n * 8); }
  void byteAlign() {
    if (pos_ & 7) skip(8 - (pos_ & 7));
  }
  void seekBit(size_t bitPos) {
    pos_ = bitPos <= sizeBits_ ? bitPos : sizeBits_;
  }
  void seekByte(size_t bytePos) { seekBit(bytePos * 8); }

  // H.264 / HEVC more_rbsp_data(): true if there is more data before the rbsp_trailing_bits.
  bool moreRbspData() const {
    if (pos_ >= sizeBits_) return false;
    // find last 1 bit in the buffer
    size_t lastByte = sizeBits_ / 8;
    while (lastByte > 0 && data_[lastByte - 1] == 0) --lastByte;
    if (lastByte == 0) return false;
    uint8_t b = data_[lastByte - 1];
    int trailing = 0;
    while (((b >> trailing) & 1) == 0) ++trailing;
    size_t lastOneBitPos = (lastByte - 1) * 8 + (7 - trailing);
    return pos_ < lastOneBitPos;
  }

 private:
  uint32_t readBit() {
    if (pos_ >= sizeBits_) {
      overrun_ = true;
      return 0;
    }
    uint32_t b = (data_[pos_ >> 3] >> (7 - (pos_ & 7))) & 1u;
    ++pos_;
    return b;
  }

  const uint8_t* data_ = nullptr;
  size_t sizeBits_ = 0;
  size_t pos_ = 0;
  bool overrun_ = false;
};

// Removes emulation prevention bytes (00 00 03 -> 00 00) from a NAL unit payload.
std::vector<uint8_t> removeEmulationPrevention(const uint8_t* data, size_t size);

// MSB-first bit writer (used by tests / section builders / SNMP BER encoding helpers).
class BitWriter {
 public:
  void u(int n, uint64_t value) {
    for (int i = n - 1; i >= 0; --i) putBit((value >> i) & 1);
  }
  void ue(uint32_t v) {
    uint64_t x = uint64_t(v) + 1;
    int len = 0;
    for (uint64_t t = x; t > 1; t >>= 1) ++len;
    u(len, 0);
    u(len + 1, x);
  }
  void se(int32_t v) { ue(v > 0 ? uint32_t(2 * int64_t(v) - 1) : uint32_t(-2 * int64_t(v))); }
  void byteAlign(uint32_t fill = 0) {
    while (bitCount_ & 7) putBit(fill);
  }
  void bytes(const uint8_t* d, size_t n) {
    byteAlign();
    buf_.insert(buf_.end(), d, d + n);
    bitCount_ += n * 8;
  }
  const std::vector<uint8_t>& data() const { return buf_; }
  std::vector<uint8_t> take() {
    std::vector<uint8_t> r = std::move(buf_);
    buf_.clear();
    bitCount_ = 0;
    return r;
  }
  size_t bitCount() const { return bitCount_; }

 private:
  void putBit(uint64_t b) {
    if ((bitCount_ & 7) == 0) buf_.push_back(0);
    if (b) buf_.back() |= uint8_t(0x80 >> (bitCount_ & 7));
    ++bitCount_;
  }
  std::vector<uint8_t> buf_;
  size_t bitCount_ = 0;
};

}  // namespace mats
