#include "mats/codec/Avs3Parser.h"

#include <algorithm>
#include <cstring>

#include "mats/core/BitReader.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

namespace {

constexpr size_t kSeqRawMax = 256;
constexpr size_t kPicRawMax = 64;
constexpr size_t kProbeScanMax = 256 * 1024;

std::string hexBytes(const std::vector<uint8_t>& v) {
  std::string s;
  s.reserve(v.size() * 2);
  static const char kHex[] = "0123456789ABCDEF";
  for (uint8_t b : v) {
    s.push_back(kHex[b >> 4]);
    s.push_back(kHex[b & 15]);
  }
  return s;
}

Json stringArray(const std::vector<std::string>& v) {
  Json a = Json::array();
  for (const auto& s : v) a.push_back(Json(s));
  return a;
}

// ue(v) with a sanity limit; sets *ok = false on malformed / out of range values.
int readUe(BitReader& br, uint32_t maxValue, bool* ok) {
  uint32_t v = br.ue();
  if (v == UINT32_MAX || v > maxValue || br.overrun()) {
    *ok = false;
    return 0;
  }
  return int(v);
}

int readSe(BitReader& br, bool* ok) {
  uint32_t k = br.ue();
  if (k == UINT32_MAX || br.overrun()) {
    *ok = false;
    return 0;
  }
  int64_t v = (int64_t(k) + 1) / 2;
  return int((k & 1) ? v : -v);
}

// reference_picture_list_set(list, rpls).
bool readRefPicListSet(BitReader& br, bool libraryPictureEnable, Avs3RefPicListSet* r) {
  *r = Avs3RefPicListSet();
  bool ok = true;
  if (libraryPictureEnable) r->referenceToLibraryEnableFlag = br.u(1) != 0;
  r->numOfRefPic = readUe(br, kAvs3MaxRefPics, &ok);
  if (!ok) return false;
  int base = 0;
  for (int i = 0; i < r->numOfRefPic; ++i) {
    bool lib = r->referenceToLibraryEnableFlag ? br.u(1) != 0 : false;
    r->libraryIndexFlag.push_back(lib);
    if (lib) {
      r->codedValue.push_back(readUe(br, 1u << 16, &ok));
      r->deltaDoi.push_back(0);
    } else {
      int absDelta = readUe(br, 1u << 16, &ok);
      int v = (absDelta != 0 && br.u(1)) ? -absDelta : absDelta;
      r->codedValue.push_back(v);
      base = (i == 0) ? v : base + v;   // DOI distances are coded differentially
      r->deltaDoi.push_back(base);
    }
    if (!ok) return false;
  }
  return !br.overrun();
}

}  // namespace

// ---------------------------------------------------------------- names / tables

const char* avs3StartCodeName(int code) {
  if (code >= kAvs3PatchStartMin && code <= kAvs3PatchStartMax) return "patch_start_code";
  switch (code) {
    case kAvs3PatchEnd: return "patch_end_code";
    case kAvs3SequenceHeader: return "video_sequence_start_code";
    case kAvs3SequenceEnd: return "video_sequence_end_code";
    case kAvs3UserData: return "user_data_start_code";
    case kAvs3IntraPictureHeader: return "intra_picture_start_code";
    case kAvs3Extension: return "extension_start_code";
    case kAvs3InterPictureHeader: return "inter_picture_start_code";
    case kAvs3VideoEdit: return "video_edit_code";
    default: return code >= 0xB8 ? "system_start_code" : "reserved";
  }
}

std::string avs3ProfileName(int profileId) {
  switch (profileId) {
    case kAvs3ProfileMain: return "Main 8 bit (0x20)";
    case kAvs3ProfileMain10: return "Main 10 bit (0x22)";
    case kAvs3ProfileHigh: return "High 8 bit (0x30)";
    case kAvs3ProfileHigh10: return "High 10 bit (0x32)";
    default: return strf("reserved (0x%02X)", unsigned(profileId));
  }
}

std::string avs3LevelName(int levelId) {
  // GB/T 33475.2-2020 Annex B level_id table (level.sublevel.max frame rate class)
  struct L {
    int id;
    const char* name;
  };
  static const L kLevels[] = {
      {0x10, "2.0.15"},  {0x12, "2.0.30"},  {0x14, "2.0.60"},  {0x20, "4.0.30"},   {0x22, "4.0.60"},
      {0x40, "6.0.30"},  {0x42, "6.2.30"},  {0x44, "6.0.60"},  {0x46, "6.2.60"},   {0x48, "6.0.120"},
      {0x4A, "6.2.120"}, {0x50, "8.0.30"},  {0x52, "8.2.30"},  {0x54, "8.0.60"},   {0x56, "8.2.60"},
      {0x58, "8.0.120"}, {0x5A, "8.2.120"}, {0x60, "10.0.30"}, {0x62, "10.2.30"},  {0x64, "10.0.60"},
      {0x66, "10.2.60"}, {0x68, "10.0.120"}, {0x6A, "10.2.120"}};
  for (const L& l : kLevels) {
    if (l.id == levelId) return strf("%s (0x%02X)", l.name, unsigned(levelId));
  }
  return strf("0x%02X (unknown)", unsigned(levelId));
}

double avs3FrameRate(int code) {
  switch (code) {
    case 1: return 24000.0 / 1001.0;
    case 2: return 24.0;
    case 3: return 25.0;
    case 4: return 30000.0 / 1001.0;
    case 5: return 30.0;
    case 6: return 50.0;
    case 7: return 60000.0 / 1001.0;
    case 8: return 60.0;
    case 9: return 100.0;
    case 10: return 120.0;
    case 11: return 200.0;
    case 12: return 240.0;
    case 13: return 300.0;
    default: return 0.0;
  }
}

const char* avs3AspectRatioName(int code) {
  switch (code) {
    case 1: return "1:1 (SAR)";
    case 2: return "4:3 (DAR)";
    case 3: return "16:9 (DAR)";
    case 4: return "2.21:1 (DAR)";
    default: return "reserved";
  }
}

const char* avs3ChromaFormatName(int code) {
  switch (code) {
    case 1: return "4:2:0";
    case 2: return "4:2:2";
    default: return "reserved";
  }
}

int avs3SamplePrecisionBits(int code) {
  switch (code) {
    case 1: return 8;
    case 2: return 10;
    default: return 0;
  }
}

const char* avs3ExtensionName(int extensionId) {
  switch (extensionId) {
    case 2: return "sequence_display_extension";
    case 3: return "temporal_scalability_extension";
    case 4: return "copyright_extension";
    case 5: return "hdr_dynamic_metadata_extension";
    case 7: return "picture_display_extension";
    case 10: return "mastering_display_and_content_metadata_extension";
    case 11: return "camera_parameters_extension";
    case 12: return "roi_parameters_extension";
    default: return "extension";
  }
}

// ---------------------------------------------------------------- Json

Json Avs3RefPicListSet::toJson() const {
  Json j = Json::object();
  j.set("reference_to_library_enable_flag", referenceToLibraryEnableFlag);
  j.set("num_of_ref_pic", numOfRefPic);
  Json e = Json::array();
  for (size_t i = 0; i < deltaDoi.size(); ++i) {
    if (i < libraryIndexFlag.size() && libraryIndexFlag[i]) e.push_back(Json(strf("library:%d", codedValue[i])));
    else e.push_back(Json(deltaDoi[i]));
  }
  j.set("delta_doi", e);
  return j;
}

int Avs3SequenceHeader::bitDepth() const {
  int b = avs3SamplePrecisionBits(samplePrecision);
  return b ? b : 8;
}

int Avs3SequenceHeader::codingBitDepth() const {
  int b = avs3SamplePrecisionBits(encodingPrecision);
  return b ? b : bitDepth();
}

Json Avs3SequenceHeader::toJson() const {
  Json j = Json::object();
  j.set("valid", valid);
  if (!error.empty()) j.set("error", error);
  if (!warnings.empty()) j.set("warnings", stringArray(warnings));
  j.set("profile_id", profileId);
  j.set("profile", avs3ProfileName(profileId));
  j.set("level_id", levelId);
  j.set("level", avs3LevelName(levelId));
  j.set("progressive_sequence", progressiveSequence);
  j.set("field_coded_sequence", fieldCodedSequence);
  j.set("library_stream_flag", libraryStreamFlag);
  j.set("library_picture_enable_flag", libraryPictureEnableFlag);
  if (libraryPictureEnableFlag) j.set("duplicate_sequence_header_flag", duplicateSequenceHeaderFlag);
  j.set("horizontal_size", horizontalSize);
  j.set("vertical_size", verticalSize);
  j.set("chroma_format", chromaFormat);
  j.set("chroma_format_name", avs3ChromaFormatName(chromaFormat));
  j.set("sample_precision", samplePrecision);
  if (encodingPrecision) j.set("encoding_precision", encodingPrecision);
  j.set("bit_depth", bitDepth());
  j.set("aspect_ratio", aspectRatio);
  j.set("aspect_ratio_name", avs3AspectRatioName(aspectRatio));
  j.set("frame_rate_code", frameRateCode);
  j.set("frame_rate", frameRate());
  j.set("bit_rate_lower", Json(bitRateLower));
  j.set("bit_rate_upper", Json(bitRateUpper));
  j.set("bit_rate_bps", Json(double(bitRateBps())));
  j.set("low_delay", lowDelay);
  j.set("temporal_id_enable_flag", temporalIdEnableFlag);
  j.set("bbv_buffer_size", Json(bbvBufferSize));
  j.set("max_dpb_minus1", maxDpbMinus1);
  if (rplParsed) {
    j.set("rpl1_index_exist_flag", rpl1IndexExistFlag);
    j.set("rpl1_same_as_rpl0_flag", rpl1SameAsRpl0Flag);
    for (int l = 0; l < 2; ++l) {
      Json a = Json::array();
      for (const auto& r : rpls[l]) a.push_back(r.toJson());
      j.set(l == 0 ? "reference_picture_list_sets_l0" : "reference_picture_list_sets_l1", a);
    }
    j.set("num_ref_default_active_minus1_l0", numRefDefaultActiveMinus1[0]);
    j.set("num_ref_default_active_minus1_l1", numRefDefaultActiveMinus1[1]);
  }
  if (partitionParsed) {
    j.set("log2_lcu_size_minus2", log2LcuSizeMinus2);
    j.set("log2_min_cu_size_minus2", log2MinCuSizeMinus2);
    j.set("log2_max_part_ratio_minus2", log2MaxPartRatioMinus2);
    j.set("max_split_times_minus6", maxSplitTimesMinus6);
    j.set("log2_min_qt_size_minus2", log2MinQtSizeMinus2);
    j.set("log2_max_bt_size_minus2", log2MaxBtSizeMinus2);
    j.set("log2_max_eqt_size_minus3", log2MaxEqtSizeMinus3);
  }
  if (toolsParsed) {
    j.set("weight_quant_enable_flag", weightQuantEnableFlag);
    if (weightQuantEnableFlag) j.set("load_seq_weight_quant_data_flag", loadSeqWeightQuantDataFlag);
    j.set("st_enable_flag", secondaryTransformEnableFlag);
    j.set("sao_enable_flag", saoEnableFlag);
    j.set("alf_enable_flag", alfEnableFlag);
    j.set("affine_enable_flag", affineEnableFlag);
    j.set("smvd_enable_flag", smvdEnableFlag);
    j.set("ipcm_enable_flag", ipcmEnableFlag);
    j.set("amvr_enable_flag", amvrEnableFlag);
    j.set("num_of_hmvp_cand", numOfHmvpCand);
    j.set("umve_enable_flag", umveEnableFlag);
    j.set("emvr_enable_flag", emvrEnableFlag);
    j.set("ipf_enable_flag", ipfEnableFlag);
    j.set("tscpm_enable_flag", tscpmEnableFlag);
    j.set("dt_enable_flag", dtEnableFlag);
    if (dtEnableFlag) j.set("log2_max_dt_size_minus4", log2MaxDtSizeMinus4);
    j.set("pbt_enable_flag", pbtEnableFlag);
    j.set("output_reorder_delay", outputReorderDelay);
    j.set("cross_patch_loop_filter_enable_flag", crossPatchLoopFilterEnableFlag);
    j.set("ref_colocated_patch_flag", refColocatedPatchFlag);
    j.set("stable_patch_flag", stablePatchFlag);
    if (stablePatchFlag) j.set("uniform_patch_flag", uniformPatchFlag);
    if (uniformPatchFlag) {
      j.set("patch_width_minus1", patchWidthMinus1);
      j.set("patch_height_minus1", patchHeightMinus1);
    }
  }
  j.set("parsed_bits", parsedBits);
  j.set("payload_bits", payloadBits);
  if (!unparsedFrom.empty()) {
    j.set("unparsed_from", unparsedFrom);
    j.set("raw_hex", hexBytes(raw));
  }
  return j;
}

mats::PictureType Avs3PictureHeader::pictureType() const {
  if (intra) return mats::PictureType::I;
  if (pictureCodingType == kAvs3CodingTypeP) return mats::PictureType::P;
  if (pictureCodingType == kAvs3CodingTypeB) return mats::PictureType::B;
  return mats::PictureType::Unknown;
}

const char* Avs3PictureHeader::typeName() const {
  switch (pictureType()) {
    case mats::PictureType::I: return "I";
    case mats::PictureType::P: return "P";
    case mats::PictureType::B: return "B";
    default: return "reserved";
  }
}

Json Avs3PictureHeader::toJson() const {
  Json j = Json::object();
  j.set("valid", valid);
  j.set("complete", complete);
  if (!error.empty()) j.set("error", error);
  if (!warnings.empty()) j.set("warnings", stringArray(warnings));
  j.set("header", intra ? "intra_picture_header" : "inter_picture_header");
  j.set("picture_type", typeName());
  j.set("bbv_delay", Json(bbvDelay));
  if (intra) {
    j.set("time_code_flag", timeCodeFlag);
    if (timeCodeFlag) j.set("time_code", Json(timeCode));
  } else {
    j.set("random_access_decodable_flag", randomAccessDecodableFlag);
    j.set("picture_coding_type", pictureCodingType);
  }
  if (!valid) return j;
  j.set("decode_order_index", decodeOrderIndex);
  if (libraryPictureIndex >= 0) j.set("library_picture_index", libraryPictureIndex);
  j.set("temporal_id", temporalId);
  j.set("picture_output_delay", pictureOutputDelay);
  j.set("bbv_check_times", bbvCheckTimes);
  j.set("progressive_frame", progressiveFrame);
  j.set("picture_structure", pictureStructure);
  j.set("top_field_first", topFieldFirst);
  j.set("repeat_first_field", repeatFirstField);
  j.set("top_field_picture_flag", topFieldPictureFlag);
  for (int l = 0; l < 2; ++l) {
    Json r = Json::object();
    r.set("ref_pic_list_set_flag", refPicListSetFlag[l]);
    if (refPicListSetFlag[l]) r.set("ref_pic_list_set_idx", refPicListSetIdx[l]);
    r.set("rpl", rpl[l].toJson());
    r.set("num_ref_idx_active", numRefIdxActive[l]);
    j.set(l == 0 ? "ref_pic_list_l0" : "ref_pic_list_l1", r);
  }
  if (!intra) j.set("num_ref_idx_active_override_flag", numRefIdxActiveOverrideFlag);
  if (qpParsed) {
    j.set("fixed_picture_qp_flag", fixedPictureQpFlag);
    j.set("picture_qp", pictureQp);
  }
  if (complete) {
    j.set("loop_filter_disable_flag", loopFilterDisableFlag);
    if (!loopFilterDisableFlag) {
      j.set("loop_filter_parameter_flag", loopFilterParameterFlag);
      j.set("alpha_c_offset", alphaCOffset);
      j.set("beta_offset", betaOffset);
    }
    j.set("chroma_quant_param_disable_flag", chromaQuantParamDisableFlag);
    j.set("chroma_quant_param_delta_cb", chromaQuantParamDeltaCb);
    j.set("chroma_quant_param_delta_cr", chromaQuantParamDeltaCr);
  }
  j.set("parsed_bits", parsedBits);
  j.set("payload_bits", payloadBits);
  if (!unparsedFrom.empty()) {
    j.set("unparsed_from", unparsedFrom);
    j.set("raw_hex", hexBytes(raw));
  }
  return j;
}

Json Avs3SequenceDisplayExtension::toJson() const {
  Json j = Json::object();
  j.set("video_format", videoFormat);
  j.set("video_format_name", videoFormatName(videoFormat));
  j.set("sample_range", sampleRange);
  j.set("colour_description", colourDescription);
  if (colourDescription) {
    j.set("colour_primaries", colourPrimaries);
    j.set("colour_primaries_name", colourPrimariesName(colourPrimaries));
    j.set("transfer_characteristics", transferCharacteristics);
    j.set("transfer_characteristics_name", transferCharacteristicsName(transferCharacteristics));
    j.set("matrix_coefficients", matrixCoefficients);
    j.set("matrix_coefficients_name", matrixCoefficientsName(matrixCoefficients));
  }
  j.set("display_horizontal_size", displayHorizontalSize);
  j.set("display_vertical_size", displayVerticalSize);
  j.set("td_mode_flag", tdModeFlag);
  if (tdModeFlag) {
    j.set("td_packing_mode", tdPackingMode);
    j.set("view_reverse_flag", viewReverseFlag);
  }
  return j;
}

Json Avs3ExtensionInfo::toJson() const {
  Json j = Json::object();
  j.set("extension_id", extensionId);
  j.set("name", avs3ExtensionName(extensionId));
  j.set("size_bytes", Json(double(sizeBytes)));
  j.set("stream_offset", Json(double(streamOffset)));
  return j;
}

// ---------------------------------------------------------------- syntax parsing

bool parseAvs3SequenceHeader(const uint8_t* payload, size_t size, Avs3SequenceHeader* out) {
  if (!out) return false;
  Avs3SequenceHeader& s = *out;
  s = Avs3SequenceHeader();
  if (!payload) size = 0;
  s.payloadBits = int(std::min<size_t>(size, size_t(1) << 24) * 8);
  if (size) s.raw.assign(payload, payload + std::min(size, kSeqRawMax));
  BitReader br(payload, size);
  auto marker = [&](const char* where) {
    if (br.u(1) != 1 && !br.overrun()) {
      ++s.markerBitErrors;
      s.warnings.push_back(strf("marker_bit %s is 0", where));
    }
  };
  auto stop = [&](const std::string& from) {
    if (s.unparsedFrom.empty()) s.unparsedFrom = from;
  };
  s.profileId = int(br.u(8));
  s.levelId = int(br.u(8));
  s.progressiveSequence = br.u(1) != 0;
  s.fieldCodedSequence = br.u(1) != 0;
  s.libraryStreamFlag = br.u(1) != 0;
  if (!s.libraryStreamFlag) {
    s.libraryPictureEnableFlag = br.u(1) != 0;
    if (s.libraryPictureEnableFlag) s.duplicateSequenceHeaderFlag = br.u(1) != 0;
  }
  marker("before horizontal_size");
  s.horizontalSize = int(br.u(14));
  marker("before vertical_size");
  s.verticalSize = int(br.u(14));
  s.chromaFormat = int(br.u(2));
  s.samplePrecision = int(br.u(3));
  if (s.profileId == kAvs3ProfileMain10 || s.profileId == kAvs3ProfileHigh10) s.encodingPrecision = int(br.u(3));
  marker("before aspect_ratio");
  s.aspectRatio = int(br.u(4));
  s.frameRateCode = int(br.u(4));
  marker("before bit_rate_lower");
  s.bitRateLower = br.u(18);
  marker("before bit_rate_upper");
  s.bitRateUpper = br.u(12);
  s.lowDelay = br.u(1) != 0;
  s.temporalIdEnableFlag = br.u(1) != 0;
  marker("before bbv_buffer_size");
  s.bbvBufferSize = br.u(18);
  marker("before max_dpb_minus1");
  s.maxDpbMinus1 = int(br.u(4));
  if (br.overrun()) {
    s.error = "truncated sequence_header";
    s.parsedBits = int(br.bitPos());
    stop("sequence_header (truncated)");
    return false;
  }
  if (s.horizontalSize == 0 || s.verticalSize == 0) {
    s.error = strf("invalid picture size %dx%d", s.horizontalSize, s.verticalSize);
    s.parsedBits = int(br.bitPos());
    stop("rpl1_index_exist_flag");
    return false;
  }
  s.valid = true;
  if (s.profileId != kAvs3ProfileMain && s.profileId != kAvs3ProfileMain10 && s.profileId != kAvs3ProfileHigh &&
      s.profileId != kAvs3ProfileHigh10)
    s.warnings.push_back(strf("unknown profile_id 0x%02X", unsigned(s.profileId)));
  if (s.chromaFormat != 1 && s.chromaFormat != 2) s.warnings.push_back(strf("reserved chroma_format %d", s.chromaFormat));
  if (!avs3SamplePrecisionBits(s.samplePrecision)) s.warnings.push_back(strf("reserved sample_precision %d", s.samplePrecision));
  if (s.encodingPrecision && !avs3SamplePrecisionBits(s.encodingPrecision))
    s.warnings.push_back(strf("reserved encoding_precision %d", s.encodingPrecision));
  if (s.frameRateCode < 1 || s.frameRateCode > 13) s.warnings.push_back(strf("reserved frame_rate_code %d", s.frameRateCode));
  if (s.aspectRatio < 1 || s.aspectRatio > 4) s.warnings.push_back(strf("reserved aspect_ratio %d", s.aspectRatio));

  // reference picture list sets
  bool ok = true;
  s.rpl1IndexExistFlag = br.u(1) != 0;
  s.rpl1SameAsRpl0Flag = br.u(1) != 0;
  marker("before num_ref_pic_list_set[0]");
  for (int list = 0; list < 2 && ok; ++list) {
    if (list == 1 && s.rpl1SameAsRpl0Flag) {
      s.rpls[1] = s.rpls[0];
      break;
    }
    int num = readUe(br, kAvs3MaxRplSets, &ok);
    if (!ok) {
      stop(strf("num_ref_pic_list_set[%d] (invalid value)", list));
      break;
    }
    for (int j = 0; j < num; ++j) {
      Avs3RefPicListSet r;
      if (!readRefPicListSet(br, s.libraryPictureEnableFlag, &r)) {
        ok = false;
        stop(strf("reference_picture_list_set(%d, %d) (invalid)", list, j));
        break;
      }
      s.rpls[list].push_back(r);
    }
  }
  if (ok) {
    s.numRefDefaultActiveMinus1[0] = readUe(br, 16, &ok);
    s.numRefDefaultActiveMinus1[1] = readUe(br, 16, &ok);
    if (!ok) stop("num_ref_default_active_minus1 (invalid)");
  }
  if (!ok || br.overrun()) {
    s.warnings.push_back("reference picture list sets could not be parsed");
    s.parsedBits = int(br.bitPos());
    stop("reference picture list sets");
    return true;
  }
  s.rplParsed = true;
  // coding unit partition parameters
  s.log2LcuSizeMinus2 = int(br.u(3));
  s.log2MinCuSizeMinus2 = int(br.u(2));
  s.log2MaxPartRatioMinus2 = int(br.u(2));
  s.maxSplitTimesMinus6 = int(br.u(3));
  s.log2MinQtSizeMinus2 = int(br.u(3));
  s.log2MaxBtSizeMinus2 = int(br.u(3));
  s.log2MaxEqtSizeMinus3 = int(br.u(2));
  marker("after log2_max_eqt_size_minus3");
  if (br.overrun()) {
    s.warnings.push_back("truncated sequence_header (partition parameters)");
    stop("log2_lcu_size_minus2");
    return true;
  }
  s.partitionParsed = true;
  s.parsedBits = int(br.bitPos());
  if (!s.isMainProfile()) {
    stop(strf("weight_quant_enable_flag (tool flags of profile 0x%02X are not parsed)", unsigned(s.profileId)));
    return true;
  }
  // tool flags (Main / Main10)
  s.weightQuantEnableFlag = br.u(1) != 0;
  if (s.weightQuantEnableFlag) {
    s.loadSeqWeightQuantDataFlag = br.u(1) != 0;
    if (s.loadSeqWeightQuantDataFlag) {
      // weight_quant_matrix(): 4x4 then 8x8 weight_quant_coeff ue(v)
      for (int i = 0; i < 16 + 64 && ok; ++i) readUe(br, 255, &ok);
      if (!ok) {
        s.warnings.push_back("invalid weight_quant_matrix");
        stop("weight_quant_matrix (invalid)");
        return true;
      }
    }
  }
  s.secondaryTransformEnableFlag = br.u(1) != 0;
  s.saoEnableFlag = br.u(1) != 0;
  s.alfEnableFlag = br.u(1) != 0;
  s.affineEnableFlag = br.u(1) != 0;
  s.smvdEnableFlag = br.u(1) != 0;
  s.ipcmEnableFlag = br.u(1) != 0;
  s.amvrEnableFlag = br.u(1) != 0;
  s.numOfHmvpCand = int(br.u(4));
  s.umveEnableFlag = br.u(1) != 0;
  if (s.numOfHmvpCand && s.amvrEnableFlag) s.emvrEnableFlag = br.u(1) != 0;
  s.ipfEnableFlag = br.u(1) != 0;
  s.tscpmEnableFlag = br.u(1) != 0;
  marker("after tscpm_enable_flag");
  s.dtEnableFlag = br.u(1) != 0;
  if (s.dtEnableFlag) s.log2MaxDtSizeMinus4 = int(br.u(2));
  s.pbtEnableFlag = br.u(1) != 0;
  if (!s.lowDelay) s.outputReorderDelay = int(br.u(5));
  s.crossPatchLoopFilterEnableFlag = br.u(1) != 0;
  s.refColocatedPatchFlag = br.u(1) != 0;
  s.stablePatchFlag = br.u(1) != 0;
  if (s.stablePatchFlag) {
    s.uniformPatchFlag = br.u(1) != 0;
    if (s.uniformPatchFlag) {
      marker("before patch_width_minus1");
      s.patchWidthMinus1 = readUe(br, 1u << 16, &ok);
      s.patchHeightMinus1 = readUe(br, 1u << 16, &ok);
    }
  }
  br.u(2);  // reserved_bits
  if (!ok || br.overrun()) {
    s.warnings.push_back("truncated sequence_header (tool flags)");
    s.parsedBits = s.partitionParsed ? s.parsedBits : 0;
    stop("weight_quant_enable_flag");
    return true;
  }
  s.toolsParsed = true;
  s.parsedBits = int(br.bitPos());
  return true;
}

bool parseAvs3PictureHeader(const uint8_t* payload, size_t size, int startCode, const Avs3SequenceHeader* seq,
                            Avs3PictureHeader* out) {
  if (!out) return false;
  Avs3PictureHeader& h = *out;
  h = Avs3PictureHeader();
  if (!payload) size = 0;
  h.intra = startCode == kAvs3IntraPictureHeader;
  h.payloadBits = int(std::min<size_t>(size, size_t(1) << 24) * 8);
  if (size) h.raw.assign(payload, payload + std::min(size, kPicRawMax));
  BitReader br(payload, size);
  auto stop = [&](const std::string& from) {
    h.parsedBits = int(br.bitPos());
    if (h.unparsedFrom.empty()) h.unparsedFrom = from;
  };
  if (h.intra) {
    h.bbvDelay = br.u(32);
    h.timeCodeFlag = br.u(1) != 0;
    if (h.timeCodeFlag) h.timeCode = br.u(24);
  } else {
    h.randomAccessDecodableFlag = br.u(1) != 0;
    h.bbvDelay = br.u(32);
    h.pictureCodingType = int(br.u(2));
    if (h.pictureCodingType != kAvs3CodingTypeP && h.pictureCodingType != kAvs3CodingTypeB)
      h.warnings.push_back(strf("reserved picture_coding_type %d", h.pictureCodingType));
  }
  if (br.overrun()) {
    h.error = "truncated picture header";
    stop("picture header (truncated)");
    return false;
  }
  if (!seq || !seq->valid) {
    stop("decode_order_index (no sequence header)");
    return false;
  }
  if (seq->libraryStreamFlag || seq->libraryPictureEnableFlag) {
    stop("decode_order_index (library picture syntax is not parsed)");
    return false;
  }
  bool ok = true;
  h.decodeOrderIndex = int(br.u(8));
  if (seq->temporalIdEnableFlag) h.temporalId = int(br.u(3));
  if (!seq->lowDelay) h.pictureOutputDelay = readUe(br, 1u << 16, &ok);
  else h.bbvCheckTimes = readUe(br, 1u << 16, &ok);
  h.progressiveFrame = br.u(1) != 0;
  h.pictureStructure = h.progressiveFrame ? 1 : int(br.u(1));
  h.topFieldFirst = br.u(1) != 0;
  h.repeatFirstField = br.u(1) != 0;
  if (seq->fieldCodedSequence) {
    h.topFieldPictureFlag = br.u(1) != 0;
    br.u(1);  // reserved_bits
  }
  if (!ok || br.overrun()) {
    h.error = "truncated picture header";
    stop("decode_order_index (truncated)");
    return false;
  }
  h.valid = true;
  if (!seq->rplParsed) {
    stop("ref_pic_list_set_flag (sequence header reference picture lists unavailable)");
    return true;
  }
  // reference picture lists
  for (int list = 0; list < 2; ++list) {
    if (list == 1 && !seq->rpl1IndexExistFlag) h.refPicListSetFlag[1] = h.refPicListSetFlag[0];
    else h.refPicListSetFlag[list] = br.u(1) != 0;
    const std::vector<Avs3RefPicListSet>& sets = seq->rpls[list];
    if (h.refPicListSetFlag[list]) {
      int idx = 0;
      if (list == 1 && !seq->rpl1IndexExistFlag) idx = h.refPicListSetIdx[0];
      else if (sets.size() > 1) idx = readUe(br, kAvs3MaxRplSets, &ok);
      h.refPicListSetIdx[list] = idx;
      if (idx >= 0 && size_t(idx) < sets.size()) h.rpl[list] = sets[size_t(idx)];
      else h.warnings.push_back(strf("ref_pic_list_set_idx[%d] = %d out of range (%zu sets)", list, idx, sets.size()));
    } else if (!readRefPicListSet(br, false, &h.rpl[list])) {
      ok = false;
    }
    if (!ok) break;
  }
  if (!ok || br.overrun()) {
    h.warnings.push_back("invalid / truncated reference picture list");
    stop("reference picture lists (invalid)");
    return true;
  }
  const bool isB = !h.intra && h.pictureCodingType == kAvs3CodingTypeB;
  if (!h.intra) {
    h.numRefIdxActiveOverrideFlag = br.u(1) != 0;
    if (h.numRefIdxActiveOverrideFlag) {
      h.numRefIdxActive[0] = readUe(br, 16, &ok) + 1;
      if (isB) h.numRefIdxActive[1] = readUe(br, 16, &ok) + 1;
    } else {
      h.numRefIdxActive[0] = seq->numRefDefaultActiveMinus1[0] + 1;
      h.numRefIdxActive[1] = isB ? seq->numRefDefaultActiveMinus1[1] + 1 : 0;
    }
  }
  h.fixedPictureQpFlag = br.u(1) != 0;
  h.pictureQp = int(br.u(7));
  if (!ok || br.overrun()) {
    h.error = "truncated picture header (picture_qp)";
    h.pictureQp = -1;
    stop("num_ref_idx_active_override_flag (truncated)");
    return true;
  }
  h.qpParsed = true;
  int maxQp = 63 + 8 * (seq->codingBitDepth() - 8);
  if (h.pictureQp > maxQp) h.warnings.push_back(strf("picture_qp %d exceeds %d", h.pictureQp, maxQp));
  if (!h.intra && !(isB && h.pictureStructure == 1)) br.u(1);  // reserved_bits
  // deblocking filter parameters
  h.loopFilterDisableFlag = br.u(1) != 0;
  if (!h.loopFilterDisableFlag) {
    h.loopFilterParameterFlag = br.u(1) != 0;
    if (h.loopFilterParameterFlag) {
      h.alphaCOffset = readSe(br, &ok);
      h.betaOffset = readSe(br, &ok);
    }
  }
  h.chromaQuantParamDisableFlag = br.u(1) != 0;
  if (!h.chromaQuantParamDisableFlag) {
    h.chromaQuantParamDeltaCb = readSe(br, &ok);
    h.chromaQuantParamDeltaCr = readSe(br, &ok);
  }
  if (!ok || br.overrun()) {
    h.warnings.push_back("truncated picture header (loop filter / chroma quant parameters)");
    stop("loop_filter_disable_flag (truncated)");
    return true;
  }
  h.complete = true;
  stop("picture-level weight quant / ALF parameters and following fields (not parsed)");
  return true;
}

bool parseAvs3SequenceDisplayExtension(const uint8_t* payload, size_t size, Avs3SequenceDisplayExtension* out) {
  if (!out) return false;
  *out = Avs3SequenceDisplayExtension();
  if (!payload || size == 0) return false;
  BitReader br(payload, size);
  if (br.u(4) != 2) return false;
  Avs3SequenceDisplayExtension& e = *out;
  e.videoFormat = int(br.u(3));
  e.sampleRange = br.u(1) != 0;
  e.colourDescription = br.u(1) != 0;
  if (e.colourDescription) {
    e.colourPrimaries = int(br.u(8));
    e.transferCharacteristics = int(br.u(8));
    e.matrixCoefficients = int(br.u(8));
  }
  e.displayHorizontalSize = int(br.u(14));
  br.u(1);  // marker_bit
  e.displayVerticalSize = int(br.u(14));
  e.tdModeFlag = br.u(1) != 0;
  if (e.tdModeFlag) {
    e.tdPackingMode = int(br.u(8));
    e.viewReverseFlag = br.u(1) != 0;
  }
  e.valid = !br.overrun();
  return e.valid;
}

int avs3ProbeStream(const uint8_t* data, size_t size) {
  if (!data || size < 8) return 0;
  size_t n = std::min(size, kProbeScanMax);
  int count = 0, inter = 0;
  for (size_t i = 0; i + 4 <= n && count < 64; ++i) {
    if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1) continue;
    if (count == 0 && i > 4096) return 0;   // elementary streams start with a start code
    ++count;
    uint8_t sc = data[i + 3];
    if (sc == kAvs3SequenceHeader) {
      Avs3SequenceHeader s;
      size_t avail = std::min<size_t>(n - (i + 4), 512);
      parseAvs3SequenceHeader(data + i + 4, avail, &s);
      bool knownProfile = s.profileId == kAvs3ProfileMain || s.profileId == kAvs3ProfileMain10 ||
                          s.profileId == kAvs3ProfileHigh || s.profileId == kAvs3ProfileHigh10;
      if (s.valid && s.markerBitErrors == 0 && knownProfile && (s.chromaFormat == 1 || s.chromaFormat == 2) &&
          avs3SamplePrecisionBits(s.samplePrecision) && s.frameRateCode >= 1 && s.frameRateCode <= 13)
        return 10;
    } else if (sc == kAvs3InterPictureHeader) {
      ++inter;
    }
    i += 2;
  }
  return inter >= 2 ? 5 : 0;
}

// ---------------------------------------------------------------- parser

Avs3Parser::Avs3Parser() = default;

void Avs3Parser::reset() { *this = Avs3Parser(); }

void Avs3Parser::error(const std::string& msg, Avs3Picture* pic) {
  ++errors_;
  lastError_ = msg;
  if (pic) {
    ++pic->info.parseErrors;
    pic->info.lastError = msg;
    pic->info.flags |= kPicParseError;
  }
}

void Avs3Parser::feed(const uint8_t* data, size_t size) {
  if (!data || size == 0) return;
  splitter_.feed(data, size, [this](const AnnexBSplitter::Output& o) { onUnit(o); });
}

void Avs3Parser::flush() {
  splitter_.flush([this](const AnnexBSplitter::Output& o) { onUnit(o); });
  if (picOpen_) finishPicture(splitter_.bytesFed());
}

bool Avs3Parser::popPicture(Avs3Picture* out) {
  if (out_.empty()) return false;
  if (out) *out = std::move(out_.front());
  out_.pop_front();
  return true;
}

void Avs3Parser::finishPicture(int64_t endOffset) {
  if (!picOpen_) return;
  cur_.info.byteOffset = curStart_;
  cur_.info.sizeBytes = endOffset > curStart_ ? endOffset - curStart_ : 0;
  cur_.info.sliceCount = cur_.patchCount;
  if (cur_.patchCount == 0) error(strf("picture %lld has no patch", static_cast<long long>(picCount_ - 1)), &cur_);
  maxPatches_ = std::max(maxPatches_, cur_.patchCount);
  out_.push_back(std::move(cur_));
  cur_ = Avs3Picture();
  picOpen_ = false;
  picEnded_ = false;
  afterPictureHeader_ = false;
}

void Avs3Parser::onUnit(const AnnexBSplitter::Output& o) {
  ++unitCount_;
  if (o.data.empty()) return;
  const int sc = o.data[0];
  const int64_t unitStart = o.offset - o.startCodeLen;
  const uint8_t* pl = o.data.data() + 1;
  const size_t pn = o.data.size() - 1;
  if (picEnded_) finishPicture(unitStart);
  auto addPreamble = [&]() {
    if (preambleStart_ < 0) preambleStart_ = unitStart;
    ++preambleUnits_;
  };
  auto preambleError = [&](const std::string& msg) {
    ++errors_;
    lastError_ = msg;
    ++preambleErrors_;
    preambleLastError_ = msg;
  };

  if (sc == kAvs3SequenceHeader) {
    if (picOpen_) finishPicture(unitStart);
    addPreamble();
    preambleSeq_ = true;
    ++seqCount_;
    Avs3SequenceHeader s;
    parseAvs3SequenceHeader(pl, pn, &s);
    if (!s.error.empty()) preambleError("sequence_header: " + s.error);
    for (const auto& w : s.warnings) preambleError("sequence_header: " + w);
    if (s.valid) {
      if (haveSeq_ && (s.horizontalSize != seq_.horizontalSize || s.verticalSize != seq_.verticalSize || s.profileId != seq_.profileId))
        lastError_ = "sequence parameters changed";  // informational (new sequence)
      seq_ = s;
      haveSeq_ = true;
    }
    return;
  }
  if (sc == kAvs3IntraPictureHeader || sc == kAvs3InterPictureHeader) {
    if (picOpen_) finishPicture(unitStart);
    cur_ = Avs3Picture();
    picOpen_ = true;
    afterPictureHeader_ = true;
    curStart_ = preambleStart_ >= 0 ? preambleStart_ : unitStart;
    cur_.sequenceHeaderBefore = preambleSeq_;
    cur_.extensionCount = preambleExt_;
    cur_.userDataCount = preambleUser_;
    PictureInfo& info = cur_.info;
    info.nalCount = preambleUnits_ + 1;
    if (preambleErrors_ > 0) {
      info.parseErrors += preambleErrors_;
      info.lastError = preambleLastError_;
      info.flags |= kPicParseError;
    }
    preambleStart_ = -1;
    preambleUnits_ = 0;
    preambleSeq_ = false;
    preambleExt_ = preambleUser_ = preambleErrors_ = 0;
    preambleLastError_.clear();
    ++picCount_;

    Avs3PictureHeader& h = cur_.header;
    parseAvs3PictureHeader(pl, pn, sc, haveSeq_ ? &seq_ : nullptr, &h);
    if (!h.error.empty()) error("picture header: " + h.error, &cur_);
    for (const auto& w : h.warnings) error("picture header: " + w, &cur_);
    if (!haveSeq_) error("picture header without a preceding sequence header", &cur_);
    lastPic_ = h;
    info.type = h.pictureType();
    if (h.intra) {
      info.isKeyFrame = true;
      info.isIrap = true;
      ++iCount_;
    } else if (info.type == mats::PictureType::P) {
      ++pCount_;
    } else if (info.type == mats::PictureType::B) {
      ++bCount_;
    }
    if (!h.intra && !h.randomAccessDecodableFlag) info.flags |= kPicRasl;
    if (h.topFieldFirst) info.flags |= kPicTopFieldFirst;
    if (h.repeatFirstField) info.flags |= kPicRepeatFirstField;
    if (haveSeq_) {
      info.width = seq_.horizontalSize;
      info.height = seq_.verticalSize;
      if (seq_.fieldCodedSequence) info.fieldStructure = h.topFieldPictureFlag ? FieldStructure::TopField : FieldStructure::BottomField;
    }
    if (h.valid) {
      if (prevDoi_ >= 0 && h.decodeOrderIndex < prevDoi_) ++doiCycles_;
      prevDoi_ = h.decodeOrderIndex;
      cur_.decodeOrderIndexFull = doiCycles_ * 256 + h.decodeOrderIndex;
      int64_t poc = cur_.decodeOrderIndexFull;
      if (!seq_.lowDelay) poc += h.pictureOutputDelay - seq_.outputReorderDelay;
      info.poc = int32_t(poc);
      info.pocValid = true;
      info.temporalId = h.temporalId;
      maxTemporalId_ = std::max(maxTemporalId_, h.temporalId);
    }
    if (h.qpParsed) {
      info.qpMin = info.qpMax = h.pictureQp;
      info.qpAvg = double(h.pictureQp);
      if (qpMin_ < 0 || h.pictureQp < qpMin_) qpMin_ = h.pictureQp;
      if (h.pictureQp > qpMax_) qpMax_ = h.pictureQp;
    }
    info.codecTypeName = h.intra ? "I (intra_picture_header)"
                                 : strf("%s (inter_picture_header%s)", h.typeName(),
                                        h.randomAccessDecodableFlag ? "" : ", not random access decodable");
    return;
  }
  if (sc == kAvs3Extension || sc == kAvs3UserData) {
    if (picOpen_ && afterPictureHeader_) {
      ++cur_.info.nalCount;
      if (sc == kAvs3Extension) ++cur_.extensionCount;
      else ++cur_.userDataCount;
    } else {
      if (picOpen_) finishPicture(unitStart);
      addPreamble();
      if (sc == kAvs3Extension) ++preambleExt_;
      else ++preambleUser_;
    }
    if (sc == kAvs3Extension && pn > 0) {
      Avs3ExtensionInfo e;
      e.extensionId = pl[0] >> 4;
      e.sizeBytes = pn + 1;
      e.streamOffset = unitStart;
      auto it = std::find_if(extensions_.begin(), extensions_.end(), [&](const Avs3ExtensionInfo& x) { return x.extensionId == e.extensionId; });
      if (it != extensions_.end()) *it = e;
      else extensions_.push_back(e);
      if (e.extensionId == 2) {
        Avs3SequenceDisplayExtension d;
        if (parseAvs3SequenceDisplayExtension(pl, pn, &d)) display_ = d;
        else if (picOpen_ && afterPictureHeader_) error("invalid sequence_display_extension", &cur_);
        else preambleError("invalid sequence_display_extension");
      }
    } else if (sc == kAvs3UserData && pn > 0) {
      std::string text = printableText(pl, pn, 1024);
      if (!text.empty() && !encoder_.present) {
        EncoderInfo e = parseEncoderInfoText(text);
        e.present = true;
        if (e.text.empty()) e.text = text;
        if (e.name.empty()) {
          // AVS3 encoders (not in the generic signature table)
          static const char* const kAvs3Encoders[] = {"uavs3e", "xavs3", "HPM", "AVS3enc", "Arcvideo"};
          for (const char* name : kAvs3Encoders) {
            size_t p = text.find(name);
            if (p == std::string::npos) continue;
            e.name = name;
            std::string rest = trim(text.substr(p + std::strlen(name)));
            size_t sp = rest.find(' ');
            e.version = sp == std::string::npos ? rest : rest.substr(0, sp);
            break;
          }
        }
        encoder_ = e;
      }
      userDataText_ = text;
    }
    return;
  }
  if (sc == kAvs3SequenceEnd) {
    if (picOpen_) {
      ++cur_.info.nalCount;
      cur_.sequenceEnd = true;
      picEnded_ = true;
    } else {
      addPreamble();
    }
    afterPictureHeader_ = false;
    return;
  }
  if (sc == kAvs3VideoEdit) {
    if (picOpen_) finishPicture(unitStart);
    addPreamble();
    return;
  }
  if (sc <= kAvs3PatchEnd) {
    if (!picOpen_) {
      preambleError(strf("%s 0x%02X outside a picture", avs3StartCodeName(sc), unsigned(sc)));
      addPreamble();
      return;
    }
    ++cur_.info.nalCount;
    if (sc <= kAvs3PatchStartMax) {
      ++cur_.patchCount;
      ++patchTotal_;
    }
    afterPictureHeader_ = false;
    return;
  }
  // reserved (0x90..0xAF, 0xB4) and system start codes (0xB8..0xFF)
  std::string msg = strf("unexpected %s 0x%02X", avs3StartCodeName(sc), unsigned(sc));
  if (picOpen_) {
    ++cur_.info.nalCount;
    error(msg, &cur_);
  } else {
    addPreamble();
    preambleError(msg);
  }
}

// ---------------------------------------------------------------- results

double Avs3Parser::frameRate() const { return haveSeq_ ? seq_.frameRate() : 0.0; }
int Avs3Parser::width() const { return haveSeq_ ? seq_.horizontalSize : 0; }
int Avs3Parser::height() const { return haveSeq_ ? seq_.verticalSize : 0; }

Json Avs3Parser::headersJson() const {
  Json j = Json::object();
  j.set("format", streamFormatName(StreamFormat::Avs3Es));
  if (haveSeq_) j.set("sequence_header", seq_.toJson());
  if (display_.valid) j.set("sequence_display_extension", display_.toJson());
  if (!extensions_.empty()) {
    Json e = Json::array();
    for (const auto& x : extensions_) e.push_back(x.toJson());
    j.set("extensions", e);
  }
  if (!userDataText_.empty()) j.set("user_data", userDataText_);
  if (encoder_.present) j.set("encoder", encoder_.toJson());
  if (picCount_ > 0) j.set("last_picture_header", lastPic_.toJson());
  Json stats = Json::object();
  stats.set("sequence_headers", Json(double(seqCount_)));
  stats.set("pictures", Json(double(picCount_)));
  stats.set("i_pictures", Json(double(iCount_)));
  stats.set("p_pictures", Json(double(pCount_)));
  stats.set("b_pictures", Json(double(bCount_)));
  stats.set("patches", Json(double(patchTotal_)));
  stats.set("start_code_units", Json(double(unitCount_)));
  stats.set("picture_qp_min", qpMin_);
  stats.set("picture_qp_max", qpMax_);
  stats.set("parse_errors", Json(double(errors_)));
  j.set("stats", stats);
  return j;
}

void Avs3Parser::encoderParameters(NameValueList* out) const {
  if (!out) return;
  if (!haveSeq_) {
    addParam(*out, "Status", "no AVS3 sequence header parsed");
    return;
  }
  const Avs3SequenceHeader& s = seq_;
  addParam(*out, "Profile", avs3ProfileName(s.profileId));
  addParam(*out, "Level", avs3LevelName(s.levelId));
  addParam(*out, "Resolution", strf("%dx%d", s.horizontalSize, s.verticalSize));
  if (display_.valid) addParam(*out, "Display size", strf("%dx%d", display_.displayHorizontalSize, display_.displayVerticalSize));
  addParam(*out, "Chroma format", avs3ChromaFormatName(s.chromaFormat));
  addParam(*out, "Bit depth", s.encodingPrecision ? strf("%d (encoding %d)", s.bitDepth(), s.codingBitDepth()) : strf("%d", s.bitDepth()));
  addParam(*out, "Scan", s.progressiveSequence ? "progressive" : (s.fieldCodedSequence ? "interlaced (field coded)" : "interlaced (frame coded)"));
  addParam(*out, "Aspect ratio", avs3AspectRatioName(s.aspectRatio));
  addParam(*out, "Frame rate", s.frameRate() > 0 ? fpsString(s.frameRate()) : strf("reserved (code %d)", s.frameRateCode));
  addParam(*out, "Declared bit rate", humanBitrate(double(s.bitRateBps())));
  addParam(*out, "BBV buffer size", strf("%llu bits", static_cast<unsigned long long>(s.bbvBufferSizeBits())));
  addParam(*out, "Low delay", s.lowDelay ? "yes" : "no");
  addParam(*out, "Temporal ID", s.temporalIdEnableFlag ? strf("enabled (max %d seen)", maxTemporalId_) : "disabled");
  addParam(*out, "Max DPB size", strf("%d", s.maxDpbMinus1 + 1));
  if (s.libraryStreamFlag || s.libraryPictureEnableFlag) addParam(*out, "Library pictures", s.libraryStreamFlag ? "library stream" : "enabled");
  if (s.rplParsed) {
    addParam(*out, "Reference picture list sets", strf("L0 %zu, L1 %zu%s", s.rpls[0].size(), s.rpls[1].size(), s.rpl1SameAsRpl0Flag ? " (L1 = L0)" : ""));
    addParam(*out, "Default active references", strf("L0 %d, L1 %d", s.numRefDefaultActiveMinus1[0] + 1, s.numRefDefaultActiveMinus1[1] + 1));
  }
  if (s.partitionParsed) {
    addParam(*out, "LCU size", strf("%dx%d", s.lcuSize(), s.lcuSize()));
    addParam(*out, "Min CU size", strf("%d", 1 << (s.log2MinCuSizeMinus2 + 2)));
    addParam(*out, "Partitioning", strf("max split %d, min QT %d, max BT %d, max EQT %d, max part ratio %d", s.maxSplitTimesMinus6 + 6,
                                        1 << (s.log2MinQtSizeMinus2 + 2), 1 << (s.log2MaxBtSizeMinus2 + 2), 1 << (s.log2MaxEqtSizeMinus3 + 3),
                                        1 << (s.log2MaxPartRatioMinus2 + 2)));
  }
  if (s.toolsParsed) {
    std::string tools;
    auto tool = [&tools](const char* name, bool on) {
      if (!on) return;
      if (!tools.empty()) tools += ", ";
      tools += name;
    };
    tool("weight_quant", s.weightQuantEnableFlag);
    tool("secondary_transform", s.secondaryTransformEnableFlag);
    tool("sao", s.saoEnableFlag);
    tool("alf", s.alfEnableFlag);
    tool("affine", s.affineEnableFlag);
    tool("smvd", s.smvdEnableFlag);
    tool("ipcm", s.ipcmEnableFlag);
    tool("amvr", s.amvrEnableFlag);
    tool("umve", s.umveEnableFlag);
    tool("emvr", s.emvrEnableFlag);
    tool("ipf", s.ipfEnableFlag);
    tool("tscpm", s.tscpmEnableFlag);
    tool("dt", s.dtEnableFlag);
    tool("pbt", s.pbtEnableFlag);
    addParam(*out, "Coding tools", tools.empty() ? "none" : tools);
    addParam(*out, "HMVP candidates", strf("%d", s.numOfHmvpCand));
    if (!s.lowDelay) addParam(*out, "Output reorder delay", strf("%d", s.outputReorderDelay));
    addParam(*out, "Patches", s.stablePatchFlag ? (s.uniformPatchFlag ? strf("stable, uniform %dx%d LCUs", s.patchWidthMinus1 + 1, s.patchHeightMinus1 + 1) : std::string("stable"))
                                                : std::string("not stable"));
  } else if (!s.unparsedFrom.empty()) {
    addParam(*out, "Sequence header", "partially parsed (from " + s.unparsedFrom + ")");
  }
  if (display_.valid && display_.colourDescription) {
    addParam(*out, "Colour primaries", colourPrimariesName(display_.colourPrimaries));
    addParam(*out, "Transfer characteristics", transferCharacteristicsName(display_.transferCharacteristics));
    addParam(*out, "Matrix coefficients", matrixCoefficientsName(display_.matrixCoefficients));
  }
  if (qpMin_ >= 0) addParam(*out, "Picture QP", strf("min %d, max %d", qpMin_, qpMax_));
  if (maxPatches_ > 0) addParam(*out, "Patches per picture (max)", strf("%d", maxPatches_));
}

}  // namespace codec
}  // namespace mats
