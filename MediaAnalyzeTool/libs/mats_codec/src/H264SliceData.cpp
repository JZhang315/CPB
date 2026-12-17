// H.264 slice_data() / macroblock_layer() parsing (ITU-T H.264 7.3.4, 7.3.5, 9.2, 9.3) without reconstruction.
#include "H264SliceData.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace mats {
namespace codec {
namespace h264 {

namespace {

inline int clip3(int lo, int hi, int v) { return v < lo ? lo : (v > hi ? hi : v); }
inline int16_t wrap16(int v) { return int16_t(uint16_t(uint32_t(v) & 0xFFFFu)); }

// Partition shape tables of P / B macroblock types (unified index - kH264MbPFirst / kH264MbBFirst).
// pred: 1 = Pred_L0, 2 = Pred_L1, 3 = BiPred, 4 = Direct.
struct InterMbDesc {
  uint8_t parts, w, h, pred0, pred1;
};
const InterMbDesc kPMbDesc[5] = {{1, 16, 16, 1, 0}, {2, 16, 8, 1, 1}, {2, 8, 16, 1, 1}, {4, 8, 8, 0, 0}, {4, 8, 8, 0, 0}};
const InterMbDesc kBMbDesc[23] = {
    {1, 16, 16, 4, 0}, {1, 16, 16, 1, 0}, {1, 16, 16, 2, 0}, {1, 16, 16, 3, 0},  // 0..3
    {2, 16, 8, 1, 1},  {2, 8, 16, 1, 1},  {2, 16, 8, 2, 2},  {2, 8, 16, 2, 2},   // 4..7
    {2, 16, 8, 1, 2},  {2, 8, 16, 1, 2},  {2, 16, 8, 2, 1},  {2, 8, 16, 2, 1},   // 8..11
    {2, 16, 8, 1, 3},  {2, 8, 16, 1, 3},  {2, 16, 8, 2, 3},  {2, 8, 16, 2, 3},   // 12..15
    {2, 16, 8, 3, 1},  {2, 8, 16, 3, 1},  {2, 16, 8, 3, 2},  {2, 8, 16, 3, 2},   // 16..19
    {2, 16, 8, 3, 3},  {2, 8, 16, 3, 3},  {4, 8, 8, 0, 0}};                      // 20..22
struct SubMbDesc {
  uint8_t parts, w, h, pred;
};
const SubMbDesc kPSubDesc[4] = {{1, 8, 8, 1}, {2, 8, 4, 1}, {2, 4, 8, 1}, {4, 4, 4, 1}};
const SubMbDesc kBSubDesc[13] = {{4, 4, 4, 4}, {1, 8, 8, 1}, {1, 8, 8, 2}, {1, 8, 8, 3}, {2, 8, 4, 1},
                                 {2, 4, 8, 1}, {2, 8, 4, 2}, {2, 4, 8, 2}, {2, 8, 4, 3}, {2, 4, 8, 3},
                                 {4, 4, 4, 1}, {4, 4, 4, 2}, {4, 4, 4, 3}};

const InterMbDesc& interDesc(int unified) {
  if (unified >= kH264MbBFirst && unified <= kH264MbB8x8) return kBMbDesc[unified - kH264MbBFirst];
  return kPMbDesc[clip3(0, 4, unified - kH264MbPFirst)];
}

// luma4x4BlkIdx -> 4x4 raster index
const uint8_t kBlkToRaster[16] = {0, 1, 4, 5, 2, 3, 6, 7, 8, 9, 12, 13, 10, 11, 14, 15};

// CABAC ctxIdxOffset + ctxBlockCatOffset per ctxBlockCat (0..13).
const int kCbfBase[14] = {85, 89, 93, 97, 101, 1012, 460, 464, 468, 1016, 472, 476, 480, 1020};
const int kSigBase[2][14] = {
    {105 + 0, 105 + 15, 105 + 29, 105 + 44, 105 + 47, 402, 484 + 0, 484 + 15, 484 + 29, 660, 528 + 0, 528 + 15, 528 + 29, 718},
    {277 + 0, 277 + 15, 277 + 29, 277 + 44, 277 + 47, 436, 776 + 0, 776 + 15, 776 + 29, 675, 820 + 0, 820 + 15, 820 + 29, 733}};
const int kLastBase[2][14] = {
    {166 + 0, 166 + 15, 166 + 29, 166 + 44, 166 + 47, 417, 572 + 0, 572 + 15, 572 + 29, 690, 616 + 0, 616 + 15, 616 + 29, 748},
    {338 + 0, 338 + 15, 338 + 29, 338 + 44, 338 + 47, 451, 864 + 0, 864 + 15, 864 + 29, 699, 908 + 0, 908 + 15, 908 + 29, 757}};
const int kAbsBase[14] = {227 + 0, 227 + 10, 227 + 20, 227 + 30, 227 + 39, 426, 952 + 0,
                          952 + 10, 952 + 20, 708, 982 + 0, 982 + 10, 982 + 20, 766};
const uint8_t kSig8x8Inc[2][63] = {
    {0,  1,  2,  3,  4,  5,  5,  4,  4,  3,  3,  4,  4,  4,  5,  5, 4,  4,  4,  4,  3,  3,  6,  7,  7,  7,  8, 9,
     10, 9,  8,  7,  7,  6,  11, 12, 13, 11, 6,  7,  8,  9,  14, 10, 9, 8,  6,  11, 12, 13, 11, 6,  9,  14, 10, 9,
     11, 12, 13, 11, 14, 10, 12},
    {0, 1,  1,  2,  2,  3,  3,  4,  5,  6,  7,  7,  7,  8,  4,  5,  6,  9,  10, 10, 8,  11, 12, 11, 9,  9,  10, 10,
     8, 11, 12, 11, 9,  9,  10, 10, 8,  11, 12, 11, 9,  9,  10, 10, 8,  13, 13, 9,  9,  10, 10, 8,  13, 13, 9,  9,
     10, 10, 14, 14, 14, 14, 14}};
// ctxBlockCat per plane: [kind][plane], kind 0 DC16, 1 AC16, 2 4x4, 3 8x8
const int kCatByPlane[4][3] = {{0, 6, 10}, {1, 7, 11}, {2, 8, 12}, {5, 9, 13}};

}  // namespace

int chromaQp(int qpY, int offset, int qpBdOffsetC) {
  static const int8_t kTab[22] = {29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36, 36, 37, 37, 37, 38, 38, 38, 39, 39, 39, 39};
  int qPI = clip3(-qpBdOffsetC, 51, qpY + offset);
  return qPI < 30 ? qPI : kTab[qPI - 30];
}

// ------------------------------------------------------------------------------------------------ slice level

bool SliceDecoder::fail(const std::string& msg) {
  if (!failed_) {
    failed_ = true;
    error_ = msg + " (mb " + std::to_string(curAddr_) + ")";
  }
  return false;
}

int SliceDecoder::nextMbAddress(int n) const {
  if (pic_->mbToSliceGroup.empty()) return n + 1;
  int i = n + 1;
  const int32_t g = pic_->mbToSliceGroup[size_t(n)];
  while (i < pic_->picSizeInMbs && pic_->mbToSliceGroup[size_t(i)] != g) ++i;
  return i;
}

bool SliceDecoder::moreRbspData() const { return bs_.pos() < lastOneBit_; }

void SliceDecoder::cls(H264SyntaxClass c) {
  if (isCabac_) {
    cabac_.setClass(int(c));
    return;
  }
  const uint64_t p = bs_.pos();
  classBitsCavlc_[int(curClass_)] += p - classStart_;
  classStart_ = p;
  curClass_ = c;
  classBinsCavlc_[int(c)]++;
}

bool SliceDecoder::decode(PictureState& pic, const SliceSetup& setup, H264SliceBlockInfo* info, H264BlockStats* stats) {
  pic_ = &pic;
  setup_ = &setup;
  sh_ = setup.sh;
  sps_ = pic.sps;
  pps_ = pic.pps;
  info_ = info;
  stats_ = stats;
  failed_ = false;
  error_.clear();
  mbsParsed_ = 0;
  sliceType_ = sh_->sliceTypeMod5();
  isI_ = sliceType_ == 2 || sliceType_ == 4;
  isP_ = sliceType_ == 0 || sliceType_ == 3;
  isB_ = sliceType_ == 1;
  sliceNum_ = setup.sliceIndex;
  isCabac_ = pps_->entropyCodingMode;
  curAddr_ = int(sh_->firstMbInSlice) * (pic.mbaff ? 2 : 1);
  cabacBottomSkipKnown_ = false;
  cabacBottomFieldRead_ = false;
  bs_.reset(setup.rbsp, setup.rbspSize);
  // rbsp_stop_one_bit position
  size_t last = setup.rbspSize;
  while (last > 0 && setup.rbsp[last - 1] == 0) --last;
  if (last == 0) return fail("slice NAL unit without rbsp_stop_one_bit");
  {
    uint8_t b = setup.rbsp[last - 1];
    int trailing = 0;
    while (((b >> trailing) & 1) == 0) ++trailing;
    lastOneBit_ = uint64_t(last - 1) * 8 + uint64_t(7 - trailing);
  }
  info->dataBitPos = sh_->headerBits;
  info->rbspBits = lastOneBit_ + 1;
  if (sh_->headerBits >= lastOneBit_ + 1) return fail("slice header extends beyond the NAL unit");
  bs_.seek(sh_->headerBits);
  qp_ = sh_->sliceQp;
  prevQpDeltaNonZero_ = false;
  std::memset(classBitsCavlc_, 0, sizeof(classBitsCavlc_));
  std::memset(classBinsCavlc_, 0, sizeof(classBinsCavlc_));
  residualBits_ = CavlcResidualBits();
  curClass_ = H264SyntaxClass::MbSkip;
  classStart_ = bs_.pos();

  bool ok;
  uint64_t endPos;
  if (isCabac_) {
    cabac_.clearAccounting();
    cabac_.setAccounting(setup.estimateBits);
    ok = decodeCabacSlice();
    endPos = (ok && info->synced) ? lastOneBit_ + 1 : cabac_.bitPos();
    const uint64_t* c = cabac_.costs();
    const uint64_t* b = cabac_.bins();
    for (int i = 0; i < kH264SyntaxClassCount; ++i) {
      stats->classBits[size_t(i)] += double(c[i]) / kCabacCostScale;
      stats->classBins[size_t(i)] += b[i];
    }
  } else {
    ok = decodeCavlcSlice();
    endPos = bs_.pos();
    cls(H264SyntaxClass::MbSkip);   // flush
    classBinsCavlc_[int(H264SyntaxClass::MbSkip)]--;
    classBitsCavlc_[int(H264SyntaxClass::CoeffToken)] += residualBits_.token;
    classBitsCavlc_[int(H264SyntaxClass::CoeffMap)] += residualBits_.map;
    classBitsCavlc_[int(H264SyntaxClass::CoeffLevel)] += residualBits_.level;
    classBinsCavlc_[int(H264SyntaxClass::CoeffToken)] += residualBits_.tokenCount;
    classBinsCavlc_[int(H264SyntaxClass::CoeffMap)] += residualBits_.mapCount;
    classBinsCavlc_[int(H264SyntaxClass::CoeffLevel)] += residualBits_.levelCount;
    for (int i = 0; i < kH264SyntaxClassCount; ++i) {
      stats->classBits[size_t(i)] += double(classBitsCavlc_[i]);
      stats->classBins[size_t(i)] += classBinsCavlc_[i];
    }
    if (ok) endPos = lastOneBit_ + 1;   // the stop bit closes the slice data
  }
  info->numMbs = uint32_t(mbsParsed_);
  info->dataBits = endPos > sh_->headerBits ? endPos - sh_->headerBits : 0;
  info->parsed = ok;
  if (!ok) {
    info->synced = false;
    if (info->error.empty()) info->error = error_.empty() ? std::string("parse error") : error_;
  }
  stats->sliceDataBits += info->dataBits;
  return ok;
}

bool SliceDecoder::checkCavlcEnd() {
  if (bs_.pos() != lastOneBit_) {
    info_->synced = false;
    info_->error = "slice data ended at bit " + std::to_string(bs_.pos()) + ", rbsp_stop_one_bit at " +
                   std::to_string(lastOneBit_);
    return true;
  }
  info_->synced = true;
  return true;
}

bool SliceDecoder::checkCabacEnd() {
  // With the 9.3.4.5 flushing procedure the last bit read into codIOffset by DecodeTerminate is
  // rbsp_stop_one_bit (decoder position == stop bit + 1). Encoders may append further codeword bits before the
  // stop bit (x264 pads the arithmetic codeword to a byte boundary), so up to 7 bits may remain.
  const uint64_t p = cabac_.bitPos();
  if (p > lastOneBit_ + 1 || lastOneBit_ + 1 - p > 7) {
    info_->synced = false;
    info_->error = "end_of_slice_flag at decoder bit " + std::to_string(p) + ", expected " +
                   std::to_string(lastOneBit_ + 1);
    return true;
  }
  info_->synced = true;
  return true;
}

bool SliceDecoder::inferFieldFlag(int addr) const {
  // 7.4.4: MB pair neighbours A (left) then B (above) of the same slice, otherwise frame.
  const int pair = addr / 2;
  const int w = pic_->widthMbs;
  if (pair % w != 0) {
    const int a = 2 * (pair - 1);
    if (available(a)) return pic_->mb[size_t(a)].has(MbState::kField);
  }
  if (pair >= w) {
    const int b = 2 * (pair - w);
    if (available(b)) return pic_->mb[size_t(b)].has(MbState::kField);
  }
  return false;
}

bool SliceDecoder::decodeCavlcSlice() {
  int addr = curAddr_;
  int skipRun = -1;
  bool prevMbSkipped = false;
  uint64_t segStart = bs_.pos();   // bits read since the previous MB belong to the next MB
  const int picSize = pic_->picSizeInMbs;
  while (true) {
    curAddr_ = addr;
    if (addr < 0 || addr >= picSize) return fail("macroblock address beyond the picture");
    if (pic_->mb[size_t(addr)].slice >= 0) return fail("macroblock already decoded (overlapping slices)");
    if (!isI_ && skipRun < 0) {
      cls(H264SyntaxClass::MbSkip);
      const uint32_t run = bs_.ue();
      if (run == UINT32_MAX || run > uint32_t(picSize - addr)) return fail("invalid mb_skip_run");
      skipRun = int(run);
      prevMbSkipped = skipRun > 0;
    }
    if (skipRun > 0) {
      bool field = pic_->field;
      if (pic_->mbaff) {
        if ((addr & 1) == 0) {
          // top MB skipped: the bottom MB's mb_field_decoding_flag (when coded) directly follows the skip run
          if (skipRun == 1 && moreRbspData()) field = bs_.peek(1) != 0;
          else field = inferFieldFlag(addr);
        } else {
          field = pic_->mb[size_t(addr - 1)].has(MbState::kField);
        }
      }
      beginMb(addr, field);
      mbStart_ = segStart;
      decodeSkipMb();
      residualStart_ = residualEnd_ = bs_.pos();
      finishMb();
      segStart = bs_.pos();
      --skipRun;
      if (skipRun == 0) {
        if (!moreRbspData()) break;
      }
      addr = nextMbAddress(addr);
      continue;
    }
    // coded macroblock
    const uint64_t start = segStart;
    bool field = pic_->field;
    if (pic_->mbaff) {
      if ((addr & 1) == 0 || prevMbSkipped) {
        cls(H264SyntaxClass::MbField);
        field = bs_.bit() != 0;
      } else {
        field = pic_->mb[size_t(addr - 1)].has(MbState::kField);
      }
    }
    beginMb(addr, field);
    mbStart_ = start;
    if (!macroblockLayer()) return false;
    finishMb();
    segStart = bs_.pos();
    skipRun = -1;
    prevMbSkipped = false;
    if (bs_.overrun()) return fail("slice data overrun");
    if (!moreRbspData()) break;
    addr = nextMbAddress(addr);
  }
  checkCavlcEnd();
  // the last macroblock closes the slice data (rbsp_stop_one_bit)
  if (info_->synced && outMb_ && lastOneBit_ + 1 > mbStart_) outMb_->bits = uint32_t(lastOneBit_ + 1 - mbStart_);
  return true;
}

bool SliceDecoder::decodeCabacSlice() {
  // cabac_alignment_one_bit
  while (!bs_.byteAligned()) {
    if (bs_.bit() != 1) return fail("cabac_alignment_one_bit is not 1");
  }
  initCabacContexts(ctx_, isI_, sh_->cabacInitIdc, sh_->sliceQp);
  cabac_.init(bs_.data(), bs_.sizeBytes(), size_t(bs_.pos() / 8));
  int addr = curAddr_;
  bool prevMbSkipped = false;
  const int picSize = pic_->picSizeInMbs;
  uint64_t segStart = sh_->headerBits;   // the first MB includes cabac_alignment_one_bit and the 9 init bits
  while (true) {
    curAddr_ = addr;
    if (addr < 0 || addr >= picSize) return fail("macroblock address beyond the picture");
    if (pic_->mb[size_t(addr)].slice >= 0) return fail("macroblock already decoded (overlapping slices)");
    const bool top = (addr & 1) == 0;
    bool field = pic_->field;
    if (pic_->mbaff) field = top ? inferFieldFlag(addr) : pic_->mb[size_t(addr - 1)].has(MbState::kField);
    const uint64_t start = segStart;
    beginMb(addr, field);
    mbStart_ = start;
    bool skip = false;
    if (!isI_) {
      if (pic_->mbaff && !top && cabacBottomSkipKnown_) {
        skip = cabacBottomSkip_;
      } else {
        cls(H264SyntaxClass::MbSkip);
        skip = readSkipFlagCabac(addr);
      }
    }
    if (!top || !pic_->mbaff) {
      cabacBottomSkipKnown_ = false;
    }
    if (skip) {
      if (pic_->mbaff && top) {
        // The skipped top MB needs the field decoding flag of the pair: read the bottom MB's mb_skip_flag (and
        // mb_field_decoding_flag) now (FFmpeg / JM order; same bitstream order as 7.3.4).
        cur_->flags |= MbState::kSkip;
        cur_->mbType = isB_ ? kH264MbBSkip : kH264MbPSkip;
        cabacBottomSkip_ = readSkipFlagCabac(addr + 1);
        cabacBottomSkipKnown_ = true;
        cabacBottomFieldRead_ = false;
        if (!cabacBottomSkip_) {
          cls(H264SyntaxClass::MbField);
          const bool f = readFieldFlag();
          cabacBottomFieldRead_ = true;
          if (f != field) {
            field = f;
            beginMb(addr, field);
          }
        }
      }
      decodeSkipMb();
      residualStart_ = residualEnd_ = cabac_.bitPos();
    } else {
      if (pic_->mbaff) {
        if (top) {
          cls(H264SyntaxClass::MbField);
          const bool f = readFieldFlag();
          if (f != field) {
            field = f;
            curField_ = f;
            cur_->flags = uint16_t(f ? (cur_->flags | MbState::kField) : (cur_->flags & ~MbState::kField));
            computeNeighbours(addr, f);
            fieldOrMbField_ = pic_->field || f;
          }
        } else if (prevMbSkipped && !cabacBottomFieldRead_) {
          cls(H264SyntaxClass::MbField);
          const bool f = readFieldFlag();
          if (f != field) {
            field = f;
            curField_ = f;
            cur_->flags = uint16_t(f ? (cur_->flags | MbState::kField) : (cur_->flags & ~MbState::kField));
            computeNeighbours(addr, f);
            fieldOrMbField_ = pic_->field || f;
          }
        }
      }
      if (!macroblockLayer()) return false;
    }
    finishMb();
    prevMbSkipped = skip;
    if (!top) cabacBottomFieldRead_ = false;
    if (cabac_.overrun()) return fail("slice data overrun");
    if (!(pic_->mbaff && top)) {
      cls(H264SyntaxClass::EndOfSlice);
      const bool eos = readEndOfSlice();
      outMb_->bits = uint32_t(cabac_.bitPos() - mbStart_);
      if (eos) break;
    }
    segStart = cabac_.bitPos();
    addr = nextMbAddress(addr);
  }
  checkCabacEnd();
  // the last macroblock closes the slice data (codeword padding and rbsp_stop_one_bit)
  if (info_->synced && outMb_ && lastOneBit_ + 1 > mbStart_) outMb_->bits = uint32_t(lastOneBit_ + 1 - mbStart_);
  return true;
}

// ------------------------------------------------------------------------------------------------ neighbours

int SliceDecoder::neighbourLocation(int xN, int yN, bool isLuma, int* xW, int* yW) const {
  const int maxW = isLuma ? 16 : pic_->mbWidthC;
  const int maxH = isLuma ? 16 : pic_->mbHeightC;
  const int w = pic_->widthMbs;
  const int addr = curAddr_;
  if (!pic_->mbaff) {
    int mb = -1;
    if (yN > maxH - 1) return -1;
    if (xN < 0) {
      if (yN < 0) mb = (addr % w != 0) ? addr - w - 1 : -1;
      else mb = (addr % w != 0) ? addr - 1 : -1;
    } else if (xN < maxW) {
      mb = yN < 0 ? addr - w : addr;
    } else {
      if (yN >= 0) return -1;
      mb = ((addr + 1) % w != 0) ? addr - w + 1 : -1;
    }
    if (mb < 0 || (mb != addr && !available(mb))) return -1;
    *xW = (xN + maxW) % maxW;
    *yW = (yN + maxH) % maxH;
    return mb;
  }
  // 6.4.12.2 (Table 6-4)
  const int pair = addr / 2;
  const bool curTop = (addr & 1) == 0;
  const bool curFrame = !curField_;
  auto pairAvail = [&](int p, bool cond) { return cond && p >= 0 && available(2 * p); };
  const bool availA = pairAvail(pair - 1, pair % w != 0);
  const bool availB = pairAvail(pair - w, true);
  const bool availC = pairAvail(pair - w + 1, (pair + 1) % w != 0);
  const bool availD = pairAvail(pair - w - 1, pair % w != 0);
  const int A = 2 * (pair - 1), B = 2 * (pair - w), C = 2 * (pair - w + 1), D = 2 * (pair - w - 1);
  auto isField = [&](int mbAddr) { return pic_->mb[size_t(mbAddr)].has(MbState::kField); };
  int mb = -1;
  int yM = 0;
  if (yN > maxH - 1) return -1;
  if (xN < 0) {
    if (yN < 0) {
      if (curFrame) {
        if (curTop) {
          if (!availD) return -1;
          mb = D + 1;
          yM = yN;
        } else {
          if (!availA) return -1;
          if (!isField(A)) {
            mb = A;
            yM = yN;
          } else {
            mb = A + 1;   // bottom field MB of the left pair (JM getAffNeighbour / FFmpeg topleft_xy)
            yM = (yN + maxH) >> 1;
          }
        }
      } else {
        if (curTop) {
          if (!availD) return -1;
          if (!isField(D)) {
            mb = D + 1;
            yM = 2 * yN;
          } else {
            mb = D;
            yM = yN;
          }
        } else {
          if (!availD) return -1;
          mb = D + 1;
          yM = yN;
        }
      }
    } else {
      if (!availA) return -1;
      const bool aField = isField(A);
      if (curFrame) {
        if (curTop) {
          if (!aField) {
            mb = A;
            yM = yN;
          } else {
            mb = A + ((yN & 1) != 0 ? 1 : 0);
            yM = yN >> 1;
          }
        } else {
          if (!aField) {
            mb = A + 1;
            yM = yN;
          } else {
            mb = A + ((yN & 1) != 0 ? 1 : 0);
            yM = (yN + maxH) >> 1;
          }
        }
      } else {
        if (curTop) {
          if (!aField) {
            if (yN < (maxH >> 1)) {
              mb = A;
              yM = yN << 1;
            } else {
              mb = A + 1;
              yM = (yN << 1) - maxH;
            }
          } else {
            mb = A;
            yM = yN;
          }
        } else {
          if (!aField) {
            if (yN < (maxH >> 1)) {
              mb = A;
              yM = (yN << 1) + 1;
            } else {
              mb = A + 1;
              yM = (yN << 1) + 1 - maxH;
            }
          } else {
            mb = A + 1;
            yM = yN;
          }
        }
      }
    }
  } else if (xN < maxW) {
    if (yN < 0) {
      if (curFrame) {
        if (curTop) {
          if (!availB) return -1;
          mb = B + 1;
          yM = yN;
        } else {
          mb = addr - 1;
          yM = yN;
        }
      } else {
        if (curTop) {
          if (!availB) return -1;
          if (!isField(B)) {
            mb = B + 1;
            yM = 2 * yN;
          } else {
            mb = B;
            yM = yN;
          }
        } else {
          if (!availB) return -1;
          mb = B + 1;
          yM = yN;
        }
      }
    } else {
      mb = addr;
      yM = yN;
    }
  } else {
    if (yN >= 0) return -1;
    if (curFrame) {
      if (curTop) {
        if (!availC) return -1;
        mb = C + 1;
        yM = yN;
      } else {
        return -1;
      }
    } else {
      if (curTop) {
        if (!availC) return -1;
        if (!isField(C)) {
          mb = C + 1;
          yM = 2 * yN;
        } else {
          mb = C;
          yM = yN;
        }
      } else {
        if (!availC) return -1;
        mb = C + 1;
        yM = yN;
      }
    }
  }
  *xW = xN & (maxW - 1);
  *yW = yM & (maxH - 1);
  return mb;
}

void SliceDecoder::computeNeighbours(int addr, bool field) {
  curAddr_ = addr;
  curField_ = field;
  int xW = 0, yW = 0;
  if (!pic_->mbaff) {
    const int w = pic_->widthMbs;
    const int a = (addr % w != 0 && available(addr - 1)) ? addr - 1 : -1;
    const int b = (addr >= w && available(addr - w)) ? addr - w : -1;
    for (int y = 0; y < 16; ++y) {
      leftL_[y].mb = a;
      leftL_[y].y = uint8_t(y);
      leftC_[y].mb = a;
      leftC_[y].y = uint8_t(y);
    }
    topL_.mb = b;
    topL_.y = 15;
    topC_.mb = b;
    topC_.y = uint8_t(pic_->mbHeightC - 1);
    diagD_.mb = neighbourLocation(-1, -1, true, &xW, &yW);
    diagD_.y = 15;
    diagC_.mb = neighbourLocation(16, -1, true, &xW, &yW);
    diagC_.y = 15;
  } else {
    for (int y = 0; y < 16; ++y) {
      leftL_[y].mb = neighbourLocation(-1, y, true, &xW, &yW);
      leftL_[y].y = uint8_t(yW);
    }
    for (int y = 0; y < pic_->mbHeightC; ++y) {
      leftC_[y].mb = neighbourLocation(-1, y, false, &xW, &yW);
      leftC_[y].y = uint8_t(yW);
    }
    topL_.mb = neighbourLocation(0, -1, true, &xW, &yW);
    topL_.y = uint8_t(yW);
    topC_.mb = neighbourLocation(0, -1, false, &xW, &yW);
    topC_.y = uint8_t(yW);
    diagD_.mb = neighbourLocation(-1, -1, true, &xW, &yW);
    diagD_.y = uint8_t(yW);
    diagC_.mb = neighbourLocation(16, -1, true, &xW, &yW);
    diagC_.y = uint8_t(yW);
  }
  mbAddrA_ = leftL_[0].mb;
  mbAddrB_ = topL_.mb;
}

const MbState* SliceDecoder::nb4x4(int x, int y, bool isLuma, int* blk) const {
  const int maxW = isLuma ? 16 : pic_->mbWidthC;
  const int maxH = isLuma ? 16 : pic_->mbHeightC;
  const int bw = maxW / 4;   // blocks per row
  if (x >= 0 && y >= 0 && x < maxW && y < maxH) {
    *blk = (y >> 2) * bw + (x >> 2);
    return cur_;
  }
  if (x < 0 && y >= 0 && y < maxH) {
    const NbLoc& n = isLuma ? leftL_[y] : leftC_[y];
    if (n.mb < 0) return nullptr;
    *blk = (n.y >> 2) * bw + (bw - 1);
    return &pic_->mb[size_t(n.mb)];
  }
  if (y < 0 && x >= 0 && x < maxW) {
    const NbLoc& n = isLuma ? topL_ : topC_;
    if (n.mb < 0) return nullptr;
    *blk = (n.y >> 2) * bw + (x >> 2);
    return &pic_->mb[size_t(n.mb)];
  }
  int xW = 0, yW = 0;
  const int mb = neighbourLocation(x, y, isLuma, &xW, &yW);
  if (mb < 0) return nullptr;
  *blk = (yW >> 2) * bw + (xW >> 2);
  return &pic_->mb[size_t(mb)];
}

// ------------------------------------------------------------------------------------------------ macroblock

void SliceDecoder::beginMb(int addr, bool field) {
  curAddr_ = addr;
  curField_ = field;
  cur_ = &pic_->mb[size_t(addr)];
  MbState& m = *cur_;
  m.slice = sliceNum_;
  m.flags = field ? MbState::kField : 0;
  m.mbType = kH264MbUnknown;
  m.cbp = 0;
  m.cbfDc = 0;
  m.chromaPredMode = 0;
  m.directMask = 0;
  std::memset(m.intraPred, -1, sizeof(m.intraPred));
  std::memset(m.nz, 0, sizeof(m.nz));
  std::memset(m.ref, -1, sizeof(m.ref));
  std::memset(m.mv, 0, sizeof(m.mv));
  std::memset(m.mvd, 0, sizeof(m.mvd));
  std::memset(mvdSigned_, 0, sizeof(mvdSigned_));
  doneMask_[0] = doneMask_[1] = 0;
  qpDelta_ = 0;
  mbIsSkipped_ = false;
  numMbPart_ = 1;
  for (int i = 0; i < 4; ++i) subMbType_[i] = -1;
  const int w = pic_->widthMbs;
  if (pic_->mbaff) {
    const int pair = addr / 2;
    mbX_ = pair % w;
    mbY_ = (pair / w) * 2 + (addr & 1);
    storageRow_ = mbY_;
  } else {
    mbX_ = addr % w;
    mbY_ = addr / w;
    storageRow_ = pic_->field ? 2 * mbY_ + (pic_->bottom ? 1 : 0) : mbY_;
  }
  fieldOrMbField_ = pic_->field || field;
  computeNeighbours(addr, field);
  outMb_ = &pic_->out->mbs[size_t(addr)];
}

bool SliceDecoder::readSkipFlagCabac(int addr) {
  // ctxIdxInc from mbAddrA / mbAddrB of the given MB (6.4.11.1) with the current field decoding flag.
  const int saveAddr = curAddr_;
  int a = mbAddrA_, b = mbAddrB_;
  if (addr != curAddr_) {
    curAddr_ = addr;
    int xW = 0, yW = 0;
    a = neighbourLocation(-1, 0, true, &xW, &yW);
    b = neighbourLocation(0, -1, true, &xW, &yW);
    curAddr_ = saveAddr;
  }
  int inc = 0;
  if (a >= 0 && !pic_->mb[size_t(a)].has(MbState::kSkip)) ++inc;
  if (b >= 0 && !pic_->mb[size_t(b)].has(MbState::kSkip)) ++inc;
  return cabac_.decodeDecision(ctx_[(isB_ ? 24 : 11) + inc]) != 0;
}

bool SliceDecoder::readFieldFlag() {
  if (!isCabac_) return bs_.bit() != 0;
  // ctxIdxInc: left / above MB pairs are field pairs (6.4.10).
  const int pair = curAddr_ / 2;
  const int w = pic_->widthMbs;
  int inc = 0;
  if (pair % w != 0) {
    const int a = 2 * (pair - 1);
    if (available(a) && pic_->mb[size_t(a)].has(MbState::kField)) ++inc;
  }
  if (pair >= w) {
    const int b = 2 * (pair - w);
    if (available(b) && pic_->mb[size_t(b)].has(MbState::kField)) ++inc;
  }
  return cabac_.decodeDecision(ctx_[70 + inc]) != 0;
}

bool SliceDecoder::readEndOfSlice() { return cabac_.decodeTerminate() != 0; }

namespace {
int decodeIntraMbTypeCabac(CabacEngine& c, CabacState* ctx, int off, bool intraSlice, int inc) {
  if (intraSlice) {
    if (!c.decodeDecision(ctx[off + inc])) return 0;
  } else {
    if (!c.decodeDecision(ctx[off])) return 0;
  }
  if (c.decodeTerminate()) return 25;
  const int s = intraSlice ? off + 2 : off;
  int t = 1;
  t += 12 * c.decodeDecision(ctx[s + 1]);
  if (c.decodeDecision(ctx[s + 2])) t += 4 + 4 * c.decodeDecision(ctx[s + 2 + (intraSlice ? 1 : 0)]);
  t += 2 * c.decodeDecision(ctx[s + 3 + (intraSlice ? 1 : 0)]);
  t += c.decodeDecision(ctx[s + 3 + (intraSlice ? 2 : 0)]);
  return t;
}
}  // namespace

int SliceDecoder::readMbType() {
  cls(H264SyntaxClass::MbType);
  if (!isCabac_) {
    const uint32_t v = bs_.ue();
    if (v == UINT32_MAX) return -1;
    if (isI_ && sliceType_ == 2) return v <= 25 ? int(v) : -1;
    if (sliceType_ == 4) {   // SI
      if (v == 0) return kH264MbSI;
      return v <= 26 ? int(v) - 1 : -1;
    }
    if (isP_) {
      if (v < 5) return kH264MbPFirst + int(v);
      return v <= 30 ? int(v) - 5 : -1;
    }
    if (v < 23) return kH264MbBFirst + int(v);
    return v <= 48 ? int(v) - 23 : -1;
  }
  if (isI_) {
    int prefixOff = 3;
    if (sliceType_ == 4) {
      // SI prefix (ctxIdx 0..2)
      int inc = 0;
      if (mbAddrA_ >= 0 && pic_->mb[size_t(mbAddrA_)].mbType != kH264MbSI) ++inc;
      if (mbAddrB_ >= 0 && pic_->mb[size_t(mbAddrB_)].mbType != kH264MbSI) ++inc;
      if (!cabac_.decodeDecision(ctx_[0 + inc])) return kH264MbSI;
    }
    int inc = 0;
    if (mbAddrA_ >= 0 && pic_->mb[size_t(mbAddrA_)].mbType != kH264MbINxN) ++inc;
    if (mbAddrB_ >= 0 && pic_->mb[size_t(mbAddrB_)].mbType != kH264MbINxN) ++inc;
    return decodeIntraMbTypeCabac(cabac_, ctx_, prefixOff, true, inc);
  }
  if (isP_) {
    if (!cabac_.decodeDecision(ctx_[14])) {
      int t;
      if (!cabac_.decodeDecision(ctx_[15])) t = 3 * cabac_.decodeDecision(ctx_[16]);
      else t = 2 - cabac_.decodeDecision(ctx_[17]);
      return kH264MbPFirst + t;
    }
    return decodeIntraMbTypeCabac(cabac_, ctx_, 17, false, 0);
  }
  // B
  int inc = 0;
  if (mbAddrA_ >= 0 && !pic_->mb[size_t(mbAddrA_)].has(MbState::kDirect16)) ++inc;
  if (mbAddrB_ >= 0 && !pic_->mb[size_t(mbAddrB_)].has(MbState::kDirect16)) ++inc;
  if (!cabac_.decodeDecision(ctx_[27 + inc])) return kH264MbBFirst + 0;
  if (!cabac_.decodeDecision(ctx_[27 + 3])) return kH264MbBFirst + 1 + cabac_.decodeDecision(ctx_[27 + 5]);
  int bits = cabac_.decodeDecision(ctx_[27 + 4]) << 3;
  bits |= cabac_.decodeDecision(ctx_[27 + 5]) << 2;
  bits |= cabac_.decodeDecision(ctx_[27 + 5]) << 1;
  bits |= cabac_.decodeDecision(ctx_[27 + 5]);
  if (bits < 8) return kH264MbBFirst + bits + 3;
  if (bits == 13) return decodeIntraMbTypeCabac(cabac_, ctx_, 32, false, 0);
  if (bits == 14) return kH264MbBFirst + 11;
  if (bits == 15) return kH264MbBFirst + 22;
  bits = (bits << 1) | cabac_.decodeDecision(ctx_[27 + 5]);
  return kH264MbBFirst + bits - 4;
}

int SliceDecoder::readSubMbType(bool isB) {
  if (!isCabac_) {
    const uint32_t v = bs_.ue();
    if (isB) return v <= 12 ? int(v) : -1;
    return v <= 3 ? int(v) : -1;
  }
  if (!isB) {
    if (cabac_.decodeDecision(ctx_[21])) return 0;
    if (!cabac_.decodeDecision(ctx_[22])) return 1;
    if (cabac_.decodeDecision(ctx_[23])) return 2;
    return 3;
  }
  if (!cabac_.decodeDecision(ctx_[36])) return 0;
  if (!cabac_.decodeDecision(ctx_[37])) return 1 + cabac_.decodeDecision(ctx_[39]);
  int t = 3;
  if (cabac_.decodeDecision(ctx_[38])) {
    if (cabac_.decodeDecision(ctx_[39])) return 11 + cabac_.decodeDecision(ctx_[39]);
    t += 4;
  }
  t += 2 * cabac_.decodeDecision(ctx_[39]);
  t += cabac_.decodeDecision(ctx_[39]);
  return t;
}

int SliceDecoder::readRefIdx(int list, int x, int y, int maxRef) {
  if (!isCabac_) {
    const uint32_t v = bs_.te(uint32_t(maxRef - 1));
    return v == UINT32_MAX ? -1 : int(v);
  }
  auto cond = [&](int xN, int yN) -> int {
    int blk = 0;
    const MbState* m = nb4x4(xN, yN, true, &blk);
    if (!m) return 0;
    if (m->has(MbState::kSkip) || m->has(MbState::kIntra)) return 0;
    const int b8 = ((blk >> 3) << 1) | ((blk & 3) >> 1);
    if (isB_ && (m->directMask & (1 << b8))) return 0;
    const int ref = m->ref[list][b8];
    if (ref < 0) return 0;
    if (pic_->mbaff && m != cur_ && !curField_ && m->has(MbState::kField)) return ref > 1 ? 1 : 0;
    return ref > 0 ? 1 : 0;
  };
  int inc = cond(x - 1, y) + 2 * cond(x, y - 1);
  int ref = 0;
  while (cabac_.decodeDecision(ctx_[54 + inc])) {
    ++ref;
    inc = ref == 1 ? 4 : 5;
    if (ref >= 64) return -1;
  }
  return ref;
}

int SliceDecoder::readMvd(int list, int comp, int x, int y) {
  if (!isCabac_) return bs_.se();
  auto absMvd = [&](int xN, int yN) -> int {
    int blk = 0;
    const MbState* m = nb4x4(xN, yN, true, &blk);
    if (!m) return 0;
    int v = m->mvd[list][blk][comp];
    if (comp == 1 && pic_->mbaff && m != cur_) {
      const bool nf = m->has(MbState::kField);
      if (!curField_ && nf) v *= 2;
      else if (curField_ && !nf) v /= 2;
    }
    return v;
  };
  const int sum = absMvd(x - 1, y) + absMvd(x, y - 1);
  const int inc = sum < 3 ? 0 : (sum > 32 ? 2 : 1);
  const int base = comp ? 47 : 40;
  if (!cabac_.decodeDecision(ctx_[base + inc])) return 0;
  int v = 1;
  int c = base + 3;
  while (v < 9 && cabac_.decodeDecision(ctx_[c])) {
    if (v < 4) ++c;
    ++v;
  }
  if (v >= 9) {
    int k = 3;
    while (cabac_.decodeBypass()) {
      v += 1 << k;
      ++k;
      if (k > 24) return INT32_MIN;
    }
    while (k--) v += cabac_.decodeBypass() << k;
  }
  return cabac_.decodeBypass() ? -v : v;
}

int SliceDecoder::readCbp() {
  cls(H264SyntaxClass::Cbp);
  const bool intra = cur_->has(MbState::kIntra);
  if (!isCabac_) {
    const uint32_t v = bs_.ue();
    if (v == UINT32_MAX) return -1;
    return mapCodedBlockPattern(v, intra, pic_->chromaArrayType);
  }
  int cbp = 0;
  // luma prefix: 4 bins, one per 8x8 block
  for (int b8 = 0; b8 < 4; ++b8) {
    const int x = (b8 & 1) * 8, y = (b8 >> 1) * 8;
    auto cond = [&](int xN, int yN) -> int {
      int blk = 0;
      const MbState* m = nb4x4(xN, yN, true, &blk);
      if (!m) return 0;
      if (m == cur_) {
        const int nb8 = ((blk >> 3) << 1) | ((blk & 3) >> 1);
        return ((cbp >> nb8) & 1) ? 0 : 1;
      }
      if (m->has(MbState::kPcm)) return 0;
      if (m->has(MbState::kSkip)) return 1;
      const int nb8 = ((blk >> 3) << 1) | ((blk & 3) >> 1);
      return ((m->cbp >> nb8) & 1) ? 0 : 1;
    };
    const int inc = cond(x - 1, y) + 2 * cond(x, y - 1);
    cbp |= cabac_.decodeDecision(ctx_[73 + inc]) << b8;
  }
  if (pic_->chromaArrayType == 1 || pic_->chromaArrayType == 2) {
    auto chromaCond = [&](int mb, int bin) -> int {
      if (mb < 0) return 0;
      const MbState& m = pic_->mb[size_t(mb)];
      if (m.has(MbState::kPcm)) return 1;
      if (m.has(MbState::kSkip)) return 0;
      const int c = m.cbp >> 4;
      return bin == 0 ? (c != 0 ? 1 : 0) : (c == 2 ? 1 : 0);
    };
    int inc = chromaCond(mbAddrA_, 0) + 2 * chromaCond(mbAddrB_, 0);
    if (cabac_.decodeDecision(ctx_[77 + inc])) {
      inc = chromaCond(mbAddrA_, 1) + 2 * chromaCond(mbAddrB_, 1);
      cbp |= (1 + cabac_.decodeDecision(ctx_[77 + 4 + inc])) << 4;
    }
  }
  return cbp;
}

int SliceDecoder::readQpDelta() {
  cls(H264SyntaxClass::QpDelta);
  if (!isCabac_) return bs_.se();
  if (!cabac_.decodeDecision(ctx_[60 + (prevQpDeltaNonZero_ ? 1 : 0)])) return 0;
  int k = 1;
  int c = 62;
  while (cabac_.decodeDecision(ctx_[c])) {
    c = 63;
    ++k;
    if (k > 200) return INT32_MIN;
  }
  return (k & 1) ? (k + 1) / 2 : -((k + 1) / 2);
}

bool SliceDecoder::readTransform8x8Flag() {
  cls(H264SyntaxClass::Transform8x8);
  if (!isCabac_) return bs_.bit() != 0;
  int inc = 0;
  if (mbAddrA_ >= 0 && pic_->mb[size_t(mbAddrA_)].has(MbState::kT8x8)) ++inc;
  if (mbAddrB_ >= 0 && pic_->mb[size_t(mbAddrB_)].has(MbState::kT8x8)) ++inc;
  return cabac_.decodeDecision(ctx_[399 + inc]) != 0;
}

int SliceDecoder::readIntraPredFlagRem(int* rem) {
  if (!isCabac_) {
    if (bs_.bit()) return 1;
    *rem = int(bs_.read(3));
    return 0;
  }
  if (cabac_.decodeDecision(ctx_[68])) return 1;
  int r = cabac_.decodeDecision(ctx_[69]);
  r |= cabac_.decodeDecision(ctx_[69]) << 1;
  r |= cabac_.decodeDecision(ctx_[69]) << 2;
  *rem = r;
  return 0;
}

int SliceDecoder::readIntraChromaMode() {
  cls(H264SyntaxClass::ChromaMode);
  if (!isCabac_) {
    const uint32_t v = bs_.ue();
    return v <= 3 ? int(v) : -1;
  }
  auto cond = [&](int mb) -> int {
    if (mb < 0) return 0;
    const MbState& m = pic_->mb[size_t(mb)];
    if (!m.has(MbState::kIntra) || m.has(MbState::kPcm)) return 0;
    return m.chromaPredMode != 0 ? 1 : 0;
  };
  const int inc = cond(mbAddrA_) + cond(mbAddrB_);
  if (!cabac_.decodeDecision(ctx_[64 + inc])) return 0;
  if (!cabac_.decodeDecision(ctx_[67])) return 1;
  if (!cabac_.decodeDecision(ctx_[67])) return 2;
  return 3;
}

bool SliceDecoder::readIntraModes() {
  cls(H264SyntaxClass::IntraMode);
  MbState& m = *cur_;
  if (m.has(MbState::kT8x8)) {
    for (int b8 = 0; b8 < 4; ++b8) {
      const int bx = (b8 & 1) * 2, by = (b8 >> 1) * 2;
      int rem = 0;
      const int flag = readIntraPredFlagRem(&rem);
      const int pred = predIntra4x4Mode(bx, by, true);
      const int mode = flag ? pred : (rem < pred ? rem : rem + 1);
      for (int j = 0; j < 4; ++j) m.intraPred[(by + (j >> 1)) * 4 + bx + (j & 1)] = int8_t(mode);
    }
  } else {
    for (int b = 0; b < 16; ++b) {
      const int r = kBlkToRaster[b];
      int rem = 0;
      const int flag = readIntraPredFlagRem(&rem);
      const int pred = predIntra4x4Mode(r & 3, r >> 2, false);
      const int mode = flag ? pred : (rem < pred ? rem : rem + 1);
      m.intraPred[r] = int8_t(mode);
    }
  }
  return true;
}

// ------------------------------------------------------------------------------------------------ macroblock_layer

bool SliceDecoder::macroblockLayer() {
  const int t = readMbType();
  if (t < 0 || t >= kH264MbTypeCount) return fail("invalid mb_type");
  mbType_ = t;
  MbState& m = *cur_;
  m.mbType = uint8_t(t);
  const bool intra = t <= kH264MbSI;
  if (intra) m.flags |= MbState::kIntra;
  if (t == kH264MbIPcm) {
    m.flags |= MbState::kPcm;
    cls(H264SyntaxClass::Pcm);
    const int pcmBits = 256 * sps_->bitDepthLuma + 2 * pic_->mbWidthC * pic_->mbHeightC * sps_->bitDepthChroma;
    residualStart_ = isCabac_ ? cabac_.bitPos() : bs_.pos();
    if (!isCabac_) {
      while (!bs_.byteAligned()) bs_.skip(1);
      bs_.skip(pcmBits);
      if (bs_.pos() > lastOneBit_ + 1) return fail("I_PCM samples beyond the slice data");
    } else {
      const uint64_t p = cabac_.bitPos();
      const uint64_t startByte = (p + 7) / 8;
      const uint64_t endByte = startByte + uint64_t(pcmBits / 8);
      if (endByte * 8 > lastOneBit_ + 1) return fail("I_PCM samples beyond the slice data");
      if (setup_->estimateBits) cabac_.costs()[int(H264SyntaxClass::Pcm)] += (endByte * 8 - p) * 65536u;
      cabac_.init(bs_.data(), bs_.sizeBytes(), size_t(endByte));
    }
    residualEnd_ = isCabac_ ? cabac_.bitPos() : bs_.pos();
    m.cbp = 0x2F;
    m.cbfDc = 7;
    std::memset(m.nz, 16, sizeof(m.nz));
    prevQpDeltaNonZero_ = false;
    qpDelta_ = 0;
    return true;
  }
  if (t == kH264MbSI) m.flags |= MbState::kSI | MbState::kINxN;
  bool i16 = false;
  int i16Cbp = 0;
  if (t >= kH264MbI16x16First && t <= 24) {
    i16 = true;
    m.flags |= MbState::kI16x16;
    const int v = t - 1;
    m.cbp = uint8_t(((v / 4) % 3) << 4 | (v >= 12 ? 15 : 0));
    i16Cbp = m.cbp;
  }
  if (t == kH264MbINxN) m.flags |= MbState::kINxN;
  bool noSubLessThan8x8 = true;
  const bool isDirect16 = t == kH264MbBDirect16x16;
  if (isDirect16) m.flags |= MbState::kDirect16;
  if (!intra && interDesc(t).parts == 4) {
    if (!readSubMbPred()) return false;
    for (int i = 0; i < 4; ++i) {
      if (isB_ && subMbType_[i] == 0) {
        if (!sps_->direct8x8Inference) noSubLessThan8x8 = false;
      } else {
        const SubMbDesc& d = isB_ ? kBSubDesc[subMbType_[i]] : kPSubDesc[subMbType_[i]];
        if (d.parts > 1) noSubLessThan8x8 = false;
      }
    }
  } else {
    if (t == kH264MbINxN && pps_->transform8x8Mode) {
      if (readTransform8x8Flag()) m.flags |= MbState::kT8x8;
    }
    if (intra) {
      if (t == kH264MbINxN || t == kH264MbSI) {
        if (!readIntraModes()) return false;
      }
      if (pic_->chromaArrayType == 1 || pic_->chromaArrayType == 2) {
        const int c = readIntraChromaMode();
        if (c < 0) return fail("invalid intra_chroma_pred_mode");
        m.chromaPredMode = uint8_t(c);
      }
    } else if (isDirect16) {
      m.directMask = 0xF;
      if (!predictDirect(0xF)) return false;
      doneMask_[0] = doneMask_[1] = 0xFFFF;
    } else {
      if (!readMbPred(interDesc(t).parts)) return false;
    }
  }
  if (!i16) {
    const int cbp = readCbp();
    if (cbp < 0) return fail("invalid coded_block_pattern");
    m.cbp = uint8_t(cbp);
    if ((cbp & 15) && pps_->transform8x8Mode && !intra && noSubLessThan8x8 &&
        (!isDirect16 || sps_->direct8x8Inference)) {
      if (readTransform8x8Flag()) m.flags |= MbState::kT8x8;
    }
  } else {
    m.cbp = uint8_t(i16Cbp);
  }
  residualStart_ = residualEnd_ = isCabac_ ? cabac_.bitPos() : bs_.pos();
  if ((m.cbp & 0x3F) != 0 || i16) {
    const int d = readQpDelta();
    const int range = 26 + pic_->qpBdOffsetY / 2;
    if (d == INT32_MIN || d < -range || d > range - 1) return fail("mb_qp_delta out of range");
    qpDelta_ = d;
    qp_ = ((qp_ + d + 52 + 2 * pic_->qpBdOffsetY) % (52 + pic_->qpBdOffsetY)) - pic_->qpBdOffsetY;
    prevQpDeltaNonZero_ = d != 0;
    residualStart_ = isCabac_ ? cabac_.bitPos() : bs_.pos();
    if (!readResidual()) return false;
    residualEnd_ = isCabac_ ? cabac_.bitPos() : bs_.pos();
  } else {
    prevQpDeltaNonZero_ = false;
  }
  return true;
}

void SliceDecoder::decodeSkipMb() {
  MbState& m = *cur_;
  mbIsSkipped_ = true;
  m.flags |= MbState::kSkip;
  if (isB_) {
    m.mbType = kH264MbBSkip;
    m.flags |= MbState::kDirect16;
    m.directMask = 0xF;
    predictDirect(0xF);
  } else {
    m.mbType = kH264MbPSkip;
    int16_t mv[2] = {0, 0};
    predictPSkip(mv);
    for (int b = 0; b < 4; ++b) m.ref[0][b] = 0;
    for (int b = 0; b < 16; ++b) {
      m.mv[0][b][0] = mv[0];
      m.mv[0][b][1] = mv[1];
    }
  }
  mbType_ = m.mbType;
  doneMask_[0] = doneMask_[1] = 0xFFFF;
  qpDelta_ = 0;
  prevQpDeltaNonZero_ = false;
}

bool SliceDecoder::readMbPred(int parts) {
  MbState& m = *cur_;
  const InterMbDesc& d = interDesc(mbType_);
  numMbPart_ = parts;
  const bool fieldMbInFrame = pic_->mbaff && curField_;
  int partPred[2] = {d.pred0, d.pred1};
  // ref_idx_l0 / ref_idx_l1
  for (int l = 0; l < 2; ++l) {
    const int maxRef = setup_->listSize[l] * (fieldMbInFrame ? 2 : 1);
    for (int p = 0; p < parts; ++p) {
      if (!(partPred[p] & (1 << l))) continue;
      const int px = d.w == 8 ? 8 * p : 0, py = d.h == 8 ? 8 * p : 0;
      int ref = 0;
      if (setup_->listSize[l] > 1 || curField_ != pic_->field) {
        cls(H264SyntaxClass::RefIdx);
        ref = readRefIdx(l, px, py, maxRef);
        if (ref < 0 || ref >= maxRef) return fail("ref_idx out of range");
      }
      for (int y = py / 8; y < (py + d.h) / 8; ++y)
        for (int x = px / 8; x < (px + d.w) / 8; ++x) m.ref[l][y * 2 + x] = int8_t(ref);
    }
  }
  // mvd_l0 / mvd_l1
  const int shapeBase = (d.w == 16 && d.h == 8) ? 1 : ((d.w == 8 && d.h == 16) ? 3 : 0);
  for (int l = 0; l < 2; ++l) {
    doneMask_[l] = 0;
    for (int p = 0; p < parts; ++p) {
      const int px = d.w == 8 ? 8 * p : 0, py = d.h == 8 ? 8 * p : 0;
      uint16_t mask = 0;
      for (int y = py / 4; y < (py + d.h) / 4; ++y)
        for (int x = px / 4; x < (px + d.w) / 4; ++x) mask = uint16_t(mask | (1u << (y * 4 + x)));
      if (partPred[p] & (1 << l)) {
        const int ref = m.ref[l][(py / 8) * 2 + px / 8];
        int16_t mvp[2];
        predictMv(l, px, py, d.w, d.h, ref, shapeBase ? shapeBase + p : 0, mvp);
        cls(H264SyntaxClass::Mvd);
        const int mx = readMvd(l, 0, px, py);
        const int my = readMvd(l, 1, px, py);
        if (mx == INT32_MIN || my == INT32_MIN) return fail("invalid mvd");
        const int16_t vx = wrap16(mvp[0] + mx), vy = wrap16(mvp[1] + my);
        const uint8_t ax = uint8_t(std::min(127, std::abs(mx))), ay = uint8_t(std::min(127, std::abs(my)));
        for (int b = 0; b < 16; ++b) {
          if (!(mask & (1u << b))) continue;
          m.mv[l][b][0] = vx;
          m.mv[l][b][1] = vy;
          m.mvd[l][b][0] = ax;
          m.mvd[l][b][1] = ay;
          mvdSigned_[l][b][0] = wrap16(mx);
          mvdSigned_[l][b][1] = wrap16(my);
        }
      }
      doneMask_[l] = uint16_t(doneMask_[l] | mask);
    }
  }
  return true;
}

bool SliceDecoder::readSubMbPred() {
  MbState& m = *cur_;
  numMbPart_ = 4;
  cls(H264SyntaxClass::SubMbType);
  for (int i = 0; i < 4; ++i) {
    const int s = readSubMbType(isB_);
    if (s < 0) return fail("invalid sub_mb_type");
    subMbType_[i] = s;
    if (isB_ && s == 0) m.directMask = uint8_t(m.directMask | (1 << i));
  }
  const bool fieldMbInFrame = pic_->mbaff && curField_;
  for (int l = 0; l < 2; ++l) {
    const int maxRef = setup_->listSize[l] * (fieldMbInFrame ? 2 : 1);
    for (int i = 0; i < 4; ++i) {
      if (isB_ && subMbType_[i] == 0) continue;
      const int pred = isB_ ? kBSubDesc[subMbType_[i]].pred : kPSubDesc[subMbType_[i]].pred;
      if (!(pred & (1 << l))) continue;
      int ref = 0;
      if ((setup_->listSize[l] > 1 || curField_ != pic_->field) && mbType_ != kH264MbP8x8Ref0) {
        cls(H264SyntaxClass::RefIdx);
        ref = readRefIdx(l, (i & 1) * 8, (i >> 1) * 8, maxRef);
        if (ref < 0 || ref >= maxRef) return fail("ref_idx out of range");
      }
      m.ref[l][i] = int8_t(ref);
    }
  }
  if (m.directMask) {
    if (!predictDirect(m.directMask)) return false;
  }
  for (int l = 0; l < 2; ++l) {
    doneMask_[l] = 0;
    for (int i = 0; i < 4; ++i) {
      const int bx = (i & 1) * 8, by = (i >> 1) * 8;
      const uint16_t mask8 = uint16_t(0x33u << ((by / 4) * 4 + bx / 4));
      if (isB_ && subMbType_[i] == 0) {
        doneMask_[l] = uint16_t(doneMask_[l] | mask8);
        continue;
      }
      const SubMbDesc& d = isB_ ? kBSubDesc[subMbType_[i]] : kPSubDesc[subMbType_[i]];
      if (!(d.pred & (1 << l))) {
        doneMask_[l] = uint16_t(doneMask_[l] | mask8);
        continue;
      }
      const int ref = m.ref[l][i];
      for (int j = 0; j < d.parts; ++j) {
        const int px = bx + (d.w == 8 ? 0 : (j % (8 / d.w)) * d.w);
        const int py = by + (d.h == 8 ? 0 : (j / (8 / d.w)) * d.h);
        int16_t mvp[2];
        predictMv(l, px, py, d.w, d.h, ref, 0, mvp);
        cls(H264SyntaxClass::Mvd);
        const int mx = readMvd(l, 0, px, py);
        const int my = readMvd(l, 1, px, py);
        if (mx == INT32_MIN || my == INT32_MIN) return fail("invalid mvd");
        const int16_t vx = wrap16(mvp[0] + mx), vy = wrap16(mvp[1] + my);
        const uint8_t ax = uint8_t(std::min(127, std::abs(mx))), ay = uint8_t(std::min(127, std::abs(my)));
        uint16_t mask = 0;
        for (int y = py / 4; y < (py + d.h) / 4; ++y)
          for (int x = px / 4; x < (px + d.w) / 4; ++x) {
            const int b = y * 4 + x;
            mask = uint16_t(mask | (1u << b));
            m.mv[l][b][0] = vx;
            m.mv[l][b][1] = vy;
            m.mvd[l][b][0] = ax;
            m.mvd[l][b][1] = ay;
            mvdSigned_[l][b][0] = wrap16(mx);
            mvdSigned_[l][b][1] = wrap16(my);
          }
        doneMask_[l] = uint16_t(doneMask_[l] | mask);
      }
    }
  }
  return true;
}

// ------------------------------------------------------------------------------------------------ residual

int SliceDecoder::nCForBlock(int plane, int blkX, int blkY, bool chroma) const {
  int bA = 0, bB = 0;
  const MbState* a = nb4x4(blkX * 4 - 1, blkY * 4, !chroma, &bA);
  const MbState* b = nb4x4(blkX * 4, blkY * 4 - 1, !chroma, &bB);
  const int nA = a ? a->nz[plane][bA] : 0;
  const int nB = b ? b->nz[plane][bB] : 0;
  if (a && b) return (nA + nB + 1) >> 1;
  if (a) return nA;
  if (b) return nB;
  return 0;
}

int SliceDecoder::ctxCbf(int cat, int plane, int blkX, int blkY, int chromaIdx) const {
  const bool curIntra = cur_->has(MbState::kIntra);
  int cond[2] = {0, 0};
  if (cat == 0 || cat == 6 || cat == 10) {
    const int mbs[2] = {mbAddrA_, mbAddrB_};
    for (int n = 0; n < 2; ++n) {
      if (mbs[n] < 0) {
        cond[n] = curIntra ? 1 : 0;
        continue;
      }
      const MbState& m = pic_->mb[size_t(mbs[n])];
      if (m.has(MbState::kPcm)) cond[n] = 1;
      else if (m.has(MbState::kI16x16)) cond[n] = (m.cbfDc >> plane) & 1;
      else cond[n] = 0;
    }
  } else if (cat == 3) {
    const int mbs[2] = {mbAddrA_, mbAddrB_};
    for (int n = 0; n < 2; ++n) {
      if (mbs[n] < 0) {
        cond[n] = curIntra ? 1 : 0;
        continue;
      }
      const MbState& m = pic_->mb[size_t(mbs[n])];
      if (m.has(MbState::kPcm)) cond[n] = 1;
      else if (m.has(MbState::kSkip) || (m.cbp >> 4) == 0) cond[n] = 0;
      else cond[n] = (m.cbfDc >> (1 + chromaIdx)) & 1;
    }
  } else {
    const bool chroma = cat == 4;
    const bool is8x8 = cat == 5 || cat == 9 || cat == 13;
    const int locs[2][2] = {{blkX * 4 - 1, blkY * 4}, {blkX * 4, blkY * 4 - 1}};
    for (int n = 0; n < 2; ++n) {
      int blk = 0;
      const MbState* m = nb4x4(locs[n][0], locs[n][1], !chroma, &blk);
      if (!m) {
        cond[n] = curIntra ? 1 : 0;
        continue;
      }
      if (m->has(MbState::kPcm)) {
        cond[n] = 1;
        continue;
      }
      if (is8x8 && m != cur_ && !m->has(MbState::kT8x8)) {
        cond[n] = 0;
        continue;
      }
      cond[n] = m->nz[plane][blk] > 0 ? 1 : 0;
    }
  }
  return kCbfBase[cat] + cond[0] + 2 * cond[1];
}

int SliceDecoder::readBlock(int cat, int plane, int blkIdx, int maxNumCoeff, int chromaIdx) {
  // blkIdx: 4x4 raster index (luma style planes), chroma AC block index (cat 4), 0 for DC blocks.
  if (!isCabac_) {
    int nC;
    if (cat == 3) nC = pic_->chromaArrayType == 1 ? -1 : -2;
    else if (cat == 4) nC = nCForBlock(plane, blkIdx & 1, blkIdx >> 1, true);
    else nC = nCForBlock(plane, blkIdx & 3, blkIdx >> 2, false);
    // flush the current class (residual bits are counted separately)
    cls(H264SyntaxClass::CoeffToken);
    classBinsCavlc_[int(H264SyntaxClass::CoeffToken)]--;
    const int n = readResidualBlockCavlc(bs_, nC, maxNumCoeff, &residualBits_);
    classStart_ = bs_.pos();
    return n;
  }
  const bool is8x8 = cat == 5 || cat == 9 || cat == 13;
  int bx = 0, by = 0;
  if (cat == 4) {
    bx = blkIdx & 1;
    by = blkIdx >> 1;
  } else {
    bx = blkIdx & 3;
    by = blkIdx >> 2;
  }
  if (!is8x8 || pic_->chromaArrayType == 3) {
    cls(H264SyntaxClass::CoeffToken);
    const int c = ctxCbf(cat, plane, bx, by, chromaIdx);
    if (!cabac_.decodeDecision(ctx_[c])) return 0;
  }
  // significance map
  cls(H264SyntaxClass::CoeffMap);
  const int f = fieldOrMbField_ ? 1 : 0;
  const int sigBase = kSigBase[f][cat];
  const int lastBase = kLastBase[f][cat];
  const int numC8x8 = pic_->chromaArrayType == 2 ? 2 : 1;
  int count = 0;
  bool lastFound = false;
  for (int i = 0; i < maxNumCoeff - 1; ++i) {
    int sInc, lInc;
    if (is8x8) {
      sInc = kSig8x8Inc[f][i];
      lInc = kLastCoeffFlagOffset8x8[i];
    } else if (cat == 3) {
      sInc = lInc = std::min(i / numC8x8, 2);
    } else {
      sInc = lInc = i;
    }
    if (cabac_.decodeDecision(ctx_[sigBase + sInc])) {
      ++count;
      if (cabac_.decodeDecision(ctx_[lastBase + lInc])) {
        lastFound = true;
        break;
      }
    }
  }
  if (!lastFound) ++count;
  // levels
  cls(H264SyntaxClass::CoeffLevel);
  const int absBase = kAbsBase[cat];
  const int gt1Max = cat == 3 ? 3 : 4;
  int eq1 = 0, gt1 = 0;
  for (int k = 0; k < count; ++k) {
    const int c0 = absBase + (gt1 != 0 ? 0 : std::min(4, 1 + eq1));
    if (!cabac_.decodeDecision(ctx_[c0])) {
      ++eq1;
    } else {
      const int c1 = absBase + 5 + std::min(gt1Max, gt1);
      int v = 1;
      while (v < 14 && cabac_.decodeDecision(ctx_[c1])) ++v;
      if (v >= 14) {
        int e = 0;
        while (cabac_.decodeBypass()) {
          if (++e > 30) return -1;
        }
        while (e--) cabac_.decodeBypass();
      }
      ++gt1;
    }
    cabac_.decodeBypass();   // coeff_sign_flag
  }
  return count;
}

bool SliceDecoder::readResidualLuma(int plane) {
  MbState& m = *cur_;
  const bool i16 = m.has(MbState::kI16x16);
  const bool t8 = m.has(MbState::kT8x8);
  if (i16) {
    const int n = readBlock(kCatByPlane[0][plane], plane, 0, 16, 0);
    if (n < 0) return fail("invalid Intra16x16 DC residual");
    if (n > 0) m.cbfDc = uint8_t(m.cbfDc | (1 << plane));
    outMb_->coefDc[plane] = uint8_t(n);
    outMb_->totalCoeffs = uint16_t(outMb_->totalCoeffs + n);
  }
  for (int b8 = 0; b8 < 4; ++b8) {
    if (!((m.cbp >> b8) & 1)) continue;
    if (t8 && isCabac_) {
      const int r0 = ((b8 >> 1) * 2) * 4 + (b8 & 1) * 2;
      const int n = readBlock(kCatByPlane[3][plane], plane, r0, 64, 0);
      if (n < 0) return fail("invalid 8x8 residual");
      const uint8_t nn = uint8_t(std::min(n, 255));
      m.nz[plane][r0] = m.nz[plane][r0 + 1] = m.nz[plane][r0 + 4] = m.nz[plane][r0 + 5] = nn;
      outMb_->totalCoeffs = uint16_t(outMb_->totalCoeffs + n);
      continue;
    }
    for (int i4 = 0; i4 < 4; ++i4) {
      const int r = kBlkToRaster[b8 * 4 + i4];
      int n;
      if (i16) n = readBlock(kCatByPlane[1][plane], plane, r, 15, 0);
      else n = readBlock(kCatByPlane[2][plane], plane, r, 16, 0);   // CAVLC 8x8: interleaved 4x4 lists
      if (n < 0) return fail("invalid residual block");
      m.nz[plane][r] = uint8_t(n);
      outMb_->totalCoeffs = uint16_t(outMb_->totalCoeffs + n);
    }
  }
  return true;
}

bool SliceDecoder::readResidual() {
  MbState& m = *cur_;
  if (!readResidualLuma(0)) return false;
  const int cat = pic_->chromaArrayType;
  if (cat == 1 || cat == 2) {
    const int numC8x8 = cat == 2 ? 2 : 1;
    const int cbpC = m.cbp >> 4;
    if (cbpC & 3) {
      for (int c = 0; c < 2; ++c) {
        const int n = readBlock(3, 1 + c, 0, 4 * numC8x8, c);
        if (n < 0) return fail("invalid chroma DC residual");
        if (n > 0) m.cbfDc = uint8_t(m.cbfDc | (2 << c));
        outMb_->coefDc[1 + c] = uint8_t(n);
        outMb_->totalCoeffs = uint16_t(outMb_->totalCoeffs + n);
      }
    }
    if (cbpC & 2) {
      for (int c = 0; c < 2; ++c) {
        for (int b = 0; b < 4 * numC8x8; ++b) {
          const int n = readBlock(4, 1 + c, b, 15, c);
          if (n < 0) return fail("invalid chroma AC residual");
          m.nz[1 + c][b] = uint8_t(n);
          outMb_->totalCoeffs = uint16_t(outMb_->totalCoeffs + n);
        }
      }
    }
  } else if (cat == 3) {
    if (!readResidualLuma(1)) return false;
    if (!readResidualLuma(2)) return false;
  }
  return true;
}

// ------------------------------------------------------------------------------------------------ output

void SliceDecoder::finishMb() {
  MbState& m = *cur_;
  H264MbInfo& o = *outMb_;
  ++mbsParsed_;
  o.mbAddr = uint32_t(curAddr_);
  o.mbX = uint16_t(mbX_);
  o.mbY = uint16_t(mbY_);
  o.x = mbX_ * 16;
  o.y = mbY_ * 16;
  o.decoded = true;
  o.sliceIndex = uint16_t(sliceNum_);
  o.mbType = m.mbType;
  o.fieldMb = pic_->field || curField_;
  o.transform8x8 = m.has(MbState::kT8x8);
  o.qpY = int8_t(qp_);
  o.qpCb = int8_t(chromaQp(qp_, pps_->chromaQpIndexOffset, pic_->qpBdOffsetC));
  o.qpCr = int8_t(chromaQp(qp_, pps_->secondChromaQpIndexOffset, pic_->qpBdOffsetC));
  o.qpDelta = int8_t(qpDelta_);
  o.lossless = sps_->qpprimeYZeroTransformBypass && qp_ + pic_->qpBdOffsetY == 0;
  o.cbp = m.has(MbState::kPcm) ? 0 : m.cbp;
  for (int i = 0; i < 4; ++i) o.subMbType[i] = subMbType_[i] >= 0 && numMbPart_ == 4 ? uint8_t(subMbType_[i]) : 0xFF;
  o.intra16x16Mode = m.has(MbState::kI16x16) ? int8_t((m.mbType - 1) % 4) : int8_t(-1);
  o.intraChromaMode = (m.has(MbState::kIntra) && !m.has(MbState::kPcm) &&
                       (pic_->chromaArrayType == 1 || pic_->chromaArrayType == 2))
                          ? int8_t(m.chromaPredMode)
                          : int8_t(-1);
  std::memcpy(o.intraModes, m.intraPred, 16);
  if (m.has(MbState::kPcm)) {
    std::memset(o.coefY, 0, 16);
    std::memset(o.coefCb, 0, 16);
    std::memset(o.coefCr, 0, 16);
  } else {
    std::memcpy(o.coefY, m.nz[0], 16);
    std::memcpy(o.coefCb, m.nz[1], 16);
    std::memcpy(o.coefCr, m.nz[2], 16);
  }
  // category
  if (m.has(MbState::kPcm)) o.category = BlockCategory::Pcm;
  else if (m.has(MbState::kIntra)) o.category = BlockCategory::Intra;
  else if (m.has(MbState::kSkip)) o.category = BlockCategory::Skip;
  else if (m.has(MbState::kDirect16)) o.category = BlockCategory::Direct;
  else {
    bool l0 = false, l1 = false;
    for (int b = 0; b < 4; ++b) {
      if (m.directMask & (1 << b)) continue;
      if (m.ref[0][b] >= 0) l0 = true;
      if (m.ref[1][b] >= 0) l1 = true;
    }
    o.category = (l0 && l1) ? BlockCategory::InterBi : (l1 ? BlockCategory::InterL1 : BlockCategory::InterL0);
    if (!l0 && !l1) o.category = BlockCategory::Direct;
  }
  // bits
  const uint64_t pos = isCabac_ ? cabac_.bitPos() : bs_.pos();
  o.bitPos = mbStart_;
  o.bits = uint32_t(pos > mbStart_ ? pos - mbStart_ : 0);
  if (residualEnd_ > residualStart_) {
    o.bitsResidual = uint32_t(residualEnd_ - residualStart_);
    o.bitsPred = residualStart_ > mbStart_ ? uint32_t(residualStart_ - mbStart_) : 0;
  } else {
    o.bitsResidual = 0;
    o.bitsPred = o.bits;
  }
  if (setup_->nalStreamOffset >= 0) {
    const uint64_t byte = mbStart_ / 8;
    const auto& ep = setup_->epPositions;
    const size_t epBefore = size_t(std::upper_bound(ep.begin(), ep.end(), uint32_t(byte)) - ep.begin());
    o.streamBitPos = (setup_->nalStreamOffset + setup_->nalHeaderBytes + int64_t(byte) + int64_t(epBefore)) * 8 +
                     int64_t(mbStart_ % 8);
  }
  if (m.has(MbState::kIntra)) {
    std::memset(m.ref, -1, sizeof(m.ref));
    std::memset(m.mv, 0, sizeof(m.mv));
  }
  emitPartitions();
  storeMotion();
}

const RefPic* SliceDecoder::refPic(int list, int refIdx) const {
  if (refIdx < 0) return nullptr;
  if (pic_->mbaff && curField_) {
    if (refIdx >= 2 * kMaxRefIdx) return nullptr;
    const RefPic* r = &setup_->fieldList[curAddr_ & 1][list][refIdx];
    return r->fs ? r : nullptr;
  }
  if (refIdx >= kMaxRefIdx) return nullptr;
  const RefPic* r = &setup_->list[list][refIdx];
  return r->fs ? r : nullptr;
}

void SliceDecoder::storeMotion() {
  if (!pic_->cur || !pic_->cur->motion) return;
  MotionMb* mm = pic_->cur->motion->at(mbX_, storageRow_);
  if (!mm) return;
  const MbState& m = *cur_;
  mm->flags = MotionMb::kDecoded;
  if (m.has(MbState::kIntra)) mm->flags |= MotionMb::kIntra;
  if (pic_->field || curField_) mm->flags |= MotionMb::kField;
  for (int l = 0; l < 2; ++l) {
    for (int b = 0; b < 4; ++b) {
      mm->ref[l][b] = m.ref[l][b];
      const RefPic* r = refPic(l, m.ref[l][b]);
      mm->refId[l][b] = r ? r->id() : -1;
    }
  }
  std::memcpy(mm->mv, m.mv, sizeof(mm->mv));
}

void SliceDecoder::addPartition(int x, int y, int w, int h, int mbPartIdx, int subMbPartIdx, int subMbType, bool direct) {
  const MbState& m = *cur_;
  H264Partition p;
  p.x = uint8_t(x);
  p.y = uint8_t(y);
  p.w = uint8_t(w);
  p.h = uint8_t(h);
  p.mbPartIdx = uint8_t(mbPartIdx);
  p.subMbPartIdx = uint8_t(subMbPartIdx);
  p.subMbType = subMbType >= 0 ? uint8_t(subMbType) : uint8_t(0xFF);
  p.direct = direct;
  const int b4 = (y / 4) * 4 + x / 4;
  const int b8 = (y / 8) * 2 + x / 8;
  for (int l = 0; l < 2; ++l) {
    p.refIdx[l] = m.ref[l][b8];
    if (p.refIdx[l] < 0) continue;
    p.mv[l][0] = m.mv[l][b4][0];
    p.mv[l][1] = m.mv[l][b4][1];
    p.mvd[l][0] = mvdSigned_[l][b4][0];
    p.mvd[l][1] = mvdSigned_[l][b4][1];
    const RefPic* r = refPic(l, p.refIdx[l]);
    if (r) {
      p.refPoc[l] = r->poc;
      p.refLongTerm[l] = r->longTerm;
    }
  }
  pic_->out->partitions.push_back(p);
}

void SliceDecoder::emitPartitions() {
  H264MbInfo& o = *outMb_;
  const MbState& m = *cur_;
  o.firstPartition = uint32_t(pic_->out->partitions.size());
  o.numPartitions = 0;
  if (m.has(MbState::kIntra)) return;
  auto same4x4 = [&](int a, int b) {
    for (int l = 0; l < 2; ++l) {
      if (m.ref[l][((a >> 3) << 1) | ((a & 3) >> 1)] != m.ref[l][((b >> 3) << 1) | ((b & 3) >> 1)]) return false;
      if (m.mv[l][a][0] != m.mv[l][b][0] || m.mv[l][a][1] != m.mv[l][b][1]) return false;
    }
    return true;
  };
  auto emitDirect8x8 = [&](int b8, int mbPartIdx) {
    const int r0 = ((b8 >> 1) * 2) * 4 + (b8 & 1) * 2;
    if (same4x4(r0, r0 + 1) && same4x4(r0, r0 + 4) && same4x4(r0, r0 + 5)) {
      addPartition((b8 & 1) * 8, (b8 >> 1) * 8, 8, 8, mbPartIdx, 0, mbPartIdx >= 0 && numMbPart_ == 4 ? 0 : -1, true);
    } else {
      for (int j = 0; j < 4; ++j)
        addPartition((b8 & 1) * 8 + (j & 1) * 4, (b8 >> 1) * 8 + (j >> 1) * 4, 4, 4, mbPartIdx, j,
                     numMbPart_ == 4 ? 0 : -1, true);
    }
  };
  if (m.has(MbState::kDirect16)) {
    bool all = true;
    for (int b = 1; b < 16 && all; ++b) all = same4x4(0, b);
    if (all) addPartition(0, 0, 16, 16, 0, 0, -1, true);
    else
      for (int b8 = 0; b8 < 4; ++b8) emitDirect8x8(b8, b8);
  } else if (m.has(MbState::kSkip)) {
    addPartition(0, 0, 16, 16, 0, 0, -1, false);
  } else if (numMbPart_ == 4) {
    for (int i = 0; i < 4; ++i) {
      if (isB_ && subMbType_[i] == 0) {
        emitDirect8x8(i, i);
        continue;
      }
      const SubMbDesc& d = isB_ ? kBSubDesc[subMbType_[i]] : kPSubDesc[subMbType_[i]];
      const int bx = (i & 1) * 8, by = (i >> 1) * 8;
      for (int j = 0; j < d.parts; ++j) {
        const int px = bx + (d.w == 8 ? 0 : (j % (8 / d.w)) * d.w);
        const int py = by + (d.h == 8 ? 0 : (j / (8 / d.w)) * d.h);
        addPartition(px, py, d.w, d.h, i, j, subMbType_[i], false);
      }
    }
  } else {
    const InterMbDesc& d = interDesc(mbType_);
    for (int p = 0; p < d.parts; ++p)
      addPartition(d.w == 8 ? 8 * p : 0, d.h == 8 ? 8 * p : 0, d.w, d.h, p, 0, -1, false);
  }
  o.numPartitions = uint8_t(pic_->out->partitions.size() - o.firstPartition);
}

}  // namespace h264
}  // namespace codec
}  // namespace mats
