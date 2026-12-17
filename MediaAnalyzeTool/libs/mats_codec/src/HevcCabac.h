#pragma once
// HEVC CABAC (ITU-T H.265 clause 9.3): context tables / initialisation and the arithmetic decoding engine
// (decision, bypass, terminate) with bit position tracking and per syntax element bin cost accounting.
// Internal header of mats_codec.
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "mats/codec/HevcBlockInfo.h"

namespace mats {
namespace codec {
namespace hevc {

// Context index layout (offsets into the context state array). Same order as the init value tables.
enum CtxOffset : int {
  kCtxSaoMerge = 0,
  kCtxSaoTypeIdx = 1,
  kCtxSplitCu = 2,               // 3
  kCtxTransquantBypass = 5,
  kCtxSkip = 6,                  // 3
  kCtxCuQpDelta = 9,             // 2 used
  kCtxPredMode = 12,
  kCtxPartMode = 13,             // 4
  kCtxPrevIntraLuma = 17,
  kCtxIntraChroma = 18,          // 1 used
  kCtxMergeFlag = 20,
  kCtxMergeIdx = 21,
  kCtxInterPredIdc = 22,         // 5
  kCtxRefIdx = 27,               // 2 (shared by both lists)
  kCtxAbsMvd = 31,               // [0] greater0, [1] greater1 (shared by both lists)
  kCtxMvpFlag = 35,
  kCtxRqtRootCbf = 36,
  kCtxSplitTransform = 37,       // 3
  kCtxCbfLuma = 40,              // 2
  kCtxCbfChroma = 42,            // 5
  kCtxTransformSkip = 47,        // 2 (luma, chroma)
  kCtxExplicitRdpcm = 49,        // 2
  kCtxExplicitRdpcmDir = 51,     // 2
  kCtxLastX = 53,                // 18
  kCtxLastY = 71,                // 18
  kCtxCsbf = 89,                 // 4
  kCtxSig = 93,                  // 44 (42 + 2 transform_skip_context)
  kCtxGt1 = 137,                 // 24
  kCtxGt2 = 161,                 // 6
  kCtxLog2ResScale = 167,        // 8
  kCtxResScaleSign = 175,        // 2
  kCtxChromaQpOffsetFlag = 177,
  kCtxChromaQpOffsetIdx = 178,
  kNumCtx = 179
};

// Context state: (pStateIdx << 1) | valMps.
struct CabacContexts {
  uint8_t state[kNumCtx];
  uint8_t statCoeff[4];          // persistent_rice_adaptation StatCoeff
};

// initType: 0 (I), 1, 2 (9.3.2.2). sliceQpY is clipped to 0..51.
void initContexts(CabacContexts* ctx, int initType, int sliceQpY);
int cabacInitType(int sliceType, bool cabacInitFlag);

struct CabacTables {
  uint8_t rangeLps[64][4];
  uint8_t transIdxLps[64];
  uint8_t renorm[32];
  float costMps[64];
  float costLps[64];
};
const CabacTables& cabacTables();

using SE = HevcSyntaxElement;

// Arithmetic decoding engine. Reads bytes from [data, data + size); bytes past the end read as 0 and are
// counted (overrunBytes()) so corrupted input can never read out of bounds.
class CabacEngine {
 public:
  void setStats(HevcSyntaxBits* stats) { stats_ = stats; }

  // 9.3.2.5: initialisation of the arithmetic decoding engine at byte `startByte`.
  void start(const uint8_t* data, size_t size, size_t startByte) {
    data_ = data;
    size_ = size;
    pos_ = startByte;
    overrun_ = 0;
    range_ = 510;
    bitsNeeded_ = -8;
    value_ = (uint32_t(readByte()) << 8);
    value_ |= readByte();
  }

  // Bit position of the 9.3.4.3 reference decoder model (bits consumed), absolute in the buffer.
  uint64_t bitPos() const { return uint64_t(pos_) * 8 + uint64_t(int64_t(bitsNeeded_) + 1); }
  size_t overrunBytes() const { return overrun_; }
  bool overrun() const { return overrun_ > 2; }  // two bytes of look-ahead are legitimately read past the end
  const uint8_t* data() const { return data_; }
  size_t size() const { return size_; }

  int decodeBin(uint8_t& st, SE e) {
    const CabacTables& t = tables();
    int pState = st >> 1;
    int mps = st & 1;
    uint32_t lps = t.rangeLps[pState][(range_ >> 6) & 3];
    range_ -= lps;
    uint32_t scaledRange = range_ << 7;
    int bin;
    if (value_ < scaledRange) {
      bin = mps;
      if (stats_) account(e, t.costMps[pState]);
      if (pState < 62) st = uint8_t(((pState + 1) << 1) | mps);
      if (scaledRange < (256u << 7)) {
        range_ = scaledRange >> 6;
        value_ <<= 1;
        if (++bitsNeeded_ == 0) {
          bitsNeeded_ = -8;
          value_ |= readByte();
        }
      }
    } else {
      bin = 1 - mps;
      if (stats_) account(e, t.costLps[pState]);
      int numBits = t.renorm[lps >> 3];
      value_ = (value_ - scaledRange) << numBits;
      range_ = lps << numBits;
      if (pState == 0) mps = 1 - mps;
      st = uint8_t((t.transIdxLps[pState] << 1) | mps);
      bitsNeeded_ += numBits;
      if (bitsNeeded_ >= 0) {
        value_ |= uint32_t(readByte()) << bitsNeeded_;
        bitsNeeded_ -= 8;
      }
    }
    return bin;
  }

  int decodeBypass(SE e) {
    value_ <<= 1;
    if (++bitsNeeded_ >= 0) {
      bitsNeeded_ = -8;
      value_ |= readByte();
    }
    if (stats_) account(e, 1.0f);
    uint32_t scaledRange = range_ << 7;
    if (value_ >= scaledRange) {
      value_ -= scaledRange;
      return 1;
    }
    return 0;
  }

  uint32_t decodeBypassBits(int n, SE e) {
    uint32_t v = 0;
    for (int i = 0; i < n; ++i) v = (v << 1) | uint32_t(decodeBypass(e));
    return v;
  }

  int decodeTerminate(SE e);

 private:
  static const CabacTables& tables() { return cabacTables(); }
  uint8_t readByte() {
    if (pos_ < size_) return data_[pos_++];
    ++pos_;
    ++overrun_;
    return 0;
  }
  void account(SE e, float cost) {
    size_t i = size_t(e);
    ++stats_->bins[i];
    stats_->bits[i] += double(cost);
  }

  const uint8_t* data_ = nullptr;
  size_t size_ = 0;
  size_t pos_ = 0;
  size_t overrun_ = 0;
  uint32_t range_ = 510;
  uint32_t value_ = 0;
  int bitsNeeded_ = -8;
  HevcSyntaxBits* stats_ = nullptr;
};

}  // namespace hevc
}  // namespace codec
}  // namespace mats
