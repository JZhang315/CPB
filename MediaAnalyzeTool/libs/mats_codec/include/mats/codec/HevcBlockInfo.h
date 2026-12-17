#pragma once
// H.265 / HEVC block level coding structure (CTU / CU / PU / TU, motion vectors, QP, SAO) as produced by
// mats::codec::HevcBlockParser (slice_segment_data() parsing without pixel reconstruction), plus per picture /
// per stream aggregation (HevcBlockStats) and flat overlay helpers for picture views.
//
// Bit accounting
// --------------
// * Measured bits ("bits", "predBits", "transformBits", CTU / CU / TU sizes) are deltas of the CABAC
//   arithmetic decoder read position.  The position used is the bit position of the ITU-T H.265 9.3.4.3
//   reference decoder model: 9 bits are read at initialisation and exactly one bit per renormalisation
//   shift (decision / bypass / terminate).  This position runs ahead of the "true" information content
//   by a roughly constant amount (<= 9 bits), so the deltas are approximate per block but consistent and
//   they add up exactly: sum(CTU bits) + alignment/PCM bits == slice data bits.  For a CU,
//   predBits = position before rqt_root_cbf / transform_tree() - position at the CU start (includes
//   cu_transquant_bypass_flag, cu_skip_flag, pred_mode_flag, part_mode, intra modes, PU syntax and PCM);
//   transformBits = the rest of the CU (rqt_root_cbf, transform tree, cu_qp_delta, residuals).
//   CTU "otherBits" = SAO syntax, split_cu_flag bins outside CUs and end_of_slice_segment_flag.
// * Estimated bits per syntax element (HevcSyntaxBits) are information content estimates: every
//   context coded bin costs -log2(p) where p is the probability of the decoded value given by the context
//   state *before* decoding (pLPS(pStateIdx) = 0.5 * a^pStateIdx, a = (0.01875 / 0.5)^(1/63), the
//   probability model underlying rangeTabLps), bypass bins cost exactly 1 bit, terminate bins cost
//   -log2(2 / ivlCurrRange) for 1 and -log2(1 - 2 / ivlCurrRange) for 0, PCM samples and
//   alignment bits are counted exactly.  The sum of all estimates is close to (but not exactly) the
//   measured slice data size; the difference is reported as "residual".
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Json.h"

namespace mats {
namespace codec {

enum class HevcCuPredMode : uint8_t { Inter = 0, Intra = 1, Skip = 2 };
enum class HevcPartMode : uint8_t {
  Part2Nx2N = 0, Part2NxN = 1, PartNx2N = 2, PartNxN = 3, Part2NxnU = 4, Part2NxnD = 5, PartnLx2N = 6, PartnRx2N = 7
};
enum class HevcSaoType : uint8_t { NotApplied = 0, Band = 1, Edge = 2 };
// PU inter prediction direction (inter_pred_idc + 1): 1 = Pred_L0, 2 = Pred_L1, 3 = Pred_BI. 0 = intra.
enum HevcInterDir : uint8_t { kHevcInterNone = 0, kHevcPredL0 = 1, kHevcPredL1 = 2, kHevcPredBi = 3 };
// Overlay / statistics category of a block.
enum class HevcBlockCategory : uint8_t { Intra = 0, InterL0, InterL1, InterBi, Skip, Merge, Pcm };
// Merge / AMVP candidate origin.
enum class HevcCandType : uint8_t { A0 = 0, A1, B0, B1, B2, Col, Combined, Zero, AmvpA, AmvpB };

const char* hevcPartModeName(HevcPartMode m);         // "PART_2Nx2N" ...
const char* hevcPredModeName(HevcCuPredMode m);       // "MODE_INTER", "MODE_INTRA", "MODE_SKIP"
const char* hevcInterDirName(int interDir);           // "Pred_L0", "Pred_L1", "Pred_BI", "-"
const char* hevcSaoTypeName(HevcSaoType t);           // "not applied", "Band", "Edge"
const char* hevcSaoEoClassName(int eoClass);          // "D0 Edge" (horizontal), "D90 Edge", "D135 Edge", "D45 Edge"
const char* hevcCandTypeName(HevcCandType t);         // "A1", "COL", "COMBINED", "ZERO_MV", ...
const char* hevcBlockCategoryName(HevcBlockCategory c);
const char* hevcIntraModeName(int mode);              // "PLANAR", "DC", "ANG_2" ... "ANG_34"

struct HevcMv {
  int16_t x = 0, y = 0;   // quarter luma sample units
  bool operator==(const HevcMv& o) const { return x == o.x && y == o.y; }
  bool operator!=(const HevcMv& o) const { return !(*this == o); }
};

// Syntax elements used for bin / bit accounting.
enum class HevcSyntaxElement : uint8_t {
  SaoMergeFlag = 0, SaoTypeIdx, SaoOffsetAbs, SaoOffsetSign, SaoBandPosition, SaoEoClass,
  SplitCuFlag, CuTransquantBypassFlag, CuSkipFlag, PredModeFlag, PartMode, PcmFlag, PcmSample,
  PrevIntraLumaPredFlag, MpmIdx, RemIntraLumaPredMode, IntraChromaPredMode,
  MergeFlag, MergeIdx, InterPredIdc, RefIdx, AbsMvdGreater0Flag, AbsMvdGreater1Flag, AbsMvdMinus2, MvdSignFlag,
  MvpFlag, RqtRootCbf, SplitTransformFlag, CbfLuma, CbfChroma, CuQpDeltaAbs, CuQpDeltaSign,
  CuChromaQpOffsetFlag, CuChromaQpOffsetIdx, Log2ResScaleAbs, ResScaleSignFlag, TransformSkipFlag,
  ExplicitRdpcmFlag, ExplicitRdpcmDirFlag, LastSigCoeffPrefix, LastSigCoeffSuffix, CodedSubBlockFlag,
  SigCoeffFlag, CoeffAbsLevelGreater1Flag, CoeffAbsLevelGreater2Flag, CoeffAbsLevelRemaining, CoeffSignFlag,
  EndOfSliceSegmentFlag, EndOfSubsetOneBit, AlignmentBits,
  Count
};
constexpr int kHevcSyntaxElementCount = int(HevcSyntaxElement::Count);
const char* hevcSyntaxElementName(HevcSyntaxElement e);   // spec names: "split_cu_flag", "sig_coeff_flag", ...

struct HevcSyntaxBits {
  std::array<uint64_t, kHevcSyntaxElementCount> bins{};   // decoded bins (PCM / alignment: bits)
  std::array<double, kHevcSyntaxElementCount> bits{};     // estimated bits
  uint64_t measuredBits = 0;                              // slice data bits measured by the decoder position
  double estimatedTotal() const;
  double residual() const { return double(measuredBits) - estimatedTotal(); }
  void add(const HevcSyntaxBits& o);
  // {"total_measured_bits", "total_estimated_bits", "residual_bits", "elements":[{"name","bins","bits","percent"}]}
  Json toJson() const;
};

struct HevcSaoParams {
  bool mergeLeft = false, mergeUp = false;
  HevcSaoType type[3] = {HevcSaoType::NotApplied, HevcSaoType::NotApplied, HevcSaoType::NotApplied};
  int8_t eoClass[3] = {0, 0, 0};          // 0 horizontal (D0), 1 vertical (D90), 2 135 deg, 3 45 deg
  uint8_t bandPosition[3] = {0, 0, 0};
  int16_t offset[3][4] = {};              // SaoOffsetVal[cIdx][i + 1] (sign applied, << log2_sao_offset_scale)
  std::string offsetsString(int cIdx) const;   // "1;1;0;-1"
};

struct HevcCtuInfo {
  int addrRs = 0, addrTs = 0;
  int x = 0, y = 0;                // luma position
  int sliceIdx = 0;                // index into HevcPictureBlocks::slices (slice segment)
  int sliceAddrRs = 0;             // SliceAddrRs (address of the independent slice)
  int tileIdx = 0;
  uint64_t bitOffset = 0;          // position of the CTU start in the slice NAL RBSP (bits, after the 2 byte NAL header)
  uint32_t bits = 0;               // CTU size (decoder position delta incl. end_of_slice_segment_flag)
  uint32_t predBits = 0, transformBits = 0, otherBits = 0;
  uint32_t saoBits = 0;
  int firstCu = 0, numCu = 0;      // range in HevcPictureBlocks::cus
  HevcSaoParams sao;
};

struct HevcCuInfo {
  uint16_t x = 0, y = 0;
  uint8_t log2Size = 3;
  uint8_t depth = 0;                       // cqtDepth
  HevcCuPredMode predMode = HevcCuPredMode::Intra;
  HevcPartMode partMode = HevcPartMode::Part2Nx2N;
  bool transquantBypass = false;
  bool pcm = false;
  bool rqtRootCbf = false;                 // residual present (rqt_root_cbf, inferred 1 for intra)
  int8_t qpY = 0;                          // QpY (8.6.1)
  int8_t qpCb = 0, qpCr = 0;               // QpCb / QpCr (without QpBdOffsetC)
  bool cuQpDeltaCoded = false;
  int8_t cuQpDelta = 0;
  uint8_t intraLuma[4] = {0, 0, 0, 0};     // IntraPredModeY per PU (1 entry unless PART_NxN)
  uint8_t intraChroma[4] = {0, 0, 0, 0};   // IntraPredModeC (after 4:2:2 mapping)
  uint8_t intraChromaSyntax[4] = {0, 0, 0, 0};  // intra_chroma_pred_mode (0..4)
  int ctuIdx = 0;
  int firstPu = 0, numPu = 0;
  int firstTu = 0, numTu = 0;
  uint32_t bits = 0, predBits = 0, transformBits = 0;
  int size() const { return 1 << log2Size; }
  bool isSkip() const { return predMode == HevcCuPredMode::Skip; }
  bool isIntra() const { return predMode == HevcCuPredMode::Intra; }
  int numIntraPu() const { return partMode == HevcPartMode::PartNxN ? 4 : 1; }
};

struct HevcMvCandidate {
  HevcCandType type = HevcCandType::Zero;
  uint8_t list = 0;          // AMVP: list (0/1); merge: 2
  uint8_t predFlags = 0;     // merge: bit0 L0, bit1 L1; AMVP: 1 << list
  int8_t refIdx[2] = {-1, -1};
  HevcMv mv[2];
};

struct HevcPuInfo {
  uint16_t x = 0, y = 0;
  uint8_t w = 0, h = 0;
  uint8_t partIdx = 0;
  bool merge = false;              // merge_flag (1 for skip)
  int8_t mergeIdx = -1;
  uint8_t interDir = kHevcInterNone;   // HevcInterDir (final, after the 8x4/4x8 bi restriction)
  int8_t refIdx[2] = {-1, -1};
  int8_t mvpFlag[2] = {-1, -1};    // mvp_l0_flag / mvp_l1_flag (-1: not present)
  HevcMv mvd[2];                   // MvdLX (AMVP only)
  HevcMv mvp[2];                   // selected predictor (AMVP only)
  HevcMv mv[2];                    // final mvLX
  int32_t refPoc[2] = {0, 0};      // POC of RefPicListX[refIdx]
  int cuIdx = 0;
  int firstCand = 0;               // range in HevcPictureBlocks::candidates (merge list, or AMVP L0 then L1)
  uint8_t numCand = 0;
  bool usesList(int l) const { return (interDir & (1 << l)) != 0; }
};

struct HevcTuInfo {
  uint16_t x = 0, y = 0;
  uint8_t log2Size = 2;
  uint8_t depth = 0;                       // trafoDepth
  uint8_t cbf = 0;                         // bit0 Y, bit1 Cb, bit2 Cr, bit3 Cb (2nd 4:2:2 block), bit4 Cr (2nd)
  bool transformSkip[3] = {false, false, false};
  bool chromaCodedHere = true;             // false when the chroma of a 4x4 luma split is coded with blkIdx 3
  int8_t qpY = 0;
  uint16_t nonZero[3] = {0, 0, 0};         // non-zero coefficients per component (Y, Cb, Cr; 4:2:2 both halves)
  int cuIdx = 0;
  uint32_t bits = 0;
  int size() const { return 1 << log2Size; }
  bool cbfLuma() const { return (cbf & 1) != 0; }
  bool cbfCb() const { return (cbf & (2 | 8)) != 0; }
  bool cbfCr() const { return (cbf & (4 | 16)) != 0; }
  bool hasResidual() const { return cbf != 0; }
};

struct HevcSliceBlockInfo {
  int segmentIdx = 0;              // slice segment index in the picture
  int nalType = 0;
  int sliceType = 2;               // 0 B, 1 P, 2 I
  bool dependent = false;
  uint32_t segmentAddress = 0;     // slice_segment_address
  uint32_t sliceAddrRs = 0;
  int sliceQpY = 26;
  int64_t streamOffset = -1;       // NAL offset in the fed stream (when known)
  uint64_t dataBitOffset = 0;      // slice data start (bits in the RBSP after the NAL header)
  uint64_t dataBits = 0;           // measured slice data bits (decoder position at the end - start)
  uint64_t rbspDataBits = 0;       // available slice data bits (RBSP size after the header)
  int firstCtu = 0, numCtu = 0;    // range in HevcPictureBlocks::ctus
  int numEntryPoints = 0;
  int entryPointsChecked = 0;      // entry points compared with the decoder substream positions
  int entryPointMismatches = 0;
  bool parsed = false;             // slice data parsed to end_of_slice_segment_flag == 1
  bool syncOk = false;             // parsed && trailing bits / cabac_zero_words match exactly at the end
  bool unsupported = false;        // stream uses tools this parser does not implement
  std::string error;               // first error, empty when ok
  std::vector<int32_t> refPocList[2];
  std::vector<uint8_t> refIsLongTerm[2];
  int collocatedPoc = -1;          // POC of ColPic (-1 none)
  bool collocatedAvailable = false;  // ColPic motion field was available
};

// Flat overlay records (luma sample units).
struct HevcOverlayRect {
  int x = 0, y = 0, w = 0, h = 0;
  HevcBlockCategory category = HevcBlockCategory::Intra;
  uint8_t interDir = 0;
  int qp = 0;
  int depth = 0;
  int index = 0;            // index into cus / pus / tus
};
struct HevcMvArrow {
  float x0 = 0, y0 = 0;     // PU centre (pixels)
  float x1 = 0, y1 = 0;     // centre + mv / 4 (pixels)
  uint8_t list = 0;         // 0 L0, 1 L1
  int refIdx = 0;
  int refPoc = 0;
  int puIndex = 0;
};

struct HevcBlockStats;
struct BlockOverlay;  // mats/codec/BlockOverlay.h (codec agnostic overlay description)

struct HevcPictureBlocks {
  int64_t decodeIndex = 0;
  int32_t poc = 0;
  int nalType = -1;
  int sliceType = 2;                      // type of the first slice
  int width = 0, height = 0;              // pic_width/height_in_luma_samples
  int ctbLog2Size = 4;
  int minCbLog2Size = 3;
  int picWidthInCtbs = 0, picHeightInCtbs = 0;
  int bitDepthLuma = 8, bitDepthChroma = 8;
  int chromaFormatIdc = 1;
  int numTileColumns = 1, numTileRows = 1;
  bool complete = false;                  // every CTU of the picture was parsed
  bool syncOk = false;                    // every slice segment ended exactly in sync
  std::vector<std::string> errors;

  std::vector<HevcSliceBlockInfo> slices;
  std::vector<HevcCtuInfo> ctus;          // decoding order
  std::vector<HevcCuInfo> cus;            // decoding order (flattened coding quadtree leaves)
  std::vector<HevcPuInfo> pus;
  std::vector<HevcTuInfo> tus;
  std::vector<HevcMvCandidate> candidates;
  std::vector<int32_t> ctuIndexByRs;      // CtbAddrRs -> index into ctus (-1 not parsed)
  HevcSyntaxBits syntax;

  // Lookups by luma position (nullptr when outside / not parsed).
  const HevcCtuInfo* ctuAt(int x, int y) const;
  const HevcCuInfo* cuAt(int x, int y) const;
  const HevcPuInfo* puAt(int x, int y) const;
  const HevcTuInfo* tuAt(int x, int y) const;
  int cuIndexAt(int x, int y) const;
  int puIndexAt(int x, int y) const;
  int tuIndexAt(int x, int y) const;

  // Overlays.
  void cuRects(std::vector<HevcOverlayRect>* out) const;   // category from pred mode / skip / pcm
  void puRects(std::vector<HevcOverlayRect>* out) const;   // Skip, Merge, InterL0/L1/Bi, Intra
  void tuRects(std::vector<HevcOverlayRect>* out) const;   // TU boundaries (category = CU category)
  void mvArrows(std::vector<HevcMvArrow>* out, bool l0 = true, bool l1 = true) const;
  // Codec agnostic overlay (mats/codec/BlockOverlay.h): codingBlocks = CUs (category intra / L0 / L1 / Bi / skip /
  // merge(=Direct) / pcm, per CU QpY, flags lossless / has residual), predictionBlocks = PUs, vectors = MV arrows
  // per PU and list (quarter sample MVs scaled to luma samples), transforms = TUs (luma non-zero count).
  void toOverlay(BlockOverlay* out) const;
  // Dominant motion: most frequent L0 MV (quarter pel) over inter PUs, weighted by area.
  HevcMv dominantMv(int list = 0) const;

  HevcBlockStats stats() const;
  // Block info of the position as shown in a "Block Info" panel (location, CTU, CU, TU, PU, candidates, SAO).
  Json blockInfoJson(int x, int y) const;
  // Picture summary; full=true includes every CTU / CU / PU / TU.
  Json toJson(bool full = false) const;
};

// Count + area pair used by every statistic.
struct HevcCountArea {
  uint64_t count = 0;
  uint64_t area = 0;        // luma samples
  void add(uint64_t a) { ++count; area += a; }
  void add(const HevcCountArea& o) { count += o.count; area += o.area; }
  Json toJson(uint64_t totalCount, uint64_t totalArea) const;
};

// Per picture statistics or stream / range accumulator (add()).
struct HevcBlockStats {
  uint64_t pictures = 0;
  uint64_t pictureArea = 0;
  // PU types (StreamEye "pu type inter"): exclusive categories L0 / L1 / BI (non skip inter PUs), skip PUs.
  HevcCountArea puInterTotal;                 // all inter PUs incl. skip
  HevcCountArea puL0, puL1, puBi, puSkip;
  HevcCountArea puMerged;                     // non skip PUs with merge_flag (subset of L0/L1/BI)
  HevcCountArea puDirAll[3];                  // direction incl. skip and merge: L0, L1, BI
  HevcCountArea puIntra;                      // intra PUs ("pu type intra")
  HevcCountArea puPcm;
  std::array<HevcCountArea, 35> intraLumaModes{};   // planar, DC, angular 2..34 (per intra PU)
  std::array<HevcCountArea, 35> intraChromaModes{};
  // CU size histogram (index log2 size 3..6 -> 0..3) by pred mode (0 inter, 1 intra, 2 skip).
  std::array<std::array<HevcCountArea, 3>, 4> cuSize{};
  HevcCountArea cuTotal;
  HevcCountArea cuIntra, cuInter, cuSkip, cuTransquantBypass;
  std::array<HevcCountArea, 4> tuSize{};      // log2 2..5
  std::array<HevcCountArea, 6> tuDepth{};     // trafoDepth 0..5
  HevcCountArea tuTotal, tuCbfLuma, tuCbfChroma, tuTransformSkip;
  // QP (per CU): histogram index qp + 64 (QpY range -48..51).
  std::array<HevcCountArea, 128> qpHist{};
  int qpMin = 0, qpMax = 0;
  double qpSum = 0, qpAreaSum = 0;
  // Motion vectors (per used list of every inter PU, quarter pel).
  uint64_t mvCount = 0;
  uint64_t mvCountList[2] = {0, 0};
  uint64_t mvAreaList[2] = {0, 0};
  int mvMaxAbsX = 0, mvMaxAbsY = 0;
  double mvSumAbsX = 0, mvSumAbsY = 0;
  uint64_t mvZero = 0;
  uint64_t mvZeroArea = 0;
  std::array<std::array<HevcCountArea, 16>, 2> refIdx{};   // ref_idx usage per list
  // CTU bits.
  uint64_t ctuCount = 0;
  uint64_t ctuBitsMin = 0, ctuBitsMax = 0, ctuBitsSum = 0;
  uint64_t predBits = 0, transformBits = 0, otherBits = 0;
  // Syntax element bit estimates.
  HevcSyntaxBits syntax;
  // Slices.
  uint64_t slices = 0, slicesInSync = 0;

  double qpAvg() const { return cuTotal.count ? qpSum / double(cuTotal.count) : 0.0; }
  double qpAvgByArea() const { return cuTotal.area ? qpAreaSum / double(cuTotal.area) : 0.0; }
  double mvAvgAbsX() const { return mvCount ? mvSumAbsX / double(mvCount) : 0.0; }
  double mvAvgAbsY() const { return mvCount ? mvSumAbsY / double(mvCount) : 0.0; }
  double ctuBitsAvg() const { return ctuCount ? double(ctuBitsSum) / double(ctuCount) : 0.0; }
  double intraPercent(bool byArea = false) const;
  double interPercent(bool byArea = false) const;   // non skip inter CUs
  double skipPercent(bool byArea = false) const;

  void addPicture(const HevcPictureBlocks& pic);
  void add(const HevcBlockStats& o);
  Json toJson() const;
};

}  // namespace codec
}  // namespace mats
