#pragma once
// H.264 slice_data() / macroblock_layer() parser without reconstruction (internal).
//
// Storage conventions:
//  * MbState (current picture) is indexed by mbAddr of the picture (field pictures: field MB addresses).
//  * MotionField (per frame store) uses the frame MB grid with FFmpeg compatible "storage rows": frame MB row y for
//    frame pictures, 2 * pairRow + isBottomMb for MBAFF frames and 2 * fieldRow + bottom_field_flag for field
//    pictures. Field macroblocks store field motion vectors / field reference indices.
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "H264Cabac.h"
#include "H264Cavlc.h"
#include "mats/codec/H264BlockInfo.h"
#include "mats/codec/H264Parser.h"

namespace mats {
namespace codec {
namespace h264 {

constexpr int kMaxRefIdx = 32;

// Motion data of one macroblock kept for the co-located picture (direct prediction).
struct MotionMb {
  enum : uint8_t { kIntra = 1, kField = 2, kDecoded = 4 };
  uint8_t flags = 0;
  int8_t ref[2][4] = {{-1, -1, -1, -1}, {-1, -1, -1, -1}};   // ref_idx as coded (field MB: field index), per 8x8
  int32_t refId[2][4] = {{-1, -1, -1, -1}, {-1, -1, -1, -1}}; // RefPic::id() of the referenced frame / field
  int16_t mv[2][16][2] = {};                                // per 4x4 (raster)
};

struct MotionField {
  int widthMbs = 0, heightMbs = 0;   // frame MB grid
  std::vector<MotionMb> mbs;
  void init(int w, int h) {
    widthMbs = w;
    heightMbs = h;
    mbs.assign(size_t(w) * size_t(h), MotionMb());
  }
  MotionMb* at(int mbX, int storageRow) {
    if (mbX < 0 || storageRow < 0 || mbX >= widthMbs || storageRow >= heightMbs) return nullptr;
    return &mbs[size_t(storageRow) * size_t(widthMbs) + size_t(mbX)];
  }
};

// A decoded frame, complementary field pair or non-paired field (decoded picture buffer entry).
struct FrameStore {
  int uid = 0;
  uint32_t frameNum = 0;
  int32_t frameNumWrap = 0;
  int32_t poc[2] = {0, 0};
  bool hasField[2] = {false, false};    // decoded fields (frames: both)
  uint8_t ref[2] = {0, 0};              // per field: 0 unused, 1 short-term, 2 long-term
  int longTermFrameIdx = -1;
  bool nonExisting = false;
  bool codedFrame = false;              // decoded as frame picture (incl. MBAFF)
  bool mbaff = false;
  bool firstFieldOnly = false;          // field picture waiting for its second field
  std::shared_ptr<MotionField> motion;

  bool anyRef() const { return ref[0] != 0 || ref[1] != 0; }
  bool anyShort() const { return ref[0] == 1 || ref[1] == 1; }
  bool anyLong() const { return ref[0] == 2 || ref[1] == 2; }
  bool frameShort() const { return ref[0] == 1 && ref[1] == 1; }
  bool frameLong() const { return ref[0] == 2 && ref[1] == 2; }
  int32_t framePoc() const;             // min of decoded field POCs
};

struct RefPic {
  FrameStore* fs = nullptr;
  uint8_t structure = 3;                // 1 top field, 2 bottom field, 3 frame
  int32_t poc = 0;
  bool longTerm = false;
  int32_t id() const { return fs ? fs->uid * 4 + structure : -1; }
};

// Per macroblock parsing state of the current picture (neighbour derivation, contexts, prediction).
struct MbState {
  enum : uint16_t {
    kField = 1, kSkip = 2, kIntra = 4, kPcm = 8, kT8x8 = 16, kI16x16 = 32, kINxN = 64, kDirect16 = 128, kSI = 256
  };
  int32_t slice = -1;                   // slice number of the picture (-1: not decoded)
  uint16_t flags = 0;
  uint8_t mbType = kH264MbUnknown;
  uint8_t cbp = 0;                      // PCM: 0x2F
  uint8_t cbfDc = 0;                    // bit0 Y DC (I16x16), bit1 Cb DC, bit2 Cr DC
  uint8_t chromaPredMode = 0;           // 0 for inter / PCM
  uint8_t directMask = 0;               // per 8x8: direct predicted
  int8_t intraPred[16];                 // Intra4x4 / Intra8x8 modes per 4x4 raster, -1 otherwise
  uint8_t nz[3][16];                    // non-zero counts per 4x4 (PCM: 16)
  int8_t ref[2][4];
  int16_t mv[2][16][2];
  uint8_t mvd[2][16][2];                // |mvd| clipped to 127
  bool has(uint16_t f) const { return (flags & f) != 0; }
};

// Neighbour location: macroblock address (-1: not available) and the row inside it (yM).
struct NbLoc {
  int32_t mb = -1;
  uint8_t y = 0;
};

// Neighbouring partition motion data (8.4.1.3.2) after MBAFF field/frame scaling.
struct NbMotion {
  bool avail = false;
  int ref = -1;
  int16_t mv[2] = {0, 0};
};

// Current picture shared by all of its slices.
struct PictureState {
  const H264Sps* sps = nullptr;
  const H264Pps* pps = nullptr;
  int widthMbs = 0, heightMbs = 0;      // picture grid
  int picSizeInMbs = 0;
  bool field = false, bottom = false, mbaff = false;
  int chromaArrayType = 1;
  int mbWidthC = 8, mbHeightC = 8;
  int qpBdOffsetY = 0, qpBdOffsetC = 0;
  int32_t poc = 0;                      // current picture / field POC
  int32_t topPoc = 0, bottomPoc = 0;
  std::vector<MbState> mb;
  std::vector<int32_t> mbToSliceGroup;  // empty: single slice group
  FrameStore* cur = nullptr;
  H264PictureBlocks* out = nullptr;
  int sliceCount = 0;
  bool unsupported = false;
};

// Inputs of one slice.
struct SliceSetup {
  const H264SliceHeader* sh = nullptr;
  const uint8_t* rbsp = nullptr;        // NAL payload after the header, emulation prevention removed
  size_t rbspSize = 0;
  std::vector<uint32_t> epPositions;    // RBSP byte offsets before which an emulation prevention byte was removed
  int64_t nalStreamOffset = -1;
  int nalHeaderBytes = 1;
  int sliceIndex = 0;
  RefPic list[2][kMaxRefIdx];
  int listSize[2] = {0, 0};             // num_ref_idx_lX_active
  // MBAFF field macroblock lists [parity of the MB][list][2 * kMaxRefIdx].
  RefPic fieldList[2][2][2 * kMaxRefIdx];
  // Temporal direct
  int dsf[kMaxRefIdx] = {};
  int dsfField[2][2 * kMaxRefIdx] = {};
  int colParity = 0;                    // frame pictures: field of a field coded co-located picture (FFmpeg col_parity)
  int colFieldOff = 0;                  // field pictures: row offset to the co-located field (FFmpeg col_fieldoff)
  bool estimateBits = true;
};

class SliceDecoder {
 public:
  // Parses the slice data of one slice into pic (MbState + output). Returns true when every macroblock was parsed;
  // info->synced tells whether the slice ended exactly at the trailing bits.
  bool decode(PictureState& pic, const SliceSetup& setup, H264SliceBlockInfo* info, H264BlockStats* stats);

 private:
  // ---- slice loop
  bool decodeCavlcSlice();
  bool decodeCabacSlice();
  int nextMbAddress(int n) const;
  bool fail(const std::string& msg);
  bool checkCabacEnd();
  bool checkCavlcEnd();
  bool moreRbspData() const;

  // ---- macroblock
  void beginMb(int addr, bool field);
  void computeNeighbours(int addr, bool field);
  bool inferFieldFlag(int addr) const;
  bool macroblockLayer();
  void decodeSkipMb();
  bool readMbPred(int mbPartCount);
  bool readSubMbPred();
  bool readIntraModes();
  bool readResidual();
  bool readResidualLuma(int plane);
  int readBlock(int cat, int plane, int blkIdx, int maxNumCoeff, int chromaIdx);
  void finishMb();
  void storeMotion();
  void emitPartitions();
  void addPartition(int x, int y, int w, int h, int mbPartIdx, int subMbPartIdx, int subMbType, bool direct);

  // ---- syntax element readers (CAVLC / CABAC)
  void cls(H264SyntaxClass c);
  bool readSkipFlagCabac(int addr);
  bool readFieldFlag();
  int readMbType();
  int readSubMbType(bool isB);
  int readRefIdx(int list, int x, int y, int maxRef);
  int readMvd(int list, int comp, int x, int y);
  int readCbp();
  int readQpDelta();
  bool readTransform8x8Flag();
  int readIntraPredFlagRem(int* rem);
  int readIntraChromaMode();
  bool readEndOfSlice();

  // ---- neighbour helpers
  bool available(int addr) const { return addr >= 0 && addr < pic_->picSizeInMbs && pic_->mb[size_t(addr)].slice == sliceNum_; }
  // 6.4.12: neighbouring luma (isLuma) / chroma location relative to the current MB. Returns MB address or -1,
  // *xW / *yW receive the location inside it.
  int neighbourLocation(int xN, int yN, bool isLuma, int* xW, int* yW) const;
  // Neighbouring 4x4 block for (x, y) inside the current MB (luma units, plane geometry for chroma): returns the
  // MbState (nullptr when unavailable) and the 4x4 raster index in it. Current MB blocks are returned as well.
  const MbState* nb4x4(int x, int y, bool isLuma, int* blk) const;
  int ctxCbf(int cat, int plane, int blkX, int blkY, int chromaIdx) const;
  int nCForBlock(int plane, int blkX, int blkY, bool chroma) const;

  // ---- prediction (H264MvPred.cpp)
  NbMotion nbMotion(int list, int xN, int yN) const;
  void predictMv(int list, int x, int y, int w, int h, int ref, int shape, int16_t mvp[2]) const;
  void predictPSkip(int16_t mv[2]);
  bool predictDirect(int part8x8Mask);   // fills ref / mv of the direct 8x8 blocks of the current MB
  bool directSpatial(int part8x8Mask);
  bool directTemporal(int part8x8Mask);
  struct ColBlock {
    const MotionMb* mb = nullptr;
    int blk8 = 0, blk4 = 0;
    int vertScale = 0;               // 0 one to one, 1 frame to field (/2), 2 field to frame (*2)
  };
  ColBlock colocated(int x4, int y4) const;
  int mapColToList0(int32_t refIdCol, bool colRefIsField) const;
  int predIntra4x4Mode(int blkX, int blkY, bool is8x8) const;
  const RefPic* refPic(int list, int refIdx) const;

  // ---- state
  PictureState* pic_ = nullptr;
  const SliceSetup* setup_ = nullptr;
  const H264SliceHeader* sh_ = nullptr;
  const H264Sps* sps_ = nullptr;
  const H264Pps* pps_ = nullptr;
  H264SliceBlockInfo* info_ = nullptr;
  H264BlockStats* stats_ = nullptr;
  BitStream bs_;
  CabacEngine cabac_;
  CabacState ctx_[1024];
  bool isCabac_ = false;
  int sliceType_ = 0;   // % 5
  bool isB_ = false, isP_ = false, isI_ = false;
  int sliceNum_ = 0;
  int qp_ = 0;
  bool prevQpDeltaNonZero_ = false;
  int curAddr_ = 0;
  bool curField_ = false;
  bool fieldOrMbField_ = false;          // field picture or field MB (field scans / ctx tables)
  uint64_t lastOneBit_ = 0;              // bit position of rbsp_stop_one_bit
  std::string error_;
  bool failed_ = false;
  int mbsParsed_ = 0;
  // CAVLC class accounting
  H264SyntaxClass curClass_ = H264SyntaxClass::MbSkip;
  uint64_t classStart_ = 0;
  uint64_t classBitsCavlc_[kH264SyntaxClassCount] = {};
  uint64_t classBinsCavlc_[kH264SyntaxClassCount] = {};
  CavlcResidualBits residualBits_;

  // current macroblock
  MbState* cur_ = nullptr;
  H264MbInfo* outMb_ = nullptr;
  int mbX_ = 0, mbY_ = 0, storageRow_ = 0;
  NbLoc leftL_[16], leftC_[16];
  NbLoc topL_, topC_, diagD_, diagC_;
  int mbAddrA_ = -1, mbAddrB_ = -1;      // 6.4.11.1
  int mbType_ = 0;                       // unified
  int subMbType_[4] = {0, 0, 0, 0};
  int numMbPart_ = 1;
  uint16_t doneMask_[2] = {0, 0};        // per list: 4x4 blocks of the current MB already predicted
  int16_t mvdSigned_[2][16][2] = {};     // signed mvd per 4x4 of the current MB (output)
  int qpDelta_ = 0;
  uint64_t mbStart_ = 0, residualStart_ = 0, residualEnd_ = 0;
  bool mbIsSkipped_ = false;
  bool cabacBottomSkipKnown_ = false;    // MBAFF: bottom skip flag read with the top MB
  bool cabacBottomSkip_ = false;
  bool cabacBottomFieldRead_ = false;
  int pendingRunStart_ = -1;
};

// Chroma QP (Table 8-15) for qPI in -QpBdOffsetC..51.
int chromaQp(int qpY, int offset, int qpBdOffsetC);
// Fills H264PictureBlocks::stats from the macroblocks / partitions (bit class totals are added by the decoder).
void computePictureStats(H264PictureBlocks* pic);

}  // namespace h264
}  // namespace codec
}  // namespace mats
