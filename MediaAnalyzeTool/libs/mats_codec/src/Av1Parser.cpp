#include "mats/codec/Av1Parser.h"

#include <algorithm>
#include <cstring>

#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

// ---------------------------------------------------------------- constants / helpers

namespace {

constexpr uint64_t kMaxObuSize = uint64_t(64) << 20;
constexpr int kWarpedModelPrecBits = 16;
constexpr int kGmAbsAlphaBits = 12;
constexpr int kGmAlphaPrecBits = 15;
constexpr int kGmAbsTransOnlyBits = 9;
constexpr int kGmTransOnlyPrecBits = 3;
constexpr int kGmAbsTransBits = 12;
constexpr int kGmTransPrecBits = 6;
constexpr int kMaxTileWidth = 4096;
constexpr int kMaxTileArea = 4096 * 2304;
constexpr int kMaxTileCols = 64;
constexpr int kMaxTileRows = 64;
constexpr int kSuperresNum = 8;
constexpr int kSuperresDenomMin = 9;
constexpr int kSuperresDenomBits = 3;
constexpr int kRestorationTileSizeMax = 256;
constexpr int kSelectScreenContentTools = 2;
constexpr int kSelectIntegerMv = 2;
constexpr int kGmIdentity = 0;
constexpr int kGmTranslation = 1;
constexpr int kGmRotZoom = 2;
constexpr int kGmAffine = 3;
constexpr size_t kMaxTemporalUnitSummaries = 2000000;

const int kSegmentationFeatureBits[kAv1SegLvlMax] = {8, 6, 6, 6, 6, 3, 0, 0};
const bool kSegmentationFeatureSigned[kAv1SegLvlMax] = {true, true, true, true, true, false, false, false};
const int kSegmentationFeatureMax[kAv1SegLvlMax] = {255, 63, 63, 63, 63, 7, 0, 0};
const int kRemapLrType[4] = {0, 3, 1, 2};  // lr_type -> RESTORE_NONE, SWITCHABLE, WIENER, SGRPROJ

int tileLog2(int blkSize, int target) {
  int k = 0;
  while ((blkSize << k) < target && k < 16) ++k;
  return k;
}

int clip3(int lo, int hi, int v) { return v < lo ? lo : (v > hi ? hi : v); }

Json intArray(const int* a, int n) {
  Json arr = Json::array();
  for (int i = 0; i < n; ++i) arr.push_back(a[i]);
  return arr;
}
Json uintArray(const uint32_t* a, int n) {
  Json arr = Json::array();
  for (int i = 0; i < n; ++i) arr.push_back(Json(a[i]));
  return arr;
}

// 1 = ok, 0 = need more data, -1 = invalid.
int parseObuHeaderEx(const uint8_t* data, size_t size, Av1ObuHeader* out, size_t* consumed) {
  *out = Av1ObuHeader();
  if (consumed) *consumed = 0;
  if (!data || size < 1) return 0;
  uint8_t h = data[0];
  out->forbiddenBit = (h & 0x80) != 0;
  out->type = (h >> 3) & 0x0f;
  out->extensionFlag = (h & 0x04) != 0;
  out->hasSizeField = (h & 0x02) != 0;
  out->reservedBit = (h & 0x01) != 0;
  if (out->forbiddenBit) return -1;
  size_t pos = 1;
  if (out->extensionFlag) {
    if (size < 2) return 0;
    out->temporalId = (data[1] >> 5) & 7;
    out->spatialId = (data[1] >> 3) & 3;
    pos = 2;
  }
  if (out->hasSizeField) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
      if (pos >= size) return 0;
      uint8_t b = data[pos++];
      v |= uint64_t(b & 0x7f) << (7 * i);
      if (!(b & 0x80)) {
        out->obuSize = v;
        out->headerBytes = pos;
        if (consumed) *consumed = pos;
        return 1;
      }
      if (i == 7) return -1;
    }
    return -1;
  }
  out->headerBytes = pos;
  if (consumed) *consumed = pos;
  return 1;
}

}  // namespace

// Bit cursor with the AV1 descriptors (f(n), su(n), ns(n), uvlc(), le(n), leb128()).
class BitReaderCursor {
 public:
  BitReaderCursor(const uint8_t* d, size_t n) : br_(d, n), data_(d), size_(n) {}
  uint32_t f(int n) { return br_.u(n); }
  bool flag() { return br_.u(1) != 0; }
  int32_t su(int n) {
    uint32_t v = br_.u(n);
    uint32_t signMask = 1u << (n - 1);
    if (v & signMask) return int32_t(int64_t(v) - int64_t(2) * int64_t(signMask));
    return int32_t(v);
  }
  uint32_t ns(uint32_t n) {
    if (n <= 1) return 0;
    int w = 0;
    uint32_t x = n;
    while (x) {
      x >>= 1;
      ++w;
    }
    uint32_t m = (1u << w) - n;
    uint32_t v = f(w - 1);
    if (v < m) return v;
    uint32_t extra = f(1);
    return (v << 1) - m + extra;
  }
  uint32_t uvlc() {
    int lz = 0;
    while (!br_.overrun() && br_.u(1) == 0) {
      if (++lz >= 32) return UINT32_MAX;
    }
    if (br_.overrun()) return 0;
    if (lz == 0) return 0;
    uint32_t v = f(lz);
    return v + (1u << lz) - 1;
  }
  // little endian n byte value at the current (byte aligned) position
  uint32_t le(int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; ++i) v |= br_.u(8) << (8 * i);
    return v;
  }
  bool leb128(uint64_t* value) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
      uint32_t b = br_.u(8);
      if (br_.overrun()) return false;
      v |= uint64_t(b & 0x7f) << (7 * i);
      if (!(b & 0x80)) {
        *value = v;
        return true;
      }
    }
    return false;
  }
  void byteAlign() { br_.byteAlign(); }
  size_t bytePos() const { return br_.bytePos(); }
  size_t bitPos() const { return br_.bitPos(); }
  size_t bitsLeft() const { return br_.bitsLeft(); }
  bool overrun() const { return br_.overrun(); }
  void skipBits(size_t n) { br_.skip(n); }
  const uint8_t* data() const { return data_; }
  size_t size() const { return size_; }

 private:
  BitReader br_;
  const uint8_t* data_;
  size_t size_;
};

// ---------------------------------------------------------------- names

const char* av1ObuTypeName(int type) {
  switch (type) {
    case kAv1ObuSequenceHeader: return "OBU_SEQUENCE_HEADER";
    case kAv1ObuTemporalDelimiter: return "OBU_TEMPORAL_DELIMITER";
    case kAv1ObuFrameHeader: return "OBU_FRAME_HEADER";
    case kAv1ObuTileGroup: return "OBU_TILE_GROUP";
    case kAv1ObuMetadata: return "OBU_METADATA";
    case kAv1ObuFrame: return "OBU_FRAME";
    case kAv1ObuRedundantFrameHeader: return "OBU_REDUNDANT_FRAME_HEADER";
    case kAv1ObuTileList: return "OBU_TILE_LIST";
    case kAv1ObuPadding: return "OBU_PADDING";
    default: return "OBU_RESERVED";
  }
}

const char* av1FrameTypeName(int frameType) {
  switch (frameType) {
    case kAv1KeyFrame: return "KEY_FRAME";
    case kAv1InterFrame: return "INTER_FRAME";
    case kAv1IntraOnlyFrame: return "INTRA_ONLY_FRAME";
    case kAv1SwitchFrame: return "SWITCH_FRAME";
    default: return "UNKNOWN";
  }
}

const char* av1MetadataTypeName(int type) {
  switch (type) {
    case kAv1MetadataHdrCll: return "HDR_CLL";
    case kAv1MetadataHdrMdcv: return "HDR_MDCV";
    case kAv1MetadataScalability: return "SCALABILITY";
    case kAv1MetadataItutT35: return "ITUT_T35";
    case kAv1MetadataTimecode: return "TIMECODE";
    default: return (type >= 6 && type <= 31) ? "UNREGISTERED_USER_PRIVATE" : "RESERVED";
  }
}

const char* av1RefFrameName(int refFrame) {
  switch (refFrame) {
    case kAv1IntraFrame: return "INTRA_FRAME";
    case kAv1LastFrame: return "LAST_FRAME";
    case kAv1Last2Frame: return "LAST2_FRAME";
    case kAv1Last3Frame: return "LAST3_FRAME";
    case kAv1GoldenFrame: return "GOLDEN_FRAME";
    case kAv1BwdrefFrame: return "BWDREF_FRAME";
    case kAv1Altref2Frame: return "ALTREF2_FRAME";
    case kAv1AltrefFrame: return "ALTREF_FRAME";
    default: return "NONE";
  }
}

const char* av1InterpolationFilterName(int f) {
  switch (f) {
    case 0: return "EIGHTTAP";
    case 1: return "EIGHTTAP_SMOOTH";
    case 2: return "EIGHTTAP_SHARP";
    case 3: return "BILINEAR";
    case 4: return "SWITCHABLE";
    default: return "UNKNOWN";
  }
}

const char* av1TxModeName(int txMode) {
  switch (txMode) {
    case 0: return "ONLY_4X4";
    case 1: return "TX_MODE_LARGEST";
    case 2: return "TX_MODE_SELECT";
    default: return "UNKNOWN";
  }
}

const char* av1RestorationTypeName(int t) {
  switch (t) {
    case 0: return "RESTORE_NONE";
    case 1: return "RESTORE_WIENER";
    case 2: return "RESTORE_SGRPROJ";
    case 3: return "RESTORE_SWITCHABLE";
    default: return "UNKNOWN";
  }
}

const char* av1GmTypeName(int t) {
  switch (t) {
    case kGmIdentity: return "IDENTITY";
    case kGmTranslation: return "TRANSLATION";
    case kGmRotZoom: return "ROTZOOM";
    case kGmAffine: return "AFFINE";
    default: return "UNKNOWN";
  }
}

const char* av1ChromaSamplePositionName(int p) {
  switch (p) {
    case 0: return "CSP_UNKNOWN";
    case 1: return "CSP_VERTICAL";
    case 2: return "CSP_COLOCATED";
    default: return "CSP_RESERVED";
  }
}

std::string av1ProfileName(int seqProfile) {
  switch (seqProfile) {
    case 0: return "Main";
    case 1: return "High";
    case 2: return "Professional";
    default: return strf("Reserved (%d)", seqProfile);
  }
}

std::string av1LevelString(int seqLevelIdx) {
  if (seqLevelIdx == 31) return "Maximum parameters";
  if (seqLevelIdx < 0 || seqLevelIdx > 23) return strf("Reserved (%d)", seqLevelIdx);
  int major = 2 + (seqLevelIdx >> 2);
  int minor = seqLevelIdx & 3;
  return strf("%d.%d", major, minor);
}

// ---------------------------------------------------------------- OBU header / leb128 / IVF

bool av1ReadLeb128(const uint8_t* data, size_t size, size_t* pos, uint64_t* value) {
  if (!data || !pos || !value) return false;
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) {
    if (*pos >= size) return false;
    uint8_t b = data[(*pos)++];
    v |= uint64_t(b & 0x7f) << (7 * i);
    if (!(b & 0x80)) {
      *value = v;
      return true;
    }
  }
  return false;
}

bool parseAv1ObuHeader(const uint8_t* data, size_t size, Av1ObuHeader* out, size_t* headerAndSizeBytes) {
  if (!out) return false;
  size_t consumed = 0;
  int r = parseObuHeaderEx(data, size, out, &consumed);
  if (headerAndSizeBytes) *headerAndSizeBytes = consumed;
  return r == 1;
}

Json Av1ObuHeader::toJson() const {
  Json j = Json::object();
  j.set("obu_type", Json(strf("%d (%s)", type, av1ObuTypeName(type))));
  j.set("obu_forbidden_bit", forbiddenBit);
  j.set("obu_extension_flag", extensionFlag);
  j.set("obu_has_size_field", hasSizeField);
  if (extensionFlag) {
    j.set("temporal_id", temporalId);
    j.set("spatial_id", spatialId);
  }
  if (hasSizeField) j.set("obu_size", Json(double(obuSize)));
  return j;
}

bool parseIvfFileHeader(const uint8_t* data, size_t size, IvfFileHeader* out) {
  if (!out) return false;
  *out = IvfFileHeader();
  if (!data || size < 32) return false;
  out->fourcc.assign(reinterpret_cast<const char*>(data), 4);
  out->version = rd16le(data + 4);
  out->headerSize = rd16le(data + 6);
  out->codecFourcc.assign(reinterpret_cast<const char*>(data + 8), 4);
  out->width = rd16le(data + 12);
  out->height = rd16le(data + 14);
  out->timebaseDen = rd32le(data + 16);
  out->timebaseNum = rd32le(data + 20);
  out->frameCount = rd32le(data + 24);
  out->valid = out->fourcc == "DKIF" && out->headerSize >= 32;
  return out->valid;
}

Json IvfFileHeader::toJson() const {
  Json j = Json::object();
  j.set("signature", fourcc);
  j.set("version", version);
  j.set("header_size", headerSize);
  j.set("codec", codecFourcc);
  j.set("width", width);
  j.set("height", height);
  j.set("timebase_den", Json(timebaseDen));
  j.set("timebase_num", Json(timebaseNum));
  j.set("frame_rate", frameRate());
  j.set("frame_count", Json(frameCount));
  return j;
}

// ---------------------------------------------------------------- Json of sequence header parts

double Av1TimingInfo::frameRate() const {
  if (numUnitsInDisplayTick == 0 || timeScale == 0) return 0.0;
  double fps = double(timeScale) / double(numUnitsInDisplayTick);
  if (equalPictureInterval) fps /= double(uint64_t(numTicksPerPictureMinus1) + 1);
  return fps;
}

Json Av1TimingInfo::toJson() const {
  Json j = Json::object();
  j.set("num_units_in_display_tick", Json(numUnitsInDisplayTick));
  j.set("time_scale", Json(timeScale));
  j.set("equal_picture_interval", equalPictureInterval);
  if (equalPictureInterval) j.set("num_ticks_per_picture_minus_1", Json(numTicksPerPictureMinus1));
  j.set("frame_rate", frameRate());
  return j;
}

Json Av1DecoderModelInfo::toJson() const {
  Json j = Json::object();
  j.set("buffer_delay_length_minus_1", bufferDelayLengthMinus1);
  j.set("num_units_in_decoding_tick", Json(numUnitsInDecodingTick));
  j.set("buffer_removal_time_length_minus_1", bufferRemovalTimeLengthMinus1);
  j.set("frame_presentation_time_length_minus_1", framePresentationTimeLengthMinus1);
  return j;
}

Json Av1OperatingPoint::toJson() const {
  Json j = Json::object();
  j.set("operating_point_idc", Json(strf("0x%03X", idc)));
  j.set("seq_level_idx", seqLevelIdx);
  j.set("level", levelString());
  j.set("seq_tier", seqTier);
  j.set("decoder_model_present_for_this_op", decoderModelPresent);
  if (decoderModelPresent) {
    j.set("decoder_buffer_delay", Json(decoderBufferDelay));
    j.set("encoder_buffer_delay", Json(encoderBufferDelay));
    j.set("low_delay_mode_flag", lowDelayModeFlag);
  }
  j.set("initial_display_delay_present_for_this_op", initialDisplayDelayPresent);
  if (initialDisplayDelayPresent) j.set("initial_display_delay_minus_1", initialDisplayDelayMinus1);
  return j;
}

const char* Av1ColorConfig::chromaFormatName() const {
  if (monoChrome) return "4:0:0";
  if (subsamplingX && subsamplingY) return "4:2:0";
  if (subsamplingX) return "4:2:2";
  return "4:4:4";
}

ColourDescription Av1ColorConfig::colourDescription() const {
  ColourDescription c;
  c.present = colorDescriptionPresent;
  c.primaries = colorPrimaries;
  c.transfer = transferCharacteristics;
  c.matrix = matrixCoefficients;
  c.fullRange = colorRange;
  c.fullRangeKnown = true;
  return c;
}

Json Av1ColorConfig::toJson() const {
  Json j = Json::object();
  j.set("high_bitdepth", highBitdepth);
  j.set("twelve_bit", twelveBit);
  j.set("bit_depth", bitDepth);
  j.set("mono_chrome", monoChrome);
  j.set("num_planes", numPlanes);
  j.set("color_description_present_flag", colorDescriptionPresent);
  j.set("color_primaries", Json(strf("%d (%s)", colorPrimaries, colourPrimariesName(colorPrimaries))));
  j.set("transfer_characteristics", Json(strf("%d (%s)", transferCharacteristics, transferCharacteristicsName(transferCharacteristics))));
  j.set("matrix_coefficients", Json(strf("%d (%s)", matrixCoefficients, matrixCoefficientsName(matrixCoefficients))));
  j.set("color_range", Json(colorRange ? "1 (full)" : "0 (studio/limited)"));
  j.set("subsampling_x", subsamplingX);
  j.set("subsampling_y", subsamplingY);
  j.set("chroma_format", chromaFormatName());
  j.set("chroma_sample_position", Json(strf("%d (%s)", chromaSamplePosition, av1ChromaSamplePositionName(chromaSamplePosition))));
  j.set("separate_uv_delta_q", separateUvDeltaQ);
  return j;
}

Json Av1SequenceHeader::toJson() const {
  Json j = Json::object();
  j.set("seq_profile", Json(strf("%d (%s)", seqProfile, profileName().c_str())));
  j.set("still_picture", stillPicture);
  j.set("reduced_still_picture_header", reducedStillPictureHeader);
  j.set("timing_info_present_flag", timingInfoPresent);
  if (timingInfoPresent) j.set("timing_info", timingInfo.toJson());
  j.set("decoder_model_info_present_flag", decoderModelInfoPresent);
  if (decoderModelInfoPresent) j.set("decoder_model_info", decoderModelInfo.toJson());
  j.set("initial_display_delay_present_flag", initialDisplayDelayPresent);
  j.set("operating_points_cnt_minus_1", int(operatingPoints.size()) - 1);
  Json ops = Json::array();
  for (const auto& op : operatingPoints) ops.push_back(op.toJson());
  j.set("operating_points", ops);
  j.set("level", levelString());
  j.set("tier", tier());
  j.set("frame_width_bits_minus_1", frameWidthBits - 1);
  j.set("frame_height_bits_minus_1", frameHeightBits - 1);
  j.set("max_frame_width_minus_1", maxFrameWidth - 1);
  j.set("max_frame_height_minus_1", maxFrameHeight - 1);
  j.set("max_frame_width", maxFrameWidth);
  j.set("max_frame_height", maxFrameHeight);
  j.set("frame_id_numbers_present_flag", frameIdNumbersPresent);
  if (frameIdNumbersPresent) {
    j.set("delta_frame_id_length_minus_2", deltaFrameIdLengthMinus2);
    j.set("additional_frame_id_length_minus_1", additionalFrameIdLengthMinus1);
  }
  j.set("use_128x128_superblock", use128x128Superblock);
  j.set("superblock_size", superblockSize());
  j.set("enable_filter_intra", enableFilterIntra);
  j.set("enable_intra_edge_filter", enableIntraEdgeFilter);
  j.set("enable_interintra_compound", enableInterintraCompound);
  j.set("enable_masked_compound", enableMaskedCompound);
  j.set("enable_warped_motion", enableWarpedMotion);
  j.set("enable_dual_filter", enableDualFilter);
  j.set("enable_order_hint", enableOrderHint);
  j.set("enable_jnt_comp", enableJntComp);
  j.set("enable_ref_frame_mvs", enableRefFrameMvs);
  j.set("seq_choose_screen_content_tools", seqChooseScreenContentTools);
  j.set("seq_force_screen_content_tools", seqForceScreenContentTools == kSelectScreenContentTools ? Json("SELECT_SCREEN_CONTENT_TOOLS") : Json(seqForceScreenContentTools));
  j.set("seq_choose_integer_mv", seqChooseIntegerMv);
  j.set("seq_force_integer_mv", seqForceIntegerMv == kSelectIntegerMv ? Json("SELECT_INTEGER_MV") : Json(seqForceIntegerMv));
  j.set("order_hint_bits", orderHintBits);
  j.set("enable_superres", enableSuperres);
  j.set("enable_cdef", enableCdef);
  j.set("enable_restoration", enableRestoration);
  j.set("color_config", colorConfig.toJson());
  j.set("film_grain_params_present", filmGrainParamsPresent);
  return j;
}

// ---------------------------------------------------------------- Json of frame header parts

Json Av1TileInfo::toJson() const {
  Json j = Json::object();
  j.set("uniform_tile_spacing_flag", uniformTileSpacing);
  j.set("tile_cols_log2", tileColsLog2);
  j.set("tile_rows_log2", tileRowsLog2);
  j.set("tile_cols", tileCols);
  j.set("tile_rows", tileRows);
  j.set("num_tiles", numTiles());
  j.set("sb_cols", sbCols);
  j.set("sb_rows", sbRows);
  j.set("tile_widths_sb", intArray(tileWidthsSb.data(), int(tileWidthsSb.size())));
  j.set("tile_heights_sb", intArray(tileHeightsSb.data(), int(tileHeightsSb.size())));
  j.set("mi_col_starts", intArray(miColStarts.data(), int(miColStarts.size())));
  j.set("mi_row_starts", intArray(miRowStarts.data(), int(miRowStarts.size())));
  j.set("context_update_tile_id", Json(contextUpdateTileId));
  j.set("tile_size_bytes", tileSizeBytes);
  return j;
}

Json Av1QuantizationParams::toJson() const {
  Json j = Json::object();
  j.set("base_q_idx", baseQIdx);
  j.set("DeltaQYDc", deltaQYDc);
  j.set("diff_uv_delta", diffUvDelta);
  j.set("DeltaQUDc", deltaQUDc);
  j.set("DeltaQUAc", deltaQUAc);
  j.set("DeltaQVDc", deltaQVDc);
  j.set("DeltaQVAc", deltaQVAc);
  j.set("using_qmatrix", usingQmatrix);
  if (usingQmatrix) {
    j.set("qm_y", qmY);
    j.set("qm_u", qmU);
    j.set("qm_v", qmV);
  }
  return j;
}

Json Av1SegmentationParams::toJson() const {
  Json j = Json::object();
  j.set("segmentation_enabled", enabled);
  if (enabled) {
    j.set("segmentation_update_map", updateMap);
    j.set("segmentation_temporal_update", temporalUpdate);
    j.set("segmentation_update_data", updateData);
    Json segs = Json::array();
    static const char* kFeatureNames[kAv1SegLvlMax] = {"ALT_Q", "ALT_LF_Y_V", "ALT_LF_Y_H", "ALT_LF_U", "ALT_LF_V", "REF_FRAME", "SKIP", "GLOBALMV"};
    for (int i = 0; i < kAv1MaxSegments; ++i) {
      Json s = Json::object();
      for (int k = 0; k < kAv1SegLvlMax; ++k) {
        if (featureEnabled[i][k]) s.set(kFeatureNames[k], featureData[i][k]);
      }
      segs.push_back(s);
    }
    j.set("segments", segs);
    j.set("SegIdPreSkip", segIdPreSkip);
    j.set("LastActiveSegId", lastActiveSegId);
  }
  return j;
}

Json Av1DeltaParams::toJson() const {
  Json j = Json::object();
  j.set("delta_q_present", deltaQPresent);
  if (deltaQPresent) j.set("delta_q_res", deltaQRes);
  j.set("delta_lf_present", deltaLfPresent);
  if (deltaLfPresent) {
    j.set("delta_lf_res", deltaLfRes);
    j.set("delta_lf_multi", deltaLfMulti);
  }
  return j;
}

Json Av1LoopFilterParams::toJson() const {
  Json j = Json::object();
  j.set("loop_filter_level", intArray(level, 4));
  j.set("loop_filter_sharpness", sharpness);
  j.set("loop_filter_delta_enabled", deltaEnabled);
  j.set("loop_filter_delta_update", deltaUpdate);
  j.set("loop_filter_ref_deltas", intArray(refDeltas, kAv1NumRefFrames));
  j.set("loop_filter_mode_deltas", intArray(modeDeltas, 2));
  return j;
}

Json Av1CdefParams::toJson() const {
  Json j = Json::object();
  j.set("cdef_damping", damping);
  j.set("cdef_bits", bits);
  int n = 1 << bits;
  j.set("cdef_y_pri_strength", intArray(yPriStrength, n));
  j.set("cdef_y_sec_strength", intArray(ySecStrength, n));
  j.set("cdef_uv_pri_strength", intArray(uvPriStrength, n));
  j.set("cdef_uv_sec_strength", intArray(uvSecStrength, n));
  return j;
}

Json Av1LrParams::toJson() const {
  Json j = Json::object();
  Json types = Json::array();
  for (int i = 0; i < 3; ++i) types.push_back(av1RestorationTypeName(frameRestorationType[i]));
  j.set("FrameRestorationType", types);
  j.set("UsesLr", usesLr);
  if (usesLr) {
    j.set("lr_unit_shift", lrUnitShift);
    j.set("lr_uv_shift", lrUvShift);
    j.set("LoopRestorationSize", intArray(loopRestorationSize, 3));
  }
  return j;
}

Json Av1GlobalMotionParams::toJson() const {
  Json j = Json::object();
  for (int ref = kAv1LastFrame; ref <= kAv1AltrefFrame; ++ref) {
    Json g = Json::object();
    g.set("GmType", av1GmTypeName(gmType[ref]));
    if (gmType[ref] != kGmIdentity) {
      Json p = Json::array();
      for (int i = 0; i < 6; ++i) p.push_back(gmParams[ref][i]);
      g.set("gm_params", p);
    }
    j.set(av1RefFrameName(ref), g);
  }
  return j;
}

Json Av1FilmGrainParams::toJson() const {
  Json j = Json::object();
  j.set("apply_grain", applyGrain);
  if (!applyGrain) return j;
  j.set("grain_seed", Json(grainSeed));
  j.set("update_grain", updateGrain);
  if (!updateGrain) {
    j.set("film_grain_params_ref_idx", filmGrainParamsRefIdx);
  }
  j.set("num_y_points", numYPoints);
  j.set("point_y_value", intArray(pointYValue, numYPoints));
  j.set("point_y_scaling", intArray(pointYScaling, numYPoints));
  j.set("chroma_scaling_from_luma", chromaScalingFromLuma);
  j.set("num_cb_points", numCbPoints);
  j.set("point_cb_value", intArray(pointCbValue, numCbPoints));
  j.set("point_cb_scaling", intArray(pointCbScaling, numCbPoints));
  j.set("num_cr_points", numCrPoints);
  j.set("point_cr_value", intArray(pointCrValue, numCrPoints));
  j.set("point_cr_scaling", intArray(pointCrScaling, numCrPoints));
  j.set("grain_scaling_minus_8", grainScalingMinus8);
  j.set("ar_coeff_lag", arCoeffLag);
  int numPosLuma = 2 * arCoeffLag * (arCoeffLag + 1);
  j.set("ar_coeffs_y_plus_128", intArray(arCoeffsYPlus128, numYPoints ? numPosLuma : 0));
  int numPosChroma = numYPoints ? numPosLuma + 1 : numPosLuma;
  j.set("ar_coeffs_cb_plus_128", intArray(arCoeffsCbPlus128, (chromaScalingFromLuma || numCbPoints) ? numPosChroma : 0));
  j.set("ar_coeffs_cr_plus_128", intArray(arCoeffsCrPlus128, (chromaScalingFromLuma || numCrPoints) ? numPosChroma : 0));
  j.set("ar_coeff_shift_minus_6", arCoeffShiftMinus6);
  j.set("grain_scale_shift", grainScaleShift);
  if (numCbPoints) {
    j.set("cb_mult", cbMult);
    j.set("cb_luma_mult", cbLumaMult);
    j.set("cb_offset", cbOffset);
  }
  if (numCrPoints) {
    j.set("cr_mult", crMult);
    j.set("cr_luma_mult", crLumaMult);
    j.set("cr_offset", crOffset);
  }
  j.set("overlap_flag", overlapFlag);
  j.set("clip_to_restricted_range", clipToRestrictedRange);
  return j;
}

Json Av1FrameHeader::toJson() const {
  Json j = Json::object();
  j.set("valid", valid);
  if (!error.empty()) j.set("error", error);
  j.set("temporal_id", temporalId);
  j.set("spatial_id", spatialId);
  j.set("show_existing_frame", showExistingFrame);
  if (showExistingFrame) {
    j.set("frame_to_show_map_idx", frameToShowMapIdx);
    j.set("display_frame_id", Json(displayFrameId));
    if (framePresentationTimePresent) j.set("frame_presentation_time", Json(framePresentationTime));
    j.set("frame_type", Json(strf("%d (%s)", frameType, frameTypeName())));
    j.set("refresh_frame_flags", Json(strf("0x%02X", refreshFrameFlags)));
    j.set("order_hint", Json(orderHint));
    j.set("frame_width", frameWidth);
    j.set("frame_height", frameHeight);
    j.set("film_grain_params", filmGrain.toJson());
    return j;
  }
  j.set("frame_type", Json(strf("%d (%s)", frameType, frameTypeName())));
  j.set("FrameIsIntra", frameIsIntra);
  j.set("show_frame", showFrame);
  j.set("showable_frame", showableFrame);
  if (framePresentationTimePresent) j.set("frame_presentation_time", Json(framePresentationTime));
  j.set("error_resilient_mode", errorResilientMode);
  j.set("disable_cdf_update", disableCdfUpdate);
  j.set("allow_screen_content_tools", allowScreenContentTools);
  j.set("force_integer_mv", forceIntegerMv);
  j.set("current_frame_id", Json(currentFrameId));
  j.set("frame_size_override_flag", frameSizeOverrideFlag);
  j.set("order_hint", Json(orderHint));
  j.set("primary_ref_frame", primaryRefFrame == kAv1PrimaryRefNone ? Json("PRIMARY_REF_NONE") : Json(primaryRefFrame));
  j.set("buffer_removal_time_present_flag", bufferRemovalTimePresent);
  if (bufferRemovalTimePresent) {
    Json arr = Json::array();
    for (uint32_t v : bufferRemovalTime) arr.push_back(v == UINT32_MAX ? Json() : Json(v));
    j.set("buffer_removal_time", arr);
  }
  j.set("refresh_frame_flags", Json(strf("0x%02X", refreshFrameFlags)));
  j.set("ref_order_hint", uintArray(refOrderHint, kAv1NumRefFrames));
  j.set("frame_width", frameWidth);
  j.set("frame_height", frameHeight);
  j.set("UpscaledWidth", upscaledWidth);
  j.set("render_and_frame_size_different", renderAndFrameSizeDifferent);
  j.set("render_width", renderWidth);
  j.set("render_height", renderHeight);
  j.set("use_superres", useSuperres);
  if (useSuperres) j.set("SuperresDenom", superresDenom);
  j.set("MiCols", miCols);
  j.set("MiRows", miRows);
  j.set("allow_intrabc", allowIntrabc);
  if (!frameIsIntra) {
    j.set("frame_refs_short_signaling", frameRefsShortSignaling);
    if (frameRefsShortSignaling) {
      j.set("last_frame_idx", lastFrameIdx);
      j.set("gold_frame_idx", goldFrameIdx);
    }
    j.set("ref_frame_idx", intArray(refFrameIdx, kAv1RefsPerFrame));
    Json refs = Json::object();
    for (int i = 0; i < kAv1RefsPerFrame; ++i) {
      Json r = Json::object();
      r.set("ref_frame_idx", refFrameIdx[i]);
      r.set("OrderHint", Json(orderHints[i + 1]));
      r.set("RefFrameSignBias", refFrameSignBias[i + 1]);
      r.set("found_ref", foundRef[i]);
      refs.set(av1RefFrameName(i + 1), r);
    }
    j.set("references", refs);
    j.set("allow_high_precision_mv", allowHighPrecisionMv);
    j.set("is_filter_switchable", isFilterSwitchable);
    j.set("interpolation_filter", Json(strf("%d (%s)", interpolationFilter, av1InterpolationFilterName(interpolationFilter))));
    j.set("is_motion_mode_switchable", isMotionModeSwitchable);
    j.set("use_ref_frame_mvs", useRefFrameMvs);
    j.set("has_backward_reference", hasBackwardReference);
  }
  j.set("disable_frame_end_update_cdf", disableFrameEndUpdateCdf);
  j.set("tile_info", tileInfo.toJson());
  j.set("quantization_params", quantization.toJson());
  j.set("segmentation_params", segmentation.toJson());
  j.set("delta_q_lf_params", delta.toJson());
  j.set("CodedLossless", codedLossless);
  j.set("AllLossless", allLossless);
  j.set("loop_filter_params", loopFilter.toJson());
  j.set("cdef_params", cdef.toJson());
  j.set("lr_params", lr.toJson());
  j.set("TxMode", av1TxModeName(txMode));
  j.set("reference_select", referenceSelect);
  j.set("skip_mode_present", skipModePresent);
  if (skipModePresent) {
    Json sm = Json::array();
    sm.push_back(av1RefFrameName(skipModeFrame[0]));
    sm.push_back(av1RefFrameName(skipModeFrame[1]));
    j.set("SkipModeFrame", sm);
  }
  j.set("allow_warped_motion", allowWarpedMotion);
  j.set("reduced_tx_set", reducedTxSet);
  j.set("global_motion_params", globalMotion.toJson());
  j.set("film_grain_params", filmGrain.toJson());
  j.set("header_bits", Json(double(headerBits)));
  return j;
}

// ---------------------------------------------------------------- metadata Json

std::string Av1MetadataTimecode::toString() const {
  return strf("%02d:%02d:%02d:%02d", hours, minutes, seconds, nFrames);
}

Json Av1MetadataTimecode::toJson() const {
  Json j = Json::object();
  j.set("counting_type", countingType);
  j.set("full_timestamp_flag", fullTimestampFlag);
  j.set("discontinuity_flag", discontinuityFlag);
  j.set("cnt_dropped_flag", cntDroppedFlag);
  j.set("n_frames", nFrames);
  if (secondsPresent) j.set("seconds_value", seconds);
  if (minutesPresent) j.set("minutes_value", minutes);
  if (hoursPresent) j.set("hours_value", hours);
  j.set("time_offset_length", timeOffsetLength);
  if (timeOffsetLength > 0) j.set("time_offset_value", Json(timeOffsetValue));
  j.set("timecode", toString());
  return j;
}

Json Av1Metadata::toJson() const {
  Json j = Json::object();
  j.set("metadata_type", Json(strf("%d (%s)", metadataType, av1MetadataTypeName(metadataType))));
  j.set("payload_size", Json(double(payloadSize)));
  if (streamOffset >= 0) j.set("offset", Json(double(streamOffset)));
  switch (metadataType) {
    case kAv1MetadataHdrCll: j.set("hdr_cll", cll.toJson()); break;
    case kAv1MetadataHdrMdcv: {
      Json m = mdcv.toJson();
      m.set("primaries_order", "R,G,B");
      j.set("hdr_mdcv", m);
      break;
    }
    case kAv1MetadataScalability: j.set("scalability_mode_idc", scalabilityModeIdc); break;
    case kAv1MetadataItutT35: j.set("itu_t_t35", t35.toJson()); break;
    case kAv1MetadataTimecode: j.set("timecode", timecode.toJson()); break;
    default: break;
  }
  return j;
}

Json Av1TemporalUnitSummary::toJson() const {
  Json j = Json::object();
  j.set("index", Json(double(index)));
  j.set("offset", Json(double(byteOffset)));
  j.set("size", Json(double(sizeBytes)));
  j.set("obu_count", obuCount);
  j.set("frame_count", frameCount);
  j.set("shown_frame_type", shownFrameType >= 0 ? Json(av1FrameTypeName(shownFrameType)) : Json());
  j.set("show_existing", showExisting);
  j.set("base_q_idx", baseQIdx);
  j.set("tile_count", tileCount);
  j.set("superblock_size", superblockSize);
  j.set("has_metadata", hasMetadata);
  if (pts != INT64_MIN) j.set("pts", Json(double(pts)));
  return j;
}

// ---------------------------------------------------------------- sequence header

namespace {

bool parseSequenceHeaderBits(const uint8_t* payload, size_t size, Av1SequenceHeader* out, std::string* err) {
  Av1SequenceHeader s;
  BitReaderCursor br(payload, size);
  s.seqProfile = int(br.f(3));
  s.stillPicture = br.flag();
  s.reducedStillPictureHeader = br.flag();
  if (s.reducedStillPictureHeader) {
    Av1OperatingPoint op;
    op.seqLevelIdx = int(br.f(5));
    s.operatingPoints.push_back(op);
  } else {
    s.timingInfoPresent = br.flag();
    if (s.timingInfoPresent) {
      s.timingInfo.numUnitsInDisplayTick = br.f(32);
      s.timingInfo.timeScale = br.f(32);
      s.timingInfo.equalPictureInterval = br.flag();
      if (s.timingInfo.equalPictureInterval) s.timingInfo.numTicksPerPictureMinus1 = br.uvlc();
      s.decoderModelInfoPresent = br.flag();
      if (s.decoderModelInfoPresent) {
        s.decoderModelInfo.bufferDelayLengthMinus1 = int(br.f(5));
        s.decoderModelInfo.numUnitsInDecodingTick = br.f(32);
        s.decoderModelInfo.bufferRemovalTimeLengthMinus1 = int(br.f(5));
        s.decoderModelInfo.framePresentationTimeLengthMinus1 = int(br.f(5));
      }
    }
    s.initialDisplayDelayPresent = br.flag();
    int cnt = int(br.f(5)) + 1;
    for (int i = 0; i < cnt; ++i) {
      Av1OperatingPoint op;
      op.idc = br.f(12);
      op.seqLevelIdx = int(br.f(5));
      if (op.seqLevelIdx > 7) op.seqTier = int(br.f(1));
      if (s.decoderModelInfoPresent) {
        op.decoderModelPresent = br.flag();
        if (op.decoderModelPresent) {
          int n = s.decoderModelInfo.bufferDelayLengthMinus1 + 1;
          op.decoderBufferDelay = br.f(n);
          op.encoderBufferDelay = br.f(n);
          op.lowDelayModeFlag = br.flag();
        }
      }
      if (s.initialDisplayDelayPresent) {
        op.initialDisplayDelayPresent = br.flag();
        if (op.initialDisplayDelayPresent) op.initialDisplayDelayMinus1 = int(br.f(4));
      }
      s.operatingPoints.push_back(op);
      if (br.overrun()) break;
    }
  }
  if (br.overrun()) {
    if (err) *err = "sequence header truncated (operating points)";
    return false;
  }
  s.frameWidthBits = int(br.f(4)) + 1;
  s.frameHeightBits = int(br.f(4)) + 1;
  s.maxFrameWidth = int(br.f(s.frameWidthBits)) + 1;
  s.maxFrameHeight = int(br.f(s.frameHeightBits)) + 1;
  if (!s.reducedStillPictureHeader) s.frameIdNumbersPresent = br.flag();
  if (s.frameIdNumbersPresent) {
    s.deltaFrameIdLengthMinus2 = int(br.f(4));
    s.additionalFrameIdLengthMinus1 = int(br.f(3));
  }
  s.use128x128Superblock = br.flag();
  s.enableFilterIntra = br.flag();
  s.enableIntraEdgeFilter = br.flag();
  if (s.reducedStillPictureHeader) {
    s.seqForceScreenContentTools = kSelectScreenContentTools;
    s.seqForceIntegerMv = kSelectIntegerMv;
    s.orderHintBits = 0;
  } else {
    s.enableInterintraCompound = br.flag();
    s.enableMaskedCompound = br.flag();
    s.enableWarpedMotion = br.flag();
    s.enableDualFilter = br.flag();
    s.enableOrderHint = br.flag();
    if (s.enableOrderHint) {
      s.enableJntComp = br.flag();
      s.enableRefFrameMvs = br.flag();
    }
    s.seqChooseScreenContentTools = br.flag();
    if (s.seqChooseScreenContentTools) s.seqForceScreenContentTools = kSelectScreenContentTools;
    else s.seqForceScreenContentTools = int(br.f(1));
    if (s.seqForceScreenContentTools > 0) {
      s.seqChooseIntegerMv = br.flag();
      if (s.seqChooseIntegerMv) s.seqForceIntegerMv = kSelectIntegerMv;
      else s.seqForceIntegerMv = int(br.f(1));
    } else {
      s.seqForceIntegerMv = kSelectIntegerMv;
    }
    if (s.enableOrderHint) s.orderHintBits = int(br.f(3)) + 1;
  }
  s.enableSuperres = br.flag();
  s.enableCdef = br.flag();
  s.enableRestoration = br.flag();
  // color_config()
  Av1ColorConfig& c = s.colorConfig;
  c.highBitdepth = br.flag();
  if (s.seqProfile == 2 && c.highBitdepth) {
    c.twelveBit = br.flag();
    c.bitDepth = c.twelveBit ? 12 : 10;
  } else {
    c.bitDepth = c.highBitdepth ? 10 : 8;
  }
  if (s.seqProfile == 1) c.monoChrome = false;
  else c.monoChrome = br.flag();
  c.numPlanes = c.monoChrome ? 1 : 3;
  c.colorDescriptionPresent = br.flag();
  if (c.colorDescriptionPresent) {
    c.colorPrimaries = int(br.f(8));
    c.transferCharacteristics = int(br.f(8));
    c.matrixCoefficients = int(br.f(8));
  }
  if (c.monoChrome) {
    c.colorRange = br.flag();
    c.subsamplingX = 1;
    c.subsamplingY = 1;
    c.chromaSamplePosition = 0;
    c.separateUvDeltaQ = false;
  } else {
    if (c.colorPrimaries == 1 && c.transferCharacteristics == 13 && c.matrixCoefficients == 0) {
      c.colorRange = true;
      c.subsamplingX = 0;
      c.subsamplingY = 0;
    } else {
      c.colorRange = br.flag();
      if (s.seqProfile == 0) {
        c.subsamplingX = 1;
        c.subsamplingY = 1;
      } else if (s.seqProfile == 1) {
        c.subsamplingX = 0;
        c.subsamplingY = 0;
      } else {
        if (c.bitDepth == 12) {
          c.subsamplingX = int(br.f(1));
          c.subsamplingY = c.subsamplingX ? int(br.f(1)) : 0;
        } else {
          c.subsamplingX = 1;
          c.subsamplingY = 0;
        }
      }
      if (c.subsamplingX && c.subsamplingY) c.chromaSamplePosition = int(br.f(2));
    }
    c.separateUvDeltaQ = br.flag();
  }
  s.filmGrainParamsPresent = br.flag();
  if (br.overrun()) {
    if (err) *err = "sequence header truncated";
    return false;
  }
  s.valid = true;
  *out = s;
  return true;
}

}  // namespace

bool Av1Parser::parseSequenceHeader(const uint8_t* payload, size_t size, Av1SequenceHeader* out, std::string* err) const {
  return parseSequenceHeaderBits(payload, size, out, err);
}

bool parseAv1SequenceHeaderObu(const uint8_t* payload, size_t size, Av1SequenceHeader* out) {
  if (!out) return false;
  std::string err;
  Av1SequenceHeader s;
  if (!payload || !parseSequenceHeaderBits(payload, size, &s, &err)) {
    *out = Av1SequenceHeader();
    return false;
  }
  *out = s;
  return true;
}

// ---------------------------------------------------------------- Av1Parser basics

Av1Parser::Av1Parser() { reset(); }

void Av1Parser::reset() {
  if (!formatFixed_) format_ = StreamFormat::Unknown;
  buf_.clear();
  bufOffset_ = 0;
  fed_ = 0;
  ivf_ = IvfFileHeader();
  ivfHeaderDone_ = false;
  seq_ = Av1SequenceHeader();
  haveSeq_ = false;
  for (auto& r : refs_) r = RefSlot();
  for (int ref = 0; ref < kAv1NumRefFrames; ++ref)
    for (int i = 0; i < 6; ++i) prevGmParams_[ref][i] = (i % 3 == 2) ? (1 << kWarpedModelPrecBits) : 0;
  lastFrameHeader_ = Av1FrameHeader();
  frameOpen_ = false;
  pending_ = Av1Picture();
  nextTileNum_ = 0;
  seenFrameHeader_ = false;
  tuOpen_ = false;
  curTu_ = Av1TemporalUnitSummary();
  tus_.clear();
  tuCount_ = 0;
  preamble_.clear();
  lastConsumedEnd_ = 0;
  out_.clear();
  shownCounter_ = 0;
  obuCount_ = 0;
  frameHeaderCount_ = 0;
  metadata_.clear();
  encoder_ = EncoderInfo();
  errors_ = 0;
  lastError_.clear();
}

void Av1Parser::setFormat(StreamFormat f) {
  if (f == StreamFormat::Av1LowOverhead || f == StreamFormat::Av1AnnexB || f == StreamFormat::Ivf) {
    format_ = f;
    formatFixed_ = true;
  } else {
    format_ = StreamFormat::Unknown;
    formatFixed_ = false;
  }
}

void Av1Parser::error(const std::string& msg) {
  ++errors_;
  lastError_ = msg;
}

void Av1Parser::frameError(const std::string& msg) {
  error(msg);
  if (frameOpen_) {
    pending_.info.parseErrors++;
    pending_.info.lastError = msg;
    pending_.info.flags |= kPicParseError;
  }
}

const Av1Metadata* Av1Parser::metadata(int metadataType) const {
  for (const auto& m : metadata_)
    if (m.metadataType == metadataType) return &m;
  return nullptr;
}

bool Av1Parser::popPicture(Av1Picture* out) {
  if (out_.empty()) return false;
  if (out) *out = std::move(out_.front());
  out_.pop_front();
  return true;
}

double Av1Parser::frameRate() const {
  if (haveSeq_ && seq_.timingInfoPresent) {
    double fps = seq_.timingInfo.frameRate();
    if (fps > 0) return fps;
  }
  if (ivf_.valid) return ivf_.frameRate();
  return 0.0;
}

int Av1Parser::width() const {
  if (haveSeq_) return seq_.maxFrameWidth;
  if (lastFrameHeader_.valid) return lastFrameHeader_.upscaledWidth;
  return ivf_.valid ? ivf_.width : 0;
}

int Av1Parser::height() const {
  if (haveSeq_) return seq_.maxFrameHeight;
  if (lastFrameHeader_.valid) return lastFrameHeader_.frameHeight;
  return ivf_.valid ? ivf_.height : 0;
}

// ---------------------------------------------------------------- input handling

void Av1Parser::detectFormat() {
  if (format_ != StreamFormat::Unknown) return;
  StreamFormat fmt = StreamFormat::Unknown;
  CodecId id = detectVideoCodec(buf_.data(), buf_.size(), &fmt);
  if (id == CodecId::AV1 && (fmt == StreamFormat::Ivf || fmt == StreamFormat::Av1AnnexB || fmt == StreamFormat::Av1LowOverhead)) {
    format_ = fmt;
    return;
  }
  if (buf_.size() >= 4 && std::memcmp(buf_.data(), "DKIF", 4) == 0) {
    format_ = StreamFormat::Ivf;
    return;
  }
  // fall back: a plausible OBU header with a size field -> low overhead, else Annex B
  if (!buf_.empty()) {
    uint8_t h = buf_[0];
    int type = (h >> 3) & 0xf;
    bool hasSize = (h & 0x02) != 0;
    bool forbidden = (h & 0x80) != 0;
    if (!forbidden && hasSize && (type == kAv1ObuTemporalDelimiter || type == kAv1ObuSequenceHeader || type == kAv1ObuFrame ||
                                  type == kAv1ObuFrameHeader || type == kAv1ObuMetadata)) {
      format_ = StreamFormat::Av1LowOverhead;
      return;
    }
    format_ = StreamFormat::Av1AnnexB;
  }
}

void Av1Parser::feed(const uint8_t* data, size_t size) {
  if (!data || size == 0) return;
  buf_.insert(buf_.end(), data, data + size);
  fed_ += int64_t(size);
  processBuffer(false);
}

void Av1Parser::flush() {
  processBuffer(true);
  if (!buf_.empty()) {
    // leftover bytes that never formed a complete OBU / temporal unit
    error(strf("%zu trailing bytes could not be parsed", buf_.size()));
    addPreambleBytes(bufOffset_, int64_t(buf_.size()), 0);
    bufOffset_ += int64_t(buf_.size());
    buf_.clear();
  }
  if (frameOpen_) emitPendingFrame(false);
  if (tuOpen_) finishTemporalUnit();
  preamble_.clear();
}

void Av1Parser::processBuffer(bool flushing) {
  if (buf_.empty()) return;
  if (format_ == StreamFormat::Unknown) {
    if (buf_.size() < 64 && !flushing) return;
    detectFormat();
    if (format_ == StreamFormat::Unknown) return;
  }
  size_t consumed = 0;
  switch (format_) {
    case StreamFormat::Ivf: consumed = processIvf(buf_.data(), buf_.size(), bufOffset_, flushing); break;
    case StreamFormat::Av1AnnexB: consumed = processAnnexB(buf_.data(), buf_.size(), bufOffset_, flushing); break;
    default: consumed = processLowOverhead(buf_.data(), buf_.size(), bufOffset_, flushing); break;
  }
  if (consumed > buf_.size()) consumed = buf_.size();
  if (consumed) {
    buf_.erase(buf_.begin(), buf_.begin() + long(consumed));
    bufOffset_ += int64_t(consumed);
  }
}

size_t Av1Parser::processLowOverhead(const uint8_t* d, size_t n, int64_t base, bool flushing) {
  size_t pos = 0;
  while (pos < n) {
    Av1ObuHeader h;
    size_t hb = 0;
    int r = parseObuHeaderEx(d + pos, n - pos, &h, &hb);
    if (r == 0) {
      if (!flushing) break;
      error("truncated OBU header at end of stream");
      addPreambleBytes(base + int64_t(pos), int64_t(n - pos), 0);
      return n;
    }
    if (r < 0 || !h.hasSizeField || h.obuSize > kMaxObuSize) {
      error(r < 0 ? "invalid OBU header" : (!h.hasSizeField ? "OBU without size field in low overhead stream" : "OBU size too large"));
      addPreambleBytes(base + int64_t(pos), 1, 0);
      ++pos;  // resync byte by byte
      continue;
    }
    size_t total = hb + size_t(h.obuSize);
    if (pos + total > n) {
      if (!flushing) break;
      error("truncated OBU at end of stream");
      addPreambleBytes(base + int64_t(pos), int64_t(n - pos), 0);
      return n;
    }
    processObu(d + pos, total, base + int64_t(pos), int64_t(total), true);
    pos += total;
  }
  return pos;
}

size_t Av1Parser::processAnnexB(const uint8_t* d, size_t n, int64_t base, bool flushing) {
  size_t pos = 0;
  while (pos < n) {
    size_t p = pos;
    uint64_t tuSize = 0;
    bool ok = av1ReadLeb128(d, n, &p, &tuSize);
    if (!ok) {
      if (p >= n && n - pos < 8 && !flushing) break;  // leb128 may be incomplete
      error("invalid temporal_unit_size");
      addPreambleBytes(base + int64_t(pos), 1, 0);
      ++pos;
      continue;
    }
    if (tuSize == 0) {
      addPreambleBytes(base + int64_t(pos), int64_t(p - pos), 0);
      pos = p;
      continue;
    }
    if (tuSize > kMaxObuSize) {
      error("temporal_unit_size too large");
      addPreambleBytes(base + int64_t(pos), 1, 0);
      ++pos;
      continue;
    }
    if (p + size_t(tuSize) > n) {
      if (!flushing) break;
      error("truncated temporal unit at end of stream");
      addPreambleBytes(base + int64_t(pos), int64_t(n - pos), 0);
      return n;
    }
    if (frameOpen_) emitPendingFrame(false);
    startTemporalUnit(base + int64_t(pos));
    addPreambleBytes(base + int64_t(pos), int64_t(p - pos), 0);
    processTemporalUnitBytes(d + p, size_t(tuSize), base + int64_t(p), true);
    pos = p + size_t(tuSize);
  }
  return pos;
}

size_t Av1Parser::processIvf(const uint8_t* d, size_t n, int64_t base, bool flushing) {
  size_t pos = 0;
  if (!ivfHeaderDone_) {
    if (n < 32) {
      if (!flushing) return 0;
      error("truncated IVF header");
      return n;
    }
    IvfFileHeader h;
    if (!parseIvfFileHeader(d, n, &h)) {
      error("invalid IVF file header");
      h.headerSize = 32;
    }
    ivf_ = h;
    ivfHeaderDone_ = true;
    size_t hs = size_t(h.headerSize >= 32 ? h.headerSize : 32);
    if (hs > n) {
      if (!flushing) return 0;
      hs = n;
    }
    addPreambleBytes(base, int64_t(hs), 0);
    pos = hs;
  }
  while (pos + 12 <= n) {
    uint32_t frameSize = rd32le(d + pos);
    int64_t pts = int64_t(rd64le(d + pos + 4));
    if (frameSize > kMaxObuSize) {
      error("IVF frame size too large");
      addPreambleBytes(base + int64_t(pos), int64_t(n - pos), 0);
      return n;
    }
    if (pos + 12 + size_t(frameSize) > n) {
      if (!flushing) break;
      error("truncated IVF frame at end of stream");
      addPreambleBytes(base + int64_t(pos), int64_t(n - pos), 0);
      return n;
    }
    if (frameOpen_) emitPendingFrame(false);
    startTemporalUnit(base + int64_t(pos));
    curTu_.pts = pts;
    addPreambleBytes(base + int64_t(pos), 12, 0);
    processTemporalUnitBytes(d + pos + 12, size_t(frameSize), base + int64_t(pos) + 12, false);
    pos += 12 + size_t(frameSize);
  }
  if (flushing && pos < n) {
    error("trailing bytes after last IVF frame");
    addPreambleBytes(base + int64_t(pos), int64_t(n - pos), 0);
    return n;
  }
  return pos;
}

// OBUs of one container delivered temporal unit (IVF frame payload = low overhead OBUs; Annex B = frame units).
void Av1Parser::processTemporalUnitBytes(const uint8_t* d, size_t n, int64_t base, bool annexB) {
  size_t pos = 0;
  if (!annexB) {
    while (pos < n) {
      Av1ObuHeader h;
      size_t hb = 0;
      int r = parseObuHeaderEx(d + pos, n - pos, &h, &hb);
      if (r != 1 || h.obuSize > kMaxObuSize) {
        error(r == 0 ? "truncated OBU header in temporal unit" : "invalid OBU header in temporal unit");
        addPreambleBytes(base + int64_t(pos), int64_t(n - pos), 0);
        return;
      }
      size_t total;
      if (h.hasSizeField) {
        total = hb + size_t(h.obuSize);
        if (pos + total > n) {
          error("OBU exceeds temporal unit");
          addPreambleBytes(base + int64_t(pos), int64_t(n - pos), 0);
          return;
        }
      } else {
        total = n - pos;  // last OBU without size field extends to the end of the temporal unit
      }
      processObu(d + pos, total, base + int64_t(pos), int64_t(total), true);
      pos += total;
    }
    return;
  }
  // Annex B: frame_unit_size, then obu_length delimited OBUs
  while (pos < n) {
    size_t p = pos;
    uint64_t fuSize = 0;
    if (!av1ReadLeb128(d, n, &p, &fuSize) || p + fuSize > n) {
      error("invalid frame_unit_size");
      addPreambleBytes(base + int64_t(pos), int64_t(n - pos), 0);
      return;
    }
    addPreambleBytes(base + int64_t(pos), int64_t(p - pos), 0);
    size_t fuEnd = p + size_t(fuSize);
    pos = p;
    while (pos < fuEnd) {
      size_t q = pos;
      uint64_t obuLen = 0;
      if (!av1ReadLeb128(d, fuEnd, &q, &obuLen) || q + obuLen > fuEnd || obuLen == 0) {
        error("invalid obu_length");
        addPreambleBytes(base + int64_t(pos), int64_t(fuEnd - pos), 0);
        pos = fuEnd;
        break;
      }
      processObu(d + q, size_t(obuLen), base + int64_t(q), int64_t(q - pos) + int64_t(obuLen), false);
      pos = q + size_t(obuLen);
    }
    pos = fuEnd;
  }
}

void Av1Parser::addPreambleBytes(int64_t offset, int64_t bytes, int obuCount) {
  if (bytes <= 0 && obuCount == 0) return;
  if (frameOpen_) {
    // between a frame header and its tile groups: attribute to the pending frame
    pending_.info.sizeBytes += bytes;
    pending_.frameDataBytes += bytes;
    pending_.info.nalCount += obuCount;
  } else {
    if (preamble_.offset < 0) preamble_.offset = offset;
    preamble_.bytes += bytes;
    preamble_.obuCount += obuCount;
  }
  if (tuOpen_) curTu_.obuCount += obuCount;
  if (offset + bytes > lastConsumedEnd_) lastConsumedEnd_ = offset + bytes;
}

void Av1Parser::startTemporalUnit(int64_t offset) {
  if (tuOpen_) finishTemporalUnit();
  tuOpen_ = true;
  curTu_ = Av1TemporalUnitSummary();
  curTu_.index = tuCount_;
  curTu_.byteOffset = offset;
  curTu_.superblockSize = haveSeq_ ? seq_.superblockSize() : 0;
  if (lastConsumedEnd_ < offset) lastConsumedEnd_ = offset;
}

void Av1Parser::finishTemporalUnit() {
  if (!tuOpen_) return;
  curTu_.sizeBytes = lastConsumedEnd_ - curTu_.byteOffset;
  if (curTu_.sizeBytes < 0) curTu_.sizeBytes = 0;
  if (tus_.size() < kMaxTemporalUnitSummaries) tus_.push_back(curTu_);
  ++tuCount_;
  tuOpen_ = false;
}

// ---------------------------------------------------------------- OBU dispatch

void Av1Parser::processObu(const uint8_t* data, size_t size, int64_t streamOffset, int64_t streamBytes, bool sizeKnown) {
  (void)sizeKnown;
  Av1ObuHeader h;
  size_t hb = 0;
  if (parseObuHeaderEx(data, size, &h, &hb) != 1) {
    error("invalid OBU header");
    addPreambleBytes(streamOffset, streamBytes, 1);
    return;
  }
  size_t payloadSize = size - hb;
  if (h.hasSizeField) {
    if (h.obuSize > payloadSize) {
      error("obu_size exceeds available bytes");
    } else {
      payloadSize = size_t(h.obuSize);
    }
  }
  const uint8_t* payload = data + hb;
  ++obuCount_;
  const int64_t obuEnd = streamOffset + streamBytes;

  switch (h.type) {
    case kAv1ObuTemporalDelimiter: {
      if (frameOpen_) emitPendingFrame(false);
      seenFrameHeader_ = false;
      // a container (IVF / Annex B) may already have opened this temporal unit
      bool freshContainerTu = tuOpen_ && curTu_.obuCount == 0 && curTu_.frameCount == 0;
      if (!freshContainerTu) startTemporalUnit(streamOffset);  // closes the previous TU before this OBU is counted
      addPreambleBytes(streamOffset, streamBytes, 1);
      return;
    }
    case kAv1ObuSequenceHeader: {
      if (!tuOpen_) startTemporalUnit(streamOffset);
      Av1SequenceHeader s;
      std::string err;
      if (parseSequenceHeader(payload, payloadSize, &s, &err)) {
        seq_ = s;
        haveSeq_ = true;
        curTu_.superblockSize = seq_.superblockSize();
      } else {
        error("sequence header: " + err);
      }
      addPreambleBytes(streamOffset, streamBytes, 1);
      return;
    }
    case kAv1ObuFrameHeader:
    case kAv1ObuRedundantFrameHeader:
    case kAv1ObuFrame: {
      if (!tuOpen_) startTemporalUnit(streamOffset);
      if (h.type == kAv1ObuRedundantFrameHeader && (frameOpen_ || seenFrameHeader_)) {
        // frame_header_copy(): identical to the active frame header, nothing new
        addPreambleBytes(streamOffset, streamBytes, 1);
        return;
      }
      if (frameOpen_) emitPendingFrame(false);
      if (!haveSeq_) {
        error("frame header before sequence header");
        addPreambleBytes(streamOffset, streamBytes, 1);
        return;
      }
      if (obuEnd > lastConsumedEnd_) lastConsumedEnd_ = obuEnd;
      BitReaderCursor br(payload, payloadSize);
      Av1FrameHeader fh;
      fh.temporalId = h.temporalId;
      fh.spatialId = h.spatialId;
      bool ok = parseUncompressedHeader(br, h, &fh);
      fh.headerBits = br.bitPos();
      lastFrameHeader_ = fh;
      ++frameHeaderCount_;
      beginFrame(fh, h, streamOffset, streamBytes);
      if (!ok) {
        frameError(fh.error.empty() ? "uncompressed_header parse error" : fh.error);
        emitPendingFrame(false);
        return;
      }
      if (fh.showExistingFrame) {
        updateReferences(fh);
        emitPendingFrame(true);
        seenFrameHeader_ = false;
        return;
      }
      updateReferences(fh);
      if (h.type == kAv1ObuFrame) {
        br.byteAlign();
        size_t hdrBytes = br.bytePos();
        if (hdrBytes > payloadSize) {
          frameError("frame header exceeds OBU_FRAME payload");
          emitPendingFrame(false);
          return;
        }
        bool done = false;
        pending_.tileGroupCount++;
        parseTileGroup(payload + hdrBytes, payloadSize - hdrBytes, &pending_, &done);
        if (done) emitPendingFrame(true);
        else seenFrameHeader_ = true;
      } else {
        seenFrameHeader_ = true;
      }
      return;
    }
    case kAv1ObuTileGroup: {
      if (!frameOpen_) {
        error("tile group without frame header");
        addPreambleBytes(streamOffset, streamBytes, 1);
        return;
      }
      pending_.info.sizeBytes += streamBytes;
      pending_.frameDataBytes += streamBytes;
      pending_.info.nalCount++;
      pending_.tileGroupCount++;
      if (tuOpen_) curTu_.obuCount++;
      if (obuEnd > lastConsumedEnd_) lastConsumedEnd_ = obuEnd;
      bool done = false;
      parseTileGroup(payload, payloadSize, &pending_, &done);
      if (done) emitPendingFrame(true);
      return;
    }
    case kAv1ObuMetadata: {
      if (!tuOpen_) startTemporalUnit(streamOffset);
      parseMetadata(payload, payloadSize, streamOffset);
      curTu_.hasMetadata = true;
      addPreambleBytes(streamOffset, streamBytes, 1);
      return;
    }
    case kAv1ObuTileList:
    case kAv1ObuPadding:
    default:
      if (!tuOpen_) startTemporalUnit(streamOffset);
      addPreambleBytes(streamOffset, streamBytes, 1);
      return;
  }
}

// ---------------------------------------------------------------- pending frame / emission

void Av1Parser::beginFrame(const Av1FrameHeader& fh, const Av1ObuHeader& obu, int64_t streamOffset, int64_t streamBytes) {
  pending_ = Av1Picture();
  pending_.frameHeader = fh;
  pending_.frameHeaderOffset = streamOffset;
  pending_.frameDataBytes = streamBytes;
  pending_.fromFrameObu = obu.type == kAv1ObuFrame;
  pending_.temporalUnitIndex = int(tuOpen_ ? curTu_.index : tuCount_);
  nextTileNum_ = 0;
  frameOpen_ = true;
  if (tuOpen_) curTu_.obuCount++;

  PictureInfo& info = pending_.info;
  info.sizeBytes = streamBytes;
  info.nalCount = 1;
  info.temporalId = fh.temporalId;
  info.pocValid = seq_.enableOrderHint;
  info.poc = int32_t(fh.orderHint);
  info.isShown = fh.showFrame || fh.showExistingFrame;
  if (fh.errorResilientMode) info.flags |= kPicErrorResilient;
  if (!fh.error.empty()) {
    info.parseErrors++;
    info.lastError = fh.error;
    info.flags |= kPicParseError;
  }
  int ft = fh.frameType;
  if (fh.showExistingFrame) {
    const RefSlot& slot = refs_[fh.frameToShowMapIdx & 7];
    info.flags |= kPicShowExisting;
    if (ft == kAv1KeyFrame) {
      info.type = mats::PictureType::I;
      info.flags |= kPicKeyFrame | kPicClosedGopStart;
      info.isKeyFrame = true;
    } else if (ft == kAv1IntraOnlyFrame) {
      info.type = mats::PictureType::I;
      info.flags |= kPicIntraOnly;
    } else {
      info.type = mats::PictureType::P;
      if (ft == kAv1SwitchFrame) info.flags |= kPicSwitch;
    }
    info.isIrap = info.isKeyFrame;
    info.isReference = fh.refreshFrameFlags != 0;
    info.width = slot.upscaledWidth;
    info.height = slot.frameHeight;
    info.qpMin = info.qpMax = slot.baseQIdx;
    info.qpAvg = slot.baseQIdx;
    info.codecTypeName = "SHOW_EXISTING_FRAME";
  } else {
    switch (ft) {
      case kAv1KeyFrame:
        info.type = mats::PictureType::I;
        info.flags |= kPicKeyFrame;
        if (fh.showFrame) info.flags |= kPicClosedGopStart;
        info.isKeyFrame = true;
        break;
      case kAv1IntraOnlyFrame:
        info.type = mats::PictureType::I;
        info.flags |= kPicIntraOnly;
        break;
      case kAv1SwitchFrame:
        info.type = mats::PictureType::P;
        info.flags |= kPicSwitch;
        break;
      default:
        info.type = fh.hasBackwardReference ? mats::PictureType::B : mats::PictureType::P;
        break;
    }
    if (!fh.showFrame) info.flags |= kPicHidden;
    info.isIrap = info.isKeyFrame;
    info.isReference = fh.refreshFrameFlags != 0;
    info.width = fh.upscaledWidth;
    info.height = fh.frameHeight;
    info.tileCount = fh.tileInfo.numTiles();
    info.sliceCount = info.tileCount;
    info.qpMin = info.qpMax = fh.quantization.baseQIdx;
    info.qpAvg = fh.quantization.baseQIdx;
    info.codecTypeName = fh.frameTypeName();
  }
}

void Av1Parser::emitPendingFrame(bool complete) {
  if (!frameOpen_) return;
  Av1Picture pic = std::move(pending_);
  pending_ = Av1Picture();
  frameOpen_ = false;
  seenFrameHeader_ = false;
  pic.complete = complete;
  PictureInfo& info = pic.info;
  if (!complete) {
    info.flags |= kPicParseError;
    if (pic.frameHeader.valid) {
      info.parseErrors++;
      info.lastError = "incomplete frame (missing tile groups)";
      if (!pic.frameHeader.showExistingFrame) error(info.lastError);
    } else if (info.parseErrors == 0) {
      info.parseErrors++;
      info.lastError = pic.frameHeader.error.empty() ? "frame header error" : pic.frameHeader.error;
    }
  }
  // attribute the preamble (TD / sequence header / metadata / container framing)
  if (preamble_.offset >= 0) {
    info.byteOffset = preamble_.offset;
    info.sizeBytes += preamble_.bytes;
    info.nalCount += preamble_.obuCount;
  } else {
    info.byteOffset = pic.frameHeaderOffset;
  }
  if (preamble_.hasMetadata) info.hasSei = true;
  if (preamble_.hasHdr) info.hasHdrMetadata = true;
  if (preamble_.hasCc) {
    info.hasCcData = true;
    info.ccPairCount += preamble_.ccPairs;
  }
  if (info.isShown && tuOpen_ && curTu_.pts != INT64_MIN) info.pts = curTu_.pts;  // IVF frame timestamp
  preamble_.clear();
  if (info.isShown) {
    info.displayIndex = shownCounter_++;
  } else {
    info.displayIndex = -1;
  }
  // temporal unit summary
  if (tuOpen_) {
    curTu_.frameCount++;
    if (info.isShown) {
      curTu_.shownFrameType = pic.frameHeader.frameType;
      curTu_.showExisting = pic.frameHeader.showExistingFrame;
      curTu_.baseQIdx = info.qpMin;
      curTu_.tileCount = info.tileCount;
    } else if (curTu_.tileCount == 0) {
      curTu_.tileCount = info.tileCount;
    }
    curTu_.superblockSize = haveSeq_ ? seq_.superblockSize() : 0;
  }
  out_.push_back(std::move(pic));
}

// ---------------------------------------------------------------- tile group

bool Av1Parser::parseTileGroup(const uint8_t* payload, size_t size, Av1Picture* pic, bool* frameDone) {
  *frameDone = false;
  const Av1FrameHeader& fh = pic->frameHeader;
  int numTiles = fh.tileInfo.numTiles();
  if (numTiles < 1) numTiles = 1;
  BitReaderCursor br(payload, size);
  bool startEndPresent = false;
  int tgStart = 0, tgEnd = numTiles - 1;
  if (numTiles > 1) startEndPresent = br.flag();
  if (numTiles > 1 && startEndPresent) {
    int tileBits = fh.tileInfo.tileColsLog2 + fh.tileInfo.tileRowsLog2;
    tgStart = int(br.f(tileBits));
    tgEnd = int(br.f(tileBits));
  }
  br.byteAlign();
  size_t hdrBytes = br.bytePos();
  if (br.overrun() || hdrBytes > size) {
    frameError("tile group header truncated");
    *frameDone = true;
    return false;
  }
  if (tgStart != nextTileNum_) frameError(strf("tile group starts at tile %d, expected %d", tgStart, nextTileNum_));
  if (tgEnd < tgStart || tgEnd >= numTiles) {
    frameError("invalid tg_end");
    *frameDone = true;
    return false;
  }
  size_t pos = hdrBytes;
  size_t sz = size - hdrBytes;
  int tileSizeBytes = fh.tileInfo.tileSizeBytes;
  for (int tileNum = tgStart; tileNum <= tgEnd; ++tileNum) {
    bool last = tileNum == tgEnd;
    uint32_t tileSize = 0;
    if (last) {
      tileSize = uint32_t(sz);
    } else {
      if (size_t(tileSizeBytes) > sz) {
        frameError("tile size field truncated");
        *frameDone = true;
        return false;
      }
      uint32_t v = 0;
      for (int i = 0; i < tileSizeBytes; ++i) v |= uint32_t(payload[pos + size_t(i)]) << (8 * i);
      tileSize = v + 1;
      pos += size_t(tileSizeBytes);
      sz -= size_t(tileSizeBytes);
      if (tileSize > sz) {
        frameError("tile size exceeds tile group");
        pic->tileSizes.push_back(uint32_t(sz));
        *frameDone = true;
        return false;
      }
      sz -= tileSize;
    }
    pic->tileSizes.push_back(tileSize);
    pos += tileSize;
  }
  nextTileNum_ = tgEnd + 1;
  *frameDone = tgEnd == numTiles - 1;
  return true;
}

// ---------------------------------------------------------------- metadata

void Av1Parser::parseMetadata(const uint8_t* payload, size_t size, int64_t streamOffset) {
  size_t pos = 0;
  uint64_t type = 0;
  if (!av1ReadLeb128(payload, size, &pos, &type)) {
    error("metadata OBU: invalid metadata_type");
    return;
  }
  Av1Metadata m;
  m.metadataType = int(type > 0x7fffffff ? 0x7fffffff : type);
  m.streamOffset = streamOffset;
  m.payloadSize = size - pos;
  const uint8_t* d = payload + pos;
  size_t n = size - pos;
  BitReaderCursor br(d, n);
  bool hdr = false, cc = false;
  int ccPairs = 0;
  switch (m.metadataType) {
    case kAv1MetadataHdrCll:
      m.cll.present = true;
      m.cll.maxContentLightLevel = uint16_t(br.f(16));
      m.cll.maxPicAverageLightLevel = uint16_t(br.f(16));
      hdr = true;
      break;
    case kAv1MetadataHdrMdcv: {
      m.mdcv.present = true;
      for (int i = 0; i < 3; ++i) {
        uint32_t x = br.f(16), y = br.f(16);
        m.mdcv.primariesX[i] = uint16_t((uint64_t(x) * 50000 + 32768) / 65536);
        m.mdcv.primariesY[i] = uint16_t((uint64_t(y) * 50000 + 32768) / 65536);
      }
      uint32_t wx = br.f(16), wy = br.f(16);
      m.mdcv.whitePointX = uint16_t((uint64_t(wx) * 50000 + 32768) / 65536);
      m.mdcv.whitePointY = uint16_t((uint64_t(wy) * 50000 + 32768) / 65536);
      uint64_t lmax = br.f(32);  // 24.8 fixed point cd/m2
      uint64_t lmin = br.f(32);  // 18.14 fixed point cd/m2
      uint64_t maxU = (lmax * 10000 + 128) / 256;
      uint64_t minU = (lmin * 10000 + 8192) / 16384;
      m.mdcv.maxLuminance = uint32_t(maxU > 0xFFFFFFFFull ? 0xFFFFFFFFull : maxU);
      m.mdcv.minLuminance = uint32_t(minU > 0xFFFFFFFFull ? 0xFFFFFFFFull : minU);
      hdr = true;
      break;
    }
    case kAv1MetadataScalability:
      m.scalabilityModeIdc = int(br.f(8));
      break;
    case kAv1MetadataItutT35: {
      m.t35 = parseT35UserData(d, n);
      if (m.t35.hasCcData) {
        cc = true;
        ccPairs = m.t35.ccCount;
      }
      if (m.t35.hdr10Plus || m.t35.dolbyVisionRpu) hdr = true;
      break;
    }
    case kAv1MetadataTimecode: {
      Av1MetadataTimecode& t = m.timecode;
      t.present = true;
      t.countingType = int(br.f(5));
      t.fullTimestampFlag = br.flag();
      t.discontinuityFlag = br.flag();
      t.cntDroppedFlag = br.flag();
      t.nFrames = int(br.f(9));
      if (t.fullTimestampFlag) {
        t.secondsPresent = t.minutesPresent = t.hoursPresent = true;
        t.seconds = int(br.f(6));
        t.minutes = int(br.f(6));
        t.hours = int(br.f(5));
      } else {
        t.secondsPresent = br.flag();
        if (t.secondsPresent) {
          t.seconds = int(br.f(6));
          t.minutesPresent = br.flag();
          if (t.minutesPresent) {
            t.minutes = int(br.f(6));
            t.hoursPresent = br.flag();
            if (t.hoursPresent) t.hours = int(br.f(5));
          }
        }
      }
      t.timeOffsetLength = int(br.f(5));
      if (t.timeOffsetLength > 0) t.timeOffsetValue = br.f(t.timeOffsetLength);
      break;
    }
    default: {
      // unregistered / private: keep printable text as encoder signature if it looks like one
      std::string text = printableText(d, n, 1024);
      if (text.size() >= 8 && !encoder_.present) {
        EncoderInfo e = parseEncoderInfoText(text);
        if (!e.name.empty()) encoder_ = e;
      }
      break;
    }
  }
  if (br.overrun()) error(strf("metadata OBU type %d truncated", m.metadataType));
  bool replaced = false;
  for (auto& existing : metadata_) {
    if (existing.metadataType == m.metadataType) {
      existing = m;
      replaced = true;
      break;
    }
  }
  if (!replaced) metadata_.push_back(m);
  // flags for the next (or the pending) frame
  if (frameOpen_) {
    pending_.info.hasSei = true;
    if (hdr) pending_.info.hasHdrMetadata = true;
    if (cc) {
      pending_.info.hasCcData = true;
      pending_.info.ccPairCount += ccPairs;
    }
  } else {
    preamble_.hasMetadata = true;
    if (hdr) preamble_.hasHdr = true;
    if (cc) {
      preamble_.hasCc = true;
      preamble_.ccPairs += ccPairs;
    }
  }
}

// ---------------------------------------------------------------- uncompressed header

int Av1Parser::getRelativeDist(uint32_t a, uint32_t b) const {
  if (!seq_.enableOrderHint || seq_.orderHintBits <= 0) return 0;
  int diff = int(a) - int(b);
  int m = 1 << (seq_.orderHintBits - 1);
  diff = (diff & (m - 1)) - (diff & m);
  return diff;
}

void Av1Parser::setupPastIndependence(Av1FrameHeader* fh) {
  for (int i = 0; i < kAv1MaxSegments; ++i)
    for (int j = 0; j < kAv1SegLvlMax; ++j) {
      fh->segmentation.featureData[i][j] = 0;
      fh->segmentation.featureEnabled[i][j] = false;
    }
  for (int ref = 0; ref < kAv1NumRefFrames; ++ref)
    for (int i = 0; i < 6; ++i) prevGmParams_[ref][i] = (i % 3 == 2) ? (1 << kWarpedModelPrecBits) : 0;
  fh->loopFilter.deltaEnabled = true;
  static const int kDefaults[kAv1NumRefFrames] = {1, 0, 0, 0, -1, 0, -1, -1};
  for (int i = 0; i < kAv1NumRefFrames; ++i) fh->loopFilter.refDeltas[i] = kDefaults[i];
  fh->loopFilter.modeDeltas[0] = fh->loopFilter.modeDeltas[1] = 0;
}

void Av1Parser::loadPrevious(Av1FrameHeader* fh) {
  int prevFrame = fh->refFrameIdx[fh->primaryRefFrame & 7];
  const RefSlot& slot = refs_[prevFrame & 7];
  for (int ref = 0; ref < kAv1NumRefFrames; ++ref)
    for (int i = 0; i < 6; ++i) prevGmParams_[ref][i] = slot.gmParams[ref][i];
  for (int i = 0; i < kAv1NumRefFrames; ++i) fh->loopFilter.refDeltas[i] = slot.lfRefDeltas[i];
  fh->loopFilter.modeDeltas[0] = slot.lfModeDeltas[0];
  fh->loopFilter.modeDeltas[1] = slot.lfModeDeltas[1];
  for (int i = 0; i < kAv1MaxSegments; ++i)
    for (int j = 0; j < kAv1SegLvlMax; ++j) {
      fh->segmentation.featureEnabled[i][j] = slot.featureEnabled[i][j];
      fh->segmentation.featureData[i][j] = slot.featureData[i][j];
    }
}

void Av1Parser::parseSuperresParams(BitReaderCursor& br, Av1FrameHeader* fh) {
  fh->useSuperres = seq_.enableSuperres ? br.flag() : false;
  if (fh->useSuperres) {
    int codedDenom = int(br.f(kSuperresDenomBits));
    fh->superresDenom = codedDenom + kSuperresDenomMin;
  } else {
    fh->superresDenom = kSuperresNum;
  }
  fh->upscaledWidth = fh->frameWidth;
  fh->frameWidth = (fh->upscaledWidth * kSuperresNum + (fh->superresDenom / 2)) / fh->superresDenom;
  // compute_image_size()
  fh->miCols = 2 * ((fh->frameWidth + 7) >> 3);
  fh->miRows = 2 * ((fh->frameHeight + 7) >> 3);
}

void Av1Parser::parseFrameSize(BitReaderCursor& br, Av1FrameHeader* fh) {
  if (fh->frameSizeOverrideFlag) {
    fh->frameWidth = int(br.f(seq_.frameWidthBits)) + 1;
    fh->frameHeight = int(br.f(seq_.frameHeightBits)) + 1;
  } else {
    fh->frameWidth = seq_.maxFrameWidth;
    fh->frameHeight = seq_.maxFrameHeight;
  }
  parseSuperresParams(br, fh);
}

void Av1Parser::parseRenderSize(BitReaderCursor& br, Av1FrameHeader* fh) {
  fh->renderAndFrameSizeDifferent = br.flag();
  if (fh->renderAndFrameSizeDifferent) {
    fh->renderWidth = int(br.f(16)) + 1;
    fh->renderHeight = int(br.f(16)) + 1;
  } else {
    fh->renderWidth = fh->upscaledWidth;
    fh->renderHeight = fh->frameHeight;
  }
}

void Av1Parser::parseFrameSizeWithRefs(BitReaderCursor& br, Av1FrameHeader* fh) {
  bool found = false;
  for (int i = 0; i < kAv1RefsPerFrame; ++i) {
    fh->foundRef[i] = br.flag();
    if (fh->foundRef[i]) {
      const RefSlot& slot = refs_[fh->refFrameIdx[i] & 7];
      fh->upscaledWidth = slot.upscaledWidth;
      fh->frameWidth = fh->upscaledWidth;
      fh->frameHeight = slot.frameHeight;
      fh->renderWidth = slot.renderWidth;
      fh->renderHeight = slot.renderHeight;
      found = true;
      break;
    }
  }
  if (!found) {
    parseFrameSize(br, fh);
    parseRenderSize(br, fh);
  } else {
    parseSuperresParams(br, fh);
  }
}

void Av1Parser::setFrameRefs(Av1FrameHeader* fh) {
  for (int i = 0; i < kAv1RefsPerFrame; ++i) fh->refFrameIdx[i] = -1;
  fh->refFrameIdx[kAv1LastFrame - kAv1LastFrame] = fh->lastFrameIdx;
  fh->refFrameIdx[kAv1GoldenFrame - kAv1LastFrame] = fh->goldFrameIdx;
  bool usedFrame[kAv1NumRefFrames] = {};
  usedFrame[fh->lastFrameIdx & 7] = true;
  usedFrame[fh->goldFrameIdx & 7] = true;
  int curFrameHint = 1 << (seq_.orderHintBits > 0 ? seq_.orderHintBits - 1 : 0);
  int shiftedOrderHints[kAv1NumRefFrames];
  for (int i = 0; i < kAv1NumRefFrames; ++i)
    shiftedOrderHints[i] = curFrameHint + getRelativeDist(refs_[i].orderHint, fh->orderHint);
  // find_latest_backward
  {
    int ref = -1, latest = 0;
    for (int i = 0; i < kAv1NumRefFrames; ++i) {
      int hint = shiftedOrderHints[i];
      if (!usedFrame[i] && hint >= curFrameHint && (ref < 0 || hint >= latest)) {
        ref = i;
        latest = hint;
      }
    }
    if (ref >= 0) {
      fh->refFrameIdx[kAv1AltrefFrame - kAv1LastFrame] = ref;
      usedFrame[ref] = true;
    }
  }
  // find_earliest_backward (BWDREF, then ALTREF2)
  for (int pass = 0; pass < 2; ++pass) {
    int ref = -1, earliest = 0;
    for (int i = 0; i < kAv1NumRefFrames; ++i) {
      int hint = shiftedOrderHints[i];
      if (!usedFrame[i] && hint >= curFrameHint && (ref < 0 || hint < earliest)) {
        ref = i;
        earliest = hint;
      }
    }
    if (ref >= 0) {
      fh->refFrameIdx[(pass == 0 ? kAv1BwdrefFrame : kAv1Altref2Frame) - kAv1LastFrame] = ref;
      usedFrame[ref] = true;
    }
  }
  static const int kRefFrameList[kAv1RefsPerFrame - 2] = {kAv1Last2Frame, kAv1Last3Frame, kAv1BwdrefFrame, kAv1Altref2Frame, kAv1AltrefFrame};
  for (int k = 0; k < kAv1RefsPerFrame - 2; ++k) {
    int refFrame = kRefFrameList[k];
    if (fh->refFrameIdx[refFrame - kAv1LastFrame] < 0) {
      // find_latest_forward
      int ref = -1, latest = 0;
      for (int i = 0; i < kAv1NumRefFrames; ++i) {
        int hint = shiftedOrderHints[i];
        if (!usedFrame[i] && hint < curFrameHint && (ref < 0 || hint >= latest)) {
          ref = i;
          latest = hint;
        }
      }
      if (ref >= 0) {
        fh->refFrameIdx[refFrame - kAv1LastFrame] = ref;
        usedFrame[ref] = true;
      }
    }
  }
  int ref = -1, earliest = 0;
  for (int i = 0; i < kAv1NumRefFrames; ++i) {
    int hint = shiftedOrderHints[i];
    if (ref < 0 || hint < earliest) {
      ref = i;
      earliest = hint;
    }
  }
  for (int i = 0; i < kAv1RefsPerFrame; ++i)
    if (fh->refFrameIdx[i] < 0) fh->refFrameIdx[i] = ref;
}

void Av1Parser::parseTileInfo(BitReaderCursor& br, Av1FrameHeader* fh) {
  Av1TileInfo& t = fh->tileInfo;
  t = Av1TileInfo();
  bool sb128 = seq_.use128x128Superblock;
  int sbCols = sb128 ? ((fh->miCols + 31) >> 5) : ((fh->miCols + 15) >> 4);
  int sbRows = sb128 ? ((fh->miRows + 31) >> 5) : ((fh->miRows + 15) >> 4);
  int sbShift = sb128 ? 5 : 4;
  int sbSize = sbShift + 2;
  int maxTileWidthSb = kMaxTileWidth >> sbSize;
  int maxTileAreaSb = kMaxTileArea >> (2 * sbSize);
  int minLog2TileCols = tileLog2(maxTileWidthSb, sbCols);
  int maxLog2TileCols = tileLog2(1, std::min(sbCols, kMaxTileCols));
  int maxLog2TileRows = tileLog2(1, std::min(sbRows, kMaxTileRows));
  int minLog2Tiles = std::max(minLog2TileCols, tileLog2(maxTileAreaSb, sbRows * sbCols));
  t.sbCols = sbCols;
  t.sbRows = sbRows;
  t.uniformTileSpacing = br.flag();
  if (t.uniformTileSpacing) {
    t.tileColsLog2 = minLog2TileCols;
    while (t.tileColsLog2 < maxLog2TileCols) {
      if (br.flag()) ++t.tileColsLog2;
      else break;
      if (br.overrun()) break;
    }
    int tileWidthSb = (sbCols + (1 << t.tileColsLog2) - 1) >> t.tileColsLog2;
    if (tileWidthSb < 1) tileWidthSb = 1;
    int i = 0;
    for (int startSb = 0; startSb < sbCols && i < kMaxTileCols; startSb += tileWidthSb) {
      t.miColStarts.push_back(startSb << sbShift);
      t.tileWidthsSb.push_back(std::min(tileWidthSb, sbCols - startSb));
      ++i;
    }
    t.miColStarts.push_back(fh->miCols);
    t.tileCols = i;
    int minLog2TileRows = std::max(minLog2Tiles - t.tileColsLog2, 0);
    t.tileRowsLog2 = minLog2TileRows;
    while (t.tileRowsLog2 < maxLog2TileRows) {
      if (br.flag()) ++t.tileRowsLog2;
      else break;
      if (br.overrun()) break;
    }
    int tileHeightSb = (sbRows + (1 << t.tileRowsLog2) - 1) >> t.tileRowsLog2;
    if (tileHeightSb < 1) tileHeightSb = 1;
    i = 0;
    for (int startSb = 0; startSb < sbRows && i < kMaxTileRows; startSb += tileHeightSb) {
      t.miRowStarts.push_back(startSb << sbShift);
      t.tileHeightsSb.push_back(std::min(tileHeightSb, sbRows - startSb));
      ++i;
    }
    t.miRowStarts.push_back(fh->miRows);
    t.tileRows = i;
  } else {
    int widestTileSb = 0;
    int startSb = 0;
    int i = 0;
    for (; startSb < sbCols && i < kMaxTileCols; ++i) {
      t.miColStarts.push_back(startSb << sbShift);
      int maxWidth = std::min(sbCols - startSb, maxTileWidthSb);
      int sizeSb = int(br.ns(uint32_t(maxWidth))) + 1;
      t.tileWidthsSb.push_back(sizeSb);
      widestTileSb = std::max(sizeSb, widestTileSb);
      startSb += sizeSb;
      if (br.overrun()) break;
    }
    t.miColStarts.push_back(fh->miCols);
    t.tileCols = i;
    t.tileColsLog2 = tileLog2(1, t.tileCols);
    if (minLog2Tiles > 0) maxTileAreaSb = (sbRows * sbCols) >> (minLog2Tiles + 1);
    else maxTileAreaSb = sbRows * sbCols;
    int maxTileHeightSb = std::max(maxTileAreaSb / std::max(widestTileSb, 1), 1);
    startSb = 0;
    i = 0;
    for (; startSb < sbRows && i < kMaxTileRows; ++i) {
      t.miRowStarts.push_back(startSb << sbShift);
      int maxHeight = std::min(sbRows - startSb, maxTileHeightSb);
      int sizeSb = int(br.ns(uint32_t(maxHeight))) + 1;
      t.tileHeightsSb.push_back(sizeSb);
      startSb += sizeSb;
      if (br.overrun()) break;
    }
    t.miRowStarts.push_back(fh->miRows);
    t.tileRows = i;
    t.tileRowsLog2 = tileLog2(1, t.tileRows);
  }
  if (t.tileCols < 1) t.tileCols = 1;
  if (t.tileRows < 1) t.tileRows = 1;
  if (t.tileColsLog2 > 0 || t.tileRowsLog2 > 0) {
    t.contextUpdateTileId = br.f(t.tileRowsLog2 + t.tileColsLog2);
    t.tileSizeBytes = int(br.f(2)) + 1;
  } else {
    t.contextUpdateTileId = 0;
  }
}

void Av1Parser::parseQuantizationParams(BitReaderCursor& br, Av1FrameHeader* fh) {
  Av1QuantizationParams& q = fh->quantization;
  auto readDeltaQ = [&br]() -> int {
    if (br.flag()) return br.su(7);
    return 0;
  };
  q.baseQIdx = int(br.f(8));
  q.deltaQYDc = readDeltaQ();
  if (seq_.colorConfig.numPlanes > 1) {
    q.diffUvDelta = seq_.colorConfig.separateUvDeltaQ ? br.flag() : false;
    q.deltaQUDc = readDeltaQ();
    q.deltaQUAc = readDeltaQ();
    if (q.diffUvDelta) {
      q.deltaQVDc = readDeltaQ();
      q.deltaQVAc = readDeltaQ();
    } else {
      q.deltaQVDc = q.deltaQUDc;
      q.deltaQVAc = q.deltaQUAc;
    }
  }
  q.usingQmatrix = br.flag();
  if (q.usingQmatrix) {
    q.qmY = int(br.f(4));
    q.qmU = int(br.f(4));
    if (!seq_.colorConfig.separateUvDeltaQ) q.qmV = q.qmU;
    else q.qmV = int(br.f(4));
  }
}

void Av1Parser::parseSegmentationParams(BitReaderCursor& br, Av1FrameHeader* fh) {
  Av1SegmentationParams& s = fh->segmentation;
  s.enabled = br.flag();
  if (s.enabled) {
    if (fh->primaryRefFrame == kAv1PrimaryRefNone) {
      s.updateMap = true;
      s.temporalUpdate = false;
      s.updateData = true;
    } else {
      s.updateMap = br.flag();
      if (s.updateMap) s.temporalUpdate = br.flag();
      s.updateData = br.flag();
    }
    if (s.updateData) {
      for (int i = 0; i < kAv1MaxSegments; ++i) {
        for (int j = 0; j < kAv1SegLvlMax; ++j) {
          int featureValue = 0;
          bool enabled = br.flag();
          s.featureEnabled[i][j] = enabled;
          int clipped = 0;
          if (enabled) {
            int bits = kSegmentationFeatureBits[j];
            int limit = kSegmentationFeatureMax[j];
            if (kSegmentationFeatureSigned[j]) {
              featureValue = br.su(1 + bits);
              clipped = clip3(-limit, limit, featureValue);
            } else {
              featureValue = int(br.f(bits));
              clipped = clip3(0, limit, featureValue);
            }
          }
          s.featureData[i][j] = clipped;
        }
        if (br.overrun()) break;
      }
    }
  } else {
    for (int i = 0; i < kAv1MaxSegments; ++i)
      for (int j = 0; j < kAv1SegLvlMax; ++j) {
        s.featureEnabled[i][j] = false;
        s.featureData[i][j] = 0;
      }
  }
  s.segIdPreSkip = false;
  s.lastActiveSegId = 0;
  for (int i = 0; i < kAv1MaxSegments; ++i)
    for (int j = 0; j < kAv1SegLvlMax; ++j)
      if (s.featureEnabled[i][j]) {
        s.lastActiveSegId = i;
        if (j >= 5) s.segIdPreSkip = true;
      }
}

void Av1Parser::parseLoopFilterParams(BitReaderCursor& br, Av1FrameHeader* fh) {
  Av1LoopFilterParams& lf = fh->loopFilter;
  if (fh->codedLossless || fh->allowIntrabc) {
    lf.level[0] = lf.level[1] = 0;
    static const int kDefaults[kAv1NumRefFrames] = {1, 0, 0, 0, -1, 0, -1, -1};
    for (int i = 0; i < kAv1NumRefFrames; ++i) lf.refDeltas[i] = kDefaults[i];
    lf.modeDeltas[0] = lf.modeDeltas[1] = 0;
    return;
  }
  lf.level[0] = int(br.f(6));
  lf.level[1] = int(br.f(6));
  if (seq_.colorConfig.numPlanes > 1) {
    if (lf.level[0] || lf.level[1]) {
      lf.level[2] = int(br.f(6));
      lf.level[3] = int(br.f(6));
    }
  }
  lf.sharpness = int(br.f(3));
  lf.deltaEnabled = br.flag();
  if (lf.deltaEnabled) {
    lf.deltaUpdate = br.flag();
    if (lf.deltaUpdate) {
      for (int i = 0; i < kAv1NumRefFrames; ++i) {
        if (br.flag()) lf.refDeltas[i] = br.su(7);
      }
      for (int i = 0; i < 2; ++i) {
        if (br.flag()) lf.modeDeltas[i] = br.su(7);
      }
    }
  }
}

void Av1Parser::parseCdefParams(BitReaderCursor& br, Av1FrameHeader* fh) {
  Av1CdefParams& c = fh->cdef;
  if (fh->codedLossless || fh->allowIntrabc || !seq_.enableCdef) {
    c.bits = 0;
    c.yPriStrength[0] = c.ySecStrength[0] = c.uvPriStrength[0] = c.uvSecStrength[0] = 0;
    c.damping = 3;
    return;
  }
  c.damping = int(br.f(2)) + 3;
  c.bits = int(br.f(2));
  for (int i = 0; i < (1 << c.bits); ++i) {
    c.yPriStrength[i] = int(br.f(4));
    c.ySecStrength[i] = int(br.f(2));
    if (c.ySecStrength[i] == 3) c.ySecStrength[i] += 1;
    if (seq_.colorConfig.numPlanes > 1) {
      c.uvPriStrength[i] = int(br.f(4));
      c.uvSecStrength[i] = int(br.f(2));
      if (c.uvSecStrength[i] == 3) c.uvSecStrength[i] += 1;
    }
  }
}

void Av1Parser::parseLrParams(BitReaderCursor& br, Av1FrameHeader* fh) {
  Av1LrParams& lr = fh->lr;
  if (fh->allLossless || fh->allowIntrabc || !seq_.enableRestoration) {
    lr.frameRestorationType[0] = lr.frameRestorationType[1] = lr.frameRestorationType[2] = 0;
    lr.usesLr = false;
    return;
  }
  lr.usesLr = false;
  bool usesChromaLr = false;
  for (int i = 0; i < seq_.colorConfig.numPlanes; ++i) {
    int lrType = int(br.f(2));
    lr.frameRestorationType[i] = kRemapLrType[lrType];
    if (lr.frameRestorationType[i] != 0) {
      lr.usesLr = true;
      if (i > 0) usesChromaLr = true;
    }
  }
  if (lr.usesLr) {
    if (seq_.use128x128Superblock) {
      lr.lrUnitShift = int(br.f(1));
      lr.lrUnitShift++;
    } else {
      lr.lrUnitShift = int(br.f(1));
      if (lr.lrUnitShift) {
        int extra = int(br.f(1));
        lr.lrUnitShift += extra;
      }
    }
    lr.loopRestorationSize[0] = kRestorationTileSizeMax >> (2 - lr.lrUnitShift);
    if (seq_.colorConfig.subsamplingX && seq_.colorConfig.subsamplingY && usesChromaLr) lr.lrUvShift = int(br.f(1));
    else lr.lrUvShift = 0;
    lr.loopRestorationSize[1] = lr.loopRestorationSize[0] >> lr.lrUvShift;
    lr.loopRestorationSize[2] = lr.loopRestorationSize[0] >> lr.lrUvShift;
  }
}

void Av1Parser::parseSkipModeParams(BitReaderCursor& br, Av1FrameHeader* fh) {
  fh->skipModeAllowed = false;
  if (fh->frameIsIntra || !fh->referenceSelect || !seq_.enableOrderHint) {
    fh->skipModeAllowed = false;
  } else {
    int forwardIdx = -1, backwardIdx = -1;
    uint32_t forwardHint = 0, backwardHint = 0;
    for (int i = 0; i < kAv1RefsPerFrame; ++i) {
      uint32_t refHint = refs_[fh->refFrameIdx[i] & 7].orderHint;
      int d = getRelativeDist(refHint, fh->orderHint);
      if (d < 0) {
        if (forwardIdx < 0 || getRelativeDist(refHint, forwardHint) > 0) {
          forwardIdx = i;
          forwardHint = refHint;
        }
      } else if (d > 0) {
        if (backwardIdx < 0 || getRelativeDist(refHint, backwardHint) < 0) {
          backwardIdx = i;
          backwardHint = refHint;
        }
      }
    }
    if (forwardIdx < 0) {
      fh->skipModeAllowed = false;
    } else if (backwardIdx >= 0) {
      fh->skipModeAllowed = true;
      fh->skipModeFrame[0] = kAv1LastFrame + std::min(forwardIdx, backwardIdx);
      fh->skipModeFrame[1] = kAv1LastFrame + std::max(forwardIdx, backwardIdx);
    } else {
      int secondForwardIdx = -1;
      uint32_t secondForwardHint = 0;
      for (int i = 0; i < kAv1RefsPerFrame; ++i) {
        uint32_t refHint = refs_[fh->refFrameIdx[i] & 7].orderHint;
        if (getRelativeDist(refHint, forwardHint) < 0) {
          if (secondForwardIdx < 0 || getRelativeDist(refHint, secondForwardHint) > 0) {
            secondForwardIdx = i;
            secondForwardHint = refHint;
          }
        }
      }
      if (secondForwardIdx < 0) {
        fh->skipModeAllowed = false;
      } else {
        fh->skipModeAllowed = true;
        fh->skipModeFrame[0] = kAv1LastFrame + std::min(forwardIdx, secondForwardIdx);
        fh->skipModeFrame[1] = kAv1LastFrame + std::max(forwardIdx, secondForwardIdx);
      }
    }
  }
  fh->skipModePresent = fh->skipModeAllowed ? br.flag() : false;
}

namespace {

uint32_t decodeSubexp(BitReaderCursor& br, uint32_t numSyms) {
  uint32_t i = 0, mk = 0, k = 3;
  for (int guard = 0; guard < 32; ++guard) {
    uint32_t b2 = i ? k + i - 1 : k;
    uint32_t a = 1u << b2;
    if (numSyms <= mk + 3 * a) {
      uint32_t v = br.ns(numSyms - mk);
      return v + mk;
    }
    if (br.flag()) {
      ++i;
      mk += a;
    } else {
      uint32_t v = br.f(int(b2));
      return v + mk;
    }
    if (br.overrun()) break;
  }
  return 0;
}

uint32_t inverseRecenter(uint32_t r, uint32_t v) {
  if (v > 2 * r) return v;
  if (v & 1) return r - ((v + 1) >> 1);
  return r + (v >> 1);
}

uint32_t decodeUnsignedSubexpWithRef(BitReaderCursor& br, uint32_t mx, uint32_t r) {
  uint32_t v = decodeSubexp(br, mx);
  if ((r << 1) <= mx) return inverseRecenter(r, v);
  return mx - 1 - inverseRecenter(mx - 1 - r, v);
}

int32_t decodeSignedSubexpWithRef(BitReaderCursor& br, int32_t low, int32_t high, int32_t r) {
  uint32_t x = decodeUnsignedSubexpWithRef(br, uint32_t(high - low), uint32_t(r - low));
  return int32_t(x) + low;
}

}  // namespace

int32_t Av1Parser::readGlobalParam(BitReaderCursor& br, int type, int ref, int idx, const Av1FrameHeader* fh) {
  int absBits = kGmAbsAlphaBits;
  int precBits = kGmAlphaPrecBits;
  if (idx < 2) {
    if (type == kGmTranslation) {
      absBits = kGmAbsTransOnlyBits - (fh->allowHighPrecisionMv ? 0 : 1);
      precBits = kGmTransOnlyPrecBits - (fh->allowHighPrecisionMv ? 0 : 1);
    } else {
      absBits = kGmAbsTransBits;
      precBits = kGmTransPrecBits;
    }
  }
  int precDiff = kWarpedModelPrecBits - precBits;
  int32_t round = (idx % 3) == 2 ? (1 << kWarpedModelPrecBits) : 0;
  int32_t sub = (idx % 3) == 2 ? (1 << precBits) : 0;
  int32_t mx = 1 << absBits;
  int32_t r = (prevGmParams_[ref][idx] >> precDiff) - sub;
  int32_t v = decodeSignedSubexpWithRef(br, -mx, mx + 1, r);
  return (v * (1 << precDiff)) + round;
}

void Av1Parser::parseGlobalMotionParams(BitReaderCursor& br, Av1FrameHeader* fh) {
  Av1GlobalMotionParams& gm = fh->globalMotion;
  for (int ref = 0; ref < kAv1NumRefFrames; ++ref) {
    gm.gmType[ref] = kGmIdentity;
    for (int i = 0; i < 6; ++i) gm.gmParams[ref][i] = (i % 3 == 2) ? (1 << kWarpedModelPrecBits) : 0;
  }
  if (fh->frameIsIntra) return;
  for (int ref = kAv1LastFrame; ref <= kAv1AltrefFrame; ++ref) {
    int type = kGmIdentity;
    bool isGlobal = br.flag();
    if (isGlobal) {
      bool isRotZoom = br.flag();
      if (isRotZoom) {
        type = kGmRotZoom;
      } else {
        bool isTranslation = br.flag();
        type = isTranslation ? kGmTranslation : kGmAffine;
      }
    }
    gm.gmType[ref] = type;
    if (type >= kGmRotZoom) {
      gm.gmParams[ref][2] = readGlobalParam(br, type, ref, 2, fh);
      gm.gmParams[ref][3] = readGlobalParam(br, type, ref, 3, fh);
      if (type == kGmAffine) {
        gm.gmParams[ref][4] = readGlobalParam(br, type, ref, 4, fh);
        gm.gmParams[ref][5] = readGlobalParam(br, type, ref, 5, fh);
      } else {
        gm.gmParams[ref][4] = -gm.gmParams[ref][3];
        gm.gmParams[ref][5] = gm.gmParams[ref][2];
      }
    }
    if (type >= kGmTranslation) {
      gm.gmParams[ref][0] = readGlobalParam(br, type, ref, 0, fh);
      gm.gmParams[ref][1] = readGlobalParam(br, type, ref, 1, fh);
    }
    if (br.overrun()) break;
  }
}

void Av1Parser::parseFilmGrainParams(BitReaderCursor& br, Av1FrameHeader* fh) {
  Av1FilmGrainParams& g = fh->filmGrain;
  g = Av1FilmGrainParams();
  if (!seq_.filmGrainParamsPresent || (!fh->showFrame && !fh->showableFrame)) return;
  g.applyGrain = br.flag();
  if (!g.applyGrain) return;
  g.grainSeed = br.f(16);
  g.updateGrain = fh->frameType == kAv1InterFrame ? br.flag() : true;
  if (!g.updateGrain) {
    g.filmGrainParamsRefIdx = int(br.f(3));
    uint32_t tempSeed = g.grainSeed;
    // load_grain_params()
    g = refs_[g.filmGrainParamsRefIdx & 7].filmGrain;
    g.applyGrain = true;
    g.updateGrain = false;
    g.grainSeed = tempSeed;
    return;
  }
  g.numYPoints = int(br.f(4));
  if (g.numYPoints > 14) {
    fh->error = "num_y_points > 14";
    g.numYPoints = 14;
  }
  for (int i = 0; i < g.numYPoints; ++i) {
    g.pointYValue[i] = int(br.f(8));
    g.pointYScaling[i] = int(br.f(8));
  }
  const Av1ColorConfig& c = seq_.colorConfig;
  g.chromaScalingFromLuma = c.monoChrome ? false : br.flag();
  if (c.monoChrome || g.chromaScalingFromLuma || (c.subsamplingX == 1 && c.subsamplingY == 1 && g.numYPoints == 0)) {
    g.numCbPoints = 0;
    g.numCrPoints = 0;
  } else {
    g.numCbPoints = int(br.f(4));
    if (g.numCbPoints > 10) {
      fh->error = "num_cb_points > 10";
      g.numCbPoints = 10;
    }
    for (int i = 0; i < g.numCbPoints; ++i) {
      g.pointCbValue[i] = int(br.f(8));
      g.pointCbScaling[i] = int(br.f(8));
    }
    g.numCrPoints = int(br.f(4));
    if (g.numCrPoints > 10) {
      fh->error = "num_cr_points > 10";
      g.numCrPoints = 10;
    }
    for (int i = 0; i < g.numCrPoints; ++i) {
      g.pointCrValue[i] = int(br.f(8));
      g.pointCrScaling[i] = int(br.f(8));
    }
  }
  g.grainScalingMinus8 = int(br.f(2));
  g.arCoeffLag = int(br.f(2));
  int numPosLuma = 2 * g.arCoeffLag * (g.arCoeffLag + 1);
  int numPosChroma;
  if (g.numYPoints) {
    numPosChroma = numPosLuma + 1;
    for (int i = 0; i < numPosLuma; ++i) g.arCoeffsYPlus128[i] = int(br.f(8));
  } else {
    numPosChroma = numPosLuma;
  }
  if (g.chromaScalingFromLuma || g.numCbPoints) {
    for (int i = 0; i < numPosChroma; ++i) g.arCoeffsCbPlus128[i] = int(br.f(8));
  }
  if (g.chromaScalingFromLuma || g.numCrPoints) {
    for (int i = 0; i < numPosChroma; ++i) g.arCoeffsCrPlus128[i] = int(br.f(8));
  }
  g.arCoeffShiftMinus6 = int(br.f(2));
  g.grainScaleShift = int(br.f(2));
  if (g.numCbPoints) {
    g.cbMult = int(br.f(8));
    g.cbLumaMult = int(br.f(8));
    g.cbOffset = int(br.f(9));
  }
  if (g.numCrPoints) {
    g.crMult = int(br.f(8));
    g.crLumaMult = int(br.f(8));
    g.crOffset = int(br.f(9));
  }
  g.overlapFlag = br.flag();
  g.clipToRestrictedRange = br.flag();
}

bool Av1Parser::parseUncompressedHeader(BitReaderCursor& br, const Av1ObuHeader& obu, Av1FrameHeader* fh) {
  auto fail = [&](const char* what) {
    if (fh->error.empty()) fh->error = what;
    fh->valid = false;
    return false;
  };
  auto check = [&](const char* what) {
    if (br.overrun()) {
      fail(what);
      return false;
    }
    return true;
  };

  int idLen = 0;
  if (seq_.frameIdNumbersPresent) idLen = seq_.additionalFrameIdLengthMinus1 + seq_.deltaFrameIdLengthMinus2 + 3;
  const uint32_t allFrames = (1u << kAv1NumRefFrames) - 1;

  if (seq_.reducedStillPictureHeader) {
    fh->showExistingFrame = false;
    fh->frameType = kAv1KeyFrame;
    fh->frameIsIntra = true;
    fh->showFrame = true;
    fh->showableFrame = false;
  } else {
    fh->showExistingFrame = br.flag();
    if (fh->showExistingFrame) {
      fh->frameToShowMapIdx = int(br.f(3));
      if (seq_.decoderModelInfoPresent && !seq_.timingInfo.equalPictureInterval) {
        fh->framePresentationTimePresent = true;
        fh->framePresentationTime = br.f(seq_.decoderModelInfo.framePresentationTimeLengthMinus1 + 1);
      }
      fh->refreshFrameFlags = 0;
      if (seq_.frameIdNumbersPresent) fh->displayFrameId = br.f(idLen);
      const RefSlot& slot = refs_[fh->frameToShowMapIdx];
      fh->frameType = slot.frameType;
      fh->frameIsIntra = fh->frameType == kAv1KeyFrame || fh->frameType == kAv1IntraOnlyFrame;
      fh->showFrame = true;
      fh->orderHint = slot.orderHint;
      fh->frameWidth = slot.frameWidth;
      fh->upscaledWidth = slot.upscaledWidth;
      fh->frameHeight = slot.frameHeight;
      fh->renderWidth = slot.renderWidth;
      fh->renderHeight = slot.renderHeight;
      fh->currentFrameId = slot.frameId;
      fh->quantization.baseQIdx = slot.baseQIdx < 0 ? 0 : slot.baseQIdx;
      if (fh->frameType == kAv1KeyFrame) fh->refreshFrameFlags = allFrames;
      if (seq_.filmGrainParamsPresent) {
        fh->filmGrain = slot.filmGrain;  // load_grain_params()
      }
      if (!slot.valid) fh->error = "show_existing_frame references an invalid slot";
      if (!check("show_existing_frame header truncated")) return false;
      fh->valid = true;
      return true;
    }
    fh->frameType = int(br.f(2));
    fh->frameIsIntra = fh->frameType == kAv1IntraOnlyFrame || fh->frameType == kAv1KeyFrame;
    fh->showFrame = br.flag();
    if (fh->showFrame && seq_.decoderModelInfoPresent && !seq_.timingInfo.equalPictureInterval) {
      fh->framePresentationTimePresent = true;
      fh->framePresentationTime = br.f(seq_.decoderModelInfo.framePresentationTimeLengthMinus1 + 1);
    }
    if (fh->showFrame) fh->showableFrame = fh->frameType != kAv1KeyFrame;
    else fh->showableFrame = br.flag();
    if (fh->frameType == kAv1SwitchFrame || (fh->frameType == kAv1KeyFrame && fh->showFrame)) fh->errorResilientMode = true;
    else fh->errorResilientMode = br.flag();
  }
  if (fh->frameType == kAv1KeyFrame && fh->showFrame) {
    for (int i = 0; i < kAv1NumRefFrames; ++i) {
      refs_[i].valid = false;
      refs_[i].orderHint = 0;
    }
    for (int i = 0; i < kAv1RefsPerFrame; ++i) fh->orderHints[kAv1LastFrame + i] = 0;
  }
  fh->disableCdfUpdate = br.flag();
  if (seq_.seqForceScreenContentTools == kSelectScreenContentTools) fh->allowScreenContentTools = br.flag();
  else fh->allowScreenContentTools = seq_.seqForceScreenContentTools != 0;
  if (fh->allowScreenContentTools) {
    if (seq_.seqForceIntegerMv == kSelectIntegerMv) fh->forceIntegerMv = br.flag();
    else fh->forceIntegerMv = seq_.seqForceIntegerMv != 0;
  } else {
    fh->forceIntegerMv = false;
  }
  if (fh->frameIsIntra) fh->forceIntegerMv = true;
  if (seq_.frameIdNumbersPresent) {
    fh->currentFrameId = br.f(idLen);
    // mark_ref_frames(idLen)
    int diffLen = seq_.deltaFrameIdLengthMinus2 + 2;
    for (int i = 0; i < kAv1NumRefFrames; ++i) {
      if (fh->currentFrameId > (1u << diffLen)) {
        if (refs_[i].frameId > fh->currentFrameId || refs_[i].frameId < (fh->currentFrameId - (1u << diffLen))) refs_[i].valid = false;
      } else {
        if (refs_[i].frameId > fh->currentFrameId && refs_[i].frameId < ((1u << idLen) + fh->currentFrameId - (1u << diffLen)))
          refs_[i].valid = false;
      }
    }
  } else {
    fh->currentFrameId = 0;
  }
  if (fh->frameType == kAv1SwitchFrame) fh->frameSizeOverrideFlag = true;
  else if (seq_.reducedStillPictureHeader) fh->frameSizeOverrideFlag = false;
  else fh->frameSizeOverrideFlag = br.flag();
  fh->orderHint = br.f(seq_.orderHintBits);
  if (fh->frameIsIntra || fh->errorResilientMode) fh->primaryRefFrame = kAv1PrimaryRefNone;
  else fh->primaryRefFrame = int(br.f(3));
  if (seq_.decoderModelInfoPresent) {
    fh->bufferRemovalTimePresent = br.flag();
    if (fh->bufferRemovalTimePresent) {
      fh->bufferRemovalTime.assign(seq_.operatingPoints.size(), UINT32_MAX);
      for (size_t opNum = 0; opNum < seq_.operatingPoints.size(); ++opNum) {
        const Av1OperatingPoint& op = seq_.operatingPoints[opNum];
        if (op.decoderModelPresent) {
          uint32_t opPtIdc = op.idc;
          bool inTemporalLayer = ((opPtIdc >> obu.temporalId) & 1) != 0;
          bool inSpatialLayer = ((opPtIdc >> (obu.spatialId + 8)) & 1) != 0;
          if (opPtIdc == 0 || (inTemporalLayer && inSpatialLayer)) {
            fh->bufferRemovalTime[opNum] = br.f(seq_.decoderModelInfo.bufferRemovalTimeLengthMinus1 + 1);
          }
        }
      }
    }
  }
  if (!check("frame header truncated (before refresh_frame_flags)")) return false;
  fh->allowHighPrecisionMv = false;
  fh->useRefFrameMvs = false;
  fh->allowIntrabc = false;
  if (fh->frameType == kAv1SwitchFrame || (fh->frameType == kAv1KeyFrame && fh->showFrame)) fh->refreshFrameFlags = allFrames;
  else fh->refreshFrameFlags = br.f(8);
  if (!fh->frameIsIntra || fh->refreshFrameFlags != allFrames) {
    if (fh->errorResilientMode && seq_.enableOrderHint) {
      for (int i = 0; i < kAv1NumRefFrames; ++i) {
        uint32_t v = br.f(seq_.orderHintBits);
        fh->refOrderHint[i] = v;
        if (v != refs_[i].orderHint) {
          refs_[i].valid = false;
          refs_[i].orderHint = v;
        }
      }
    }
  }
  for (int i = 0; i < kAv1NumRefFrames; ++i) fh->refOrderHint[i] = refs_[i].orderHint;
  if (fh->frameIsIntra) {
    parseFrameSize(br, fh);
    parseRenderSize(br, fh);
    if (fh->allowScreenContentTools && fh->upscaledWidth == fh->frameWidth) fh->allowIntrabc = br.flag();
    for (int i = 0; i < kAv1RefsPerFrame; ++i) fh->refFrameIdx[i] = 0;
  } else {
    if (!seq_.enableOrderHint) {
      fh->frameRefsShortSignaling = false;
    } else {
      fh->frameRefsShortSignaling = br.flag();
      if (fh->frameRefsShortSignaling) {
        fh->lastFrameIdx = int(br.f(3));
        fh->goldFrameIdx = int(br.f(3));
        setFrameRefs(fh);
      }
    }
    for (int i = 0; i < kAv1RefsPerFrame; ++i) {
      if (!fh->frameRefsShortSignaling) fh->refFrameIdx[i] = int(br.f(3));
      if (seq_.frameIdNumbersPresent) {
        fh->deltaFrameIdMinus1[i] = br.f(seq_.deltaFrameIdLengthMinus2 + 2);
        uint32_t deltaFrameId = fh->deltaFrameIdMinus1[i] + 1;
        fh->expectedFrameId[i] = (fh->currentFrameId + (1u << idLen) - deltaFrameId) % (1u << idLen);
      }
    }
    if (!check("frame header truncated (references)")) return false;
    if (fh->frameSizeOverrideFlag && !fh->errorResilientMode) parseFrameSizeWithRefs(br, fh);
    else {
      parseFrameSize(br, fh);
      parseRenderSize(br, fh);
    }
    if (fh->forceIntegerMv) fh->allowHighPrecisionMv = false;
    else fh->allowHighPrecisionMv = br.flag();
    // read_interpolation_filter()
    fh->isFilterSwitchable = br.flag();
    if (fh->isFilterSwitchable) fh->interpolationFilter = 4;
    else fh->interpolationFilter = int(br.f(2));
    fh->isMotionModeSwitchable = br.flag();
    if (fh->errorResilientMode || !seq_.enableRefFrameMvs) fh->useRefFrameMvs = false;
    else fh->useRefFrameMvs = br.flag();
    for (int i = 0; i < kAv1RefsPerFrame; ++i) {
      int refFrame = kAv1LastFrame + i;
      uint32_t hint = refs_[fh->refFrameIdx[i] & 7].orderHint;
      fh->orderHints[refFrame] = hint;
      if (!seq_.enableOrderHint) fh->refFrameSignBias[refFrame] = false;
      else fh->refFrameSignBias[refFrame] = getRelativeDist(hint, fh->orderHint) > 0;
      if (fh->refFrameSignBias[refFrame]) fh->hasBackwardReference = true;
    }
  }
  if (!check("frame header truncated (frame size)")) return false;
  if (fh->frameWidth <= 0 || fh->frameHeight <= 0 || fh->frameWidth > 65536 || fh->frameHeight > 65536) return fail("invalid frame size");
  if (seq_.reducedStillPictureHeader || fh->disableCdfUpdate) fh->disableFrameEndUpdateCdf = true;
  else fh->disableFrameEndUpdateCdf = br.flag();
  if (fh->primaryRefFrame == kAv1PrimaryRefNone) setupPastIndependence(fh);
  else loadPrevious(fh);
  parseTileInfo(br, fh);
  if (!check("frame header truncated (tile info)")) return false;
  parseQuantizationParams(br, fh);
  parseSegmentationParams(br, fh);
  if (!check("frame header truncated (segmentation)")) return false;
  // delta_q_params()
  fh->delta.deltaQRes = 0;
  fh->delta.deltaQPresent = false;
  if (fh->quantization.baseQIdx > 0) fh->delta.deltaQPresent = br.flag();
  if (fh->delta.deltaQPresent) fh->delta.deltaQRes = int(br.f(2));
  // delta_lf_params()
  fh->delta.deltaLfPresent = false;
  fh->delta.deltaLfRes = 0;
  fh->delta.deltaLfMulti = false;
  if (fh->delta.deltaQPresent) {
    if (!fh->allowIntrabc) fh->delta.deltaLfPresent = br.flag();
    if (fh->delta.deltaLfPresent) {
      fh->delta.deltaLfRes = int(br.f(2));
      fh->delta.deltaLfMulti = br.flag();
    }
  }
  // lossless derivation (get_qindex with ignoreDeltaQ = 1)
  fh->codedLossless = true;
  for (int segmentId = 0; segmentId < kAv1MaxSegments; ++segmentId) {
    int qindex = fh->quantization.baseQIdx;
    if (fh->segmentation.enabled && fh->segmentation.featureEnabled[segmentId][0]) {
      qindex = clip3(0, 255, fh->quantization.baseQIdx + fh->segmentation.featureData[segmentId][0]);
    }
    bool lossless = qindex == 0 && fh->quantization.deltaQYDc == 0 && fh->quantization.deltaQUAc == 0 &&
                    fh->quantization.deltaQUDc == 0 && fh->quantization.deltaQVAc == 0 && fh->quantization.deltaQVDc == 0;
    fh->losslessArray[segmentId] = lossless;
    if (!lossless) fh->codedLossless = false;
  }
  fh->allLossless = fh->codedLossless && fh->frameWidth == fh->upscaledWidth;
  parseLoopFilterParams(br, fh);
  parseCdefParams(br, fh);
  parseLrParams(br, fh);
  if (!check("frame header truncated (loop filter / cdef / lr)")) return false;
  // read_tx_mode()
  if (fh->codedLossless) {
    fh->txMode = 0;
    fh->txModeSelect = false;
  } else {
    fh->txModeSelect = br.flag();
    fh->txMode = fh->txModeSelect ? 2 : 1;
  }
  // frame_reference_mode()
  fh->referenceSelect = fh->frameIsIntra ? false : br.flag();
  parseSkipModeParams(br, fh);
  if (fh->frameIsIntra || fh->errorResilientMode || !seq_.enableWarpedMotion) fh->allowWarpedMotion = false;
  else fh->allowWarpedMotion = br.flag();
  fh->reducedTxSet = br.flag();
  parseGlobalMotionParams(br, fh);
  if (!check("frame header truncated (global motion)")) return false;
  parseFilmGrainParams(br, fh);
  if (!check("frame header truncated (film grain)")) return false;
  fh->valid = fh->error.empty();
  return fh->valid;
}

void Av1Parser::updateReferences(const Av1FrameHeader& fh) {
  if (fh.showExistingFrame) {
    if (fh.frameType != kAv1KeyFrame) return;
    // reference frame loading process + update of all slots
    RefSlot loaded = refs_[fh.frameToShowMapIdx & 7];
    loaded.valid = true;
    for (int i = 0; i < kAv1NumRefFrames; ++i) refs_[i] = loaded;
    return;
  }
  if (fh.refreshFrameFlags == 0) return;
  RefSlot s;
  s.valid = true;
  s.frameId = fh.currentFrameId;
  s.frameType = fh.frameType;
  s.orderHint = fh.orderHint;
  s.upscaledWidth = fh.upscaledWidth;
  s.frameWidth = fh.frameWidth;
  s.frameHeight = fh.frameHeight;
  s.renderWidth = fh.renderWidth;
  s.renderHeight = fh.renderHeight;
  for (int i = 0; i < kAv1NumRefFrames; ++i) s.savedOrderHints[i] = fh.orderHints[i];
  for (int ref = 0; ref < kAv1NumRefFrames; ++ref)
    for (int i = 0; i < 6; ++i) s.gmParams[ref][i] = fh.globalMotion.gmParams[ref][i];
  for (int i = 0; i < kAv1NumRefFrames; ++i) s.lfRefDeltas[i] = fh.loopFilter.refDeltas[i];
  s.lfModeDeltas[0] = fh.loopFilter.modeDeltas[0];
  s.lfModeDeltas[1] = fh.loopFilter.modeDeltas[1];
  for (int i = 0; i < kAv1MaxSegments; ++i)
    for (int j = 0; j < kAv1SegLvlMax; ++j) {
      s.featureEnabled[i][j] = fh.segmentation.featureEnabled[i][j];
      s.featureData[i][j] = fh.segmentation.featureData[i][j];
    }
  s.filmGrain = fh.filmGrain;
  s.baseQIdx = fh.quantization.baseQIdx;
  s.showableFrame = fh.showableFrame;
  s.bitDepth = seq_.colorConfig.bitDepth;
  s.subsamplingX = seq_.colorConfig.subsamplingX;
  s.subsamplingY = seq_.colorConfig.subsamplingY;
  for (int i = 0; i < kAv1NumRefFrames; ++i) {
    if ((fh.refreshFrameFlags >> i) & 1) refs_[i] = s;
  }
}

// ---------------------------------------------------------------- reports

Json Av1Parser::headersJson() const {
  Json j = Json::object();
  j.set("format", streamFormatName(format_));
  if (ivf_.valid) j.set("ivf_header", ivf_.toJson());
  if (haveSeq_) j.set("sequence_header", seq_.toJson());
  if (lastFrameHeader_.valid || !lastFrameHeader_.error.empty()) j.set("last_frame_header", lastFrameHeader_.toJson());
  if (!metadata_.empty()) {
    Json m = Json::object();
    for (const auto& md : metadata_) m.set(av1MetadataTypeName(md.metadataType), md.toJson());
    j.set("metadata", m);
  }
  if (encoder_.present) j.set("encoder", encoder_.toJson());
  Json stats = Json::object();
  stats.set("obu_count", Json(double(obuCount_)));
  stats.set("frame_header_count", Json(double(frameHeaderCount_)));
  stats.set("shown_frame_count", Json(double(shownCounter_)));
  stats.set("temporal_unit_count", Json(double(tuCount_)));
  stats.set("parse_errors", Json(double(errors_)));
  j.set("stats", stats);
  return j;
}

void Av1Parser::encoderParameters(NameValueList* out) const {
  if (!out) return;
  if (!haveSeq_) {
    if (ivf_.valid) {
      addParam(*out, "Container", "IVF");
      addParam(*out, "Resolution", strf("%dx%d", ivf_.width, ivf_.height));
      addParam(*out, "Frame rate", fpsString(ivf_.frameRate()));
    }
    return;
  }
  const Av1SequenceHeader& s = seq_;
  addParam(*out, "Profile", s.profileName());
  addParam(*out, "Level", s.levelString() + (s.tier() ? " (High tier)" : " (Main tier)"));
  addParam(*out, "Resolution (max)", strf("%dx%d", s.maxFrameWidth, s.maxFrameHeight));
  if (lastFrameHeader_.valid && (lastFrameHeader_.upscaledWidth != s.maxFrameWidth || lastFrameHeader_.frameHeight != s.maxFrameHeight)) {
    addParam(*out, "Resolution (last frame)", strf("%dx%d", lastFrameHeader_.upscaledWidth, lastFrameHeader_.frameHeight));
  }
  if (lastFrameHeader_.valid && lastFrameHeader_.renderAndFrameSizeDifferent) {
    addParam(*out, "Render size", strf("%dx%d", lastFrameHeader_.renderWidth, lastFrameHeader_.renderHeight));
  }
  addParam(*out, "Bit depth", strf("%d", s.bitDepth()));
  addParam(*out, "Chroma format", s.colorConfig.chromaFormatName());
  if (s.colorConfig.subsamplingX && s.colorConfig.subsamplingY && !s.colorConfig.monoChrome)
    addParam(*out, "Chroma sample position", av1ChromaSamplePositionName(s.colorConfig.chromaSamplePosition));
  double fps = frameRate();
  addParam(*out, "Frame rate", fps > 0 ? fpsString(fps) + (s.timingInfoPresent ? " (timing_info)" : " (IVF)") : "unknown");
  if (s.stillPicture) addParam(*out, "Still picture", s.reducedStillPictureHeader ? "yes (reduced header)" : "yes");
  addParam(*out, "Superblock size", strf("%dx%d", s.superblockSize(), s.superblockSize()));
  addParam(*out, "Colour primaries", colourPrimariesName(s.colorConfig.colorPrimaries));
  addParam(*out, "Transfer characteristics", transferCharacteristicsName(s.colorConfig.transferCharacteristics));
  addParam(*out, "Matrix coefficients", matrixCoefficientsName(s.colorConfig.matrixCoefficients));
  addParam(*out, "Colour range", s.colorConfig.colorRange ? "Full" : "Limited (studio)");
  const Av1Metadata* cll = metadata(kAv1MetadataHdrCll);
  const Av1Metadata* mdcv = metadata(kAv1MetadataHdrMdcv);
  if (cll && cll->cll.present)
    addParam(*out, "HDR content light level", strf("MaxCLL %u cd/m2, MaxFALL %u cd/m2", unsigned(cll->cll.maxContentLightLevel), unsigned(cll->cll.maxPicAverageLightLevel)));
  if (mdcv && mdcv->mdcv.present) addParam(*out, "HDR mastering display", mdcv->mdcv.summary());
  const Av1Metadata* t35 = metadata(kAv1MetadataItutT35);
  if (t35 && t35->t35.present) addParam(*out, "ITU-T T.35 metadata", t35->t35.kind);
  addParam(*out, "Order hints", s.enableOrderHint ? strf("enabled (%d bits)", s.orderHintBits) : "disabled");
  std::string tools;
  auto tool = [&tools](const char* name, bool on) {
    if (!on) return;
    if (!tools.empty()) tools += ", ";
    tools += name;
  };
  tool("filter_intra", s.enableFilterIntra);
  tool("intra_edge_filter", s.enableIntraEdgeFilter);
  tool("interintra_compound", s.enableInterintraCompound);
  tool("masked_compound", s.enableMaskedCompound);
  tool("warped_motion", s.enableWarpedMotion);
  tool("dual_filter", s.enableDualFilter);
  tool("jnt_comp", s.enableJntComp);
  tool("ref_frame_mvs", s.enableRefFrameMvs);
  tool("superres", s.enableSuperres);
  tool("cdef", s.enableCdef);
  tool("loop_restoration", s.enableRestoration);
  tool("film_grain", s.filmGrainParamsPresent);
  addParam(*out, "Sequence tools", tools.empty() ? "none" : tools);
  addParam(*out, "Screen content tools", s.seqForceScreenContentTools == kSelectScreenContentTools ? "per frame" : (s.seqForceScreenContentTools ? "forced on" : "off"));
  if (s.frameIdNumbersPresent) addParam(*out, "Frame id numbers", "present");
  if (lastFrameHeader_.valid && !lastFrameHeader_.showExistingFrame) {
    const Av1FrameHeader& f = lastFrameHeader_;
    addParam(*out, "Tiles (last frame)", strf("%dx%d (%d)", f.tileInfo.tileCols, f.tileInfo.tileRows, f.tileInfo.numTiles()));
    addParam(*out, "Transform mode (last frame)", av1TxModeName(f.txMode));
    addParam(*out, "CDEF (last frame)", (seq_.enableCdef && !f.codedLossless) ? strf("damping %d, %d strengths", f.cdef.damping, 1 << f.cdef.bits) : "off");
    addParam(*out, "Loop filter (last frame)", strf("level %d/%d sharpness %d", f.loopFilter.level[0], f.loopFilter.level[1], f.loopFilter.sharpness));
    if (f.lr.usesLr) addParam(*out, "Loop restoration (last frame)", strf("%s/%s/%s", av1RestorationTypeName(f.lr.frameRestorationType[0]), av1RestorationTypeName(f.lr.frameRestorationType[1]), av1RestorationTypeName(f.lr.frameRestorationType[2])));
    if (f.segmentation.enabled) addParam(*out, "Segmentation (last frame)", "enabled");
    if (f.filmGrain.applyGrain) addParam(*out, "Film grain (last frame)", "applied");
  }
  if (s.operatingPoints.size() > 1) addParam(*out, "Operating points", strf("%d", int(s.operatingPoints.size())));
  if (s.decoderModelInfoPresent) addParam(*out, "Decoder model", "present");
  if (encoder_.present && !encoder_.name.empty()) addParam(*out, "Encoder", encoder_.name + (encoder_.version.empty() ? "" : " " + encoder_.version));
}

}  // namespace codec
}  // namespace mats
