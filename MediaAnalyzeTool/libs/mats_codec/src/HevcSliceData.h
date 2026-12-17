#pragma once
// HEVC slice_segment_data() parser (ITU-T H.265 7.3.8): coding quadtree, CU / PU / TU syntax, residual
// coding (coefficients counted, values discarded), SAO, cu_qp_delta + QP derivation (8.6.1), PCM, tiles /
// WPP / dependent slice segments with CABAC context storage and synchronisation.  Internal header.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "HevcCabac.h"
#include "mats/codec/HevcBlockInfo.h"
#include "mats/codec/HevcParser.h"

namespace mats {
namespace codec {
namespace hevc {

constexpr int kMaxRefs = 16;

// Motion data of a 4x4 block of the current picture.
struct MvField {
  uint8_t predFlags = 0;          // bit0 L0, bit1 L1 (0: intra / not inter)
  int8_t refIdx[2] = {-1, -1};
  HevcMv mv[2];
};

// Motion data stored for later use as collocated picture (16x16 granularity, 8.5.3.2.8).
struct ColMv {
  uint8_t predFlags = 0;          // 0: intra / unavailable
  uint8_t isLongTerm = 0;         // bit per list
  HevcMv mv[2];
  int32_t refPoc[2] = {0, 0};
};

struct MotionField {
  int32_t poc = 0;
  int w16 = 0, h16 = 0;
  std::vector<ColMv> field;
  const ColMv* at(int x, int y) const {
    int bx = x >> 4, by = y >> 4;
    if (bx < 0 || by < 0 || bx >= w16 || by >= h16) return nullptr;
    return &field[size_t(by) * size_t(w16) + size_t(bx)];
  }
};

// Reference picture lists of a slice (POCs).
struct RefLists {
  int num[2] = {0, 0};
  int32_t poc[2][kMaxRefs] = {};
  bool isLongTerm[2][kMaxRefs] = {};
};

// Per 4x4 block state of the picture being parsed.
struct BlkState {
  int8_t predMode = -1;           // -1 not decoded yet, else HevcCuPredMode (0 inter, 1 intra, 2 skip)
  uint8_t ctDepth = 0;
  uint8_t intraMode = 1;          // IntraPredModeY (DC default)
  uint8_t pcm = 0;
  int8_t qpY = 0;
};

// Geometry + state of the picture whose slices are being parsed.
struct PicContext {
  HevcSps sps;
  HevcPps pps;
  int32_t poc = 0;
  // geometry
  int width = 0, height = 0;
  int ctbLog2 = 4, ctbSize = 16;
  int minCbLog2 = 3, minTbLog2 = 2, maxTbLog2 = 5;
  int widthCtbs = 0, heightCtbs = 0, sizeCtbs = 0;
  int w4 = 0, h4 = 0;             // picture size in 4x4 blocks
  int chromaArrayType = 1;
  int subWidthC = 2, subHeightC = 2;
  int qpBdOffsetY = 0, qpBdOffsetC = 0;
  int log2MinCuQpDeltaSize = 4;
  int log2MinCuChromaQpOffsetSize = 4;
  std::vector<int> colBd, rowBd;  // tile boundaries in CTBs (numTileColumns + 1 / numTileRows + 1 entries)
  std::vector<int> ctbAddrRsToTs, ctbAddrTsToRs, tileIdTs;  // tileIdTs indexed by CtbAddrInTs
  std::vector<int> ctbTileIdx;    // indexed by CtbAddrInRs
  std::vector<int> ctbColOfTile;  // tile column index per CTB column
  // state
  std::vector<int32_t> ctbSliceAddr;   // SliceAddrRs per CTB (rs), -1 not decoded
  std::vector<BlkState> blk;           // 4x4
  std::vector<MvField> mvf;            // 4x4
  std::vector<ColMv> colField;         // 16x16 of the current picture
  // CABAC storage (9.3.2.3 / 9.3.2.4)
  CabacContexts wppStorage{};
  bool wppStorageValid = false;
  CabacContexts dsStorage{};
  bool dsStorageValid = false;
  int prevQpY = 26;                    // QpY of the previous CU in decoding order (qPY_PREV)
  int lastIndependentSliceQp = 26;
  int sliceCount = 0;                  // independent slices started

  // Builds the geometry from SPS/PPS. Returns false (with *err) when unsupported / inconsistent.
  bool setup(const HevcSps& s, const HevcPps& p, std::string* err);
  int tileIdOfRs(int rs) const { return tileIdTs[size_t(ctbAddrRsToTs[size_t(rs)])]; }
  int ctbAddrOf(int x, int y) const { return (y >> ctbLog2) * widthCtbs + (x >> ctbLog2); }
  BlkState& blkAt(int x, int y) { return blk[size_t(y >> 2) * size_t(w4) + size_t(x >> 2)]; }
  const BlkState& blkAt(int x, int y) const { return blk[size_t(y >> 2) * size_t(w4) + size_t(x >> 2)]; }
  MvField& mvAt(int x, int y) { return mvf[size_t(y >> 2) * size_t(w4) + size_t(x >> 2)]; }
  const MvField& mvAt(int x, int y) const { return mvf[size_t(y >> 2) * size_t(w4) + size_t(x >> 2)]; }
  // 6.4.1 z-scan availability of (xN, yN) for the current block at (xCurr, yCurr), using "already decoded",
  // same slice (SliceAddrRs) and same tile.
  bool available(int xCurr, int yCurr, int xN, int yN) const {
    if (xN < 0 || yN < 0 || xN >= width || yN >= height) return false;
    if (blkAt(xN, yN).predMode < 0) return false;
    int ctbN = ctbAddrOf(xN, yN), ctbC = ctbAddrOf(xCurr, yCurr);
    if (ctbN == ctbC) return true;
    if (ctbSliceAddr[size_t(ctbN)] != ctbSliceAddr[size_t(ctbC)]) return false;
    return ctbTileIdx[size_t(ctbN)] == ctbTileIdx[size_t(ctbC)];
  }
};

// Everything the slice data parser needs about the current slice segment.
struct SliceContext {
  HevcSliceHeader sh;              // complete header (dependent segments: fields of the independent slice)
  uint32_t sliceAddrRs = 0;
  RefLists refs;
  const MotionField* colPic = nullptr;   // collocated picture motion field (nullptr: unavailable)
  int32_t colPoc = -1;
  bool noBackwardPred = false;           // DiffPicOrderCnt(aPic, CurrPic) <= 0 for every reference picture
};

// Decodes one slice segment's data (7.3.8.1) and appends CTU / CU / PU / TU records to *out.
// rbsp: slice NAL RBSP (after the 2 byte NAL header); dataStartByte: first slice data byte (end of the header).
// epbRawPos: raw NAL positions (header included) of removed emulation prevention bytes, used to check the
// entry points (may be null). Returns false on errors (info->error set). Never throws.
bool decodeSliceData(PicContext& pic, const SliceContext& slice, const uint8_t* rbsp, size_t size, size_t dataStartByte,
                     const std::vector<size_t>* epbRawPos, bool keepCandidates, HevcPictureBlocks* out,
                     HevcSliceBlockInfo* info);

}  // namespace hevc
}  // namespace codec
}  // namespace mats
