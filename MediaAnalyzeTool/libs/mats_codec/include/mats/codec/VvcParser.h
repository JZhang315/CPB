#pragma once
// VVC / H.266 (ITU-T H.266 | ISO/IEC 23090-3, v1..v3) bitstream syntax parser: OPI, DCI, VPS, SPS, PPS, APS,
// AUD, picture header, slice header, SEI, POC derivation, picture unit / access unit assembly.
// Pure syntax parsing (no decoding, no slice data).
//
// Reliability notes (see also the per-field comments):
//   reliable:     NAL types, PTL incl. general_constraints_info (v1 + v2 bits), dpb_parameters, picture size /
//                 conformance window (incl. PPS inference from the SPS), bit depth, chroma format, CTU size,
//                 all SPS/PPS tool flags, ref_pic_list_struct (SPS, PH, SH), general/ols timing HRD, VUI,
//                 subpicture layout, tile grid, rectangular slice layout (6.5.1), PH / SH fields incl. RPL,
//                 pred_weight_table, SliceQpY, entry point count (derived exactly as in 7.4.8 for whole-tile,
//                 in-tile and raster-scan slices), POC (8.3.1), IRAP/GDR/RASL/RADL classification, AU/PU
//                 boundaries (7.4.2.4.3 / 7.4.2.4.4).
//   best effort:  VPS output layer set derivations for multi-layer VPS (NumMultiLayerOlss), picture timing SEI
//                 (parsed up to pt_dpb_output_delay; needs a preceding buffering period SEI).
//   multi-layer:  only the base layer (lowest nuh_layer_id with VCL data) is assembled into pictures; NAL units of
//                 other layers are attached to the current access unit (counted in size / nalTypes) unparsed.
//   not parsed:   ALF filter coefficients and scaling list coefficients in APS (only the header flags + the payload
//                 size are reported; LMCS APS is fully parsed), slice data, SEI payloads other than the ones listed
//                 in VvcSei (reported with type/size/hex), extension data flags.
#include <cstdint>
#include <deque>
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

// ------------------------------------------------------------------ names / helpers
std::string vvcProfileName(int generalProfileIdc);    // 1 "Main 10", 2 "Main 12", 17 "Multilayer Main 10", 33 "Main 10 4:4:4", 65 "Main 10 Still Picture", ...
std::string vvcLevelString(int generalLevelIdc);      // 16*major + 3*minor: 16 -> "1.0", 51 -> "3.1", 83 -> "5.1", 105 -> "6.3", 255 -> "15.5"
const char* vvcTierName(bool tierFlag);               // "Main" / "High"
const char* vvcSliceTypeName(int sliceType);          // 0 "B", 1 "P", 2 "I"
const char* vvcSeiPayloadTypeName(int payloadType, bool prefix);
const char* vvcApsTypeName(int apsParamsType);         // 0 "ALF", 1 "LMCS", 2 "SCALING"
const char* vvcAudPicTypeName(int audPicType);         // 0 "I", 1 "P, I", 2 "B, P, I"

inline int vvcCeilLog2(uint32_t v) {
  int n = 0;
  while (n < 32 && (uint64_t(1) << n) < uint64_t(v)) ++n;
  return n;
}

// ------------------------------------------------------------------ profile_tier_level (7.3.3)
struct VvcGeneralConstraintsInfo {
  bool present = false;                 // gci_present_flag
  bool intraOnlyConstraint = false;
  bool allLayersIndependentConstraint = false;
  bool oneAuOnlyConstraint = false;
  int sixteenMinusMaxBitDepthIdc = 0;
  int threeMinusMaxChromaFormatIdc = 0;
  bool noMixedNaluTypesInPic = false;
  bool noTrail = false, noStsa = false, noRasl = false, noRadl = false, noIdr = false, noCra = false, noGdr = false;
  bool noAps = false, noIdrRpl = false;
  bool oneTilePerPic = false, picHeaderInSliceHeader = false, oneSlicePerPic = false, noRectangularSlice = false;
  bool oneSlicePerSubpic = false, noSubpicInfo = false;
  int threeMinusMaxLog2CtuSizeIdc = 0;
  bool noPartitionConstraintsOverride = false, noMtt = false, noQtbttDualTreeIntra = false;
  bool noPalette = false, noIbc = false, noIsp = false, noMrl = false, noMip = false, noCclm = false;
  bool noRefPicResampling = false, noResChangeInClvs = false, noWeightedPrediction = false, noRefWraparound = false;
  bool noTemporalMvp = false, noSbtmvp = false, noAmvr = false, noBdof = false, noSmvd = false, noDmvr = false;
  bool noMmvd = false, noAffineMotion = false, noProf = false, noBcw = false, noCiip = false, noGpm = false;
  bool noLumaTransformSize64 = false, noTransformSkip = false, noBdpcm = false, noMts = false, noLfnst = false;
  bool noJointCbcr = false, noSbt = false, noAct = false, noExplicitScalingList = false, noDepQuant = false;
  bool noSignDataHiding = false, noCuQpDelta = false, noChromaQpOffset = false;
  bool noSao = false, noAlf = false, noCcalf = false, noLmcs = false, noLadf = false, noVirtualBoundaries = false;
  int numAdditionalBits = 0;            // gci_num_additional_bits (v2) / gci_num_reserved_bits (v1)
  // v2 (range extensions), present when gci_num_additional_bits > 5
  bool allRapPicturesConstraint = false;
  bool noExtendedPrecisionProcessing = false, noTsResidualCodingRice = false, noRrcRiceExtension = false;
  bool noPersistentRiceAdaptation = false, noReverseLastSigCoeff = false;
  Json toJson() const;
};

struct VvcProfileTierLevel {
  bool profileTierPresent = true;
  int generalProfileIdc = 0;
  bool generalTierFlag = false;
  int generalLevelIdc = 0;
  bool frameOnlyConstraint = false;     // ptl_frame_only_constraint_flag
  bool multilayerEnabled = false;       // ptl_multilayer_enabled_flag
  VvcGeneralConstraintsInfo gci;
  std::vector<bool> sublayerLevelPresent;   // index = sublayer i (size maxNumSubLayersMinus1)
  std::vector<int> sublayerLevelIdc;        // -1 when not present
  std::vector<uint32_t> subProfiles;        // general_sub_profile_idc[]
  std::string profileName() const { return vvcProfileName(generalProfileIdc); }
  std::string levelString() const { return vvcLevelString(generalLevelIdc); }
  const char* tierName() const { return vvcTierName(generalTierFlag); }
  Json toJson() const;
};

struct VvcDpbParameters {
  // indexed by sublayer (size = maxSubLayersMinus1 + 1); lower sublayers are filled from the highest when
  // sublayer info is not signalled (subLayerInfoFlag == 0).
  std::vector<int> maxDecPicBufferingMinus1;
  std::vector<int> maxNumReorderPics;
  std::vector<int> maxLatencyIncreasePlus1;
  Json toJson() const;
};

// general_timing_hrd_parameters() + ols_timing_hrd_parameters() (7.3.5)
struct VvcTimingHrd {
  bool present = false;
  uint32_t numUnitsInTick = 0;
  uint32_t timeScale = 0;
  bool nalHrdParamsPresent = false;
  bool vclHrdParamsPresent = false;
  bool samePicTimingInAllOls = false;
  bool duHrdParamsPresent = false;
  int tickDivisorMinus2 = 0;
  int bitRateScale = 0;
  int cpbSizeScale = 0;
  int cpbSizeDuScale = 0;
  int hrdCpbCntMinus1 = 0;
  // ols_timing_hrd_parameters, per sublayer i (firstSubLayer..maxSubLayers); vectors sized maxSubLayers+1
  std::vector<bool> fixedPicRateGeneral;
  std::vector<bool> fixedPicRateWithinCvs;
  std::vector<int> elementalDurationInTcMinus1;
  std::vector<bool> lowDelayHrd;
  HrdParameters nalHrd;                 // sublayer_hrd_parameters of the highest sublayer (NAL)
  HrdParameters vclHrd;                 // (VCL)
  double frameRate() const;             // time_scale / num_units_in_tick (/ (elemental_duration+1) of the highest sublayer when fixed)
  Json toJson() const;
};

// ref_pic_list_struct() (7.3.10)
struct VvcRefPicListEntry {
  bool interLayerRefPic = false;        // inter_layer_ref_pic_flag
  bool stRefPic = true;                 // st_ref_pic_flag
  int absDeltaPocSt = 0;                // abs_delta_poc_st (raw)
  bool strpEntrySign = false;           // strp_entry_sign_flag
  int deltaPocValSt = 0;                // derived DeltaPocValSt (signed, per entry; not cumulated)
  int rplsPocLsbLt = -1;                // rpls_poc_lsb_lt (-1 when ltrp_in_header_flag)
  int ilrpIdx = 0;
};
struct VvcRefPicListStruct {
  int numRefEntries = 0;
  bool ltrpInHeader = false;            // ltrp_in_header_flag (inferred 1 for the inline structure)
  std::vector<VvcRefPicListEntry> entries;
  int numLtrpEntries() const;
  Json toJson() const;
};

// vui_parameters() (H.274 / H.266 Annex D)
struct VvcVui {
  bool present = false;
  int payloadSizeMinus1 = 0;
  bool progressiveSource = false;
  bool interlacedSource = false;
  bool nonPackedConstraint = false;
  bool nonProjectedConstraint = false;
  bool aspectRatioInfoPresent = false;
  bool aspectRatioConstant = false;
  int aspectRatioIdc = 0;
  int sarWidth = 0;
  int sarHeight = 0;
  bool overscanInfoPresent = false;
  bool overscanAppropriate = false;
  bool colourDescriptionPresent = false;
  ColourDescription colour;
  bool chromaLocInfoPresent = false;
  int chromaSampleLocTypeFrame = 0;
  int chromaSampleLocTypeTopField = 0;
  int chromaSampleLocTypeBottomField = 0;
  bool truncated = false;               // vui_parameters() ran past sps_vui_payload_size
  Rational sar() const;                 // 0:0 when unknown
  Json toJson() const;
};

struct VvcSubpic {
  int ctuTopLeftX = 0;                  // in CTUs
  int ctuTopLeftY = 0;
  int widthInCtus = 1;
  int heightInCtus = 1;
  bool treatedAsPic = true;             // sps_subpic_treated_as_pic_flag
  bool loopFilterAcrossEnabled = false; // sps_loop_filter_across_subpic_enabled_flag
  int subpicId = 0;                     // sps_subpic_id (or index)
  Json toJson() const;
};

// ------------------------------------------------------------------ SPS (7.3.2.4)
struct VvcSps {
  bool valid = false;
  int layerId = 0;                      // nuh_layer_id of the SPS NAL unit (set by VvcParser)
  int spsId = 0;                        // sps_seq_parameter_set_id
  int vpsId = 0;                        // sps_video_parameter_set_id
  int maxSublayersMinus1 = 0;
  int chromaFormatIdc = 1;
  int log2CtuSizeMinus5 = 0;
  bool ptlDpbHrdParamsPresent = false;
  VvcProfileTierLevel ptl;
  bool gdrEnabled = false;
  bool refPicResamplingEnabled = false;
  bool resChangeInClvsAllowed = false;
  uint32_t picWidthMaxInLumaSamples = 0;
  uint32_t picHeightMaxInLumaSamples = 0;
  bool conformanceWindow = false;
  uint32_t confWinLeftOffset = 0, confWinRightOffset = 0, confWinTopOffset = 0, confWinBottomOffset = 0;
  bool subpicInfoPresent = false;
  int numSubpicsMinus1 = 0;
  bool independentSubpics = true;
  bool subpicSameSize = false;
  std::vector<VvcSubpic> subpics;       // size numSubpicsMinus1 + 1 (one full-picture subpicture when not present)
  int subpicIdLenMinus1 = 0;
  bool subpicIdMappingExplicitlySignalled = false;
  bool subpicIdMappingPresent = false;
  int bitDepthMinus8 = 0;
  bool entropyCodingSyncEnabled = false;
  bool entryPointOffsetsPresent = false;
  int log2MaxPicOrderCntLsbMinus4 = 0;
  bool pocMsbCycleFlag = false;
  int pocMsbCycleLenMinus1 = 0;
  int numExtraPhBytes = 0;
  std::vector<bool> extraPhBitPresent;  // size numExtraPhBytes*8
  int numExtraShBytes = 0;
  std::vector<bool> extraShBitPresent;
  bool sublayerDpbParamsFlag = false;
  VvcDpbParameters dpb;
  int log2MinLumaCodingBlockSizeMinus2 = 0;
  bool partitionConstraintsOverrideEnabled = false;
  int log2DiffMinQtMinCbIntraSliceLuma = 0;
  int maxMttHierarchyDepthIntraSliceLuma = 0;
  int log2DiffMaxBtMinQtIntraSliceLuma = 0;
  int log2DiffMaxTtMinQtIntraSliceLuma = 0;
  bool qtbttDualTreeIntra = false;
  int log2DiffMinQtMinCbIntraSliceChroma = 0;
  int maxMttHierarchyDepthIntraSliceChroma = 0;
  int log2DiffMaxBtMinQtIntraSliceChroma = 0;
  int log2DiffMaxTtMinQtIntraSliceChroma = 0;
  int log2DiffMinQtMinCbInterSlice = 0;
  int maxMttHierarchyDepthInterSlice = 0;
  int log2DiffMaxBtMinQtInterSlice = 0;
  int log2DiffMaxTtMinQtInterSlice = 0;
  bool maxLumaTransformSize64 = false;
  bool transformSkipEnabled = false;
  int log2TransformSkipMaxSizeMinus2 = 0;
  bool bdpcmEnabled = false;
  bool mtsEnabled = false;
  bool explicitMtsIntraEnabled = false;
  bool explicitMtsInterEnabled = false;
  bool lfnstEnabled = false;
  bool jointCbcrEnabled = false;
  bool sameQpTableForChroma = false;
  struct ChromaQpTable {
    int qpTableStartMinus26 = 0;
    int numPointsInQpTableMinus1 = 0;
    std::vector<int> deltaQpInValMinus1;
    std::vector<int> deltaQpDiffVal;
  };
  std::vector<ChromaQpTable> chromaQpTables;
  bool saoEnabled = false;
  bool alfEnabled = false;
  bool ccalfEnabled = false;
  bool lmcsEnabled = false;
  bool weightedPred = false;
  bool weightedBipred = false;
  bool longTermRefPics = false;
  bool interLayerPredictionEnabled = false;
  bool idrRplPresent = false;
  bool rpl1SameAsRpl0 = false;
  int numRefPicLists[2] = {0, 0};
  std::vector<VvcRefPicListStruct> refPicLists[2];
  bool refWraparoundEnabled = false;
  bool temporalMvpEnabled = false;
  bool sbtmvpEnabled = false;
  bool amvrEnabled = false;
  bool bdofEnabled = false;
  bool bdofControlPresentInPh = false;
  bool smvdEnabled = false;
  bool dmvrEnabled = false;
  bool dmvrControlPresentInPh = false;
  bool mmvdEnabled = false;
  bool mmvdFullpelOnlyEnabled = false;
  int sixMinusMaxNumMergeCand = 0;
  bool sbtEnabled = false;
  bool affineEnabled = false;
  int fiveMinusMaxNumSubblockMergeCand = 0;
  bool sixParamAffineEnabled = false;
  bool affineAmvrEnabled = false;
  bool affineProfEnabled = false;
  bool profControlPresentInPh = false;
  bool bcwEnabled = false;
  bool ciipEnabled = false;
  bool gpmEnabled = false;
  int maxNumMergeCandMinusMaxNumGpmCand = 0;
  int log2ParallelMergeLevelMinus2 = 0;
  bool ispEnabled = false;
  bool mrlEnabled = false;
  bool mipEnabled = false;
  bool cclmEnabled = false;
  bool chromaHorizontalCollocated = true;
  bool chromaVerticalCollocated = true;
  bool paletteEnabled = false;
  bool actEnabled = false;
  int minQpPrimeTs = 0;
  bool ibcEnabled = false;
  int sixMinusMaxNumIbcMergeCand = 0;
  bool ladfEnabled = false;
  int numLadfIntervalsMinus2 = 0;
  int ladfLowestIntervalQpOffset = 0;
  std::vector<int> ladfQpOffset;
  std::vector<int> ladfDeltaThresholdMinus1;
  bool explicitScalingListEnabled = false;
  bool scalingMatrixForLfnstDisabled = false;
  bool scalingMatrixForAlternativeColourSpaceDisabled = false;
  bool scalingMatrixDesignatedColourSpace = false;
  bool depQuantEnabled = false;
  bool signDataHidingEnabled = false;
  bool virtualBoundariesEnabled = false;
  bool virtualBoundariesPresent = false;
  std::vector<int> virtualBoundaryPosXMinus1;
  std::vector<int> virtualBoundaryPosYMinus1;
  bool timingHrdParamsPresent = false;
  bool sublayerCpbParamsPresent = false;
  VvcTimingHrd timingHrd;
  bool fieldSeq = false;
  bool vuiParametersPresent = false;
  VvcVui vui;
  bool extensionPresent = false;
  bool rangeExtensionFlag = false;
  int extension7bits = 0;
  // range extension (sps_range_extension(), v2) - parsed when present
  bool extendedPrecisionProcessing = false;
  bool tsResidualCodingRicePresentInSh = false;
  bool rrcRiceExtension = false;
  bool persistentRiceAdaptation = false;
  bool reverseLastSigCoeff = false;
  bool trailingBitsOk = false;          // rbsp_trailing_bits found where expected (whole SPS consumed exactly)

  // derived
  int ctbSizeY() const { return 1 << (log2CtuSizeMinus5 + 5); }
  int ctbLog2SizeY() const { return log2CtuSizeMinus5 + 5; }
  int minCbSizeY() const { return 1 << (log2MinLumaCodingBlockSizeMinus2 + 2); }
  int bitDepth() const { return bitDepthMinus8 + 8; }
  int log2MaxPicOrderCntLsb() const { return log2MaxPicOrderCntLsbMinus4 + 4; }
  int maxNumMergeCand() const { return 6 - sixMinusMaxNumMergeCand; }
  int subWidthC() const { return chromaFormatIdc == 1 || chromaFormatIdc == 2 ? 2 : 1; }
  int subHeightC() const { return chromaFormatIdc == 1 ? 2 : 1; }
  int picWidthInCtbsY() const;
  int picHeightInCtbsY() const;
  int croppedWidth() const;             // pic_width_max minus conformance window (luma samples)
  int croppedHeight() const;
  int numExtraPhBits() const;
  int numExtraShBits() const;
  int numSubpics() const { return subpicInfoPresent ? numSubpicsMinus1 + 1 : 1; }
  int minQtSizeIntraY() const { return 1 << (log2MinLumaCodingBlockSizeMinus2 + 2 + log2DiffMinQtMinCbIntraSliceLuma); }
  int minQtSizeInterY() const { return 1 << (log2MinLumaCodingBlockSizeMinus2 + 2 + log2DiffMinQtMinCbInterSlice); }
  int maxTbSizeY() const { return maxLumaTransformSize64 ? 64 : 32; }
  double frameRate() const { return timingHrdParamsPresent ? timingHrd.frameRate() : 0.0; }
  Json toJson() const;
};

// ------------------------------------------------------------------ PPS (7.3.2.5)
struct VvcSliceLayout {
  int sliceIdx = 0;
  int topLeftTileIdx = 0;               // SliceTopLeftTileIdx
  int widthInTiles = 1;                 // sliceWidthInTiles
  int heightInTiles = 1;                // sliceHeightInTiles
  int heightInCtus = 0;                 // for slices inside one tile (0 when the slice covers whole tiles)
  int ctbX = 0;                         // top-left CTB of the slice
  int ctbY = 0;
  int widthInCtbs = 0;                  // CTB rectangle covered by the slice
  int heightInCtbs = 0;
  int numCtus = 0;
  int subpicIdx = -1;                   // filled when the SPS is known
  Json toJson() const;
};

struct VvcPps {
  bool valid = false;
  int layerId = 0;                      // nuh_layer_id of the PPS NAL unit (set by VvcParser)
  int ppsId = 0;
  int spsId = 0;
  bool mixedNaluTypesInPic = false;
  uint32_t picWidthInLumaSamples = 0;
  uint32_t picHeightInLumaSamples = 0;
  bool conformanceWindow = false;
  uint32_t confWinLeftOffset = 0, confWinRightOffset = 0, confWinTopOffset = 0, confWinBottomOffset = 0;
  bool confWinInferredFromSps = false;  // window not signalled, inferred from the SPS (same picture size)
  bool scalingWindowExplicitSignalling = false;
  int scalingWinLeftOffset = 0, scalingWinRightOffset = 0, scalingWinTopOffset = 0, scalingWinBottomOffset = 0;
  bool outputFlagPresent = false;
  bool noPicPartition = false;
  bool subpicIdMappingPresent = false;
  int numSubpicsMinus1 = 0;
  int subpicIdLenMinus1 = 0;
  std::vector<int> subpicId;
  bool log2CtuSizePresent = false;      // pps_log2_ctu_size_minus5 present (only when !pps_no_pic_partition_flag)
  int log2CtuSizeMinus5 = 0;
  int numExpTileColumnsMinus1 = 0;
  int numExpTileRowsMinus1 = 0;
  std::vector<int> tileColumnWidthMinus1;  // explicit values
  std::vector<int> tileRowHeightMinus1;
  bool loopFilterAcrossTilesEnabled = false;
  bool rectSliceFlag = true;
  bool singleSlicePerSubpic = false;
  int numSlicesInPicMinus1 = 0;
  bool tileIdxDeltaPresent = false;
  std::vector<int> sliceWidthInTilesMinus1;      // raw (indexed by slice i, as signalled or inferred)
  std::vector<int> sliceHeightInTilesMinus1;
  std::vector<int> numExpSlicesInTile;
  std::vector<std::vector<int>> expSliceHeightInCtusMinus1;
  std::vector<int> tileIdxDeltaVal;
  bool loopFilterAcrossSlicesEnabled = false;
  bool cabacInitPresent = false;
  int numRefIdxDefaultActiveMinus1[2] = {0, 0};
  bool rpl1IdxPresent = false;
  bool weightedPred = false;
  bool weightedBipred = false;
  bool refWraparoundEnabled = false;
  int picWidthMinusWraparoundOffset = 0;
  int initQpMinus26 = 0;
  bool cuQpDeltaEnabled = false;
  bool chromaToolOffsetsPresent = false;
  int cbQpOffset = 0;
  int crQpOffset = 0;
  bool jointCbcrQpOffsetPresent = false;
  int jointCbcrQpOffsetValue = 0;
  bool sliceChromaQpOffsetsPresent = false;
  bool cuChromaQpOffsetListEnabled = false;
  int chromaQpOffsetListLenMinus1 = 0;
  std::vector<int> cbQpOffsetList, crQpOffsetList, jointCbcrQpOffsetList;
  bool deblockingFilterControlPresent = false;
  bool deblockingFilterOverrideEnabled = false;
  bool deblockingFilterDisabled = false;
  bool dbfInfoInPh = false;
  int lumaBetaOffsetDiv2 = 0, lumaTcOffsetDiv2 = 0;
  int cbBetaOffsetDiv2 = 0, cbTcOffsetDiv2 = 0, crBetaOffsetDiv2 = 0, crTcOffsetDiv2 = 0;
  bool rplInfoInPh = false;
  bool saoInfoInPh = false;
  bool alfInfoInPh = false;
  bool wpInfoInPh = false;
  bool qpDeltaInfoInPh = false;
  bool pictureHeaderExtensionPresent = false;
  bool sliceHeaderExtensionPresent = false;
  bool extensionFlag = false;

  // derived tile grid (6.5.1) - CTU size from pps_log2_ctu_size_minus5 (or 1 tile when no partition)
  int picWidthInCtbsY = 0;
  int picHeightInCtbsY = 0;
  std::vector<int> colWidth;            // in CTBs, size numTileColumns
  std::vector<int> rowHeight;
  std::vector<int> colBd;               // size numTileColumns + 1
  std::vector<int> rowBd;
  int numTileColumns = 1;
  int numTileRows = 1;
  int numTilesInPic() const { return numTileColumns * numTileRows; }
  int numSlicesInPic() const;           // rect: pps_num_slices_in_pic_minus1 + 1 (or subpics); raster: unknown (0)
  std::vector<VvcSliceLayout> slices;   // rectangular slices, empty for raster scan slices
  bool sliceLayoutValid = false;
  // per subpicture (filled by VvcParser / deriveVvcSliceSubpics when the SPS is known)
  std::vector<int> numSlicesInSubpic;              // NumSlicesInSubpic[]
  std::vector<std::vector<int>> sliceSubpicToPicIdx;  // SliceSubpicToPicIdx[subpic][k]
  int initQp() const { return 26 + initQpMinus26; }
  int croppedWidth() const;             // pps size minus pps conformance window (needs SubWidthC -> assumes 4:2:0 when unknown; use VvcParser for exact)
  int croppedHeight() const;
  int croppedWidth(const VvcSps& sps) const;   // exact (SubWidthC from the SPS)
  int croppedHeight(const VvcSps& sps) const;
  // Recomputes the tile grid for a given CTU size (used when pps_no_pic_partition_flag = 1 and the SPS CTU size is known).
  void deriveTileGrid(int ctbLog2SizeY);
  Json toJson() const;
};
// Completes the SPS dependent PPS derivations: conformance window inference, tile grid for
// pps_no_pic_partition_flag, single-slice-per-subpicture layout, NumSlicesInSubpic / SliceSubpicToPicIdx.
void deriveVvcPpsWithSps(VvcPps* pps, const VvcSps& sps);

// ------------------------------------------------------------------ ref_pic_lists() (7.3.9) and pred_weight_table() (7.3.8)
struct VvcRefPicLists {
  bool present = false;
  bool rplSpsFlag[2] = {false, false};
  int rplIdx[2] = {0, 0};
  VvcRefPicListStruct rpl[2];           // resolved (copied from SPS or parsed inline)
  struct LtrpInfo {
    int pocLsbLt = -1;                  // poc_lsb_lt (when ltrp_in_header_flag)
    bool deltaPocMsbCyclePresent = false;
    int deltaPocMsbCycleLt = 0;
  };
  std::vector<LtrpInfo> ltrp[2];
  Json toJson() const;
};

struct VvcPredWeightTable {
  bool present = false;
  int lumaLog2WeightDenom = 0;
  int deltaChromaLog2WeightDenom = 0;
  int numL0Weights = 0;                 // NumWeightsL0
  int numL1Weights = 0;                 // NumWeightsL1
  struct Entry {
    bool lumaWeightFlag = false;
    bool chromaWeightFlag = false;
    int deltaLumaWeight = 0;
    int lumaOffset = 0;
    int deltaChromaWeight[2] = {0, 0};
    int deltaChromaOffset[2] = {0, 0};
  };
  std::vector<Entry> l0, l1;
  Json toJson() const;
};

// ------------------------------------------------------------------ picture header (7.3.2.8)
struct VvcPictureHeader {
  bool valid = false;
  bool gdrOrIrapPic = false;
  bool nonRefPic = false;
  bool gdrPic = false;
  bool interSliceAllowed = false;
  bool intraSliceAllowed = true;
  int ppsId = 0;
  int spsId = -1;                       // resolved through the PPS
  int picOrderCntLsb = 0;
  int recoveryPocCnt = 0;
  std::vector<bool> extraBits;
  bool pocMsbCyclePresent = false;
  int pocMsbCycleVal = 0;
  bool alfEnabled = false;
  int numAlfApsIdsLuma = 0;
  std::vector<int> alfApsIdLuma;
  bool alfCbEnabled = false, alfCrEnabled = false;
  int alfApsIdChroma = 0;
  bool alfCcCbEnabled = false, alfCcCrEnabled = false;
  int alfCcCbApsId = 0, alfCcCrApsId = 0;
  bool lmcsEnabled = false;
  int lmcsApsId = 0;
  bool chromaResidualScale = false;
  bool explicitScalingListEnabled = false;
  int scalingListApsId = 0;
  bool virtualBoundariesPresent = false;
  std::vector<int> virtualBoundaryPosXMinus1;
  std::vector<int> virtualBoundaryPosYMinus1;
  bool picOutputFlag = true;
  VvcRefPicLists rpl;                   // when pps_rpl_info_in_ph_flag
  bool partitionConstraintsOverride = false;
  int log2DiffMinQtMinCbIntraSliceLuma = 0;
  int maxMttHierarchyDepthIntraSliceLuma = 0;
  int log2DiffMaxBtMinQtIntraSliceLuma = 0;
  int log2DiffMaxTtMinQtIntraSliceLuma = 0;
  int log2DiffMinQtMinCbIntraSliceChroma = 0;
  int maxMttHierarchyDepthIntraSliceChroma = 0;
  int log2DiffMaxBtMinQtIntraSliceChroma = 0;
  int log2DiffMaxTtMinQtIntraSliceChroma = 0;
  int cuQpDeltaSubdivIntraSlice = 0;
  int cuChromaQpOffsetSubdivIntraSlice = 0;
  int log2DiffMinQtMinCbInterSlice = 0;
  int maxMttHierarchyDepthInterSlice = 0;
  int log2DiffMaxBtMinQtInterSlice = 0;
  int log2DiffMaxTtMinQtInterSlice = 0;
  int cuQpDeltaSubdivInterSlice = 0;
  int cuChromaQpOffsetSubdivInterSlice = 0;
  bool temporalMvpEnabled = false;
  bool collocatedFromL0 = true;
  int collocatedRefIdx = 0;
  bool mmvdFullpelOnly = false;
  bool mvdL1Zero = false;
  bool bdofDisabled = false;
  bool dmvrDisabled = false;
  bool profDisabled = false;
  VvcPredWeightTable predWeightTable;   // when pps_wp_info_in_ph_flag
  bool qpDeltaPresent = false;          // pps_qp_delta_info_in_ph_flag
  int qpDelta = 0;
  bool jointCbcrSign = false;
  bool saoLumaEnabled = false;
  bool saoChromaEnabled = false;
  bool deblockingParamsPresent = false;
  bool deblockingFilterDisabled = false;
  int lumaBetaOffsetDiv2 = 0, lumaTcOffsetDiv2 = 0;
  int cbBetaOffsetDiv2 = 0, cbTcOffsetDiv2 = 0, crBetaOffsetDiv2 = 0, crTcOffsetDiv2 = 0;
  int extensionLength = 0;
  size_t headerBits = 0;                // bits of picture_header_structure()
  Json toJson() const;
};

// ------------------------------------------------------------------ slice header (7.3.7.1)
struct VvcSliceHeader {
  bool valid = false;
  int nalUnitType = -1;
  int ppsId = -1;
  int spsId = -1;
  bool pictureHeaderInSliceHeader = false;
  VvcPictureHeader ph;                  // embedded PH (valid only when pictureHeaderInSliceHeader)
  int subpicId = 0;
  int subpicIdx = 0;                    // CurrSubpicIdx
  int sliceAddress = 0;
  int sliceIdx = -1;                    // rectangular slices: index into VvcPps::slices (-1 for raster scan / unknown)
  std::vector<bool> extraBits;
  int numTilesInSliceMinus1 = 0;
  int sliceType = 2;                    // 0 B, 1 P, 2 I
  bool noOutputOfPriorPics = false;
  bool alfEnabled = false;
  int numAlfApsIdsLuma = 0;
  std::vector<int> alfApsIdLuma;
  bool alfCbEnabled = false, alfCrEnabled = false;
  int alfApsIdChroma = 0;
  bool alfCcCbEnabled = false, alfCcCrEnabled = false;
  int alfCcCbApsId = 0, alfCcCrApsId = 0;
  bool lmcsUsed = false;
  bool explicitScalingListUsed = false;
  VvcRefPicLists rpl;                   // when !pps_rpl_info_in_ph_flag (else copy of PH lists)
  bool numRefIdxActiveOverride = false;
  int numRefIdxActiveMinus1[2] = {0, 0};
  int numRefIdxActive[2] = {0, 0};      // derived NumRefIdxActive
  bool cabacInit = false;
  bool collocatedFromL0 = true;
  int collocatedRefIdx = 0;
  VvcPredWeightTable predWeightTable;
  int qpDelta = 0;                      // sh_qp_delta (0 when the PH carries the delta)
  int sliceQpY = 26;                    // derived SliceQpY
  int cbQpOffset = 0, crQpOffset = 0, jointCbcrQpOffset = 0;
  bool cuChromaQpOffsetEnabled = false;
  bool saoLumaUsed = false;
  bool saoChromaUsed = false;
  bool deblockingParamsPresent = false;
  bool deblockingFilterDisabled = false;
  int lumaBetaOffsetDiv2 = 0, lumaTcOffsetDiv2 = 0;
  int cbBetaOffsetDiv2 = 0, cbTcOffsetDiv2 = 0, crBetaOffsetDiv2 = 0, crTcOffsetDiv2 = 0;
  bool depQuantUsed = false;
  bool signDataHidingUsed = false;
  bool tsResidualCodingDisabled = false;
  int tsResidualCodingRiceIdxMinus1 = 0;   // v2
  bool reverseLastSigCoeff = false;        // v2
  int sliceHeaderExtensionLength = 0;
  int numCtusInSlice = 0;               // derived (0 when unknown)
  int numEntryPoints = 0;               // derived NumEntryPoints
  bool entryPointsKnown = true;         // false when the slice geometry could not be derived (offsets not consumed)
  int entryOffsetLenMinus1 = 0;
  std::vector<uint32_t> entryPointOffsetMinus1;   // capped to 4096 entries
  size_t headerBits = 0;                // bits consumed up to and including byte_alignment()
  const char* sliceTypeName() const { return vvcSliceTypeName(sliceType); }
  bool isIntra() const { return sliceType == 2; }
  Json toJson() const;
};

// ------------------------------------------------------------------ SEI (Annex D / H.274)
struct VvcSeiMessage {
  int payloadType = 0;
  size_t payloadSize = 0;
  bool prefix = true;
  std::string name;
  Json fields;                          // parsed fields (may be empty for unknown types)
};
struct VvcFrameFieldInfo {
  bool present = false;
  bool fieldPic = false;
  bool bottomField = false;
  bool pairingIndicated = false;
  bool pairedWithNextField = false;
  bool displayFieldsFromFrame = false;
  bool topFieldFirst = false;
  int displayElementalPeriodsMinus1 = 0;
  int sourceScanType = 0;               // 0 interlaced, 1 progressive, 2 unknown, 3 reserved
  bool duplicate = false;
  Json toJson() const;
};
struct VvcDecodedPictureHash {
  bool present = false;
  int hashType = -1;                    // 0 MD5, 1 CRC, 2 checksum
  bool singleComponent = false;
  std::vector<std::string> values;      // hex, per component
  const char* hashTypeName() const;
  Json toJson() const;
};
// buffering_period() (H.266 D.3.2) - kept by VvcParser to interpret the following picture timing SEI.
struct VvcBufferingPeriod {
  bool present = false;
  bool nalHrdParamsPresent = false;
  bool vclHrdParamsPresent = false;
  int cpbInitialRemovalDelayLengthMinus1 = 23;
  int cpbRemovalDelayLengthMinus1 = 23;
  int dpbOutputDelayLengthMinus1 = 23;
  bool duHrdParamsPresent = false;
  int duCpbRemovalDelayIncrementLengthMinus1 = 0;
  int dpbOutputDelayDuLengthMinus1 = 0;
  bool duCpbParamsInPicTimingSei = false;
  bool duDpbParamsInPicTimingSei = false;
  bool concatenation = false;
  bool additionalConcatenationInfoPresent = false;
  uint32_t maxInitialRemovalDelayForConcatenation = 0;
  uint32_t cpbRemovalDelayDeltaMinus1 = 0;
  int maxSublayersMinus1 = 0;
  bool cpbRemovalDelayDeltasPresent = false;
  int numCpbRemovalDelayDeltasMinus1 = 0;
  std::vector<uint32_t> cpbRemovalDelayDeltaVal;
  int cpbCntMinus1 = 0;
  bool sublayerInitialCpbRemovalDelayPresent = false;
  // highest sublayer, per CPB
  std::vector<uint32_t> nalInitialCpbRemovalDelay, nalInitialCpbRemovalOffset;
  std::vector<uint32_t> vclInitialCpbRemovalDelay, vclInitialCpbRemovalOffset;
  bool sublayerDpbOutputOffsetsPresent = false;
  bool altCpbParamsPresent = false;
  bool useAltCpbParams = false;
  bool complete = false;                // parsed to the end without overrun
  Json toJson() const;
};
// pic_timing() (H.266 D.3.3) - parsed up to pt_dpb_output_delay (the remaining DU / alt CPB fields are not parsed).
struct VvcPicTiming {
  bool present = false;
  bool parsed = false;                  // false when no buffering period was known (payload not interpreted)
  uint32_t cpbRemovalDelayMinus1 = 0;   // pt_cpb_removal_delay_minus1[bp_max_sublayers_minus1]
  uint32_t dpbOutputDelay = 0;          // pt_dpb_output_delay
  Json toJson() const;
};
struct VvcSei {
  std::vector<VvcSeiMessage> messages;
  bool bufferingPeriod = false;
  bool picTiming = false;
  bool decodingUnitInfo = false;
  VvcBufferingPeriod bp;
  VvcPicTiming pt;
  VvcFrameFieldInfo frameFieldInfo;
  VvcDecodedPictureHash decodedPictureHash;
  bool userDataUnregistered = false;
  std::string userDataUnregisteredUuid;    // hex of the 16 byte UUID (last one)
  std::string userDataUnregisteredText;    // printable text (last one)
  EncoderInfo encoder;                     // parsed from user_data_unregistered text (when recognised)
  std::vector<T35UserData> t35;
  MasteringDisplayColourVolume mdcv;
  ContentLightLevel cll;
  bool alternativeTransferCharacteristicsPresent = false;
  int preferredTransferCharacteristics = 0;
  bool recoveryPoint = false;              // (not a VVC SEI; parsed if present)
  int recoveryPocCnt = 0;
  bool exactMatch = false;
  bool brokenLink = false;
  bool dependentRapIndication = false;
  bool scalableNesting = false;
  bool filmGrain = false;
  bool subpictureLevelInfo = false;
  bool hasCcData() const;
  int ccPairCount() const;
  bool hasHdrMetadata() const;
  void merge(const VvcSei& other);         // appends messages, overrides the "last" values present in `other`
  Json toJson() const;
};
// Context needed to interpret some SEI payloads (all optional).
struct VvcSeiContext {
  const VvcBufferingPeriod* bp = nullptr;  // last buffering period (for pic_timing)
  int temporalId = 0;                      // TemporalId of the SEI NAL unit (pic_timing)
};
// Parses an SEI RBSP (NAL payload without header, EP removed). Appends to *out. Returns false when a message
// was truncated / malformed (messages parsed so far are kept).
bool parseVvcSei(const uint8_t* rbsp, size_t size, bool prefix, VvcSei* out, const VvcSeiContext* ctx = nullptr);

// ------------------------------------------------------------------ VPS / DCI / OPI / APS / AUD
struct VvcVps {
  bool valid = false;
  bool partial = false;                 // parsing stopped early (overrun / unsupported) - fields after are unreliable
  int vpsId = 0;
  int maxLayersMinus1 = 0;
  int maxSublayersMinus1 = 0;
  bool defaultPtlDpbHrdMaxTid = true;
  bool allIndependentLayers = true;
  std::vector<int> layerId;
  std::vector<bool> independentLayer;
  std::vector<std::vector<bool>> directRefLayer;   // [i][j], j < i
  bool eachLayerIsAnOls = true;
  int olsModeIdc = 0;
  int numOutputLayerSetsMinus2 = 0;
  int numPtlsMinus1 = 0;
  std::vector<bool> ptPresent;
  std::vector<int> ptlMaxTid;
  std::vector<VvcProfileTierLevel> ptl;
  std::vector<int> olsPtlIdx;
  int totalNumOlss = 1;
  int numMultiLayerOlss = 0;
  int numDpbParamsMinus1 = 0;
  bool sublayerDpbParamsPresent = false;
  std::vector<VvcDpbParameters> dpb;
  bool timingHrdParamsPresent = false;
  bool sublayerCpbParamsPresent = false;
  int numOlsTimingHrdParamsMinus1 = 0;
  VvcTimingHrd timingHrd;               // general timing + the first ols_timing_hrd_parameters()
  bool extensionFlag = false;
  Json toJson() const;
};
struct VvcDci {
  bool valid = false;
  int numPtlsMinus1 = 0;
  std::vector<VvcProfileTierLevel> ptl;
  bool extensionFlag = false;
  Json toJson() const;
};
struct VvcOpi {
  bool valid = false;
  bool olsInfoPresent = false;
  bool htidInfoPresent = false;
  int olsIdx = 0;
  int htidPlus1 = 0;
  Json toJson() const;
};
struct VvcAps {
  bool valid = false;
  bool prefix = true;                   // PREFIX_APS_NUT / SUFFIX_APS_NUT (set by VvcParser)
  int apsParamsType = 0;                // 0 ALF, 1 LMCS, 2 SCALING
  int apsId = 0;
  bool chromaPresent = false;
  size_t payloadBytes = 0;              // size of the type specific payload (+ extension + trailing bits), rounded up
  size_t payloadBits = 0;               // bits from the end of the APS header to the rbsp_stop_one_bit
  // ALF header (coefficients not parsed)
  bool alfLumaFilterSignal = false;
  bool alfChromaFilterSignal = false;
  bool alfCcCbFilterSignal = false;
  bool alfCcCrFilterSignal = false;
  // LMCS (fully parsed)
  int lmcsMinBinIdx = 0;
  int lmcsDeltaMaxBinIdx = 0;
  int lmcsDeltaCwPrecMinus1 = 0;
  std::vector<int> lmcsDeltaCw;         // signed lmcs_delta_abs_cw for bins min..max
  int lmcsDeltaCrs = 0;                 // signed lmcs_delta_abs_crs
  bool payloadParsed = false;           // type specific payload fully parsed (LMCS) - false: header only / skipped
  Json toJson() const;
};
struct VvcAud {
  bool valid = false;
  bool irapOrGdr = false;
  int picType = 0;                      // 0 I, 1 P/I, 2 B/P/I
  Json toJson() const;
};

bool parseVvcVps(const uint8_t* rbsp, size_t size, VvcVps* out);
bool parseVvcSps(const uint8_t* rbsp, size_t size, VvcSps* out);
bool parseVvcPps(const uint8_t* rbsp, size_t size, VvcPps* out);   // tile grid derived from the PPS itself
bool parseVvcDci(const uint8_t* rbsp, size_t size, VvcDci* out);
bool parseVvcOpi(const uint8_t* rbsp, size_t size, VvcOpi* out);
bool parseVvcAps(const uint8_t* rbsp, size_t size, VvcAps* out);
bool parseVvcAud(const uint8_t* rbsp, size_t size, VvcAud* out);

// Parameter set lookup used by the PH / slice header parsers (the PPS id is inside the PH).
class VvcParameterSetLookup {
 public:
  virtual ~VvcParameterSetLookup() = default;
  virtual const VvcSps* lookupSps(int id) const = 0;
  virtual const VvcPps* lookupPps(int id) const = 0;
};
// Simple lookup over two maps. Call deriveVvcPpsWithSps() on stored PPSs (or use VvcParser) for subpicture streams.
class VvcParameterSetMap : public VvcParameterSetLookup {
 public:
  std::map<int, VvcSps> sps;
  std::map<int, VvcPps> pps;
  const VvcSps* lookupSps(int id) const override;
  const VvcPps* lookupPps(int id) const override;
};
// PH_NUT payload.
bool parseVvcPictureHeader(const uint8_t* rbsp, size_t size, const VvcParameterSetLookup& ps, VvcPictureHeader* out);
// Slice NAL payload. `phFromNal` is the picture header received in a PH_NUT (may be nullptr when the slice embeds it).
bool parseVvcSliceHeader(const uint8_t* rbsp, size_t size, int nalUnitType, const VvcParameterSetLookup& ps,
                         const VvcPictureHeader* phFromNal, VvcSliceHeader* out);

// ------------------------------------------------------------------ access unit / picture
struct VvcPicture {
  PictureInfo info;
  VvcPictureHeader ph;                  // picture header (from PH_NUT or the first slice)
  std::vector<VvcSliceHeader> slices;
  int spsId = -1;
  int ppsId = -1;
  int firstVclNalType = -1;
  int layerId = 0;
  int32_t poc = 0;                      // PicOrderCntVal
  int32_t picOrderCntMsb = 0;
  bool irap = false;                    // IDR / CRA (nal_unit_type 7..9)
  bool gdr = false;                     // GDR_NUT
  bool clvsStart = false;               // first picture of a coded layer video sequence (IDR, or CRA/GDR after start/EOS)
  bool noOutputBeforeRecovery = false;  // NoOutputBeforeRecoveryFlag (IRAP/GDR)
  bool mixedNalTypes = false;           // VCL NAL units of different types in the picture
  bool hasPhNal = false;                // PH_NUT present
  bool hasAud = false;
  int audPicType = -1;
  bool hasEos = false;                  // EOS/EOB NAL in this AU
  int otherLayerNalCount = 0;           // NAL units of non-base layers attached to this AU (not parsed)
  std::vector<int> nalTypes;            // all NAL types of the AU in order
  VvcSei sei;                           // merged prefix + suffix SEI of the AU
  int apsCount = 0;
  Json toJson() const;
};

class VvcParser : public VvcParameterSetLookup {
 public:
  VvcParser();
  ~VvcParser() override;
  VvcParser(const VvcParser&) = delete;
  VvcParser& operator=(const VvcParser&) = delete;

  void feedNal(const NalUnit& nal);
  void flush();
  bool popPicture(VvcPicture* out);
  void reset();

  const VvcSps* sps(int id) const;
  const VvcPps* pps(int id) const;
  const VvcVps* vps(int id) const;
  const VvcAps* aps(int type, int id) const;
  const VvcSps* activeSps() const;
  const VvcPps* activePps() const;
  const VvcSps* lookupSps(int id) const override { return sps(id); }
  const VvcPps* lookupPps(int id) const override { return pps(id); }
  const VvcDci* dci() const { return dci_.valid ? &dci_ : nullptr; }
  const VvcOpi* opi() const { return opi_.valid ? &opi_ : nullptr; }
  const VvcSei& lastSei() const { return lastSei_; }
  const VvcPictureHeader& lastPictureHeader() const { return lastPh_; }
  const VvcSliceHeader& lastSliceHeader() const { return lastSlice_; }
  const std::string& lastError() const { return lastError_; }

  Json headersJson() const;              // {"opi":..,"dci":..,"vps":[..],"sps":[..],"pps":[..],"aps":[..],"sei":..,"last_picture_header":..,"last_slice_header":..,"encoder":..}
  void encoderParameters(NameValueList* out) const;
  double frameRate() const;
  int width() const;
  int height() const;
  const EncoderInfo& encoderInfo() const { return encoderInfo_; }
  int64_t parseErrorCount() const { return parseErrors_; }
  int64_t pictureCount() const { return pictureCount_; }
  int64_t nalCount() const { return nalCount_; }

 private:
  struct AuState;
  void startAu(const NalUnit& nal, const VvcSliceHeader& sh);
  void finishAu();
  void addNalToAu(const NalUnit& nal);   // attaches to the current picture (with VCL) or to the pending prefix
  void addNalToPrefix(const NalUnit& nal);
  void error(const std::string& msg);
  void deriveSliceSubpics(VvcPps* pps, const VvcSps& sps) const;
  void onSps(const VvcSps& s);

  std::map<int, VvcVps> vps_;
  std::map<int, VvcSps> sps_;
  std::map<int, VvcPps> pps_;
  std::map<int, VvcAps> aps_;            // key: type * 32 + id
  VvcDci dci_;
  VvcOpi opi_;
  VvcAud lastAud_;
  VvcSei lastSei_;
  VvcBufferingPeriod lastBp_;
  VvcPictureHeader lastPh_;
  VvcSliceHeader lastSlice_;
  bool haveLastSlice_ = false;
  int activeSpsId_ = -1;
  int activePpsId_ = -1;
  int baseLayerId_ = -1;                 // nuh_layer_id assembled into pictures
  EncoderInfo encoderInfo_;
  std::unique_ptr<AuState> au_;          // current picture (has VCL)
  std::unique_ptr<AuState> prefix_;      // NAL units preceding the next picture's first VCL NAL unit
  std::deque<VvcPicture> pictures_;
  int64_t parseErrors_ = 0;
  int64_t pictureCount_ = 0;
  int64_t nalCount_ = 0;
  std::string lastError_;
  // POC state (8.3.1), base layer
  bool havePrevTid0_ = false;
  int32_t prevTid0PocLsb_ = 0;
  int32_t prevTid0PocMsb_ = 0;
  bool firstPictureInSequence_ = true;  // NoOutputBeforeRecoveryFlag for the next CRA/GDR (start / after EOS)
};

}  // namespace codec
}  // namespace mats
