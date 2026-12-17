#pragma once
// H.265 / HEVC bitstream syntax parser: VPS, SPS, PPS, SEI, slice segment headers, access unit
// assembly, POC derivation, IRAP / leading picture classification. Pure syntax parsing (no decoding).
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

struct HevcProfileTierLevel {
  int generalProfileSpace = 0;
  bool generalTier = false;                       // 0 Main, 1 High
  int generalProfileIdc = 0;
  uint32_t generalProfileCompatibilityFlags = 0;  // bit j (MSB first) = general_profile_compatibility_flag[j]
  bool progressiveSource = false;
  bool interlacedSource = false;
  bool nonPackedConstraint = false;
  bool frameOnlyConstraint = false;
  // range extension / SCC constraint flags (general_max_12bit_constraint_flag ... general_lower_bit_rate_constraint_flag)
  bool max12bit = false, max10bit = false, max8bit = false, max422chroma = false, max420chroma = false,
       maxMonochrome = false, intraConstraint = false, onePictureOnly = false, lowerBitRate = false, max14bit = false;
  bool inbld = false;
  int generalLevelIdc = 0;
  struct SubLayer {
    bool profilePresent = false;
    bool levelPresent = false;
    int profileIdc = 0;
    bool tier = false;
    int levelIdc = 0;
  };
  std::vector<SubLayer> subLayers;
  std::string profileName() const;     // "Main", "Main 10", "Main Still Picture", "Main 4:2:2 10", "Main 4:4:4", "SCC Main"...
  std::string levelName() const;       // "5.1"
  std::string tierName() const { return generalTier ? "High" : "Main"; }
  Json toJson() const;
};

struct HevcSubLayerOrderingInfo {
  int maxDecPicBufferingMinus1 = 0;
  int maxNumReorderPics = 0;
  int maxLatencyIncreasePlus1 = 0;
};

struct HevcHrd {
  bool present = false;
  bool nalHrdPresent = false;
  bool vclHrdPresent = false;
  bool subPicHrdParamsPresent = false;
  int tickDivisorMinus2 = 0;
  int duCpbRemovalDelayIncrementLengthMinus1 = 0;
  bool subPicCpbParamsInPicTimingSei = false;
  int dpbOutputDelayDuLengthMinus1 = 0;
  int bitRateScale = 0, cpbSizeScale = 0, cpbSizeDuScale = 0;
  int initialCpbRemovalDelayLengthMinus1 = 23;
  int auCpbRemovalDelayLengthMinus1 = 23;
  int dpbOutputDelayLengthMinus1 = 23;
  struct SubLayer {
    bool fixedPicRateGeneral = false;
    bool fixedPicRateWithinCvs = false;
    int elementalDurationInTcMinus1 = 0;
    bool lowDelayHrd = false;
    int cpbCnt = 1;
    HrdParameters nal, vcl;   // cpb lists (bitRate/cpbSize scales copied)
  };
  std::vector<SubLayer> subLayers;
  // first sub layer / first CPB convenience
  uint64_t bitRateBps() const;
  uint64_t cpbSizeBits() const;
  bool isCbr() const;
  Json toJson() const;
};

struct HevcVps {
  bool valid = false;
  int vpsId = 0;
  bool baseLayerInternal = true;
  bool baseLayerAvailable = true;
  int maxLayers = 1;
  int maxSubLayers = 1;
  bool temporalIdNesting = false;
  HevcProfileTierLevel ptl;
  bool subLayerOrderingInfoPresent = false;
  std::vector<HevcSubLayerOrderingInfo> ordering;
  int maxLayerId = 0;
  int numLayerSets = 1;
  bool timingInfoPresent = false;
  uint32_t numUnitsInTick = 0, timeScale = 0;
  bool pocProportionalToTiming = false;
  int numTicksPocDiffOneMinus1 = 0;
  int numHrdParameters = 0;
  std::vector<HevcHrd> hrd;
  bool extensionPresent = false;
  double frameRate() const;
  Json toJson() const;
};

struct HevcScalingListData {
  bool present = false;        // scaling_list_data() parsed (as opposed to default)
  bool predModeFlag[4][6] = {};
  uint32_t predMatrixIdDelta[4][6] = {};
  int dcCoef[4][6] = {};       // sizeId 2,3
  std::vector<uint8_t> lists[4][6];  // coefficients (coefNum entries) when explicitly coded
  Json toJson() const;
};

struct HevcShortTermRps {
  bool interRefPicSetPrediction = false;
  int deltaIdxMinus1 = 0;
  bool deltaRpsSign = false;
  int absDeltaRpsMinus1 = 0;
  std::vector<int32_t> deltaPocS0, deltaPocS1;         // derived DeltaPocS0 / DeltaPocS1
  std::vector<bool> usedByCurrPicS0, usedByCurrPicS1;  // derived
  int numNegativePics() const { return int(deltaPocS0.size()); }
  int numPositivePics() const { return int(deltaPocS1.size()); }
  int numDeltaPocs() const { return numNegativePics() + numPositivePics(); }
  int numUsedByCurr() const;
  Json toJson() const;
};

struct HevcVui {
  bool aspectRatioInfoPresent = false;
  int aspectRatioIdc = 0;
  int sarWidth = 0, sarHeight = 0;
  bool overscanInfoPresent = false, overscanAppropriate = false;
  bool videoSignalTypePresent = false;
  int videoFormat = 5;
  bool videoFullRange = false;
  ColourDescription colour;
  bool chromaLocInfoPresent = false;
  int chromaSampleLocTypeTopField = 0, chromaSampleLocTypeBottomField = 0;
  bool neutralChromaIndication = false;
  bool fieldSeq = false;
  bool frameFieldInfoPresent = false;
  bool defaultDisplayWindow = false;
  int defDispWinLeft = 0, defDispWinRight = 0, defDispWinTop = 0, defDispWinBottom = 0;
  bool timingInfoPresent = false;
  uint32_t numUnitsInTick = 0, timeScale = 0;
  bool pocProportionalToTiming = false;
  int numTicksPocDiffOneMinus1 = 0;
  bool hrdParametersPresent = false;
  HevcHrd hrd;
  bool bitstreamRestriction = false;
  bool tilesFixedStructure = false;
  bool motionVectorsOverPicBoundaries = true;
  bool restrictedRefPicLists = false;
  int minSpatialSegmentationIdc = 0;
  int maxBytesPerPicDenom = 2, maxBitsPerMinCuDenom = 1;
  int log2MaxMvLengthHorizontal = 15, log2MaxMvLengthVertical = 15;
  Rational sar() const;
  double frameRate() const;      // time_scale / num_units_in_tick
  Json toJson() const;
};

struct HevcSps {
  bool valid = false;
  int vpsId = 0;
  int maxSubLayers = 1;
  bool temporalIdNesting = false;
  HevcProfileTierLevel ptl;
  int spsId = 0;
  int chromaFormatIdc = 1;
  bool separateColourPlane = false;
  int picWidthInLumaSamples = 0;
  int picHeightInLumaSamples = 0;
  bool conformanceWindow = false;
  int confWinLeft = 0, confWinRight = 0, confWinTop = 0, confWinBottom = 0;  // in chroma units (SubWidthC/SubHeightC)
  int bitDepthLuma = 8, bitDepthChroma = 8;
  int log2MaxPicOrderCntLsb = 4;
  bool subLayerOrderingInfoPresent = false;
  std::vector<HevcSubLayerOrderingInfo> ordering;     // index = sub layer (size maxSubLayers)
  int log2MinLumaCodingBlockSize = 3;                 // log2_min_luma_coding_block_size_minus3 + 3
  int log2DiffMaxMinLumaCodingBlockSize = 0;
  int log2MinLumaTransformBlockSize = 2;
  int log2DiffMaxMinLumaTransformBlockSize = 0;
  int maxTransformHierarchyDepthInter = 0;
  int maxTransformHierarchyDepthIntra = 0;
  bool scalingListEnabled = false;
  bool scalingListDataPresent = false;
  HevcScalingListData scalingList;
  bool ampEnabled = false;
  bool sampleAdaptiveOffsetEnabled = false;
  bool pcmEnabled = false;
  int pcmBitDepthLuma = 8, pcmBitDepthChroma = 8;
  int log2MinPcmLumaCodingBlockSize = 3, log2DiffMaxMinPcmLumaCodingBlockSize = 0;
  bool pcmLoopFilterDisabled = false;
  std::vector<HevcShortTermRps> shortTermRps;
  bool longTermRefPicsPresent = false;
  std::vector<uint32_t> ltRefPicPocLsbSps;
  std::vector<bool> usedByCurrPicLtSps;
  bool temporalMvpEnabled = false;
  bool strongIntraSmoothingEnabled = false;
  bool vuiPresent = false;
  HevcVui vui;
  bool extensionPresent = false;
  bool rangeExtension = false, multilayerExtension = false, extension3d = false, sccExtension = false;
  int extension4bits = 0;
  // range extension flags
  bool transformSkipRotationEnabled = false, transformSkipContextEnabled = false, implicitRdpcmEnabled = false,
       explicitRdpcmEnabled = false, extendedPrecisionProcessing = false, intraSmoothingDisabled = false,
       highPrecisionOffsetsEnabled = false, persistentRiceAdaptationEnabled = false, cabacBypassAlignmentEnabled = false;
  // multilayer
  bool interViewMvVertConstraint = false;
  // scc
  bool sccCurrPicRefEnabled = false, paletteModeEnabled = false;
  int paletteMaxSize = 0, deltaPaletteMaxPredictorSize = 0;
  int motionVectorResolutionControlIdc = 0;
  bool intraBoundaryFilteringDisabled = false;

  int chromaArrayType() const { return separateColourPlane ? 0 : chromaFormatIdc; }
  int subWidthC() const { return (chromaFormatIdc == 1 || chromaFormatIdc == 2) ? 2 : 1; }
  int subHeightC() const { return chromaFormatIdc == 1 ? 2 : 1; }
  int width() const;                                  // cropped by the conformance window
  int height() const;
  int ctbLog2Size() const { return log2MinLumaCodingBlockSize + log2DiffMaxMinLumaCodingBlockSize; }
  int ctbSize() const { return 1 << ctbLog2Size(); }
  int minCbSize() const { return 1 << log2MinLumaCodingBlockSize; }
  int minTbSize() const { return 1 << log2MinLumaTransformBlockSize; }
  int maxTbSize() const { return 1 << (log2MinLumaTransformBlockSize + log2DiffMaxMinLumaTransformBlockSize); }
  int picWidthInCtbs() const { return (picWidthInLumaSamples + ctbSize() - 1) / ctbSize(); }
  int picHeightInCtbs() const { return (picHeightInLumaSamples + ctbSize() - 1) / ctbSize(); }
  int picSizeInCtbs() const { return picWidthInCtbs() * picHeightInCtbs(); }
  int maxPicOrderCntLsb() const { return 1 << log2MaxPicOrderCntLsb; }
  double frameRate() const { return vuiPresent ? vui.frameRate() : 0.0; }
  std::string profileName() const { return ptl.profileName(); }
  std::string levelName() const { return ptl.levelName(); }
  Json toJson() const;
};

struct HevcPps {
  bool valid = false;
  int ppsId = 0;
  int spsId = 0;
  bool dependentSliceSegmentsEnabled = false;
  bool outputFlagPresent = false;
  int numExtraSliceHeaderBits = 0;
  bool signDataHidingEnabled = false;
  bool cabacInitPresent = false;
  int numRefIdxL0DefaultActive = 1, numRefIdxL1DefaultActive = 1;
  int initQp = 26;                                    // init_qp_minus26 + 26
  bool constrainedIntraPred = false;
  bool transformSkipEnabled = false;
  bool cuQpDeltaEnabled = false;
  int diffCuQpDeltaDepth = 0;
  int cbQpOffset = 0, crQpOffset = 0;
  bool sliceChromaQpOffsetsPresent = false;
  bool weightedPred = false, weightedBipred = false;
  bool transquantBypassEnabled = false;
  bool tilesEnabled = false;
  bool entropyCodingSyncEnabled = false;              // WPP
  int numTileColumns = 1, numTileRows = 1;
  bool uniformSpacing = true;
  std::vector<int> columnWidthMinus1, rowHeightMinus1;  // explicit (numTileColumns-1 / numTileRows-1 entries)
  bool loopFilterAcrossTilesEnabled = true;
  bool loopFilterAcrossSlicesEnabled = false;
  bool deblockingFilterControlPresent = false;
  bool deblockingFilterOverrideEnabled = false;
  bool ppsDeblockingFilterDisabled = false;
  int betaOffsetDiv2 = 0, tcOffsetDiv2 = 0;
  bool scalingListDataPresent = false;
  HevcScalingListData scalingList;
  bool listsModificationPresent = false;
  int log2ParallelMergeLevel = 2;
  bool sliceSegmentHeaderExtensionPresent = false;
  bool extensionPresent = false;
  bool rangeExtension = false, multilayerExtension = false, extension3d = false, sccExtension = false;
  int extension4bits = 0;
  // range extension
  int log2MaxTransformSkipBlockSize = 2;
  bool crossComponentPredictionEnabled = false;
  bool chromaQpOffsetListEnabled = false;
  int diffCuChromaQpOffsetDepth = 0;
  std::vector<int> cbQpOffsetList, crQpOffsetList;
  int log2SaoOffsetScaleLuma = 0, log2SaoOffsetScaleChroma = 0;
  // scc
  bool ppsCurrPicRefEnabled = false;

  // Tile grid derived with the SPS (column widths / row heights in CTBs).
  void tileGrid(const HevcSps& sps, std::vector<int>* colWidths, std::vector<int>* rowHeights) const;
  int tileCount() const { return tilesEnabled ? numTileColumns * numTileRows : 1; }
  Json toJson() const;
};

struct HevcClockTimestamp {
  bool present = false;
  bool unitsFieldBased = false;
  int countingType = 0;
  bool fullTimestamp = false, discontinuity = false, cntDropped = false;
  int nFrames = 0;
  bool secondsPresent = false, minutesPresent = false, hoursPresent = false;
  int seconds = 0, minutes = 0, hours = 0;
  int timeOffsetLength = 0;
  int32_t timeOffset = 0;
  std::string toString() const;
  Json toJson() const;
};

struct HevcPicTiming {
  bool present = false;
  bool hasFrameFieldInfo = false;
  int picStruct = 0;                 // Table D.2 (0 frame, 1 top, 2 bottom, 3 TB, 4 BT, 5 TBT, 6 BTB, 7 doubling, 8 tripling, 9..12 paired fields)
  int sourceScanType = 0;            // 0 interlaced, 1 progressive, 2 unknown, 3 reserved
  bool duplicateFlag = false;
  bool hasDelays = false;
  uint32_t auCpbRemovalDelayMinus1 = 0;
  uint32_t picDpbOutputDelay = 0;
  uint32_t picDpbOutputDuDelay = 0;
  const char* picStructName() const;
  const char* sourceScanTypeName() const;
  Json toJson() const;
};

struct HevcBufferingPeriod {
  bool present = false;
  int spsId = 0;
  bool irapCpbParamsPresent = false;
  uint32_t cpbDelayOffset = 0, dpbDelayOffset = 0;
  bool concatenation = false;
  uint32_t auCpbRemovalDelayDeltaMinus1 = 0;
  struct Delay { uint32_t initialCpbRemovalDelay = 0, initialCpbRemovalDelayOffset = 0; };
  std::vector<Delay> nal, vcl;
  Json toJson() const;
};

struct HevcRecoveryPoint {
  bool present = false;
  int recoveryPocCnt = 0;
  bool exactMatch = false, brokenLink = false;
  Json toJson() const;
};

struct HevcDecodedPictureHash {
  bool present = false;
  int hashType = -1;                 // 0 MD5, 1 CRC, 2 checksum
  const char* hashTypeName() const;
  std::vector<std::string> values;   // per colour component (hex)
  Json toJson() const;
};

struct HevcSeiMessage {
  int payloadType = -1;
  size_t payloadSize = 0;
  bool suffix = false;
  std::string name;
  Json fields;
};

struct HevcSei {
  std::vector<HevcSeiMessage> messages;
  HevcBufferingPeriod bufferingPeriod;
  HevcPicTiming picTiming;
  HevcRecoveryPoint recoveryPoint;
  HevcDecodedPictureHash pictureHash;
  bool hasActiveParameterSets = false;
  int activeVpsId = -1;
  std::vector<int> activeSpsIds;
  bool hasPanScanRect = false;
  bool hasFramePackingArrangement = false;
  int framePackingArrangementType = -1;
  bool hasDisplayOrientation = false;
  bool hasTimeCode = false;
  std::vector<HevcClockTimestamp> timeCodes;
  int alternativeTransferCharacteristics = -1;
  MasteringDisplayColourVolume mdcv;
  ContentLightLevel cll;
  std::vector<T35UserData> t35;
  std::vector<std::string> unregisteredUuids;
  EncoderInfo encoder;               // x265 (UUID 2ca2de09-b517-47db-bb55-a4fe7fc2fc4e) or any text payload
  bool hasCcData() const;
  int ccPairCount() const;
  bool hasHdr10Plus() const;
  bool hasHdr() const { return mdcv.present || cll.present || hasHdr10Plus(); }
  void clear() { *this = HevcSei(); }
  Json toJson() const;
};
const char* hevcSeiPayloadTypeName(int type, bool suffix);

struct HevcWeightEntry {
  bool lumaWeightFlag = false;
  int deltaLumaWeight = 0, lumaOffset = 0;
  bool chromaWeightFlag = false;
  int deltaChromaWeight[2] = {0, 0}, deltaChromaOffset[2] = {0, 0};
};
struct HevcPredWeightTable {
  bool present = false;
  int lumaLog2WeightDenom = 0;
  int deltaChromaLog2WeightDenom = 0;
  std::vector<HevcWeightEntry> l0, l1;
  Json toJson() const;
};

struct HevcSliceHeader {
  bool valid = false;
  int nalType = 0;
  int temporalId = 0;
  bool firstSliceSegmentInPic = false;
  bool noOutputOfPriorPics = false;
  int ppsId = 0;
  int spsId = 0;
  bool dependentSliceSegment = false;
  uint32_t sliceSegmentAddress = 0;
  uint32_t sliceReservedFlags = 0;      // slice_reserved_flag bits (MSB first)
  int sliceType = 2;                    // 0 B, 1 P, 2 I
  bool picOutputFlag = true;
  int colourPlaneId = 0;
  uint32_t slicePicOrderCntLsb = 0;
  bool shortTermRefPicSetSpsFlag = false;
  int shortTermRefPicSetIdx = 0;
  HevcShortTermRps shortTermRps;        // the active RPS (from SPS by idx or inline)
  size_t shortTermRefPicSetBits = 0;    // st_ref_pic_set() bits in the slice header
  int numLongTermSps = 0, numLongTermPics = 0;
  struct LongTerm { int ltIdxSps = -1; uint32_t pocLsbLt = 0; bool usedByCurrPicLt = false; bool deltaPocMsbPresent = false; uint32_t deltaPocMsbCycleLt = 0; };
  std::vector<LongTerm> longTerm;
  bool sliceTemporalMvpEnabled = false;
  bool sliceSaoLuma = false, sliceSaoChroma = false;
  bool numRefIdxActiveOverride = false;
  int numRefIdxL0Active = 0, numRefIdxL1Active = 0;
  int numPicTotalCurr = 0;
  bool refPicListModificationL0 = false, refPicListModificationL1 = false;
  std::vector<uint32_t> listEntryL0, listEntryL1;
  bool mvdL1Zero = false;
  bool cabacInit = false;
  bool collocatedFromL0 = true;
  int collocatedRefIdx = 0;
  HevcPredWeightTable predWeightTable;
  int fiveMinusMaxNumMergeCand = 0;
  bool useIntegerMv = false;
  int sliceQpDelta = 0;
  int sliceCbQpOffset = 0, sliceCrQpOffset = 0;
  bool cuChromaQpOffsetEnabled = false;
  bool deblockingFilterOverride = false;
  bool sliceDeblockingFilterDisabled = false;
  int sliceBetaOffsetDiv2 = 0, sliceTcOffsetDiv2 = 0;
  bool sliceLoopFilterAcrossSlicesEnabled = false;
  uint32_t numEntryPointOffsets = 0;
  int offsetLenMinus1 = 0;
  std::vector<uint32_t> entryPointOffsetMinus1;   // capped to 4096 entries
  uint32_t sliceSegmentHeaderExtensionLength = 0;
  // derived
  int sliceQpY = 26;                    // 26 + init_qp_minus26 + slice_qp_delta
  int maxNumMergeCand() const { return 5 - fiveMinusMaxNumMergeCand; }
  size_t headerBits = 0;
  const char* sliceTypeName() const;    // "B", "P", "I"
  mats::PictureType pictureType() const;
  bool isIntra() const { return sliceType == 2; }
  Json toJson() const;
};

struct HevcPicture {
  PictureInfo info;
  std::vector<HevcSliceHeader> slices;  // independent and dependent slice segments
  HevcSei sei;                          // prefix + suffix SEI of the AU
  int vpsId = -1, spsId = -1, ppsId = -1;
  int nalType = -1;                     // first VCL NAL type
  bool irap = false;
  bool noRaslOutputFlag = false;
  int32_t poc = 0;
  int32_t pocMsb = 0;
  bool hasAud = false;
  int audPicType = -1;
  bool hasEosBefore = false;
  std::vector<int> nalTypes;
  int independentSliceCount = 0;
  int dependentSliceCount = 0;
};

class HevcParser {
 public:
  HevcParser();
  ~HevcParser();
  HevcParser(const HevcParser&) = delete;
  HevcParser& operator=(const HevcParser&) = delete;

  void feedNal(const NalUnit& nal);
  void flush();
  bool popPicture(HevcPicture* out);
  void reset();

  const HevcVps* vps(int id) const;
  const HevcSps* sps(int id) const;
  const HevcPps* pps(int id) const;
  const HevcSps* activeSps() const;
  const HevcPps* activePps() const;
  const HevcVps* activeVps() const;
  const std::map<int, HevcVps>& allVps() const { return vps_; }
  const std::map<int, HevcSps>& allSps() const { return sps_; }
  const std::map<int, HevcPps>& allPps() const { return pps_; }
  const HevcSei& lastSei() const { return lastSei_; }

  Json headersJson() const;              // {"vps":[...], "sps":[...], "pps":[...], "sei":{...}, "last_slice_header":{...}}
  void encoderParameters(NameValueList* out) const;
  double frameRate() const;              // SPS VUI timing, else VPS timing (0 if absent)
  int width() const;
  int height() const;
  const EncoderInfo& encoderInfo() const { return encoderInfo_; }
  int64_t parseErrorCount() const { return parseErrors_; }
  int64_t pictureCount() const { return pictureCount_; }
  int64_t nalCount() const { return nalCount_; }

  // One shot parsers (RBSP without emulation prevention bytes).
  static bool parseVps(const uint8_t* rbsp, size_t size, HevcVps* out);
  static bool parseSps(const uint8_t* rbsp, size_t size, HevcSps* out);
  static bool parsePps(const uint8_t* rbsp, size_t size, HevcPps* out);
  // Appends SEI messages. activeSps may be null (HRD dependent fields are then skipped).
  static bool parseSei(const uint8_t* rbsp, size_t size, bool suffix, const HevcSps* activeSps, HevcSei* out);
  static bool parseSliceHeader(const NalUnit& nal, const std::function<const HevcSps*(int)>& spsLookup,
                               const std::function<const HevcPps*(int)>& ppsLookup, HevcSliceHeader* out);
  static bool parseSliceHeader(const NalUnit& nal, const HevcSps& sps, const HevcPps& pps, HevcSliceHeader* out);

 private:
  struct Pending;
  void startNewPicture(const NalUnit& nal, const HevcSliceHeader& sh);
  void finishPicture();
  void addPendingNonVcl(const NalUnit& nal);
  void mergeSei(HevcSei& dst, const HevcSei& src);
  void error(const std::string& msg);

  std::map<int, HevcVps> vps_;
  std::map<int, HevcSps> sps_;
  std::map<int, HevcPps> pps_;
  int activeSpsId_ = -1, activePpsId_ = -1;
  std::unique_ptr<Pending> pending_;
  std::unique_ptr<Pending> prefix_;
  std::vector<HevcPicture> ready_;
  size_t readyPos_ = 0;
  bool firstPictureInStream_ = true;
  bool eosSeen_ = false;
  HevcSei lastSei_;
  HevcSliceHeader lastSlice_;
  bool haveLastSlice_ = false;
  EncoderInfo encoderInfo_;
  int64_t parseErrors_ = 0;
  int64_t pictureCount_ = 0;
  int64_t nalCount_ = 0;
  std::string lastError_;
  // POC state: prevTid0Pic
  int32_t prevTid0PocLsb_ = 0;
  int32_t prevTid0PocMsb_ = 0;
  bool havePrevTid0_ = false;
  // field pairing (field_seq_flag streams)
  bool lastFieldPending_ = false;
};

}  // namespace codec
}  // namespace mats
