#pragma once
// H.264 / AVC macroblock level coding structure (ITU-T H.264 (08/2021) 7.3.4 / 7.3.5, 9.2 CAVLC, 9.3 CABAC)
// extracted without pixel reconstruction: macroblock types, partitions, reference indices, motion vector
// differences and final motion vectors (8.4.1 incl. spatial / temporal direct), intra prediction modes (8.3.1.1 /
// 8.3.2.1), QP_Y / QP_C, coded block pattern, non-zero coefficient counts and bit costs, per picture statistics and
// codec agnostic overlay helpers (BlockOverlay).
//
// Usage:
//   H264BlockParser parser;
//   parser.feedAnnexB(data, size);          // or feedNal() for every NAL unit in decoding order
//   parser.flush();
//   H264PictureBlocks pic;
//   while (parser.popPicture(&pic)) { ... }  // or setPictureCallback()
//
// Coordinates: every picture (frame or field) has its own macroblock grid. For field pictures (field_pic_flag = 1)
// MbInfo::x / y are in field lines. In MBAFF frames a field macroblock pair covers 16x32 frame samples; the top /
// bottom field macroblock is reported at the upper / lower 16 lines of the pair ("storage" position, like the
// FFmpeg MV export) with fieldMb = true; its partitions / motion vectors use field units (vertical).
//
// Bit accounting:
//   * CAVLC: MB / element bit counts are exact codeword lengths.
//   * CABAC: per MB bits are deltas of the arithmetic decoder read position (9 bits read at initialisation, one
//     bit per renormalisation shift - the ITU-T 9.3.3.2 decoder model); they add up to the slice data size.
//     Per syntax element bits are information estimates: -log2(p) of every context coded bin from the context
//     state before decoding, 1 bit per bypass bin, terminate bins -log2(2/range) / -log2(1-2/range).
//   * Macroblock bits add up to the slice data size: the first MB of a slice also carries cabac_alignment_one_bit
//     and the 9 CABAC initialisation bits, the last one the codeword padding / rbsp_stop_one_bit. A CAVLC
//     mb_skip_run belongs to the first skipped MB of the run (a run of 0 to the coded MB that follows).
//   * "pred" bits = everything of the macroblock before residual() (mb_type ... mb_qp_delta), "residual" bits =
//     residual().
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mats/codec/BlockOverlay.h"
#include "mats/codec/Nal.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"

namespace mats {
namespace codec {

// Unified macroblock type index (independent of the slice type):
//   0 I_NxN, 1..24 I_16x16_<predMode>_<cbpChroma>_<cbpLuma>, 25 I_PCM, 26 SI,
//   27..31 P mb_type 0..4 (P_L0_16x16, P_L0_L0_16x8, P_L0_L0_8x16, P_8x8, P_8x8ref0), 32 P_Skip,
//   33..55 B mb_type 0..22 (B_Direct_16x16 ... B_8x8), 56 B_Skip.
enum : uint8_t {
  kH264MbINxN = 0, kH264MbI16x16First = 1, kH264MbIPcm = 25, kH264MbSI = 26, kH264MbPFirst = 27, kH264MbP8x8 = 30,
  kH264MbP8x8Ref0 = 31, kH264MbPSkip = 32, kH264MbBFirst = 33, kH264MbBDirect16x16 = 33, kH264MbB8x8 = 55,
  kH264MbBSkip = 56, kH264MbTypeCount = 57, kH264MbUnknown = 0xFF
};
const char* h264MbTypeName(int unifiedMbType);          // "I_NxN", "I_16x16_2_1_0", "P_L0_16x8", "B_Bi_8x16", "B_Skip"
// Sub-macroblock type name: P (isB=false) 0..3 "P_L0_8x8".."P_L0_4x4", B 0..12 "B_Direct_8x8".."B_Bi_4x4".
const char* h264SubMbTypeName(bool isB, int subMbType);
// Intra prediction mode names (Intra4x4/8x8: "Vertical", "Horizontal", "DC", "Diagonal_Down_Left", ...).
const char* h264Intra4x4ModeName(int mode);
const char* h264Intra16x16ModeName(int mode);
const char* h264IntraChromaModeName(int mode);

enum class H264PicStructure : uint8_t { Frame = 0, TopField = 1, BottomField = 2 };

// One prediction partition / sub-macroblock partition (inter macroblocks only).
struct H264Partition {
  uint8_t x = 0, y = 0, w = 16, h = 16;  // luma samples relative to the macroblock (field units for field MBs)
  uint8_t mbPartIdx = 0, subMbPartIdx = 0;
  uint8_t subMbType = 0xFF;              // raw sub_mb_type for P_8x8 / B_8x8, 0xFF otherwise
  bool direct = false;                   // derived by direct prediction (B_Skip, B_Direct_16x16, B_Direct_8x8)
  int8_t refIdx[2] = {-1, -1};           // -1: list not used
  int16_t mvd[2][2] = {{0, 0}, {0, 0}};  // mvd_lX (0 for skip / direct)
  int16_t mv[2][2] = {{0, 0}, {0, 0}};   // final mvLX, quarter samples
  int32_t refPoc[2] = {0, 0};            // POC of the referenced frame / field (valid when refIdx >= 0)
  bool refLongTerm[2] = {false, false};
  bool predFlag(int list) const { return refIdx[list] >= 0; }
  BlockCategory category(bool skipMb) const;
};

struct H264MbInfo {
  uint32_t mbAddr = 0;
  uint16_t mbX = 0, mbY = 0;             // MB column / row (MBAFF: row of the "storage" position, see above)
  int32_t x = 0, y = 0;                  // luma position of the macroblock (picture lines)
  bool decoded = false;                  // macroblock was parsed (false: missing slice / error)
  uint16_t sliceIndex = 0;               // index into H264PictureBlocks::slices
  uint8_t mbType = kH264MbUnknown;       // unified mb type (see above)
  uint8_t subMbType[4] = {0xFF, 0xFF, 0xFF, 0xFF};
  BlockCategory category = BlockCategory::Unknown;
  bool fieldMb = false;                  // field macroblock (MBAFF field pair or field picture)
  bool transform8x8 = false;
  bool lossless = false;                 // qpprime_y_zero_transform_bypass_flag && QP'Y == 0
  int8_t qpY = 0;                        // QP_Y (-QpBdOffsetY..51)
  int8_t qpCb = 0, qpCr = 0;             // QP_C (without QpBdOffsetC)
  int8_t qpDelta = 0;                    // mb_qp_delta (0 when absent)
  uint8_t cbp = 0;                       // bits 0..3 CodedBlockPatternLuma, bits 4..5 CodedBlockPatternChroma
  int8_t intra16x16Mode = -1;            // Intra16x16PredMode
  int8_t intraChromaMode = -1;           // intra_chroma_pred_mode
  int8_t intraModes[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};  // Intra4x4 / Intra8x8 modes, 4x4 raster order
  // Non-zero coefficient counts (TotalCoeff / number of significant coefficients), 4x4 raster order inside the MB.
  // Luma with transform_size_8x8_flag: CAVLC - per interleaved 4x4 list; CABAC - the 8x8 count in all 4 entries.
  // Chroma (4:2:0 / 4:2:2): AC blocks in chroma4x4BlkIdx order (2 x 2 / 2 x 4); 4:4:4: like luma.
  uint8_t coefY[16] = {};
  uint8_t coefCb[16] = {};
  uint8_t coefCr[16] = {};
  uint8_t coefDc[3] = {0, 0, 0};         // Intra16x16 luma DC, Cb DC, Cr DC (4:4:4: Cb / Cr Intra16x16 DC)
  uint16_t totalCoeffs = 0;              // all coefficients of the macroblock
  uint32_t firstPartition = 0;           // range in H264PictureBlocks::partitions
  uint8_t numPartitions = 0;
  // Bits.
  uint64_t bitPos = 0;                   // position of the macroblock in the slice NAL RBSP (bits after the NAL header)
  int64_t streamBitPos = -1;             // absolute bit position in the fed stream (emulation prevention mapped), -1 unknown
  uint32_t bits = 0;                     // total bits
  uint32_t bitsPred = 0;                 // mb_skip/field/type, sub types, modes, ref_idx, mvd, cbp, transform flag, mb_qp_delta
  uint32_t bitsResidual = 0;             // residual()

  const char* typeName() const { return h264MbTypeName(mbType); }
  bool isIntra() const { return mbType <= kH264MbSI; }
  bool isSkip() const { return mbType == kH264MbPSkip || mbType == kH264MbBSkip; }
  bool isPcm() const { return mbType == kH264MbIPcm; }
  bool isDirect16x16() const { return mbType == kH264MbBDirect16x16 || mbType == kH264MbBSkip; }
  bool isInter() const { return mbType >= kH264MbPFirst && mbType != kH264MbUnknown; }
};

struct H264SliceBlockInfo {
  int index = 0;
  int sliceType = 0;                     // slice_type % 5 (0 P, 1 B, 2 I, 3 SP, 4 SI)
  int nalType = 0, nalRefIdc = 0;
  uint32_t firstMb = 0;                  // first_mb_in_slice * (1 + MbaffFrameFlag)
  uint32_t numMbs = 0;                   // macroblocks parsed (incl. skipped)
  bool cabac = false;
  int cabacInitIdc = 0;
  int sliceQp = 0;
  bool directSpatial = false;
  int numRefIdxActive[2] = {0, 0};
  std::vector<int32_t> refPoc[2];        // POC of RefPicListX entries (frame POC for frames, field POC for fields)
  std::vector<uint8_t> refLongTerm[2];
  int64_t streamOffset = -1;             // NAL unit offset in the fed stream
  uint64_t dataBitPos = 0;               // slice_data() start (bits in the RBSP after the NAL header)
  uint64_t dataBits = 0;                 // slice data bits consumed (up to and including the stop bit)
  uint64_t rbspBits = 0;                 // RBSP payload bits up to and including rbsp_stop_one_bit
  bool parsed = false;                   // all macroblocks parsed without syntax error
  bool synced = false;                   // parsed && slice ended exactly at rbsp_trailing_bits
  bool unsupported = false;              // uses a feature this parser does not handle
  std::string error;                     // first error (empty when ok)
};

// Syntax element classes for bit accounting.
enum class H264SyntaxClass : uint8_t {
  MbSkip = 0,      // mb_skip_run / mb_skip_flag
  MbField,         // mb_field_decoding_flag
  MbType,
  SubMbType,
  Transform8x8,    // transform_size_8x8_flag
  IntraMode,       // prev_intra*_pred_mode_flag / rem_intra*_pred_mode
  ChromaMode,      // intra_chroma_pred_mode
  RefIdx,
  Mvd,
  Cbp,             // coded_block_pattern
  QpDelta,         // mb_qp_delta
  CoeffToken,      // CAVLC coeff_token / CABAC coded_block_flag
  CoeffMap,        // CAVLC total_zeros + run_before / CABAC significant + last flags
  CoeffLevel,      // CAVLC trailing ones signs + level_prefix/suffix / CABAC coeff_abs_level_minus1 + sign
  Pcm,             // pcm_alignment_zero_bit + pcm samples
  EndOfSlice,      // CABAC end_of_slice_flag (CAVLC: none)
  Count
};
constexpr int kH264SyntaxClassCount = int(H264SyntaxClass::Count);
const char* h264SyntaxClassName(H264SyntaxClass c);

// Count and luma area (samples) pair.
struct H264CountArea {
  uint64_t count = 0;
  uint64_t area = 0;
  void add(uint64_t a) { ++count; area += a; }
  void add(const H264CountArea& o) { count += o.count; area += o.area; }
};

// Partition size classes of H264BlockStats::partSize.
enum H264PartSize : int { kH264Part16x16 = 0, kH264Part16x8, kH264Part8x16, kH264Part8x8, kH264Part8x4, kH264Part4x8, kH264Part4x4, kH264PartSizeCount };
const char* h264PartSizeName(int partSize);

// Per picture statistics, also used as accumulator (add()) for ranges / the whole stream.
struct H264BlockStats {
  uint64_t pictures = 0;
  uint64_t pictureType[3] = {0, 0, 0};       // I, P, B pictures
  H264CountArea mbTotal;                     // decoded macroblocks
  std::array<H264CountArea, kH264MbTypeCount> mbType{};
  std::array<H264CountArea, int(BlockCategory::Count)> mbCategory{};    // per macroblock category
  std::array<H264CountArea, int(BlockCategory::Count)> partCategory{};  // per partition (inter) / MB (intra)
  std::array<H264CountArea, kH264PartSizeCount> partSize{};             // inter partitions (incl. skip / direct)
  H264CountArea transform8x8;                // macroblocks with transform_size_8x8_flag
  H264CountArea intra4x4, intra8x8, intra16x16, pcm;
  // Motion vectors: one entry per inter partition and used list (quarter samples).
  struct Mv {
    uint64_t count = 0, zero = 0;
    uint64_t area = 0, zeroArea = 0;
    int maxAbsX = 0, maxAbsY = 0;
    double sumAbsX = 0, sumAbsY = 0;
    double avgAbsX() const { return count ? sumAbsX / double(count) : 0.0; }
    double avgAbsY() const { return count ? sumAbsY / double(count) : 0.0; }
    void add(const Mv& o);
  };
  Mv mv[2];                                  // per list
  Mv mvAll;                                  // both lists
  std::array<std::array<H264CountArea, 32>, 2> refIdx{};   // ref_idx usage per list (partitions)
  // QP_Y (per macroblock): histogram index qp + 64.
  std::array<H264CountArea, 128> qpHist{};
  int qpMin = 0, qpMax = 0;
  double qpSum = 0;
  // Bits.
  uint64_t mbBits = 0, predBits = 0, residualBits = 0;
  uint64_t sliceDataBits = 0;                // measured slice data bits (all slices)
  std::array<double, kH264SyntaxClassCount> classBits{};   // estimated (CABAC) / exact (CAVLC) bits per class
  std::array<uint64_t, kH264SyntaxClassCount> classBins{}; // bins (CABAC) / codewords (CAVLC)
  uint64_t slices = 0, slicesSynced = 0;

  double qpAvg() const { return mbTotal.count ? qpSum / double(mbTotal.count) : 0.0; }
  double classBitsTotal() const;
  double bitsResidual() const { return double(sliceDataBits) - classBitsTotal(); }  // measured - sum of estimates
  double percent(const H264CountArea& v, bool byArea) const;   // relative to mbTotal
  void add(const H264BlockStats& o);
  Json toJson() const;
};

// Picture output of H264BlockParser.
struct H264PictureBlocks {
  int64_t decodeIndex = 0;               // picture counter (decoding order; each field counts)
  H264PicStructure structure = H264PicStructure::Frame;
  bool mbaff = false;
  bool idr = false;
  int nalRefIdc = 0;
  uint32_t frameNum = 0;
  int32_t poc = 0;                       // PicOrderCnt(CurrPic): frame = min(top, bottom), field = field POC
  int32_t topPoc = 0, bottomPoc = 0;
  char pictureType = '?';                // 'I', 'P', 'B' (highest slice type), 'p' SP, 'i' SI
  int profileIdc = 0;
  int chromaFormatIdc = 1;
  int bitDepthLuma = 8, bitDepthChroma = 8;
  bool cabac = false;
  int widthMbs = 0, heightMbs = 0;       // picture MB grid (field pictures: field height)
  int width = 0, height = 0;             // coded luma size of the picture grid
  int64_t streamOffset = -1;             // first slice NAL offset
  std::vector<H264MbInfo> mbs;           // indexed by mbAddr (PicSizeInMbs entries)
  std::vector<H264Partition> partitions;
  std::vector<H264SliceBlockInfo> slices;
  H264BlockStats stats;
  std::vector<std::string> errors;
  bool unsupported = false;              // a feature this parser does not handle was encountered

  bool isField() const { return structure != H264PicStructure::Frame; }
  int mbsDecoded() const;
  bool complete() const;                 // every MB parsed and every slice in sync
  // Macroblock / partition covering a luma position of this picture grid (nullptr when none / not decoded).
  const H264MbInfo* mbAt(int px, int py) const;
  const H264Partition* partitionAt(int px, int py, const H264MbInfo** mbOut = nullptr) const;
  // Overlay. frameCoordinates: field pictures are mapped onto frame lines (y * 2, vertical vectors * 2).
  void toOverlay(BlockOverlay* out, bool frameCoordinates = true) const;
  // Summary JSON; includeMbs adds one object per macroblock (with partitions).
  Json toJson(bool includeMbs = false) const;
  Json mbJson(const H264MbInfo& mb) const;   // "Block Info" style description of one macroblock
};

// Stream level accumulator: totals and per picture type (I / P / B).
class H264BlockStatsAccumulator {
 public:
  void add(const H264PictureBlocks& pic);
  void reset();
  const H264BlockStats& total() const { return total_; }
  const H264BlockStats& byType(char pictureType) const;   // 'I', 'P', 'B'
  Json toJson() const;   // {"total":{...},"I":{...},"P":{...},"B":{...}}

 private:
  H264BlockStats total_;
  H264BlockStats perType_[3];
};

struct H264BlockParserOptions {
  bool estimateCabacBits = true;         // -log2(p) per bin accounting (small cost)
  bool computeStats = true;              // fill H264PictureBlocks::stats and the stream accumulator
  size_t maxQueuedPictures = 0;          // pull mode: oldest pictures are dropped beyond this (0 = unlimited)
  size_t maxErrors = 1000;               // errors() list limit (errorCount() keeps counting)
};

struct H264BlockError {
  int64_t pictureIndex = -1;
  int sliceIndex = -1;
  int64_t streamOffset = -1;             // NAL offset
  int32_t mbAddr = -1;
  std::string message;
};

// Decoding order NAL unit consumer producing H264PictureBlocks. Never throws; corrupt input is reported as errors.
class H264BlockParser {
 public:
  using PictureCallback = std::function<void(const H264PictureBlocks&)>;
  struct Counters {
    int64_t nalUnits = 0;
    int64_t slices = 0;
    int64_t slicesParsed = 0;            // all MBs parsed without syntax error
    int64_t slicesSynced = 0;            // ... and ended exactly at the trailing bits
    int64_t slicesUnsupported = 0;
    int64_t slicesSkipped = 0;           // redundant pictures, missing parameter sets, auxiliary / extension NALs
    int64_t pictures = 0;
    int64_t mbsParsed = 0;
    int64_t mbsExpected = 0;
  };

  explicit H264BlockParser(const H264BlockParserOptions& options = H264BlockParserOptions());
  ~H264BlockParser();
  H264BlockParser(const H264BlockParser&) = delete;
  H264BlockParser& operator=(const H264BlockParser&) = delete;

  // Pictures are delivered to the callback when set, otherwise queued for popPicture().
  void setPictureCallback(PictureCallback cb);
  // One NAL unit (parsed with parseNalUnit(NalCodec::AVC, ...)); nal.streamOffset is used for positions.
  Status feedNal(const NalUnit& nal);
  // One NAL unit given as raw bytes (header first, emulation prevention present).
  Status feedNal(const uint8_t* data, size_t size, int64_t streamOffset = -1);
  // A complete Annex B buffer (all NAL units are fed; call flush() at the end of the stream).
  Status feedAnnexB(const uint8_t* data, size_t size, int64_t baseOffset = 0);
  // End of stream: completes the pending picture.
  Status flush();
  bool popPicture(H264PictureBlocks* out);
  void reset();

  const std::vector<H264BlockError>& errors() const;
  int64_t errorCount() const;
  const Counters& counters() const;
  const H264BlockStatsAccumulator& streamStats() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace codec
}  // namespace mats
