#pragma once
// H.264 / MPEG-4 AVC bitstream syntax parser: SPS, PPS, SEI, slice headers, access unit assembly,
// POC derivation and field pairing. Pure syntax parsing (no decoding).
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/codec/CodecCommon.h"
#include "mats/codec/Nal.h"
#include "mats/codec/PictureInfo.h"

namespace mats {
namespace codec {

// Scaling lists (SPS or PPS). 6 x 4x4 (Intra Y/Cb/Cr, Inter Y/Cb/Cr) + up to 6 x 8x8.
struct H264ScalingLists {
  bool matrixPresent = false;
  bool listPresent[12] = {false, false, false, false, false, false, false, false, false, false, false, false};
  bool useDefault[12] = {false, false, false, false, false, false, false, false, false, false, false, false};
  uint8_t list4x4[6][16] = {};
  uint8_t list8x8[6][64] = {};
  Json toJson() const;
};

struct H264Vui {
  bool aspectRatioInfoPresent = false;
  int aspectRatioIdc = 0;
  int sarWidth = 0, sarHeight = 0;            // Extended_SAR values (idc 255)
  bool overscanInfoPresent = false;
  bool overscanAppropriate = false;
  bool videoSignalTypePresent = false;
  int videoFormat = 5;
  bool videoFullRange = false;
  ColourDescription colour;
  bool chromaLocInfoPresent = false;
  int chromaSampleLocTypeTopField = 0;
  int chromaSampleLocTypeBottomField = 0;
  bool timingInfoPresent = false;
  uint32_t numUnitsInTick = 0;
  uint32_t timeScale = 0;
  bool fixedFrameRate = false;
  bool nalHrdPresent = false;
  HrdParameters nalHrd;
  bool vclHrdPresent = false;
  HrdParameters vclHrd;
  bool lowDelayHrd = false;
  bool picStructPresent = false;
  bool bitstreamRestriction = false;
  bool motionVectorsOverPicBoundaries = true;
  int maxBytesPerPicDenom = 2;
  int maxBitsPerMbDenom = 1;
  int log2MaxMvLengthHorizontal = 16;
  int log2MaxMvLengthVertical = 16;
  int maxNumReorderFrames = -1;              // -1 = not signalled
  int maxDecFrameBuffering = -1;

  Rational sar() const;                       // 0:0 when unspecified
  double frameRate() const;                   // time_scale / (2 * num_units_in_tick), 0 when absent
  Json toJson() const;
};

struct H264Sps {
  bool valid = false;
  int profileIdc = 0;
  bool constraintSet[6] = {false, false, false, false, false, false};
  int levelIdc = 0;
  int spsId = 0;
  int chromaFormatIdc = 1;
  bool separateColourPlane = false;
  int bitDepthLuma = 8;
  int bitDepthChroma = 8;
  bool qpprimeYZeroTransformBypass = false;
  H264ScalingLists scaling;
  int log2MaxFrameNum = 4;                    // log2_max_frame_num_minus4 + 4
  int picOrderCntType = 0;
  int log2MaxPicOrderCntLsb = 4;              // type 0
  bool deltaPicOrderAlwaysZero = false;       // type 1
  int offsetForNonRefPic = 0;
  int offsetForTopToBottomField = 0;
  std::vector<int> offsetForRefFrame;         // num_ref_frames_in_pic_order_cnt_cycle entries
  int maxNumRefFrames = 0;
  bool gapsInFrameNumValueAllowed = false;
  int picWidthInMbs = 0;                      // pic_width_in_mbs_minus1 + 1
  int picHeightInMapUnits = 0;                // pic_height_in_map_units_minus1 + 1
  bool frameMbsOnly = true;
  bool mbAdaptiveFrameField = false;
  bool direct8x8Inference = false;
  bool frameCropping = false;
  int cropLeft = 0, cropRight = 0, cropTop = 0, cropBottom = 0;  // in units of frame_crop_*_offset
  bool vuiPresent = false;
  H264Vui vui;

  int chromaArrayType() const { return separateColourPlane ? 0 : chromaFormatIdc; }
  int frameHeightInMbs() const { return (2 - (frameMbsOnly ? 1 : 0)) * picHeightInMapUnits; }
  int codedWidth() const { return picWidthInMbs * 16; }
  int codedHeight() const { return frameHeightInMbs() * 16; }
  int width() const;                          // cropped
  int height() const;
  int maxFrameNum() const { return 1 << log2MaxFrameNum; }
  int maxPicOrderCntLsb() const { return 1 << log2MaxPicOrderCntLsb; }
  std::string profileName() const;            // "High", "Constrained Baseline", "High 4:4:4 Predictive", ...
  std::string levelName() const;              // "3.1", "1b"
  double frameRate() const { return vuiPresent ? vui.frameRate() : 0.0; }
  Json toJson() const;
};

struct H264Pps {
  bool valid = false;
  int ppsId = 0;
  int spsId = 0;
  bool entropyCodingMode = false;             // 0 CAVLC, 1 CABAC
  bool bottomFieldPicOrderInFramePresent = false;
  int numSliceGroups = 1;
  int sliceGroupMapType = 0;
  std::vector<uint32_t> runLengthMinus1;      // map type 0
  std::vector<uint32_t> topLeft, bottomRight; // map type 2
  bool sliceGroupChangeDirection = false;     // map type 3..5
  uint32_t sliceGroupChangeRateMinus1 = 0;
  uint32_t picSizeInMapUnits = 0;             // map type 6
  std::vector<uint32_t> sliceGroupId;
  int numRefIdxL0DefaultActive = 1;
  int numRefIdxL1DefaultActive = 1;
  bool weightedPred = false;
  int weightedBipredIdc = 0;
  int picInitQp = 26;                         // pic_init_qp_minus26 + 26
  int picInitQs = 26;
  int chromaQpIndexOffset = 0;
  bool deblockingFilterControlPresent = false;
  bool constrainedIntraPred = false;
  bool redundantPicCntPresent = false;
  bool hasExtendedFields = false;             // transform_8x8_mode_flag etc. present
  bool transform8x8Mode = false;
  H264ScalingLists scaling;
  int secondChromaQpIndexOffset = 0;
  Json toJson() const;
};

struct H264ClockTimestamp {
  bool present = false;
  int ctType = 0;
  bool nuitFieldBased = false;
  int countingType = 0;
  bool fullTimestamp = false;
  bool discontinuity = false;
  bool cntDropped = false;
  int nFrames = 0;
  bool secondsPresent = false, minutesPresent = false, hoursPresent = false;
  int seconds = 0, minutes = 0, hours = 0;
  int32_t timeOffset = 0;
  std::string toString() const;               // "hh:mm:ss:ff"
  Json toJson() const;
};

struct H264PicTiming {
  bool present = false;
  bool hasDelays = false;                     // CpbDpbDelaysPresentFlag
  uint32_t cpbRemovalDelay = 0;
  uint32_t dpbOutputDelay = 0;
  bool hasPicStruct = false;
  int picStruct = 0;                          // 0 frame, 1 top, 2 bottom, 3 top-bottom, 4 bottom-top, 5 TBT, 6 BTB, 7 frame doubling, 8 frame tripling
  int numClockTs = 0;
  H264ClockTimestamp clockTs[3];
  const char* picStructName() const;
  Json toJson() const;
};

struct H264BufferingPeriod {
  bool present = false;
  int spsId = 0;
  struct Delay { uint32_t initialCpbRemovalDelay = 0; uint32_t initialCpbRemovalDelayOffset = 0; };
  std::vector<Delay> nal, vcl;
  Json toJson() const;
};

struct H264RecoveryPoint {
  bool present = false;
  int recoveryFrameCnt = 0;
  bool exactMatch = false;
  bool brokenLink = false;
  int changingSliceGroupIdc = 0;
  Json toJson() const;
};

// One SEI message (generic) - fields holds the parsed values (name/value tree) for all recognised types.
struct H264SeiMessage {
  int payloadType = -1;
  size_t payloadSize = 0;
  std::string name;
  Json fields;
};

// All SEI messages of one access unit (merged) with typed accessors for the important ones.
struct H264Sei {
  std::vector<H264SeiMessage> messages;
  H264BufferingPeriod bufferingPeriod;
  H264PicTiming picTiming;
  H264RecoveryPoint recoveryPoint;
  bool hasPanScanRect = false;
  bool hasDecRefPicMarkingRepetition = false;
  bool hasFramePackingArrangement = false;
  int framePackingArrangementType = -1;       // 3 side-by-side, 4 top-bottom, 5 temporal interleaving...
  bool hasDisplayOrientation = false;
  bool hasGreenMetadata = false;
  int alternativeTransferCharacteristics = -1;
  MasteringDisplayColourVolume mdcv;
  ContentLightLevel cll;
  std::vector<T35UserData> t35;               // user_data_registered_itu_t_t35 messages
  std::vector<std::string> unregisteredUuids; // hex UUIDs of user_data_unregistered messages
  EncoderInfo encoder;                        // from x264 (UUID dc45e9bd-e6d9-48b7-962c-d820d923eeef) or any text payload
  bool hasCcData() const;
  int ccPairCount() const;
  bool hasHdr() const { return mdcv.present || cll.present; }
  void clear() { *this = H264Sei(); }
  Json toJson() const;
};
const char* h264SeiPayloadTypeName(int type);

struct H264RefPicListModification {
  uint32_t modificationOfPicNumsIdc = 3;
  uint32_t value = 0;                         // abs_diff_pic_num_minus1 or long_term_pic_num
};
struct H264WeightEntry {
  bool lumaWeightFlag = false;
  int lumaWeight = 0, lumaOffset = 0;
  bool chromaWeightFlag = false;
  int chromaWeight[2] = {0, 0}, chromaOffset[2] = {0, 0};
};
struct H264PredWeightTable {
  bool present = false;
  int lumaLog2WeightDenom = 0;
  int chromaLog2WeightDenom = 0;
  std::vector<H264WeightEntry> l0, l1;
  Json toJson() const;
};
struct H264Mmco {
  uint32_t op = 0;                            // memory_management_control_operation
  uint32_t differenceOfPicNumsMinus1 = 0;
  uint32_t longTermPicNum = 0;
  uint32_t longTermFrameIdx = 0;
  uint32_t maxLongTermFrameIdxPlus1 = 0;
};
struct H264DecRefPicMarking {
  bool present = false;
  bool noOutputOfPriorPics = false;           // IDR
  bool longTermReference = false;             // IDR
  bool adaptiveRefPicMarkingMode = false;     // non-IDR
  std::vector<H264Mmco> mmco;
  bool hasMmco5() const;
  Json toJson() const;
};

struct H264SliceHeader {
  bool valid = false;
  int nalType = 0;
  int nalRefIdc = 0;
  bool idr = false;
  uint32_t firstMbInSlice = 0;
  int sliceType = 0;                          // 0..9 (5..9 = all slices of the picture have the same type)
  int ppsId = 0;
  int spsId = 0;
  int colourPlaneId = 0;
  uint32_t frameNum = 0;
  bool fieldPic = false;
  bool bottomField = false;
  uint32_t idrPicId = 0;
  uint32_t picOrderCntLsb = 0;
  int32_t deltaPicOrderCntBottom = 0;
  int32_t deltaPicOrderCnt[2] = {0, 0};
  uint32_t redundantPicCnt = 0;
  bool directSpatialMvPred = false;
  bool numRefIdxActiveOverride = false;
  int numRefIdxL0Active = 0;
  int numRefIdxL1Active = 0;
  bool refPicListModificationL0 = false, refPicListModificationL1 = false;
  std::vector<H264RefPicListModification> rplmL0, rplmL1;
  H264PredWeightTable predWeightTable;
  H264DecRefPicMarking decRefPicMarking;
  int cabacInitIdc = 0;
  int sliceQpDelta = 0;
  bool spForSwitch = false;
  int sliceQsDelta = 0;
  int disableDeblockingFilterIdc = 0;
  int sliceAlphaC0OffsetDiv2 = 0;
  int sliceBetaOffsetDiv2 = 0;
  uint32_t sliceGroupChangeCycle = 0;
  // derived
  int sliceQp = 0;                            // 26 + pic_init_qp_minus26 + slice_qp_delta
  int sliceQs = 0;
  size_t headerBits = 0;                      // bits consumed by the slice header
  bool mbaffFrame = false;

  int sliceTypeMod5() const { return sliceType % 5; }
  const char* sliceTypeName() const;          // "P", "B", "I", "SP", "SI"
  mats::PictureType pictureType() const;
  bool isIntra() const { int t = sliceTypeMod5(); return t == 2 || t == 4; }
  Json toJson() const;
};

// One decoded-order access unit (a frame, a field pair, or an unpaired field).
struct H264Picture {
  PictureInfo info;
  std::vector<H264SliceHeader> slices;        // all slices (both fields for a pair)
  H264Sei sei;                                // SEI messages of the AU (prefix)
  int spsId = -1;
  int ppsId = -1;
  bool idr = false;
  uint32_t idrPicId = 0;
  uint32_t frameNum = 0;
  int32_t topFieldOrderCnt = 0;
  int32_t bottomFieldOrderCnt = 0;
  int32_t picOrderCnt = 0;                    // min(top, bottom) for frames / the field's POC
  bool hasAud = false;
  int audPrimaryPicType = -1;
  bool mbaff = false;
  int nalRefIdc = 0;
  bool mixedSliceTypes = false;
  std::vector<int> nalTypes;                  // NAL types of the AU in order
};

class H264Parser {
 public:
  H264Parser();
  ~H264Parser();
  H264Parser(const H264Parser&) = delete;
  H264Parser& operator=(const H264Parser&) = delete;
  // Feeds one NAL unit (decode order). nal.streamOffset / rawSize / startCodeLen are used for offsets and sizes.
  void feedNal(const NalUnit& nal);
  // End of stream: emits the pending access unit.
  void flush();
  // FIFO of completed access units (decode order). Returns false when none is pending.
  bool popPicture(H264Picture* out);
  void reset();

  const H264Sps* sps(int id) const;
  const H264Pps* pps(int id) const;
  const H264Sps* activeSps() const;           // SPS referenced by the last slice
  const H264Pps* activePps() const;
  const std::map<int, H264Sps>& allSps() const { return sps_; }
  const std::map<int, H264Pps>& allPps() const { return pps_; }
  const H264Sei& lastSei() const { return lastSei_; }

  Json headersJson() const;                   // {"sps":[...], "pps":[...], "sei":{...}, "last_slice_header":{...}}
  void encoderParameters(NameValueList* out) const;
  double frameRate() const;                   // from the active SPS VUI (0 if absent)
  int width() const;
  int height() const;
  const EncoderInfo& encoderInfo() const { return encoderInfo_; }
  int64_t parseErrorCount() const { return parseErrors_; }
  int64_t pictureCount() const { return pictureCount_; }
  int64_t nalCount() const { return nalCount_; }

  // One shot parsers on RBSP data (emulation prevention already removed). Return false on malformed input
  // (the output still holds everything parsed before the problem; out->valid tells whether the mandatory part was parsed).
  static bool parseSps(const uint8_t* rbsp, size_t size, H264Sps* out);
  // PPS parsing needs the SPS chroma_format_idc for the scaling list count (nullptr => assume 4:2:0).
  static bool parsePps(const uint8_t* rbsp, size_t size, const H264Sps* sps, H264Pps* out);
  // Appends SEI messages to *out. activeSps is used for pic_timing / buffering_period field lengths (may be null).
  static bool parseSei(const uint8_t* rbsp, size_t size, const H264Sps* activeSps, H264Sei* out);
  static bool parseSliceHeader(const NalUnit& nal, const std::function<const H264Sps*(int)>& spsLookup,
                               const std::function<const H264Pps*(int)>& ppsLookup, H264SliceHeader* out);
  static bool parseSliceHeader(const NalUnit& nal, const H264Sps& sps, const H264Pps& pps, H264SliceHeader* out);
  static std::string profileName(int profileIdc, const bool constraintSet[6]);

 private:
  struct Pending;                             // access unit under construction
  void startNewPicture(const NalUnit& nal, const H264SliceHeader& sh);
  bool isFirstVclOfNewPicture(const H264SliceHeader& sh) const;
  void finishPicture();
  void derivePoc(const H264SliceHeader& sh, const H264Sps& sps, int32_t* top, int32_t* bottom);
  void addPendingNonVcl(const NalUnit& nal);
  void error(const std::string& msg);

  std::map<int, H264Sps> sps_;
  std::map<int, H264Pps> pps_;
  int activeSpsId_ = -1;
  int activePpsId_ = -1;
  std::unique_ptr<Pending> pending_;          // current picture (has VCL)
  std::unique_ptr<Pending> prefix_;           // non-VCL NALs collected before the next picture
  std::vector<H264Picture> ready_;
  size_t readyPos_ = 0;
  H264Picture* lastField_ = nullptr;          // candidate first field for pairing (points into ready_)
  bool lastFieldPending_ = false;
  H264Sei lastSei_;
  H264SliceHeader lastSlice_;
  bool haveLastSlice_ = false;
  EncoderInfo encoderInfo_;
  int64_t parseErrors_ = 0;
  int64_t pictureCount_ = 0;
  int64_t nalCount_ = 0;
  std::string lastError_;
  // POC state (8.2.1)
  int32_t prevPicOrderCntMsb_ = 0;
  uint32_t prevPicOrderCntLsb_ = 0;
  int32_t prevFrameNumOffset_ = 0;
  uint32_t prevFrameNum_ = 0;
  bool prevRefHadMmco5_ = false;
  int32_t prevRefTempPicOrderCnt_ = 0;        // for mmco5 handling
  bool prevRefWasBottomField_ = false;
  bool pocStateValid_ = false;
};

}  // namespace codec
}  // namespace mats
