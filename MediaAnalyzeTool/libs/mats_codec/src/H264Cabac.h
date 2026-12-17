#pragma once
// H.264 CABAC arithmetic decoding engine (ITU-T H.264 9.3.1.2, 9.3.3.2) with per-bin information cost accounting.
// Internal header.
#include <cstddef>
#include <cstdint>

#include "H264CabacTables.h"

namespace mats {
namespace codec {
namespace h264 {

// Context state: (pStateIdx << 1) | valMPS.
using CabacState = uint8_t;

// Initialises the 1024 context variables (9.3.1.1). sliceQp = SliceQPY (clipped to 0..51 here).
void initCabacContexts(CabacState* states, bool intraSlice, int cabacInitIdc, int sliceQp);

// Information cost tables in 1/65536 bit units: -log2(p) of decoding the MPS / LPS in state pStateIdx.
extern const uint32_t* const kCabacCostMps;
extern const uint32_t* const kCabacCostLps;
constexpr double kCabacCostScale = 65536.0;
uint32_t cabacTerminateCost(uint32_t range, bool one);

class CabacEngine {
 public:
  // Starts decoding at byte position bytePos of data (size bytes; reads beyond return zero bytes).
  void init(const uint8_t* data, size_t size, size_t bytePos) {
    data_ = data;
    size_ = size;
    pos_ = bytePos;
    value_ = 0;
    bits_ = -9;
    range_ = 510;
    overrunBytes_ = 0;
    refill();
  }

  int decodeDecision(CabacState& st) {
    const unsigned s = st >> 1;
    unsigned mps = st & 1u;
    const uint32_t lps = kRangeTabLps[s][(range_ >> 6) & 3];
    range_ -= lps;
    const uint64_t scaled = uint64_t(range_) << bits_;
    if (value_ < scaled) {
      if (accounting_) cost_[cls_] += kCabacCostMps[s];
      st = CabacState((unsigned(kTransIdxMps[s]) << 1) | mps);
      if (range_ < 256) {
        range_ <<= 1;
        if (--bits_ < 0) refill();
      }
      ++bins_[cls_];
      return int(mps);
    }
    value_ -= scaled;
    if (accounting_) cost_[cls_] += kCabacCostLps[s];
    const int bin = int(mps ^ 1u);
    if (s == 0) mps ^= 1u;
    st = CabacState((unsigned(kTransIdxLps[s]) << 1) | mps);
    int shift = 0;
    uint32_t r = lps;
    while (r < 256) {
      r <<= 1;
      ++shift;
    }
    range_ = r;
    bits_ -= shift;
    if (bits_ < 0) refill();
    ++bins_[cls_];
    return bin;
  }

  int decodeBypass() {
    if (--bits_ < 0) refill();
    if (accounting_) cost_[cls_] += 65536u;
    ++bins_[cls_];
    const uint64_t scaled = uint64_t(range_) << bits_;
    if (value_ >= scaled) {
      value_ -= scaled;
      return 1;
    }
    return 0;
  }

  int decodeTerminate() {
    range_ -= 2;
    const uint64_t scaled = uint64_t(range_) << bits_;
    ++bins_[cls_];
    if (value_ >= scaled) {
      if (accounting_) cost_[cls_] += cabacTerminateCost(range_ + 2, true);
      return 1;
    }
    if (accounting_) cost_[cls_] += cabacTerminateCost(range_ + 2, false);
    if (range_ < 256) {
      range_ <<= 1;
      if (--bits_ < 0) refill();
    }
    return 0;
  }

  // Bit position of the decoder model (bits read into codIOffset) relative to the start of data.
  uint64_t bitPos() const { return uint64_t(pos_) * 8 - uint64_t(bits_); }
  // True when the decoder model position is beyond the data end.
  bool overrun() const { return bitPos() > uint64_t(size_) * 8; }

  // Accounting.
  void setClass(int c) { cls_ = c; }
  int cls() const { return cls_; }
  void setAccounting(bool on) { accounting_ = on; }
  uint64_t* costs() { return cost_; }
  uint64_t* bins() { return bins_; }
  void clearAccounting() {
    for (int i = 0; i < kMaxClasses; ++i) cost_[i] = bins_[i] = 0;
  }
  static constexpr int kMaxClasses = 20;

 private:
  void refill() {
    while (bits_ < 24) {
      uint8_t b = 0;
      if (pos_ < size_) b = data_[pos_];
      else ++overrunBytes_;
      ++pos_;
      value_ = (value_ << 8) | b;
      bits_ += 8;
    }
  }

  const uint8_t* data_ = nullptr;
  size_t size_ = 0;
  size_t pos_ = 0;          // next byte to load
  uint64_t value_ = 0;      // codIOffset << bits_ | look-ahead bits
  int bits_ = 0;            // look-ahead bits below the 9 bit offset
  uint32_t range_ = 510;
  size_t overrunBytes_ = 0;
  int cls_ = 0;
  bool accounting_ = true;
  uint64_t cost_[kMaxClasses] = {};
  uint64_t bins_[kMaxClasses] = {};
};

}  // namespace h264
}  // namespace codec
}  // namespace mats
