// HEVC slice_segment_data() parsing (ITU-T H.265 7.3.8 / 9.3) without pixel reconstruction.
#include "HevcSliceData.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "HevcMvDerivation.h"

namespace mats {
namespace codec {
namespace hevc {

// ------------------------------------------------------------------------------------------------ geometry

bool PicContext::setup(const HevcSps& s, const HevcPps& p, std::string* err) {
  sps = s;
  pps = p;
  width = s.picWidthInLumaSamples;
  height = s.picHeightInLumaSamples;
  ctbLog2 = s.ctbLog2Size();
  minCbLog2 = s.log2MinLumaCodingBlockSize;
  minTbLog2 = s.log2MinLumaTransformBlockSize;
  maxTbLog2 = s.log2MinLumaTransformBlockSize + s.log2DiffMaxMinLumaTransformBlockSize;
  if (width <= 0 || height <= 0 || width > 16888 || height > 16888 || ctbLog2 < 4 || ctbLog2 > 6 || minCbLog2 < 3 ||
      minCbLog2 > ctbLog2 || minTbLog2 < 2 || minTbLog2 >= minCbLog2 || maxTbLog2 > 5 || maxTbLog2 > ctbLog2 ||
      maxTbLog2 < minTbLog2) {
    if (err) *err = "unsupported or invalid SPS block size configuration";
    return false;
  }
  if (int64_t(width) * int64_t(height) > 35651584) {  // MaxLumaPs of level 6.2
    if (err) *err = "picture size exceeds the level 6.2 limit";
    return false;
  }
  if ((width % (1 << minCbLog2)) || (height % (1 << minCbLog2))) {
    if (err) *err = "picture size is not a multiple of MinCbSizeY";
    return false;
  }
  ctbSize = 1 << ctbLog2;
  widthCtbs = (width + ctbSize - 1) >> ctbLog2;
  heightCtbs = (height + ctbSize - 1) >> ctbLog2;
  sizeCtbs = widthCtbs * heightCtbs;
  w4 = width >> 2;
  h4 = height >> 2;
  chromaArrayType = s.chromaArrayType();
  subWidthC = (chromaArrayType == 1 || chromaArrayType == 2) ? 2 : 1;
  subHeightC = chromaArrayType == 1 ? 2 : 1;
  qpBdOffsetY = 6 * (s.bitDepthLuma - 8);
  qpBdOffsetC = 6 * (s.bitDepthChroma - 8);
  log2MinCuQpDeltaSize = ctbLog2 - (p.cuQpDeltaEnabled ? p.diffCuQpDeltaDepth : 0);
  log2MinCuChromaQpOffsetSize = ctbLog2 - (p.chromaQpOffsetListEnabled ? p.diffCuChromaQpOffsetDepth : 0);
  if (log2MinCuQpDeltaSize < minCbLog2) log2MinCuQpDeltaSize = minCbLog2;
  if (log2MinCuChromaQpOffsetSize < minCbLog2) log2MinCuChromaQpOffsetSize = minCbLog2;

  // tiles (6.5.1)
  colBd.assign(1, 0);
  rowBd.assign(1, 0);
  if (p.tilesEnabled) {
    std::vector<int> cw, rh;
    p.tileGrid(s, &cw, &rh);
    int acc = 0;
    for (int w : cw) {
      acc += w;
      colBd.push_back(acc);
    }
    acc = 0;
    for (int h : rh) {
      acc += h;
      rowBd.push_back(acc);
    }
    if (colBd.back() != widthCtbs || rowBd.back() != heightCtbs || cw.empty() || rh.empty()) {
      if (err) *err = "inconsistent tile grid";
      return false;
    }
    for (size_t i = 1; i < colBd.size(); ++i)
      if (colBd[i] <= colBd[i - 1]) {
        if (err) *err = "inconsistent tile grid";
        return false;
      }
    for (size_t i = 1; i < rowBd.size(); ++i)
      if (rowBd[i] <= rowBd[i - 1]) {
        if (err) *err = "inconsistent tile grid";
        return false;
      }
  } else {
    colBd.push_back(widthCtbs);
    rowBd.push_back(heightCtbs);
  }
  const int numCols = int(colBd.size()) - 1, numRows = int(rowBd.size()) - 1;
  ctbColOfTile.assign(size_t(widthCtbs), 0);
  for (int i = 0; i < numCols; ++i)
    for (int x = colBd[size_t(i)]; x < colBd[size_t(i) + 1]; ++x) ctbColOfTile[size_t(x)] = i;
  ctbAddrRsToTs.assign(size_t(sizeCtbs), 0);
  ctbAddrTsToRs.assign(size_t(sizeCtbs), 0);
  tileIdTs.assign(size_t(sizeCtbs), 0);
  ctbTileIdx.assign(size_t(sizeCtbs), 0);
  for (int rs = 0; rs < sizeCtbs; ++rs) {
    int tbX = rs % widthCtbs, tbY = rs / widthCtbs;
    int tileX = ctbColOfTile[size_t(tbX)];
    int tileY = 0;
    for (int j = 0; j < numRows; ++j)
      if (tbY >= rowBd[size_t(j)]) tileY = j;
    int v = 0;
    for (int i = 0; i < tileX; ++i) v += (rowBd[size_t(tileY) + 1] - rowBd[size_t(tileY)]) * (colBd[size_t(i) + 1] - colBd[size_t(i)]);
    for (int j = 0; j < tileY; ++j) v += widthCtbs * (rowBd[size_t(j) + 1] - rowBd[size_t(j)]);
    v += (tbY - rowBd[size_t(tileY)]) * (colBd[size_t(tileX) + 1] - colBd[size_t(tileX)]) + tbX - colBd[size_t(tileX)];
    if (v < 0 || v >= sizeCtbs) {
      if (err) *err = "inconsistent tile grid";
      return false;
    }
    ctbAddrRsToTs[size_t(rs)] = v;
    ctbAddrTsToRs[size_t(v)] = rs;
    ctbTileIdx[size_t(rs)] = tileY * numCols + tileX;
  }
  for (int ts = 0; ts < sizeCtbs; ++ts) tileIdTs[size_t(ts)] = ctbTileIdx[size_t(ctbAddrTsToRs[size_t(ts)])];

  ctbSliceAddr.assign(size_t(sizeCtbs), -1);
  blk.assign(size_t(w4) * size_t(h4), BlkState());
  mvf.assign(size_t(w4) * size_t(h4), MvField());
  colField.assign(size_t((width + 15) >> 4) * size_t((height + 15) >> 4), ColMv());
  wppStorageValid = false;
  dsStorageValid = false;
  prevQpY = 26;
  sliceCount = 0;
  return true;
}

// ------------------------------------------------------------------------------------------------ scans

namespace {

struct ScanPos {
  uint8_t x, y;
};

struct ScanTables {
  // [log2BlockSize 0..3][scanIdx 0 diag, 1 horizontal, 2 vertical][pos]
  ScanPos scan[4][3][64];
  uint8_t inv[4][3][8][8];  // [log2][scanIdx][y][x] -> pos
};

ScanTables buildScans() {
  ScanTables t{};
  for (int log2 = 0; log2 < 4; ++log2) {
    int blk = 1 << log2;
    // 6.5.3 up-right diagonal
    int i = 0, x = 0, y = 0;
    bool stop = false;
    while (!stop) {
      while (y >= 0) {
        if (x < blk && y < blk) {
          t.scan[log2][0][i].x = uint8_t(x);
          t.scan[log2][0][i].y = uint8_t(y);
          ++i;
        }
        --y;
        ++x;
      }
      y = x;
      x = 0;
      if (i >= blk * blk) stop = true;
    }
    // 6.5.4 horizontal, 6.5.5 vertical
    for (int k = 0; k < blk * blk; ++k) {
      t.scan[log2][1][k].x = uint8_t(k % blk);
      t.scan[log2][1][k].y = uint8_t(k / blk);
      t.scan[log2][2][k].x = uint8_t(k / blk);
      t.scan[log2][2][k].y = uint8_t(k % blk);
    }
    for (int s = 0; s < 3; ++s)
      for (int k = 0; k < blk * blk; ++k) t.inv[log2][s][t.scan[log2][s][k].y][t.scan[log2][s][k].x] = uint8_t(k);
  }
  return t;
}

const ScanTables& scans() {
  static const ScanTables t = buildScans();
  return t;
}

const uint8_t kCtxIdxMap4x4[16] = {0, 1, 4, 5, 2, 3, 4, 5, 6, 6, 8, 8, 7, 7, 8, 8};
const uint8_t kChroma422ModeMap[35] = {0,  1,  2,  2,  2,  2,  3,  5,  7,  8,  10, 12, 13, 15, 17, 18, 19, 20,
                                       21, 22, 23, 23, 24, 24, 25, 25, 26, 27, 27, 28, 28, 29, 29, 30, 31};
const int kQpCTable[14] = {29, 30, 31, 32, 33, 33, 34, 34, 35, 35, 36, 36, 37, 37};

int clip3(int lo, int hi, int v) { return v < lo ? lo : (v > hi ? hi : v); }

int popcount16(uint32_t v) {
  int n = 0;
  while (v) {
    v &= v - 1;
    ++n;
  }
  return n;
}

// Current coding unit state.
struct CuState {
  int x0 = 0, y0 = 0, log2CbSize = 3, nCbS = 8;
  HevcCuPredMode predMode = HevcCuPredMode::Intra;
  HevcPartMode partMode = HevcPartMode::Part2Nx2N;
  bool tqBypass = false;
  bool intraSplit = false;
  int maxTrafoDepth = 0;
  bool mergeFlag0 = false;
  uint8_t intraChromaSyntax[4] = {0, 0, 0, 0};
  uint8_t intraChroma[4] = {0, 0, 0, 0};
  int cuIdx = 0;
  bool isIntra() const { return predMode == HevcCuPredMode::Intra; }
};

class Decoder {
 public:
  Decoder(PicContext& pic, const SliceContext& slice, HevcPictureBlocks* out, bool keepCand, HevcSliceBlockInfo* info)
      : pic_(pic), sl_(slice), sh_(slice.sh), out_(out), keepCand_(keepCand), info_(info) {}

  bool run(const uint8_t* rbsp, size_t size, size_t dataStart, const std::vector<size_t>* epb);

 private:
  // --- helpers
  void fail(const std::string& msg) {
    if (!failed_) {
      failed_ = true;
      info_->error = msg;
    }
  }
  int bin(int ctxIdx, SE e) { return eng_.decodeBin(ctx_.state[ctxIdx], e); }
  int bypass(SE e) { return eng_.decodeBypass(e); }
  void initCtx() { initContexts(&ctx_, cabacInitType(sh_.sliceType, sh_.cabacInit), sh_.sliceQpY); }
  bool startSubstream(size_t byte);
  void syncWpp(int ctbAddrRs);
  bool checkEntryPoint(size_t byte);

  // --- syntax
  void parseSao(int rx, int ry, HevcCtuInfo& ctu);
  bool codingQuadtree(int x0, int y0, int log2CbSize, int depth);
  void codingUnit(int x0, int y0, int log2CbSize, int depth);
  void predictionUnit(CuState& cu, int x0, int y0, int nPbW, int nPbH, int partIdx);
  void mvdCoding(HevcMv* mvd);
  void pcmSample(CuState& cu);
  void intraModes(CuState& cu, HevcCuInfo& rec);
  void transformTree(CuState& cu, int x0, int y0, int xBase, int yBase, int log2TrafoSize, int trafoDepth, int blkIdx,
                     const uint8_t parentCbfCb[2], const uint8_t parentCbfCr[2]);
  void transformUnit(CuState& cu, int x0, int y0, int xBase, int yBase, int log2TrafoSize, int trafoDepth, int blkIdx,
                     bool cbfLuma, const uint8_t cbfCb[2], const uint8_t cbfCr[2], const uint8_t parentCbfCb[2],
                     const uint8_t parentCbfCr[2]);
  int residualCoding(CuState& cu, int x0, int y0, int log2TrafoSize, int cIdx, bool* transformSkipOut);
  uint32_t coeffAbsLevelRemaining(int rice);
  void deltaQp();
  void chromaQpOffset();
  void crossCompPred(int c);
  void startQg();
  int computeQpY(int xCb, int yCb);
  void markCu(const CuState& cu, int depth);
  void storeMotion(int x0, int y0, int w, int h, const MvField& f);
  int intraPredModeY(int xPb, int yPb, int prevFlag, int mpmIdx, int remMode);
  int chromaModeOf(const CuState& cu, int x, int y) const;
  int chromaSyntaxOf(const CuState& cu, int x, int y) const;

  PicContext& pic_;
  const SliceContext& sl_;
  const HevcSliceHeader& sh_;
  HevcPictureBlocks* out_;
  bool keepCand_;
  HevcSliceBlockInfo* info_;
  CabacEngine eng_;
  CabacContexts ctx_{};
  const uint8_t* rbsp_ = nullptr;
  size_t size_ = 0;
  size_t dataStart_ = 0;
  const std::vector<size_t>* epb_ = nullptr;
  size_t substreamIdx_ = 0;
  uint64_t rawDataStart_ = 0;
  bool failed_ = false;
  int ctbAddrTs_ = 0, ctbAddrRs_ = 0;
  int ctuIdx_ = 0;
  // QP state
  bool resetQpPrev_ = true;
  int qgPrevQp_ = 26;
  bool isCuQpDeltaCoded_ = false;
  int cuQpDeltaVal_ = 0;
  bool isCuChromaQpOffsetCoded_ = false;
  int cuQpOffsetCb_ = 0, cuQpOffsetCr_ = 0;
};

// ------------------------------------------------------------------------------------------------ CABAC setup

bool Decoder::startSubstream(size_t byte) {
  if (byte >= size_) {
    fail("substream starts beyond the end of the slice data");
    return false;
  }
  eng_.start(rbsp_, size_, byte);
  return true;
}

void Decoder::syncWpp(int ctbAddrRs) {
  // 9.3.1: spatial neighbour T (x0 + CtbSizeY, y0 - CtbSizeY)
  int x0 = (ctbAddrRs % pic_.widthCtbs) << pic_.ctbLog2;
  int y0 = (ctbAddrRs / pic_.widthCtbs) << pic_.ctbLog2;
  int xT = x0 + pic_.ctbSize, yT = y0 - pic_.ctbSize;
  bool availT = false;
  if (xT < pic_.width && yT >= 0) {
    int ctbT = pic_.ctbAddrOf(xT, yT);
    availT = pic_.ctbSliceAddr[size_t(ctbT)] == int32_t(sl_.sliceAddrRs) &&
             pic_.ctbTileIdx[size_t(ctbT)] == pic_.ctbTileIdx[size_t(ctbAddrRs)];
  }
  if (availT && pic_.wppStorageValid)
    ctx_ = pic_.wppStorage;
  else
    initCtx();
}

bool Decoder::checkEntryPoint(size_t byte) {
  // entry_point_offset_minus1[] count NAL bytes (emulation prevention bytes included) from the slice data start
  if (!epb_) return true;
  if (substreamIdx_ == 0 || substreamIdx_ > sh_.entryPointOffsetMinus1.size()) return true;
  uint64_t expectedRaw = rawDataStart_;
  for (size_t i = 0; i < substreamIdx_; ++i) expectedRaw += uint64_t(sh_.entryPointOffsetMinus1[i]) + 1;
  uint64_t raw = uint64_t(byte) + 2;
  for (size_t p : *epb_) {
    if (p <= raw)
      ++raw;
    else
      break;
  }
  ++info_->entryPointsChecked;
  if (raw != expectedRaw) {
    ++info_->entryPointMismatches;
    return false;
  }
  return true;
}

// ------------------------------------------------------------------------------------------------ slice data

bool Decoder::run(const uint8_t* rbsp, size_t size, size_t dataStart, const std::vector<size_t>* epb) {
  rbsp_ = rbsp;
  size_ = size;
  dataStart_ = dataStart;
  epb_ = epb;
  HevcSyntaxBits* stats = &out_->syntax;
  eng_.setStats(stats);
  if (epb_) {
    uint64_t raw = uint64_t(dataStart) + 2;
    for (size_t p : *epb_) {
      if (p <= raw)
        ++raw;
      else
        break;
    }
    rawDataStart_ = raw;
  }
  const PicContext& pc = pic_;
  int ctbAddrRs = int(sh_.sliceSegmentAddress);
  if (ctbAddrRs < 0 || ctbAddrRs >= pc.sizeCtbs) {
    fail("slice_segment_address out of range");
    return false;
  }
  ctbAddrTs_ = pc.ctbAddrRsToTs[size_t(ctbAddrRs)];
  info_->firstCtu = int(out_->ctus.size());
  info_->dataBitOffset = uint64_t(dataStart) * 8;
  info_->rbspDataBits = size > dataStart ? uint64_t(size - dataStart) * 8 : 0;
  info_->numEntryPoints = int(sh_.numEntryPointOffsets);

  if (!startSubstream(dataStart)) return false;
  // context initialisation at the start of the slice segment (9.3.1)
  {
    bool firstInTile = ctbAddrTs_ == 0 || pc.tileIdTs[size_t(ctbAddrTs_)] != pc.tileIdTs[size_t(ctbAddrTs_ - 1)];
    bool wppRowStart = pc.pps.entropyCodingSyncEnabled &&
                       (ctbAddrRs % pc.widthCtbs == 0 || pc.tileIdOfRs(ctbAddrRs) != pc.tileIdOfRs(ctbAddrRs - 1));
    pic_.ctbSliceAddr[size_t(ctbAddrRs)] = int32_t(sl_.sliceAddrRs);  // needed by the T availability check
    if (firstInTile) {
      initCtx();
    } else if (wppRowStart) {
      syncWpp(ctbAddrRs);
    } else if (sh_.dependentSliceSegment) {
      if (pic_.dsStorageValid) {
        ctx_ = pic_.dsStorage;
      } else {
        initCtx();
        fail("dependent slice segment without preceding slice segment data");
      }
    } else {
      initCtx();
    }
    resetQpPrev_ = !sh_.dependentSliceSegment || firstInTile || wppRowStart;
    if (!sh_.dependentSliceSegment) {
      cuQpOffsetCb_ = 0;
      cuQpOffsetCr_ = 0;
    }
  }

  uint64_t substreamStartBit = uint64_t(dataStart) * 8;
  bool endOfSlice = false;
  const bool saoInSlice = sh_.sliceSaoLuma || sh_.sliceSaoChroma;
  while (!failed_) {
    ctbAddrRs = pc.ctbAddrTsToRs[size_t(ctbAddrTs_)];
    ctbAddrRs_ = ctbAddrRs;
    const int xCtb = (ctbAddrRs % pc.widthCtbs) << pc.ctbLog2;
    const int yCtb = (ctbAddrRs / pc.widthCtbs) << pc.ctbLog2;
    if (out_->ctuIndexByRs[size_t(ctbAddrRs)] >= 0) {
      fail("CTU decoded twice (overlapping slices)");
      break;
    }
    pic_.ctbSliceAddr[size_t(ctbAddrRs)] = int32_t(sl_.sliceAddrRs);
    ctuIdx_ = int(out_->ctus.size());
    out_->ctuIndexByRs[size_t(ctbAddrRs)] = ctuIdx_;
    out_->ctus.emplace_back();
    {
      HevcCtuInfo& ctu = out_->ctus.back();
      ctu.addrRs = ctbAddrRs;
      ctu.addrTs = ctbAddrTs_;
      ctu.x = xCtb;
      ctu.y = yCtb;
      ctu.sliceIdx = int(out_->slices.size()) - 1;
      ctu.sliceAddrRs = int(sl_.sliceAddrRs);
      ctu.tileIdx = pc.ctbTileIdx[size_t(ctbAddrRs)];
      ctu.bitOffset = substreamStartBit;
      ctu.firstCu = int(out_->cus.size());
    }
    const uint64_t ctuStart = substreamStartBit;
    if (saoInSlice) {
      uint64_t p0 = eng_.bitPos();
      parseSao(xCtb >> pc.ctbLog2, yCtb >> pc.ctbLog2, out_->ctus[size_t(ctuIdx_)]);
      out_->ctus[size_t(ctuIdx_)].saoBits = uint32_t(eng_.bitPos() - p0);
    }
    codingQuadtree(xCtb, yCtb, pc.ctbLog2, 0);
    if (failed_) break;
    endOfSlice = eng_.decodeTerminate(SE::EndOfSliceSegmentFlag) != 0;
    {
      HevcCtuInfo& ctu = out_->ctus[size_t(ctuIdx_)];
      uint64_t end = eng_.bitPos();
      ctu.bits = uint32_t(end - ctuStart);
      ctu.numCu = int(out_->cus.size()) - ctu.firstCu;
      for (int i = ctu.firstCu; i < ctu.firstCu + ctu.numCu; ++i) {
        ctu.predBits += out_->cus[size_t(i)].predBits;
        ctu.transformBits += out_->cus[size_t(i)].transformBits;
      }
      ctu.otherBits = ctu.bits >= ctu.predBits + ctu.transformBits ? ctu.bits - ctu.predBits - ctu.transformBits : 0;
      substreamStartBit = end;
    }
    if (eng_.overrun()) {
      fail("slice data truncated (CABAC read past the end of the NAL unit)");
      break;
    }
    // WPP storage (9.3.2.4) after the 2nd CTB of a row of a tile
    if (pc.pps.entropyCodingSyncEnabled) {
      const bool store = ctbAddrRs % pc.widthCtbs == 1 ||
                         (ctbAddrRs > 1 && pc.tileIdOfRs(ctbAddrRs) != pc.tileIdOfRs(ctbAddrRs - 2));
      if (store) {
        pic_.wppStorage = ctx_;
        pic_.wppStorageValid = true;
      }
    }
    ++ctbAddrTs_;
    if (endOfSlice) break;
    if (ctbAddrTs_ >= pc.sizeCtbs) {
      fail("end_of_slice_segment_flag missing at the end of the picture");
      break;
    }
    const int nextRs = pc.ctbAddrTsToRs[size_t(ctbAddrTs_)];
    bool newTile = pc.pps.tilesEnabled && pc.tileIdTs[size_t(ctbAddrTs_)] != pc.tileIdTs[size_t(ctbAddrTs_ - 1)];
    bool newRow = pc.pps.entropyCodingSyncEnabled &&
                  (nextRs % pc.widthCtbs == 0 || pc.tileIdOfRs(nextRs) != pc.tileIdOfRs(nextRs - 1));
    if (newTile || newRow) {
      int one = eng_.decodeTerminate(SE::EndOfSubsetOneBit);
      if (!one) {
        fail("end_of_subset_one_bit is not 1");
        break;
      }
      uint64_t p = eng_.bitPos();
      size_t nextByte = size_t((p + 7) >> 3);
      out_->syntax.bins[size_t(SE::AlignmentBits)] += nextByte * 8 - p;
      out_->syntax.bits[size_t(SE::AlignmentBits)] += double(nextByte * 8 - p);
      ++substreamIdx_;
      checkEntryPoint(nextByte);
      if (!startSubstream(nextByte)) break;
      substreamStartBit = uint64_t(nextByte) * 8;
      pic_.ctbSliceAddr[size_t(nextRs)] = int32_t(sl_.sliceAddrRs);
      if (newTile)
        initCtx();
      else
        syncWpp(nextRs);
      resetQpPrev_ = true;
    }
  }
  info_->numCtu = int(out_->ctus.size()) - info_->firstCtu;
  if (failed_) {
    info_->dataBits = eng_.bitPos() > uint64_t(dataStart) * 8 ? eng_.bitPos() - uint64_t(dataStart) * 8 : 0;
    return false;
  }
  info_->parsed = true;
  // dependent slice storage (9.3.2.4)
  if (pc.pps.dependentSliceSegmentsEnabled) {
    pic_.dsStorage = ctx_;
    pic_.dsStorageValid = true;
  }
  // Sync check: the bit consumed last by the terminate bin is rbsp_stop_one_bit, followed by
  // rbsp_alignment_zero_bits and cabac_zero_words (0x0000) up to the end of the RBSP.
  const uint64_t p = eng_.bitPos();
  info_->dataBits = p - uint64_t(dataStart) * 8;
  out_->syntax.measuredBits += info_->dataBits;
  bool ok = p >= 1 && p <= uint64_t(size) * 8;
  if (ok) {
    uint64_t stop = p - 1;
    ok = ((rbsp[stop >> 3] >> (7 - (stop & 7))) & 1) != 0;
    for (uint64_t b = p; ok && (b & 7); ++b) ok = ((rbsp[b >> 3] >> (7 - (b & 7))) & 1) == 0;
    for (size_t i = size_t((p + 7) >> 3); ok && i < size; ++i) ok = rbsp[i] == 0;
  }
  info_->syncOk = ok && info_->entryPointMismatches == 0 && !eng_.overrun();
  if (!ok) info_->error = "slice data end does not match rbsp_slice_segment_trailing_bits";
  else if (info_->entryPointMismatches) info_->error = "entry point offsets do not match the parsed substreams";
  return true;
}

// ------------------------------------------------------------------------------------------------ SAO

void Decoder::parseSao(int rx, int ry, HevcCtuInfo& ctu) {
  const PicContext& pc = pic_;
  HevcSaoParams& sao = ctu.sao;
  const int rs = ctbAddrRs_;
  if (rx > 0) {
    bool leftInSlice = rs > int(sl_.sliceAddrRs);
    bool leftInTile = pc.tileIdOfRs(rs) == pc.tileIdOfRs(rs - 1);
    if (leftInSlice && leftInTile) sao.mergeLeft = bin(kCtxSaoMerge, SE::SaoMergeFlag) != 0;
  }
  if (ry > 0 && !sao.mergeLeft) {
    bool upInSlice = (rs - pc.widthCtbs) >= int(sl_.sliceAddrRs);
    bool upInTile = pc.tileIdOfRs(rs) == pc.tileIdOfRs(rs - pc.widthCtbs);
    if (upInSlice && upInTile) sao.mergeUp = bin(kCtxSaoMerge, SE::SaoMergeFlag) != 0;
  }
  if (sao.mergeLeft || sao.mergeUp) {
    int src = out_->ctuIndexByRs[size_t(sao.mergeLeft ? rs - 1 : rs - pc.widthCtbs)];
    if (src >= 0) {
      HevcSaoParams copy = out_->ctus[size_t(src)].sao;
      copy.mergeLeft = sao.mergeLeft;
      copy.mergeUp = sao.mergeUp;
      sao = copy;
    }
    return;
  }
  const int numComp = pc.chromaArrayType != 0 ? 3 : 1;
  for (int c = 0; c < numComp; ++c) {
    if (!((sh_.sliceSaoLuma && c == 0) || (sh_.sliceSaoChroma && c > 0))) {
      sao.type[c] = HevcSaoType::NotApplied;
      continue;
    }
    if (c < 2) {
      int t = 0;
      if (bin(kCtxSaoTypeIdx, SE::SaoTypeIdx)) t = bypass(SE::SaoTypeIdx) ? 2 : 1;
      sao.type[c] = HevcSaoType(t);
    } else {
      sao.type[2] = sao.type[1];
      sao.eoClass[2] = sao.eoClass[1];
    }
    if (sao.type[c] == HevcSaoType::NotApplied) continue;
    const int bitDepth = c == 0 ? pc.sps.bitDepthLuma : pc.sps.bitDepthChroma;
    const int cMax = (1 << (std::min(bitDepth, 10) - 5)) - 1;
    const int scale = c == 0 ? pc.pps.log2SaoOffsetScaleLuma : pc.pps.log2SaoOffsetScaleChroma;
    int absv[4];
    for (int i = 0; i < 4; ++i) {
      int v = 0;
      while (v < cMax && bypass(SE::SaoOffsetAbs)) ++v;
      absv[i] = v;
    }
    if (sao.type[c] == HevcSaoType::Band) {
      for (int i = 0; i < 4; ++i) {
        int sign = absv[i] ? bypass(SE::SaoOffsetSign) : 0;
        sao.offset[c][i] = int16_t((sign ? -absv[i] : absv[i]) * (1 << scale));
      }
      sao.bandPosition[c] = uint8_t(eng_.decodeBypassBits(5, SE::SaoBandPosition));
    } else {
      if (c < 2) sao.eoClass[c] = int8_t(eng_.decodeBypassBits(2, SE::SaoEoClass));
      for (int i = 0; i < 4; ++i) sao.offset[c][i] = int16_t((i < 2 ? absv[i] : -absv[i]) * (1 << scale));
    }
  }
}

// ------------------------------------------------------------------------------------------------ quadtree / CU

void Decoder::startQg() {
  // qPY_PREV: SliceQpY for the first QG of a slice / tile / CTB row (WPP), else QpY of the previous CU.
  // resetQpPrev_ stays set until the first CU of the QG is decoded (nested quadtree levels >= QG size).
  qgPrevQp_ = resetQpPrev_ ? sh_.sliceQpY : pic_.prevQpY;
}

int Decoder::computeQpY(int xCb, int yCb) {
  const PicContext& pc = pic_;
  const int mask = (1 << pc.log2MinCuQpDeltaSize) - 1;
  const int xQg = xCb - (xCb & mask), yQg = yCb - (yCb & mask);
  const int curCtb = ctbAddrRs_;
  int qpA = qgPrevQp_, qpB = qgPrevQp_;
  if (pc.available(xCb, yCb, xQg - 1, yQg) && pc.ctbAddrOf(xQg - 1, yQg) == curCtb) qpA = pc.blkAt(xQg - 1, yQg).qpY;
  if (pc.available(xCb, yCb, xQg, yQg - 1) && pc.ctbAddrOf(xQg, yQg - 1) == curCtb) qpB = pc.blkAt(xQg, yQg - 1).qpY;
  int pred = (qpA + qpB + 1) >> 1;
  return ((pred + cuQpDeltaVal_ + 52 + 2 * pc.qpBdOffsetY) % (52 + pc.qpBdOffsetY)) - pc.qpBdOffsetY;
}

bool Decoder::codingQuadtree(int x0, int y0, int log2CbSize, int depth) {
  const PicContext& pc = pic_;
  const int cbSize = 1 << log2CbSize;
  int split;
  if (x0 + cbSize <= pc.width && y0 + cbSize <= pc.height && log2CbSize > pc.minCbLog2) {
    int inc = 0;
    if (pc.available(x0, y0, x0 - 1, y0) && pc.blkAt(x0 - 1, y0).ctDepth > depth) ++inc;
    if (pc.available(x0, y0, x0, y0 - 1) && pc.blkAt(x0, y0 - 1).ctDepth > depth) ++inc;
    split = bin(kCtxSplitCu + inc, SE::SplitCuFlag);
  } else {
    split = log2CbSize > pc.minCbLog2 ? 1 : 0;
  }
  if (log2CbSize >= pc.log2MinCuQpDeltaSize) {
    isCuQpDeltaCoded_ = false;
    cuQpDeltaVal_ = 0;
    startQg();
  }
  if (sh_.cuChromaQpOffsetEnabled && log2CbSize >= pc.log2MinCuChromaQpOffsetSize) isCuChromaQpOffsetCoded_ = false;
  if (split) {
    const int x1 = x0 + (cbSize >> 1), y1 = y0 + (cbSize >> 1);
    codingQuadtree(x0, y0, log2CbSize - 1, depth + 1);
    if (failed_) return false;
    if (x1 < pc.width) codingQuadtree(x1, y0, log2CbSize - 1, depth + 1);
    if (failed_) return false;
    if (y1 < pc.height) codingQuadtree(x0, y1, log2CbSize - 1, depth + 1);
    if (failed_) return false;
    if (x1 < pc.width && y1 < pc.height) codingQuadtree(x1, y1, log2CbSize - 1, depth + 1);
  } else {
    codingUnit(x0, y0, log2CbSize, depth);
  }
  return !failed_;
}

void Decoder::markCu(const CuState& cu, int depth) {
  PicContext& pc = pic_;
  const int xe = std::min(cu.x0 + cu.nCbS, pc.width), ye = std::min(cu.y0 + cu.nCbS, pc.height);
  for (int y = cu.y0; y < ye; y += 4) {
    BlkState* b = &pc.blk[size_t(y >> 2) * size_t(pc.w4) + size_t(cu.x0 >> 2)];
    for (int x = cu.x0; x < xe; x += 4, ++b) {
      b->predMode = int8_t(cu.predMode);
      b->ctDepth = uint8_t(depth);
      b->intraMode = 1;
      b->pcm = 0;
    }
  }
}

void Decoder::storeMotion(int x0, int y0, int w, int h, const MvField& f) {
  PicContext& pc = pic_;
  const int xe = std::min(x0 + w, pc.width), ye = std::min(y0 + h, pc.height);
  for (int y = y0; y < ye; y += 4) {
    MvField* m = &pc.mvf[size_t(y >> 2) * size_t(pc.w4) + size_t(x0 >> 2)];
    for (int x = x0; x < xe; x += 4) *m++ = f;
  }
  // 16x16 compressed field for use as collocated picture: entries whose top-left 4x4 is inside the block
  const int w16 = (pc.width + 15) >> 4;
  for (int y = (y0 + 15) & ~15; y < ye; y += 16)
    for (int x = (x0 + 15) & ~15; x < xe; x += 16) {
      ColMv& c = pc.colField[size_t(y >> 4) * size_t(w16) + size_t(x >> 4)];
      c = ColMv();
      c.predFlags = f.predFlags;
      for (int l = 0; l < 2; ++l) {
        if (!(f.predFlags & (1 << l))) continue;
        int r = f.refIdx[l];
        c.mv[l] = f.mv[l];
        if (r >= 0 && r < sl_.refs.num[l]) {
          c.refPoc[l] = sl_.refs.poc[l][r];
          if (sl_.refs.isLongTerm[l][r]) c.isLongTerm = uint8_t(c.isLongTerm | (1 << l));
        }
      }
    }
}

void Decoder::codingUnit(int x0, int y0, int log2CbSize, int depth) {
  PicContext& pc = pic_;
  const uint64_t cuStart = eng_.bitPos();
  CuState cu;
  cu.x0 = x0;
  cu.y0 = y0;
  cu.log2CbSize = log2CbSize;
  cu.nCbS = 1 << log2CbSize;
  cu.cuIdx = int(out_->cus.size());
  out_->cus.emplace_back();
  {
    HevcCuInfo& rec = out_->cus.back();
    rec.x = uint16_t(x0);
    rec.y = uint16_t(y0);
    rec.log2Size = uint8_t(log2CbSize);
    rec.depth = uint8_t(depth);
    rec.ctuIdx = ctuIdx_;
    rec.firstPu = int(out_->pus.size());
    rec.firstTu = int(out_->tus.size());
  }
  if (pc.pps.transquantBypassEnabled) cu.tqBypass = bin(kCtxTransquantBypass, SE::CuTransquantBypassFlag) != 0;
  bool skip = false;
  if (sh_.sliceType != 2) {
    int inc = 0;
    if (pc.available(x0, y0, x0 - 1, y0) && pc.blkAt(x0 - 1, y0).predMode == int8_t(HevcCuPredMode::Skip)) ++inc;
    if (pc.available(x0, y0, x0, y0 - 1) && pc.blkAt(x0, y0 - 1).predMode == int8_t(HevcCuPredMode::Skip)) ++inc;
    skip = bin(kCtxSkip + inc, SE::CuSkipFlag) != 0;
  }
  bool pcm = false;
  bool rqtRootCbf = false;
  uint64_t predEnd = 0;
  if (skip) {
    cu.predMode = HevcCuPredMode::Skip;
    markCu(cu, depth);
    predictionUnit(cu, x0, y0, cu.nCbS, cu.nCbS, 0);
    predEnd = eng_.bitPos();
  } else {
    if (sh_.sliceType != 2)
      cu.predMode = bin(kCtxPredMode, SE::PredModeFlag) ? HevcCuPredMode::Intra : HevcCuPredMode::Inter;
    else
      cu.predMode = HevcCuPredMode::Intra;
    if (!cu.isIntra() || log2CbSize == pc.minCbLog2) {
      // part_mode (9.3.3.7 / Table 9-43)
      HevcPartMode pm;
      if (bin(kCtxPartMode + 0, SE::PartMode)) {
        pm = HevcPartMode::Part2Nx2N;
      } else if (cu.isIntra()) {
        pm = HevcPartMode::PartNxN;
      } else if (log2CbSize == pc.minCbLog2) {
        if (bin(kCtxPartMode + 1, SE::PartMode))
          pm = HevcPartMode::Part2NxN;
        else if (log2CbSize == 3)
          pm = HevcPartMode::PartNx2N;
        else
          pm = bin(kCtxPartMode + 2, SE::PartMode) ? HevcPartMode::PartNx2N : HevcPartMode::PartNxN;
      } else if (!pc.sps.ampEnabled) {
        pm = bin(kCtxPartMode + 1, SE::PartMode) ? HevcPartMode::Part2NxN : HevcPartMode::PartNx2N;
      } else if (bin(kCtxPartMode + 1, SE::PartMode)) {
        if (bin(kCtxPartMode + 3, SE::PartMode))
          pm = HevcPartMode::Part2NxN;
        else
          pm = bypass(SE::PartMode) ? HevcPartMode::Part2NxnD : HevcPartMode::Part2NxnU;
      } else {
        if (bin(kCtxPartMode + 3, SE::PartMode))
          pm = HevcPartMode::PartNx2N;
        else
          pm = bypass(SE::PartMode) ? HevcPartMode::PartnRx2N : HevcPartMode::PartnLx2N;
      }
      cu.partMode = pm;
    }
    cu.intraSplit = cu.isIntra() && cu.partMode == HevcPartMode::PartNxN;
    markCu(cu, depth);
    HevcCuInfo& rec = out_->cus[size_t(cu.cuIdx)];
    if (cu.isIntra()) {
      if (cu.partMode == HevcPartMode::Part2Nx2N && pc.sps.pcmEnabled && log2CbSize >= pc.sps.log2MinPcmLumaCodingBlockSize &&
          log2CbSize <= pc.sps.log2MinPcmLumaCodingBlockSize + pc.sps.log2DiffMaxMinPcmLumaCodingBlockSize)
        pcm = eng_.decodeTerminate(SE::PcmFlag) != 0;
      if (pcm) {
        pcmSample(cu);
      } else {
        intraModes(cu, rec);
      }
      // intra CUs: no motion
      storeMotion(x0, y0, cu.nCbS, cu.nCbS, MvField());
    } else {
      const int n = cu.nCbS, h = n / 2, q = n / 4;
      switch (cu.partMode) {
        case HevcPartMode::Part2Nx2N: predictionUnit(cu, x0, y0, n, n, 0); break;
        case HevcPartMode::Part2NxN:
          predictionUnit(cu, x0, y0, n, h, 0);
          predictionUnit(cu, x0, y0 + h, n, h, 1);
          break;
        case HevcPartMode::PartNx2N:
          predictionUnit(cu, x0, y0, h, n, 0);
          predictionUnit(cu, x0 + h, y0, h, n, 1);
          break;
        case HevcPartMode::Part2NxnU:
          predictionUnit(cu, x0, y0, n, q, 0);
          predictionUnit(cu, x0, y0 + q, n, n - q, 1);
          break;
        case HevcPartMode::Part2NxnD:
          predictionUnit(cu, x0, y0, n, n - q, 0);
          predictionUnit(cu, x0, y0 + n - q, n, q, 1);
          break;
        case HevcPartMode::PartnLx2N:
          predictionUnit(cu, x0, y0, q, n, 0);
          predictionUnit(cu, x0 + q, y0, n - q, n, 1);
          break;
        case HevcPartMode::PartnRx2N:
          predictionUnit(cu, x0, y0, n - q, n, 0);
          predictionUnit(cu, x0 + n - q, y0, q, n, 1);
          break;
        case HevcPartMode::PartNxN:
          predictionUnit(cu, x0, y0, h, h, 0);
          predictionUnit(cu, x0 + h, y0, h, h, 1);
          predictionUnit(cu, x0, y0 + h, h, h, 2);
          predictionUnit(cu, x0 + h, y0 + h, h, h, 3);
          break;
      }
    }
    predEnd = eng_.bitPos();
    if (!pcm && !failed_) {
      rqtRootCbf = true;
      if (!cu.isIntra() && !(cu.partMode == HevcPartMode::Part2Nx2N && cu.mergeFlag0))
        rqtRootCbf = bin(kCtxRqtRootCbf, SE::RqtRootCbf) != 0;
      if (rqtRootCbf) {
        cu.maxTrafoDepth = cu.isIntra() ? pc.sps.maxTransformHierarchyDepthIntra + (cu.intraSplit ? 1 : 0)
                                        : pc.sps.maxTransformHierarchyDepthInter;
        const uint8_t zero[2] = {0, 0};
        transformTree(cu, x0, y0, x0, y0, log2CbSize, 0, 0, zero, zero);
      }
    }
  }
  // QP (8.6.1)
  int qpY = computeQpY(x0, y0);
  pc.prevQpY = qpY;
  resetQpPrev_ = false;
  {
    const int xe = std::min(x0 + cu.nCbS, pc.width), ye = std::min(y0 + cu.nCbS, pc.height);
    for (int y = y0; y < ye; y += 4) {
      BlkState* b = &pc.blk[size_t(y >> 2) * size_t(pc.w4) + size_t(x0 >> 2)];
      for (int x = x0; x < xe; x += 4, ++b) b->qpY = int8_t(qpY);
    }
  }
  HevcCuInfo& rec = out_->cus[size_t(cu.cuIdx)];
  rec.predMode = cu.predMode;
  rec.partMode = cu.partMode;
  rec.transquantBypass = cu.tqBypass;
  rec.pcm = pcm;
  rec.rqtRootCbf = rqtRootCbf;
  rec.qpY = int8_t(qpY);
  rec.cuQpDeltaCoded = isCuQpDeltaCoded_;
  rec.cuQpDelta = int8_t(cuQpDeltaVal_);
  auto chromaQp = [&](int offset) {
    int qpi = clip3(-pc.qpBdOffsetC, 57, qpY + offset);
    if (pc.chromaArrayType == 1) {
      if (qpi < 30) return qpi;
      if (qpi > 43) return qpi - 6;
      return kQpCTable[qpi - 30];
    }
    return std::min(qpi, 51);
  };
  rec.qpCb = int8_t(chromaQp(pc.pps.cbQpOffset + sh_.sliceCbQpOffset + cuQpOffsetCb_));
  rec.qpCr = int8_t(chromaQp(pc.pps.crQpOffset + sh_.sliceCrQpOffset + cuQpOffsetCr_));
  for (int i = 0; i < 4; ++i) {
    rec.intraChroma[i] = cu.intraChroma[i];
    rec.intraChromaSyntax[i] = cu.intraChromaSyntax[i];
  }
  rec.numPu = int(out_->pus.size()) - rec.firstPu;
  rec.numTu = int(out_->tus.size()) - rec.firstTu;
  for (int i = rec.firstTu; i < rec.firstTu + rec.numTu; ++i) out_->tus[size_t(i)].qpY = int8_t(qpY);
  const uint64_t cuEnd = eng_.bitPos();
  rec.bits = uint32_t(cuEnd - cuStart);
  rec.predBits = uint32_t(predEnd - cuStart);
  rec.transformBits = uint32_t(cuEnd - predEnd);
}

void Decoder::pcmSample(CuState& cu) {
  const PicContext& pc = pic_;
  const uint64_t p = eng_.bitPos();
  const size_t startByte = size_t((p + 7) >> 3);
  out_->syntax.bins[size_t(SE::AlignmentBits)] += startByte * 8 - p;
  out_->syntax.bits[size_t(SE::AlignmentBits)] += double(startByte * 8 - p);
  uint64_t bits = uint64_t(cu.nCbS) * uint64_t(cu.nCbS) * uint64_t(pc.sps.pcmBitDepthLuma);
  if (pc.chromaArrayType != 0)
    bits += 2 * uint64_t(cu.nCbS / pc.subWidthC) * uint64_t(cu.nCbS / pc.subHeightC) * uint64_t(pc.sps.pcmBitDepthChroma);
  out_->syntax.bins[size_t(SE::PcmSample)] += bits;
  out_->syntax.bits[size_t(SE::PcmSample)] += double(bits);
  const size_t next = startByte + size_t((bits + 7) >> 3);
  const int xe = std::min(cu.x0 + cu.nCbS, pc.width), ye = std::min(cu.y0 + cu.nCbS, pc.height);
  for (int y = cu.y0; y < ye; y += 4)
    for (int x = cu.x0; x < xe; x += 4) pic_.blkAt(x, y).pcm = 1;
  if (next >= size_) {
    fail("PCM samples exceed the slice data");
    return;
  }
  // 9.3.2.5: re-initialise the arithmetic decoding engine after the PCM samples
  eng_.start(rbsp_, size_, next);
}

int Decoder::intraPredModeY(int xPb, int yPb, int prevFlag, int mpmIdx, int remMode) {
  // 8.4.2
  const PicContext& pc = pic_;
  auto cand = [&](int xN, int yN, bool isB) {
    if (!pc.available(xPb, yPb, xN, yN)) return 1;
    const BlkState& b = pc.blkAt(xN, yN);
    if (b.predMode != int8_t(HevcCuPredMode::Intra) || b.pcm) return 1;
    if (isB && yPb - 1 < ((yPb >> pc.ctbLog2) << pc.ctbLog2)) return 1;
    return int(b.intraMode);
  };
  int a = cand(xPb - 1, yPb, false);
  int b = cand(xPb, yPb - 1, true);
  int c[3];
  if (a == b) {
    if (a < 2) {
      c[0] = 0;
      c[1] = 1;
      c[2] = 26;
    } else {
      c[0] = a;
      c[1] = 2 + ((a + 29) % 32);
      c[2] = 2 + ((a - 2 + 1) % 32);
    }
  } else {
    c[0] = a;
    c[1] = b;
    if (a != 0 && b != 0)
      c[2] = 0;
    else if (a != 1 && b != 1)
      c[2] = 1;
    else
      c[2] = 26;
  }
  if (prevFlag) return c[mpmIdx];
  if (c[0] > c[1]) std::swap(c[0], c[1]);
  if (c[0] > c[2]) std::swap(c[0], c[2]);
  if (c[1] > c[2]) std::swap(c[1], c[2]);
  int mode = remMode;
  for (int i = 0; i < 3; ++i)
    if (mode >= c[i]) ++mode;
  return mode;
}

void Decoder::intraModes(CuState& cu, HevcCuInfo& rec) {
  PicContext& pc = pic_;
  const int nParts = cu.partMode == HevcPartMode::PartNxN ? 4 : 1;
  const int pb = nParts == 4 ? cu.nCbS / 2 : cu.nCbS;
  int prevFlag[4] = {0, 0, 0, 0};
  for (int i = 0; i < nParts; ++i) prevFlag[i] = bin(kCtxPrevIntraLuma, SE::PrevIntraLumaPredFlag);
  for (int i = 0; i < nParts; ++i) {
    int mpm = 0, rem = 0;
    if (prevFlag[i]) {
      while (mpm < 2 && bypass(SE::MpmIdx)) ++mpm;
    } else {
      rem = int(eng_.decodeBypassBits(5, SE::RemIntraLumaPredMode));
    }
    const int xPb = cu.x0 + (i & 1) * pb, yPb = cu.y0 + (i >> 1) * pb;
    int mode = intraPredModeY(xPb, yPb, prevFlag[i], mpm, rem);
    rec.intraLuma[i] = uint8_t(mode);
    const int xe = std::min(xPb + pb, pc.width), ye = std::min(yPb + pb, pc.height);
    for (int y = yPb; y < ye; y += 4)
      for (int x = xPb; x < xe; x += 4) pc.blkAt(x, y).intraMode = uint8_t(mode);
    // PU record (intra)
    HevcPuInfo pu;
    pu.x = uint16_t(xPb);
    pu.y = uint16_t(yPb);
    pu.w = uint8_t(std::min(pb, 255));
    pu.h = uint8_t(std::min(pb, 255));
    pu.partIdx = uint8_t(i);
    pu.cuIdx = cu.cuIdx;
    pu.firstCand = int(out_->candidates.size());
    out_->pus.push_back(pu);
  }
  if (nParts == 1)
    for (int i = 1; i < 4; ++i) rec.intraLuma[i] = rec.intraLuma[0];
  // chroma (8.4.3)
  if (pc.chromaArrayType == 0) return;
  const int nChroma = pc.chromaArrayType == 3 ? nParts : 1;
  static const int kModeTable[4] = {0, 26, 10, 1};
  for (int i = 0; i < nChroma; ++i) {
    int syn = 4;
    if (bin(kCtxIntraChroma, SE::IntraChromaPredMode)) syn = int(eng_.decodeBypassBits(2, SE::IntraChromaPredMode));
    const int lumaMode = rec.intraLuma[i];
    int mode;
    if (syn == 4)
      mode = lumaMode;
    else
      mode = kModeTable[syn] == lumaMode ? 34 : kModeTable[syn];
    if (pc.chromaArrayType == 2) mode = kChroma422ModeMap[mode];
    cu.intraChromaSyntax[i] = uint8_t(syn);
    cu.intraChroma[i] = uint8_t(mode);
  }
  if (nChroma == 1)
    for (int i = 1; i < 4; ++i) {
      cu.intraChromaSyntax[i] = cu.intraChromaSyntax[0];
      cu.intraChroma[i] = cu.intraChroma[0];
    }
}

int Decoder::chromaSyntaxOf(const CuState& cu, int x, int y) const {
  if (pic_.chromaArrayType != 3 || cu.partMode != HevcPartMode::PartNxN) return cu.intraChromaSyntax[0];
  int h = cu.nCbS / 2;
  return cu.intraChromaSyntax[((y - cu.y0) >= h ? 2 : 0) + ((x - cu.x0) >= h ? 1 : 0)];
}

int Decoder::chromaModeOf(const CuState& cu, int x, int y) const {
  if (pic_.chromaArrayType != 3 || cu.partMode != HevcPartMode::PartNxN) return cu.intraChroma[0];
  int h = cu.nCbS / 2;
  int idx = ((y - cu.y0) >= h ? 2 : 0) + ((x - cu.x0) >= h ? 1 : 0);
  return cu.intraChroma[idx];
}

// ------------------------------------------------------------------------------------------------ PU

void Decoder::mvdCoding(HevcMv* mvd) {
  int g0[2], g1[2] = {0, 0};
  g0[0] = bin(kCtxAbsMvd + 0, SE::AbsMvdGreater0Flag);
  g0[1] = bin(kCtxAbsMvd + 0, SE::AbsMvdGreater0Flag);
  if (g0[0]) g1[0] = bin(kCtxAbsMvd + 1, SE::AbsMvdGreater1Flag);
  if (g0[1]) g1[1] = bin(kCtxAbsMvd + 1, SE::AbsMvdGreater1Flag);
  int v[2] = {0, 0};
  for (int c = 0; c < 2; ++c) {
    if (!g0[c]) continue;
    int64_t absv = 1;
    if (g1[c]) {
      // abs_mvd_minus2: EG1
      int k = 1;
      int64_t val = 0;
      while (bypass(SE::AbsMvdMinus2)) {
        val += int64_t(1) << k;
        if (++k > 31) {
          fail("abs_mvd_minus2 prefix too long");
          return;
        }
      }
      val += int64_t(eng_.decodeBypassBits(k, SE::AbsMvdMinus2));
      absv = val + 2;
    }
    int sign = bypass(SE::MvdSignFlag);
    if (absv > 32768) absv = 32768;
    v[c] = int(sign ? -absv : absv);
  }
  mvd->x = int16_t(clip3(-32768, 32767, v[0]));
  mvd->y = int16_t(clip3(-32768, 32767, v[1]));
}

void Decoder::predictionUnit(CuState& cu, int x0, int y0, int nPbW, int nPbH, int partIdx) {
  const PicContext& pc = pic_;
  HevcPuInfo pu;
  pu.x = uint16_t(x0);
  pu.y = uint16_t(y0);
  pu.w = uint8_t(std::min(nPbW, 255));
  pu.h = uint8_t(std::min(nPbH, 255));
  pu.partIdx = uint8_t(partIdx);
  pu.cuIdx = cu.cuIdx;
  pu.firstCand = int(out_->candidates.size());
  const int maxCand = sh_.maxNumMergeCand();
  int interPredIdc = 0;  // 0 L0, 1 L1, 2 BI
  if (cu.predMode == HevcCuPredMode::Skip) {
    pu.merge = true;
  } else {
    pu.merge = bin(kCtxMergeFlag, SE::MergeFlag) != 0;
  }
  if (pu.merge) {
    int idx = 0;
    if (maxCand > 1) {
      if (bin(kCtxMergeIdx, SE::MergeIdx)) {
        idx = 1;
        while (idx < maxCand - 1 && bypass(SE::MergeIdx)) ++idx;
      }
    }
    pu.mergeIdx = int8_t(idx);
  } else {
    if (sh_.sliceType == 0) {
      if (nPbW + nPbH != 12 && bin(kCtxInterPredIdc + std::min(int(out_->cus[size_t(cu.cuIdx)].depth), 3), SE::InterPredIdc))
        interPredIdc = 2;
      else
        interPredIdc = bin(kCtxInterPredIdc + 4, SE::InterPredIdc);
    }
    for (int X = 0; X < 2; ++X) {
      if (X == 0 && interPredIdc == 1) continue;
      if (X == 1 && interPredIdc == 0) continue;
      const int numRef = X == 0 ? sh_.numRefIdxL0Active : sh_.numRefIdxL1Active;
      int refIdx = 0;
      if (numRef > 1) {
        const int cMax = numRef - 1;
        while (refIdx < cMax && refIdx < 2 && bin(kCtxRefIdx + refIdx, SE::RefIdx)) ++refIdx;
        if (refIdx == 2)
          while (refIdx < cMax && bypass(SE::RefIdx)) ++refIdx;
      }
      pu.refIdx[X] = int8_t(refIdx);
      if (X == 1 && sh_.mvdL1Zero && interPredIdc == 2)
        pu.mvd[1] = HevcMv();
      else
        mvdCoding(&pu.mvd[X]);
      pu.mvpFlag[X] = int8_t(bin(kCtxMvpFlag, SE::MvpFlag));
    }
  }
  if (failed_) return;
  if (partIdx == 0) cu.mergeFlag0 = pu.merge;

  // motion derivation (8.5.3.2)
  PuGeom g;
  g.xCb = cu.x0;
  g.yCb = cu.y0;
  g.nCbS = cu.nCbS;
  g.xPb = x0;
  g.yPb = y0;
  g.nPbW = nPbW;
  g.nPbH = nPbH;
  g.partIdx = partIdx;
  g.partMode = cu.partMode;
  MvField f;
  if (pu.merge) {
    PuGeom gm = g;
    if (pc.pps.log2ParallelMergeLevel > 2 && cu.nCbS == 8) {
      gm.xPb = cu.x0;
      gm.yPb = cu.y0;
      gm.nPbW = cu.nCbS;
      gm.nPbH = cu.nCbS;
      gm.partIdx = 0;
    }
    HevcMvCandidate list[5];
    int n = 0;
    deriveMergeList(pc, sl_, gm, list, &n);
    int idx = std::min(int(pu.mergeIdx), n - 1);
    if (idx < 0) idx = 0;
    const HevcMvCandidate& c = list[idx];
    f.predFlags = c.predFlags;
    for (int l = 0; l < 2; ++l) {
      f.refIdx[l] = (c.predFlags & (1 << l)) ? c.refIdx[l] : int8_t(-1);
      if (c.predFlags & (1 << l)) f.mv[l] = c.mv[l];
    }
    if (f.predFlags == 3 && nPbW + nPbH == 12) {
      f.predFlags = 1;
      f.refIdx[1] = -1;
      f.mv[1] = HevcMv();
    }
    if (keepCand_)
      for (int i = 0; i < n; ++i) out_->candidates.push_back(list[i]);
  } else {
    f.predFlags = uint8_t(interPredIdc == 0 ? 1 : (interPredIdc == 1 ? 2 : 3));
    for (int X = 0; X < 2; ++X) {
      if (!(f.predFlags & (1 << X))) continue;
      HevcMvCandidate list[2];
      deriveAmvpList(pc, sl_, g, X, pu.refIdx[X], list);
      const HevcMv mvp = list[pu.mvpFlag[X] ? 1 : 0].mv[X];
      pu.mvp[X] = mvp;
      int ux = (int(mvp.x) + int(pu.mvd[X].x) + 65536) & 0xFFFF;
      int uy = (int(mvp.y) + int(pu.mvd[X].y) + 65536) & 0xFFFF;
      f.mv[X].x = int16_t(ux >= 32768 ? ux - 65536 : ux);
      f.mv[X].y = int16_t(uy >= 32768 ? uy - 65536 : uy);
      f.refIdx[X] = pu.refIdx[X];
      if (keepCand_) {
        out_->candidates.push_back(list[0]);
        out_->candidates.push_back(list[1]);
      }
    }
  }
  pu.interDir = f.predFlags;
  for (int l = 0; l < 2; ++l) {
    pu.refIdx[l] = f.refIdx[l];
    pu.mv[l] = f.mv[l];
    int r = f.refIdx[l];
    pu.refPoc[l] = (r >= 0 && r < sl_.refs.num[l]) ? sl_.refs.poc[l][r] : 0;
  }
  pu.numCand = uint8_t(int(out_->candidates.size()) - pu.firstCand);
  storeMotion(x0, y0, nPbW, nPbH, f);
  out_->pus.push_back(pu);
}

// ------------------------------------------------------------------------------------------------ TU

void Decoder::transformTree(CuState& cu, int x0, int y0, int xBase, int yBase, int log2TrafoSize, int trafoDepth,
                            int blkIdx, const uint8_t parentCbfCb[2], const uint8_t parentCbfCr[2]) {
  if (failed_) return;
  const PicContext& pc = pic_;
  const int cat = pc.chromaArrayType;
  int split;
  if (log2TrafoSize <= pc.maxTbLog2 && log2TrafoSize > pc.minTbLog2 && trafoDepth < cu.maxTrafoDepth &&
      !(cu.intraSplit && trafoDepth == 0)) {
    split = bin(kCtxSplitTransform + 5 - log2TrafoSize, SE::SplitTransformFlag);
  } else {
    bool interSplit = pc.sps.maxTransformHierarchyDepthInter == 0 && cu.predMode == HevcCuPredMode::Inter &&
                      cu.partMode != HevcPartMode::Part2Nx2N && trafoDepth == 0;
    split = (log2TrafoSize > pc.maxTbLog2 || (cu.intraSplit && trafoDepth == 0) || interSplit) ? 1 : 0;
  }
  uint8_t cbfCb[2] = {0, 0}, cbfCr[2] = {0, 0};
  if ((log2TrafoSize > 2 && cat != 0) || cat == 3) {
    const int ctxInc = std::min(trafoDepth, 4);
    if (trafoDepth == 0 || parentCbfCb[0]) {
      cbfCb[0] = uint8_t(bin(kCtxCbfChroma + ctxInc, SE::CbfChroma));
      if (cat == 2 && (!split || log2TrafoSize == 3)) cbfCb[1] = uint8_t(bin(kCtxCbfChroma + ctxInc, SE::CbfChroma));
    }
    if (trafoDepth == 0 || parentCbfCr[0]) {
      cbfCr[0] = uint8_t(bin(kCtxCbfChroma + ctxInc, SE::CbfChroma));
      if (cat == 2 && (!split || log2TrafoSize == 3)) cbfCr[1] = uint8_t(bin(kCtxCbfChroma + ctxInc, SE::CbfChroma));
    }
  }
  if (split) {
    const int h = 1 << (log2TrafoSize - 1);
    transformTree(cu, x0, y0, x0, y0, log2TrafoSize - 1, trafoDepth + 1, 0, cbfCb, cbfCr);
    transformTree(cu, x0 + h, y0, x0, y0, log2TrafoSize - 1, trafoDepth + 1, 1, cbfCb, cbfCr);
    transformTree(cu, x0, y0 + h, x0, y0, log2TrafoSize - 1, trafoDepth + 1, 2, cbfCb, cbfCr);
    transformTree(cu, x0 + h, y0 + h, x0, y0, log2TrafoSize - 1, trafoDepth + 1, 3, cbfCb, cbfCr);
  } else {
    bool cbfLuma = true;
    // chroma flags relevant for this TU: for 4x4 luma TUs in 4:2:0 / 4:2:2 the parent's flags
    const bool useParent = cat != 3 && log2TrafoSize == 2;
    const uint8_t* cb = useParent ? parentCbfCb : cbfCb;
    const uint8_t* cr = useParent ? parentCbfCr : cbfCr;
    if (cu.isIntra() || trafoDepth != 0 || cb[0] || cr[0] || (cat == 2 && (cb[1] || cr[1])))
      cbfLuma = bin(kCtxCbfLuma + (trafoDepth == 0 ? 1 : 0), SE::CbfLuma) != 0;
    transformUnit(cu, x0, y0, xBase, yBase, log2TrafoSize, trafoDepth, blkIdx, cbfLuma, cbfCb, cbfCr, parentCbfCb,
                  parentCbfCr);
  }
}

void Decoder::deltaQp() {
  if (!pic_.pps.cuQpDeltaEnabled || isCuQpDeltaCoded_) return;
  isCuQpDeltaCoded_ = true;
  int v = 0;
  while (v < 5 && bin(kCtxCuQpDelta + (v == 0 ? 0 : 1), SE::CuQpDeltaAbs)) ++v;
  if (v == 5) {
    // EG0 suffix
    int k = 0;
    int64_t suf = 0;
    while (bypass(SE::CuQpDeltaAbs)) {
      suf += int64_t(1) << k;
      if (++k > 16) {
        fail("cu_qp_delta_abs suffix too long");
        return;
      }
    }
    suf += int64_t(eng_.decodeBypassBits(k, SE::CuQpDeltaAbs));
    v = int(std::min<int64_t>(suf + 5, 1000));
  }
  if (v && bypass(SE::CuQpDeltaSign)) v = -v;
  const int lo = -(26 + pic_.qpBdOffsetY / 2), hi = 25 + pic_.qpBdOffsetY / 2;
  if (v < lo || v > hi) {
    fail("cu_qp_delta out of range");
    return;
  }
  cuQpDeltaVal_ = v;
}

void Decoder::chromaQpOffset() {
  if (!sh_.cuChromaQpOffsetEnabled || isCuChromaQpOffsetCoded_) return;
  const HevcPps& pps = pic_.pps;
  int flag = bin(kCtxChromaQpOffsetFlag, SE::CuChromaQpOffsetFlag);
  int idx = 0;
  const int lenMinus1 = int(pps.cbQpOffsetList.size()) - 1;
  if (flag && lenMinus1 > 0)
    while (idx < lenMinus1 && bin(kCtxChromaQpOffsetIdx, SE::CuChromaQpOffsetIdx)) ++idx;
  isCuChromaQpOffsetCoded_ = true;
  if (flag && idx < int(pps.cbQpOffsetList.size()) && idx < int(pps.crQpOffsetList.size())) {
    cuQpOffsetCb_ = pps.cbQpOffsetList[size_t(idx)];
    cuQpOffsetCr_ = pps.crQpOffsetList[size_t(idx)];
  } else {
    cuQpOffsetCb_ = 0;
    cuQpOffsetCr_ = 0;
  }
}

void Decoder::crossCompPred(int c) {
  int v = 0;
  while (v < 4 && bin(kCtxLog2ResScale + 4 * c + v, SE::Log2ResScaleAbs)) ++v;
  if (v) bin(kCtxResScaleSign + c, SE::ResScaleSignFlag);
}

void Decoder::transformUnit(CuState& cu, int x0, int y0, int xBase, int yBase, int log2TrafoSize, int trafoDepth,
                            int blkIdx, bool cbfLuma, const uint8_t cbfCb[2], const uint8_t cbfCr[2],
                            const uint8_t parentCbfCb[2], const uint8_t parentCbfCr[2]) {
  const PicContext& pc = pic_;
  const int cat = pc.chromaArrayType;
  const uint64_t tuStart = eng_.bitPos();
  const int log2TrafoSizeC = std::max(2, log2TrafoSize - (cat == 3 ? 0 : 1));
  const bool chromaAtParent = cat != 3 && log2TrafoSize == 2;
  const uint8_t* cb = chromaAtParent ? parentCbfCb : cbfCb;
  const uint8_t* cr = chromaAtParent ? parentCbfCr : cbfCr;
  const bool cbfChroma = cat != 0 && (cb[0] || cr[0] || (cat == 2 && (cb[1] || cr[1])));
  HevcTuInfo tu;
  tu.x = uint16_t(x0);
  tu.y = uint16_t(y0);
  tu.log2Size = uint8_t(log2TrafoSize);
  tu.depth = uint8_t(trafoDepth);
  tu.cuIdx = cu.cuIdx;
  tu.chromaCodedHere = !chromaAtParent || blkIdx == 3;
  tu.cbf = uint8_t(cbfLuma ? 1 : 0);
  if (tu.chromaCodedHere && cat != 0) {
    tu.cbf = uint8_t(tu.cbf | (cb[0] ? 2 : 0) | (cr[0] ? 4 : 0) | (cb[1] ? 8 : 0) | (cr[1] ? 16 : 0));
  }
  if (cbfLuma || cbfChroma) {
    deltaQp();
    if (cbfChroma && !cu.tqBypass) chromaQpOffset();
    if (failed_) return;
    bool ts = false;
    if (cbfLuma) {
      tu.nonZero[0] = uint16_t(residualCoding(cu, x0, y0, log2TrafoSize, 0, &ts));
      tu.transformSkip[0] = ts;
    }
    const int nSub = cat == 2 ? 2 : 1;
    if (log2TrafoSize > 2 || cat == 3) {
      const bool ccp = pc.pps.crossComponentPredictionEnabled && cbfLuma &&
                       (cu.predMode == HevcCuPredMode::Inter || chromaSyntaxOf(cu, x0, y0) == 4);
      if (ccp) crossCompPred(0);
      for (int t = 0; t < nSub && !failed_; ++t)
        if (cbfCb[t]) {
          tu.nonZero[1] = uint16_t(tu.nonZero[1] + residualCoding(cu, x0, y0 + (t << log2TrafoSizeC), log2TrafoSizeC, 1, &ts));
          tu.transformSkip[1] = tu.transformSkip[1] || ts;
        }
      if (ccp) crossCompPred(1);
      for (int t = 0; t < nSub && !failed_; ++t)
        if (cbfCr[t]) {
          tu.nonZero[2] = uint16_t(tu.nonZero[2] + residualCoding(cu, x0, y0 + (t << log2TrafoSizeC), log2TrafoSizeC, 2, &ts));
          tu.transformSkip[2] = tu.transformSkip[2] || ts;
        }
    } else if (blkIdx == 3) {
      for (int t = 0; t < nSub && !failed_; ++t)
        if (parentCbfCb[t]) {
          tu.nonZero[1] = uint16_t(tu.nonZero[1] + residualCoding(cu, xBase, yBase + (t << log2TrafoSizeC), log2TrafoSize, 1, &ts));
          tu.transformSkip[1] = tu.transformSkip[1] || ts;
        }
      for (int t = 0; t < nSub && !failed_; ++t)
        if (parentCbfCr[t]) {
          tu.nonZero[2] = uint16_t(tu.nonZero[2] + residualCoding(cu, xBase, yBase + (t << log2TrafoSizeC), log2TrafoSize, 2, &ts));
          tu.transformSkip[2] = tu.transformSkip[2] || ts;
        }
    }
  }
  tu.bits = uint32_t(eng_.bitPos() - tuStart);
  out_->tus.push_back(tu);
}

uint32_t Decoder::coeffAbsLevelRemaining(int rice) {
  int prefix = 0;
  while (bypass(SE::CoeffAbsLevelRemaining)) {
    if (++prefix > 32) {
      fail("coeff_abs_level_remaining prefix too long");
      return 0;
    }
  }
  if (prefix <= 3) {
    uint32_t suffix = eng_.decodeBypassBits(rice, SE::CoeffAbsLevelRemaining);
    return (uint32_t(prefix) << rice) + suffix;
  }
  const int n = prefix - 3 + rice;
  if (n > 32) {
    fail("coeff_abs_level_remaining escape too long");
    return 0;
  }
  uint64_t suffix = 0;
  for (int i = 0; i < n; ++i) suffix = (suffix << 1) | uint64_t(bypass(SE::CoeffAbsLevelRemaining));
  uint64_t v = (((uint64_t(1) << (prefix - 3)) + 2) << rice) + suffix;
  return v > 0x7FFFFFFFu ? 0x7FFFFFFFu : uint32_t(v);
}

int Decoder::residualCoding(CuState& cu, int x0, int y0, int log2TrafoSize, int cIdx, bool* transformSkipOut) {
  const PicContext& pc = pic_;
  const HevcSps& sps = pc.sps;
  const ScanTables& st = scans();
  bool transformSkip = false;
  if (pc.pps.transformSkipEnabled && !cu.tqBypass && log2TrafoSize <= pc.pps.log2MaxTransformSkipBlockSize)
    transformSkip = bin(kCtxTransformSkip + (cIdx ? 1 : 0), SE::TransformSkipFlag) != 0;
  *transformSkipOut = transformSkip;
  bool explicitRdpcm = false;
  if (cu.predMode == HevcCuPredMode::Inter && sps.explicitRdpcmEnabled && (transformSkip || cu.tqBypass)) {
    explicitRdpcm = bin(kCtxExplicitRdpcm + (cIdx ? 1 : 0), SE::ExplicitRdpcmFlag) != 0;
    if (explicitRdpcm) bin(kCtxExplicitRdpcmDir + (cIdx ? 1 : 0), SE::ExplicitRdpcmDirFlag);
  }
  // last significant coefficient
  int ctxOffset, ctxShift;
  if (cIdx == 0) {
    ctxOffset = 3 * (log2TrafoSize - 2) + ((log2TrafoSize - 1) >> 2);
    ctxShift = (log2TrafoSize + 1) >> 2;
  } else {
    ctxOffset = 15;
    ctxShift = log2TrafoSize - 2;
  }
  const int maxPrefix = (log2TrafoSize << 1) - 1;
  int px = 0, py = 0;
  while (px < maxPrefix && bin(kCtxLastX + ctxOffset + (px >> ctxShift), SE::LastSigCoeffPrefix)) ++px;
  while (py < maxPrefix && bin(kCtxLastY + ctxOffset + (py >> ctxShift), SE::LastSigCoeffPrefix)) ++py;
  int lastX = px, lastY = py;
  if (px > 3) {
    int nb = (px >> 1) - 1;
    lastX = (1 << nb) * (2 + (px & 1)) + int(eng_.decodeBypassBits(nb, SE::LastSigCoeffSuffix));
  }
  if (py > 3) {
    int nb = (py >> 1) - 1;
    lastY = (1 << nb) * (2 + (py & 1)) + int(eng_.decodeBypassBits(nb, SE::LastSigCoeffSuffix));
  }
  // scanIdx (7.4.9.11)
  int predModeIntra = 1;
  int scanIdx = 0;
  if (cu.isIntra()) {
    predModeIntra = cIdx == 0 ? int(pic_.blkAt(x0, y0).intraMode) : chromaModeOf(cu, x0, y0);
    if (log2TrafoSize == 2 || (log2TrafoSize == 3 && cIdx == 0) || (log2TrafoSize == 3 && pc.chromaArrayType == 3)) {
      if (predModeIntra >= 6 && predModeIntra <= 14)
        scanIdx = 2;
      else if (predModeIntra >= 22 && predModeIntra <= 30)
        scanIdx = 1;
    }
  }
  if (scanIdx == 2) std::swap(lastX, lastY);
  const int size = 1 << log2TrafoSize;
  if (lastX >= size || lastY >= size) {
    fail("last significant coefficient position outside the transform block");
    return 0;
  }
  const int log2Sb = log2TrafoSize - 2;
  const int sbW = 1 << log2Sb;
  const ScanPos* sbScan = st.scan[log2Sb][scanIdx];
  const ScanPos* cScan = st.scan[2][scanIdx];
  const int lastSubBlock = st.inv[log2Sb][scanIdx][lastY >> 2][lastX >> 2];
  const int lastScanPos = st.inv[2][scanIdx][lastY & 3][lastX & 3];
  uint8_t csbf[8][8];
  std::memset(csbf, 0, sizeof(csbf));
  const bool tsContext = sps.transformSkipContextEnabled && (transformSkip || cu.tqBypass);
  const bool signHiddenAllowed =
      pc.pps.signDataHidingEnabled &&
      !(cu.tqBypass || (cu.isIntra() && sps.implicitRdpcmEnabled && transformSkip && (predModeIntra == 10 || predModeIntra == 26)) ||
        explicitRdpcm);
  const int sbTypeBase = (cIdx == 0 ? 2 : 0) + ((transformSkip || cu.tqBypass) ? 1 : 0);
  int greater1CtxState = 1;
  bool firstSb = true;
  int total = 0;
  for (int i = lastSubBlock; i >= 0; --i) {
    const int xS = sbScan[i].x, yS = sbScan[i].y;
    bool inferSbDc = false;
    if (i < lastSubBlock && i > 0) {
      int csbfCtx = 0;
      if (xS < sbW - 1) csbfCtx += csbf[xS + 1][yS];
      if (yS < sbW - 1) csbfCtx += csbf[xS][yS + 1];
      csbf[xS][yS] = uint8_t(bin(kCtxCsbf + std::min(csbfCtx, 1) + (cIdx ? 2 : 0), SE::CodedSubBlockFlag));
      inferSbDc = true;
    } else {
      csbf[xS][yS] = 1;
    }
    uint32_t sigMask = 0;
    int nStart = 15;
    if (i == lastSubBlock) {
      sigMask = 1u << lastScanPos;
      nStart = lastScanPos - 1;
    }
    if (csbf[xS][yS]) {
      int prevCsbf = 0;
      if (xS < sbW - 1) prevCsbf += csbf[xS + 1][yS];
      if (yS < sbW - 1) prevCsbf += csbf[xS][yS + 1] << 1;
      for (int n = nStart; n >= 0; --n) {
        const int xP = cScan[n].x, yP = cScan[n].y;
        if (n > 0 || !inferSbDc) {
          int sigCtx;
          if (tsContext) {
            sigCtx = cIdx == 0 ? 42 : 16;
          } else if (log2TrafoSize == 2) {
            sigCtx = kCtxIdxMap4x4[(yP << 2) + xP];
          } else if (xS == 0 && yS == 0 && xP == 0 && yP == 0) {
            sigCtx = 0;
          } else {
            if (prevCsbf == 0)
              sigCtx = (xP + yP == 0) ? 2 : (xP + yP < 3) ? 1 : 0;
            else if (prevCsbf == 1)
              sigCtx = (yP == 0) ? 2 : (yP == 1) ? 1 : 0;
            else if (prevCsbf == 2)
              sigCtx = (xP == 0) ? 2 : (xP == 1) ? 1 : 0;
            else
              sigCtx = 2;
            if (cIdx == 0) {
              if (xS > 0 || yS > 0) sigCtx += 3;
              sigCtx += log2TrafoSize == 3 ? (scanIdx == 0 ? 9 : 15) : 21;
            } else {
              sigCtx += log2TrafoSize == 3 ? 9 : 12;
            }
          }
          const int ctxInc = cIdx == 0 ? sigCtx : 27 + sigCtx;
          if (bin(kCtxSig + ctxInc, SE::SigCoeffFlag)) {
            sigMask |= 1u << n;
            inferSbDc = false;
          }
        } else {
          sigMask |= 1u;  // inferred DC
        }
      }
    }
    if (!sigMask) continue;
    const int numSig = popcount16(sigMask);
    total += numSig;
    // greater1 / greater2 (9.3.4.2.6 / 9.3.4.2.7)
    int ctxSet = (i == 0 || cIdx > 0) ? 0 : 2;
    if (!firstSb && greater1CtxState == 0) ++ctxSet;
    firstSb = false;
    int greater1Ctx = 1;
    uint32_t g1Mask = 0;
    int firstG1 = -1;
    int cnt = 0;
    int lastSigPos = -1, firstSigPos = 16;
    for (int n = 15; n >= 0; --n) {
      if (!(sigMask & (1u << n))) continue;
      if (lastSigPos < 0) lastSigPos = n;
      firstSigPos = n;
      if (cnt < 8) {
        const int inc = ctxSet * 4 + greater1Ctx + (cIdx > 0 ? 16 : 0);
        if (bin(kCtxGt1 + inc, SE::CoeffAbsLevelGreater1Flag)) {
          g1Mask |= 1u << n;
          greater1Ctx = 0;
          if (firstG1 < 0) firstG1 = n;
        } else if (greater1Ctx > 0 && greater1Ctx < 3) {
          ++greater1Ctx;
        }
      }
      ++cnt;
    }
    greater1CtxState = greater1Ctx;
    int g2 = 0;
    if (firstG1 >= 0) g2 = bin(kCtxGt2 + ctxSet + (cIdx > 0 ? 4 : 0), SE::CoeffAbsLevelGreater2Flag);
    const bool signHidden = signHiddenAllowed && (lastSigPos - firstSigPos > 3);
    eng_.decodeBypassBits(numSig - (signHidden ? 1 : 0), SE::CoeffSignFlag);
    // remaining levels
    int cRice = 0;
    if (sps.persistentRiceAdaptationEnabled) cRice = ctx_.statCoeff[sbTypeBase] / 4;
    bool firstRemaining = true;
    int numSigCoeff = 0;
    for (int n = 15; n >= 0 && !failed_; --n) {
      if (!(sigMask & (1u << n))) continue;
      const int baseLevel = 1 + ((g1Mask >> n) & 1) + ((n == firstG1) ? g2 : 0);
      const int threshold = numSigCoeff < 8 ? ((n == firstG1) ? 3 : 2) : 1;
      if (baseLevel == threshold) {
        const uint32_t rem = coeffAbsLevelRemaining(cRice);
        const uint64_t absLevel = uint64_t(baseLevel) + rem;
        if (sps.persistentRiceAdaptationEnabled && firstRemaining) {
          uint8_t& sc = ctx_.statCoeff[sbTypeBase];
          if (rem >= (3u << (sc / 4)))
            ++sc;
          else if (2 * uint64_t(rem) < (uint64_t(1) << (sc / 4)) && sc > 0)
            --sc;
        }
        firstRemaining = false;
        if (absLevel > uint64_t(3) * (uint64_t(1) << cRice))
          cRice = sps.persistentRiceAdaptationEnabled ? cRice + 1 : std::min(cRice + 1, 4);
      }
      ++numSigCoeff;
    }
  }
  return total;
}

}  // namespace

bool decodeSliceData(PicContext& pic, const SliceContext& slice, const uint8_t* rbsp, size_t size, size_t dataStartByte,
                     const std::vector<size_t>* epbRawPos, bool keepCandidates, HevcPictureBlocks* out,
                     HevcSliceBlockInfo* info) {
  Decoder d(pic, slice, out, keepCandidates, info);
  return d.run(rbsp, size, dataStartByte, epbRawPos);
}

}  // namespace hevc
}  // namespace codec
}  // namespace mats
