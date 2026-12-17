#include "mats/codec/Mpeg2VideoParser.h"

#include <algorithm>
#include <cstring>

#include "mats/core/BitReader.h"
#include "mats/core/StringUtil.h"
#include "mats/codec/Nal.h"

namespace mats {
namespace codec {

// ---------------------------------------------------------------- tables

const char* mpeg2StartCodeName(int code) {
  if (code >= kMpeg2ScSliceMin && code <= kMpeg2ScSliceMax) return "slice_start_code";
  switch (code) {
    case kMpeg2ScPicture: return "picture_start_code";
    case 0xB0: case 0xB1: case 0xB6: return "reserved";
    case kMpeg2ScUserData: return "user_data_start_code";
    case kMpeg2ScSequenceHeader: return "sequence_header_code";
    case kMpeg2ScSequenceError: return "sequence_error_code";
    case kMpeg2ScExtension: return "extension_start_code";
    case kMpeg2ScSequenceEnd: return "sequence_end_code";
    case kMpeg2ScGroup: return "group_start_code";
    default: return code >= 0xB9 ? "system_start_code" : "unknown";
  }
}

const char* mpeg2ExtensionName(int id) {
  switch (id) {
    case kMpeg2ExtSequence: return "sequence_extension";
    case kMpeg2ExtSequenceDisplay: return "sequence_display_extension";
    case kMpeg2ExtQuantMatrix: return "quant_matrix_extension";
    case kMpeg2ExtCopyright: return "copyright_extension";
    case kMpeg2ExtSequenceScalable: return "sequence_scalable_extension";
    case kMpeg2ExtPictureDisplay: return "picture_display_extension";
    case kMpeg2ExtPictureCoding: return "picture_coding_extension";
    case kMpeg2ExtPictureSpatialScalable: return "picture_spatial_scalable_extension";
    case kMpeg2ExtPictureTemporalScalable: return "picture_temporal_scalable_extension";
    case kMpeg2ExtCameraParameters: return "camera_parameters_extension";
    case kMpeg2ExtItuT: return "ITU-T_extension";
    default: return "reserved_extension";
  }
}

const char* mpeg2ProfileName(int profile) {
  switch (profile) {
    case 1: return "High";
    case 2: return "Spatially Scalable";
    case 3: return "SNR Scalable";
    case 4: return "Main";
    case 5: return "Simple";
    default: return "Reserved";
  }
}

const char* mpeg2LevelName(int level) {
  switch (level) {
    case 4: return "High";
    case 6: return "High 1440";
    case 8: return "Main";
    case 10: return "Low";
    default: return "Reserved";
  }
}

std::string mpeg2ProfileLevelString(int v) {
  if (v & 0x80) {
    switch (v) {
      case 0x82: return "4:2:2@High";
      case 0x85: return "4:2:2@Main";
      case 0x8A: return "Multi-view@High";
      case 0x8B: return "Multi-view@High 1440";
      case 0x8D: return "Multi-view@Main";
      case 0x8E: return "Multi-view@Low";
      default: return strf("escape profile_and_level 0x%02X", v);
    }
  }
  int profile = (v >> 4) & 7;
  int level = v & 0xF;
  std::string p = mpeg2ProfileName(profile);
  std::string l = mpeg2LevelName(level);
  if (p == "Reserved") p = strf("profile %d", profile);
  if (l == "Reserved") l = strf("level %d", level);
  return p + "@" + l;
}

double mpeg2FrameRate(int code, int extN, int extD) {
  static const double kRates[9] = {0.0, 24000.0 / 1001.0, 24.0, 25.0, 30000.0 / 1001.0, 30.0, 50.0, 60000.0 / 1001.0, 60.0};
  if (code < 1 || code > 8) return 0.0;
  return kRates[code] * double(extN + 1) / double(extD + 1);
}

const char* mpeg2AspectRatioName(int code) {
  switch (code) {
    case 1: return "1:1 (square sample)";
    case 2: return "4:3";
    case 3: return "16:9";
    case 4: return "2.21:1";
    case 0: return "forbidden";
    default: return "reserved";
  }
}

double mpeg1PelAspectRatio(int code) {
  static const double kTable[15] = {0.0, 1.0, 0.6735, 0.7031, 0.7615, 0.8055, 0.8437, 0.8935,
                                    0.9157, 0.9815, 1.0255, 1.0695, 1.0950, 1.1575, 1.2015};
  if (code < 1 || code > 14) return 0.0;
  return kTable[code];
}

const char* mpeg2ChromaFormatName(int f) {
  switch (f) {
    case 1: return "4:2:0";
    case 2: return "4:2:2";
    case 3: return "4:4:4";
    default: return "reserved";
  }
}

const char* mpeg2PictureStructureName(int s) {
  switch (s) {
    case 1: return "Top field";
    case 2: return "Bottom field";
    case 3: return "Frame";
    default: return "reserved";
  }
}

const char* mpeg2PictureCodingTypeName(int t) {
  switch (t) {
    case 1: return "I";
    case 2: return "P";
    case 3: return "B";
    case 4: return "D";
    default: return "reserved";
  }
}

const char* mpeg2ScalableModeName(int m) {
  switch (m) {
    case 0: return "data partitioning";
    case 1: return "spatial scalability";
    case 2: return "SNR scalability";
    case 3: return "temporal scalability";
    default: return "unknown";
  }
}

int mpeg2QuantiserScale(int code, bool qScaleType) {
  static const int kNonLinear[32] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 18, 20, 22,
                                     24, 28, 32, 36, 40, 44, 48, 52, 56, 64, 72, 80, 88, 96, 104, 112};
  if (code < 0 || code > 31) return 0;
  return qScaleType ? kNonLinear[code] : 2 * code;
}

// ---------------------------------------------------------------- Json helpers

namespace {

Json matrixJson(const uint8_t* m) {
  Json a = Json::array();
  for (int i = 0; i < 64; ++i) a.push_back(int(m[i]));
  return a;
}

void readMatrix(BitReader& br, uint8_t* m) {
  for (int i = 0; i < 64; ++i) m[i] = uint8_t(br.u(8));
}

}  // namespace

Json Mpeg2SequenceHeader::toJson() const {
  Json j = Json::object();
  j.set("horizontal_size_value", horizontalSizeValue);
  j.set("vertical_size_value", verticalSizeValue);
  j.set("aspect_ratio_information", strf("%d (%s)", aspectRatioInformation, mpeg2AspectRatioName(aspectRatioInformation)));
  j.set("frame_rate_code", strf("%d (%s fps)", frameRateCode, fpsString(mpeg2FrameRate(frameRateCode)).c_str()));
  j.set("bit_rate_value", Json(double(bitRateValue)));
  j.set("bit_rate_value_bps", bitRateValue == 0x3FFFF ? Json("variable") : Json(double(bitRateValue) * 400.0));
  j.set("marker_bit", markerBit);
  j.set("vbv_buffer_size_value", vbvBufferSizeValue);
  j.set("vbv_buffer_size_bits", Json(double(vbvBufferSizeValue) * 16.0 * 1024.0));
  j.set("constrained_parameters_flag", constrainedParametersFlag);
  j.set("load_intra_quantiser_matrix", loadIntraQuantiserMatrix);
  if (loadIntraQuantiserMatrix) j.set("intra_quantiser_matrix", matrixJson(intraQuantiserMatrix));
  j.set("load_non_intra_quantiser_matrix", loadNonIntraQuantiserMatrix);
  if (loadNonIntraQuantiserMatrix) j.set("non_intra_quantiser_matrix", matrixJson(nonIntraQuantiserMatrix));
  return j;
}

Json Mpeg2SequenceExtension::toJson() const {
  Json j = Json::object();
  j.set("profile_and_level_indication", strf("0x%02X (%s)", profileAndLevelIndication, profileLevelString().c_str()));
  j.set("escape_bit", escapeBit);
  if (!escapeBit) {
    j.set("profile", strf("%d (%s)", profile, mpeg2ProfileName(profile)));
    j.set("level", strf("%d (%s)", level, mpeg2LevelName(level)));
  }
  j.set("progressive_sequence", progressiveSequence);
  j.set("chroma_format", strf("%d (%s)", chromaFormat, mpeg2ChromaFormatName(chromaFormat)));
  j.set("horizontal_size_extension", horizontalSizeExtension);
  j.set("vertical_size_extension", verticalSizeExtension);
  j.set("bit_rate_extension", bitRateExtension);
  j.set("marker_bit", markerBit);
  j.set("vbv_buffer_size_extension", vbvBufferSizeExtension);
  j.set("low_delay", lowDelay);
  j.set("frame_rate_extension_n", frameRateExtensionN);
  j.set("frame_rate_extension_d", frameRateExtensionD);
  return j;
}

ColourDescription Mpeg2SequenceDisplayExtension::colour() const {
  ColourDescription c;
  c.present = colourDescription;
  if (colourDescription) {
    c.primaries = colourPrimaries;
    c.transfer = transferCharacteristics;
    c.matrix = matrixCoefficients;
  }
  c.fullRangeKnown = false;
  return c;
}

Json Mpeg2SequenceDisplayExtension::toJson() const {
  Json j = Json::object();
  j.set("video_format", strf("%d (%s)", videoFormat, videoFormatName(videoFormat)));
  j.set("colour_description", colourDescription);
  if (colourDescription) {
    j.set("colour_primaries", strf("%d (%s)", colourPrimaries, colourPrimariesName(colourPrimaries)));
    j.set("transfer_characteristics", strf("%d (%s)", transferCharacteristics, transferCharacteristicsName(transferCharacteristics)));
    j.set("matrix_coefficients", strf("%d (%s)", matrixCoefficients, matrixCoefficientsName(matrixCoefficients)));
  }
  j.set("display_horizontal_size", displayHorizontalSize);
  j.set("display_vertical_size", displayVerticalSize);
  return j;
}

Json Mpeg2SequenceScalableExtension::toJson() const {
  Json j = Json::object();
  j.set("scalable_mode", strf("%d (%s)", scalableMode, mpeg2ScalableModeName(scalableMode)));
  j.set("layer_id", layerId);
  if (scalableMode == 1) {
    j.set("lower_layer_prediction_horizontal_size", lowerLayerPredictionHorizontalSize);
    j.set("lower_layer_prediction_vertical_size", lowerLayerPredictionVerticalSize);
    j.set("horizontal_subsampling_factor_m", horizontalSubsamplingFactorM);
    j.set("horizontal_subsampling_factor_n", horizontalSubsamplingFactorN);
    j.set("vertical_subsampling_factor_m", verticalSubsamplingFactorM);
    j.set("vertical_subsampling_factor_n", verticalSubsamplingFactorN);
  }
  if (scalableMode == 3) {
    j.set("picture_mux_enable", pictureMuxEnable);
    if (pictureMuxEnable) j.set("mux_to_progressive_sequence", muxToProgressiveSequence);
    j.set("picture_mux_order", pictureMuxOrder);
    j.set("picture_mux_factor", pictureMuxFactor);
  }
  return j;
}

std::string Mpeg2GopHeader::timeCodeString() const {
  return strf("%02d:%02d:%02d%c%02d", hours, minutes, seconds, dropFrameFlag ? ';' : ':', pictures);
}

Json Mpeg2GopHeader::toJson() const {
  Json j = Json::object();
  j.set("drop_frame_flag", dropFrameFlag);
  j.set("time_code", timeCodeString());
  j.set("time_code_hours", hours);
  j.set("time_code_minutes", minutes);
  j.set("time_code_seconds", seconds);
  j.set("time_code_pictures", pictures);
  j.set("closed_gop", closedGop);
  j.set("broken_link", brokenLink);
  return j;
}

Json Mpeg2PictureHeader::toJson() const {
  Json j = Json::object();
  j.set("temporal_reference", temporalReference);
  j.set("picture_coding_type", strf("%d (%s)", pictureCodingType, codingTypeName()));
  j.set("vbv_delay", vbvDelay == 0xFFFF ? Json("0xFFFF (variable)") : Json(vbvDelay));
  if (pictureCodingType == 2 || pictureCodingType == 3) {
    j.set("full_pel_forward_vector", fullPelForwardVector);
    j.set("forward_f_code", forwardFCode);
  }
  if (pictureCodingType == 3) {
    j.set("full_pel_backward_vector", fullPelBackwardVector);
    j.set("backward_f_code", backwardFCode);
  }
  j.set("extra_information_picture_bytes", extraInformationCount);
  return j;
}

Json Mpeg2PictureCodingExtension::toJson() const {
  Json j = Json::object();
  j.set("f_code_0_0_forward_horizontal", fCode[0][0]);
  j.set("f_code_0_1_forward_vertical", fCode[0][1]);
  j.set("f_code_1_0_backward_horizontal", fCode[1][0]);
  j.set("f_code_1_1_backward_vertical", fCode[1][1]);
  j.set("intra_dc_precision", strf("%d (%d bit)", intraDcPrecision, 8 + intraDcPrecision));
  j.set("picture_structure", strf("%d (%s)", pictureStructure, mpeg2PictureStructureName(pictureStructure)));
  j.set("top_field_first", topFieldFirst);
  j.set("frame_pred_frame_dct", framePredFrameDct);
  j.set("concealment_motion_vectors", concealmentMotionVectors);
  j.set("q_scale_type", qScaleType);
  j.set("intra_vlc_format", intraVlcFormat);
  j.set("alternate_scan", alternateScan);
  j.set("repeat_first_field", repeatFirstField);
  j.set("chroma_420_type", chroma420Type);
  j.set("progressive_frame", progressiveFrame);
  j.set("composite_display_flag", compositeDisplayFlag);
  if (compositeDisplayFlag) {
    j.set("v_axis", vAxis);
    j.set("field_sequence", fieldSequence);
    j.set("sub_carrier", subCarrier);
    j.set("burst_amplitude", burstAmplitude);
    j.set("sub_carrier_phase", subCarrierPhase);
  }
  return j;
}

Json Mpeg2QuantMatrixExtension::toJson() const {
  Json j = Json::object();
  j.set("load_intra_quantiser_matrix", loadIntraQuantiserMatrix);
  if (loadIntraQuantiserMatrix) j.set("intra_quantiser_matrix", matrixJson(intraQuantiserMatrix));
  j.set("load_non_intra_quantiser_matrix", loadNonIntraQuantiserMatrix);
  if (loadNonIntraQuantiserMatrix) j.set("non_intra_quantiser_matrix", matrixJson(nonIntraQuantiserMatrix));
  j.set("load_chroma_intra_quantiser_matrix", loadChromaIntraQuantiserMatrix);
  if (loadChromaIntraQuantiserMatrix) j.set("chroma_intra_quantiser_matrix", matrixJson(chromaIntraQuantiserMatrix));
  j.set("load_chroma_non_intra_quantiser_matrix", loadChromaNonIntraQuantiserMatrix);
  if (loadChromaNonIntraQuantiserMatrix) j.set("chroma_non_intra_quantiser_matrix", matrixJson(chromaNonIntraQuantiserMatrix));
  return j;
}

Json Mpeg2PictureDisplayExtension::toJson() const {
  Json j = Json::object();
  j.set("number_of_frame_centre_offsets", numberOfFrameCentreOffsets);
  Json arr = Json::array();
  for (int i = 0; i < numberOfFrameCentreOffsets && i < 3; ++i) {
    Json o = Json::object();
    o.set("frame_centre_horizontal_offset", frameCentreHorizontalOffset[i]);
    o.set("frame_centre_vertical_offset", frameCentreVerticalOffset[i]);
    o.set("horizontal_offset_pixels", frameCentreHorizontalOffset[i] / 16.0);
    o.set("vertical_offset_pixels", frameCentreVerticalOffset[i] / 16.0);
    arr.push_back(o);
  }
  j.set("frame_centre_offsets", arr);
  return j;
}

Json Mpeg2CopyrightExtension::toJson() const {
  Json j = Json::object();
  j.set("copyright_flag", copyrightFlag);
  j.set("copyright_identifier", copyrightIdentifier);
  j.set("original_or_copy", originalOrCopy);
  j.set("copyright_number", strf("0x%016llX", static_cast<unsigned long long>(copyrightNumber)));
  return j;
}

Json Mpeg2UserData::toJson() const {
  Json j = Json::object();
  j.set("size", Json(double(size)));
  if (!text.empty()) j.set("text", text);
  j.set("atsc_a53", atscA53);
  if (cc.present) j.set("cc", cc.toJson());
  j.set("dvd_captions", dvdCaptions);
  j.set("scte20", scte20);
  if (hasCcData()) j.set("cc_count", cc.ccCount);
  return j;
}

Json Mpeg2Picture::toJson() const {
  Json j = info.toJson();
  j.set("picture_header", header.toJson());
  if (hasCodingExt) j.set("picture_coding_extension", codingExt.toJson());
  if (isFieldPair) {
    j.set("second_field_picture_header", secondFieldHeader.toJson());
    j.set("second_field_picture_coding_extension", secondFieldCodingExt.toJson());
  }
  j.set("slice_count", sliceCount);
  j.set("quantiser_scale_code_min", quantiserScaleCodeMin);
  j.set("quantiser_scale_code_max", quantiserScaleCodeMax);
  j.set("quantiser_scale_code_avg", quantiserScaleCodeAvg);
  j.set("quantiser_scale_avg", quantiserScaleAvg);
  j.set("sequence_header_before", sequenceHeaderBefore);
  j.set("gop_header_before", gopHeaderBefore);
  if (gopHeaderBefore) j.set("gop_header", gop.toJson());
  if (hasQuantMatrixExt) j.set("quant_matrix_extension", quantMatrixExt.toJson());
  if (hasPictureDisplayExt) j.set("picture_display_extension", displayExt.toJson());
  if (userDataCount > 0) {
    j.set("user_data_count", userDataCount);
    j.set("user_data", userData.toJson());
  }
  return j;
}

// ---------------------------------------------------------------- one-shot parsers

bool parseMpeg2SequenceHeader(const uint8_t* p, size_t size, Mpeg2SequenceHeader* out) {
  if (!out) return false;
  *out = Mpeg2SequenceHeader();
  if (!p || size < 8) return false;
  BitReader br(p, size);
  out->horizontalSizeValue = int(br.u(12));
  out->verticalSizeValue = int(br.u(12));
  out->aspectRatioInformation = int(br.u(4));
  out->frameRateCode = int(br.u(4));
  out->bitRateValue = br.u(18);
  out->markerBit = br.flag();
  out->vbvBufferSizeValue = int(br.u(10));
  out->constrainedParametersFlag = br.flag();
  out->loadIntraQuantiserMatrix = br.flag();
  if (out->loadIntraQuantiserMatrix) readMatrix(br, out->intraQuantiserMatrix);
  out->loadNonIntraQuantiserMatrix = br.flag();
  if (out->loadNonIntraQuantiserMatrix) readMatrix(br, out->nonIntraQuantiserMatrix);
  if (br.overrun()) return false;
  if (out->horizontalSizeValue == 0 || out->verticalSizeValue == 0 || out->frameRateCode == 0) return false;
  out->valid = true;
  return true;
}

int mpeg2ExtensionIdentifier(const uint8_t* p, size_t size) {
  if (!p || size < 1) return -1;
  return p[0] >> 4;
}

bool parseMpeg2SequenceExtension(const uint8_t* p, size_t size, Mpeg2SequenceExtension* out) {
  if (!out) return false;
  *out = Mpeg2SequenceExtension();
  if (!p || size < 6) return false;
  BitReader br(p, size);
  if (br.u(4) != kMpeg2ExtSequence) return false;
  out->profileAndLevelIndication = int(br.u(8));
  out->escapeBit = (out->profileAndLevelIndication & 0x80) != 0;
  out->profile = (out->profileAndLevelIndication >> 4) & 7;
  out->level = out->profileAndLevelIndication & 0xF;
  out->progressiveSequence = br.flag();
  out->chromaFormat = int(br.u(2));
  out->horizontalSizeExtension = int(br.u(2));
  out->verticalSizeExtension = int(br.u(2));
  out->bitRateExtension = int(br.u(12));
  out->markerBit = br.flag();
  out->vbvBufferSizeExtension = int(br.u(8));
  out->lowDelay = br.flag();
  out->frameRateExtensionN = int(br.u(2));
  out->frameRateExtensionD = int(br.u(5));
  if (br.overrun()) return false;
  out->valid = true;
  return true;
}

bool parseMpeg2SequenceDisplayExtension(const uint8_t* p, size_t size, Mpeg2SequenceDisplayExtension* out) {
  if (!out) return false;
  *out = Mpeg2SequenceDisplayExtension();
  if (!p || size < 5) return false;
  BitReader br(p, size);
  if (br.u(4) != kMpeg2ExtSequenceDisplay) return false;
  out->videoFormat = int(br.u(3));
  out->colourDescription = br.flag();
  if (out->colourDescription) {
    out->colourPrimaries = int(br.u(8));
    out->transferCharacteristics = int(br.u(8));
    out->matrixCoefficients = int(br.u(8));
  }
  out->displayHorizontalSize = int(br.u(14));
  br.skip(1);  // marker
  out->displayVerticalSize = int(br.u(14));
  if (br.overrun()) return false;
  out->valid = true;
  return true;
}

bool parseMpeg2SequenceScalableExtension(const uint8_t* p, size_t size, Mpeg2SequenceScalableExtension* out) {
  if (!out) return false;
  *out = Mpeg2SequenceScalableExtension();
  if (!p || size < 2) return false;
  BitReader br(p, size);
  if (br.u(4) != kMpeg2ExtSequenceScalable) return false;
  out->scalableMode = int(br.u(2));
  out->layerId = int(br.u(4));
  if (out->scalableMode == 1) {
    out->lowerLayerPredictionHorizontalSize = int(br.u(14));
    br.skip(1);
    out->lowerLayerPredictionVerticalSize = int(br.u(14));
    out->horizontalSubsamplingFactorM = int(br.u(5));
    out->horizontalSubsamplingFactorN = int(br.u(5));
    out->verticalSubsamplingFactorM = int(br.u(5));
    out->verticalSubsamplingFactorN = int(br.u(5));
  } else if (out->scalableMode == 3) {
    out->pictureMuxEnable = br.flag();
    if (out->pictureMuxEnable) out->muxToProgressiveSequence = br.flag();
    out->pictureMuxOrder = int(br.u(3));
    out->pictureMuxFactor = int(br.u(3));
  }
  if (br.overrun()) return false;
  out->valid = true;
  return true;
}

bool parseMpeg2GopHeader(const uint8_t* p, size_t size, Mpeg2GopHeader* out) {
  if (!out) return false;
  *out = Mpeg2GopHeader();
  if (!p || size < 4) return false;
  BitReader br(p, size);
  out->dropFrameFlag = br.flag();
  out->hours = int(br.u(5));
  out->minutes = int(br.u(6));
  br.skip(1);  // marker_bit
  out->seconds = int(br.u(6));
  out->pictures = int(br.u(6));
  out->closedGop = br.flag();
  out->brokenLink = br.flag();
  if (br.overrun()) return false;
  out->valid = true;
  return true;
}

bool parseMpeg2PictureHeader(const uint8_t* p, size_t size, Mpeg2PictureHeader* out) {
  if (!out) return false;
  *out = Mpeg2PictureHeader();
  if (!p || size < 4) return false;
  BitReader br(p, size);
  out->temporalReference = int(br.u(10));
  out->pictureCodingType = int(br.u(3));
  out->vbvDelay = int(br.u(16));
  if (out->pictureCodingType == 2 || out->pictureCodingType == 3) {
    out->fullPelForwardVector = br.flag();
    out->forwardFCode = int(br.u(3));
  }
  if (out->pictureCodingType == 3) {
    out->fullPelBackwardVector = br.flag();
    out->backwardFCode = int(br.u(3));
  }
  int guard = 0;
  while (!br.overrun() && br.bitsLeft() >= 9 && br.flag()) {  // extra_bit_picture
    br.skip(8);                                               // extra_information_picture
    ++out->extraInformationCount;
    if (++guard > 4096) break;
  }
  if (br.overrun() && br.bitPos() < 29) return false;  // truncated mandatory part
  if (out->pictureCodingType < 1 || out->pictureCodingType > 4) return false;
  out->valid = true;
  return true;
}

bool parseMpeg2PictureCodingExtension(const uint8_t* p, size_t size, Mpeg2PictureCodingExtension* out) {
  if (!out) return false;
  *out = Mpeg2PictureCodingExtension();
  if (!p || size < 5) return false;
  BitReader br(p, size);
  if (br.u(4) != kMpeg2ExtPictureCoding) return false;
  out->fCode[0][0] = int(br.u(4));
  out->fCode[0][1] = int(br.u(4));
  out->fCode[1][0] = int(br.u(4));
  out->fCode[1][1] = int(br.u(4));
  out->intraDcPrecision = int(br.u(2));
  out->pictureStructure = int(br.u(2));
  out->topFieldFirst = br.flag();
  out->framePredFrameDct = br.flag();
  out->concealmentMotionVectors = br.flag();
  out->qScaleType = br.flag();
  out->intraVlcFormat = br.flag();
  out->alternateScan = br.flag();
  out->repeatFirstField = br.flag();
  out->chroma420Type = br.flag();
  out->progressiveFrame = br.flag();
  out->compositeDisplayFlag = br.flag();
  if (out->compositeDisplayFlag) {
    out->vAxis = br.flag();
    out->fieldSequence = int(br.u(3));
    out->subCarrier = br.flag();
    out->burstAmplitude = int(br.u(7));
    out->subCarrierPhase = int(br.u(8));
  }
  if (br.overrun()) return false;
  if (out->pictureStructure == 0) return false;
  out->valid = true;
  return true;
}

bool parseMpeg2QuantMatrixExtension(const uint8_t* p, size_t size, Mpeg2QuantMatrixExtension* out) {
  if (!out) return false;
  *out = Mpeg2QuantMatrixExtension();
  if (!p || size < 1) return false;
  BitReader br(p, size);
  if (br.u(4) != kMpeg2ExtQuantMatrix) return false;
  out->loadIntraQuantiserMatrix = br.flag();
  if (out->loadIntraQuantiserMatrix) readMatrix(br, out->intraQuantiserMatrix);
  out->loadNonIntraQuantiserMatrix = br.flag();
  if (out->loadNonIntraQuantiserMatrix) readMatrix(br, out->nonIntraQuantiserMatrix);
  out->loadChromaIntraQuantiserMatrix = br.flag();
  if (out->loadChromaIntraQuantiserMatrix) readMatrix(br, out->chromaIntraQuantiserMatrix);
  out->loadChromaNonIntraQuantiserMatrix = br.flag();
  if (out->loadChromaNonIntraQuantiserMatrix) readMatrix(br, out->chromaNonIntraQuantiserMatrix);
  if (br.overrun()) return false;
  out->valid = true;
  return true;
}

bool parseMpeg2PictureDisplayExtension(const uint8_t* p, size_t size, bool progressiveSequence,
                                       const Mpeg2PictureCodingExtension& pce, Mpeg2PictureDisplayExtension* out) {
  if (!out) return false;
  *out = Mpeg2PictureDisplayExtension();
  if (!p || size < 1) return false;
  int n;
  if (progressiveSequence) {
    n = pce.repeatFirstField ? (pce.topFieldFirst ? 3 : 2) : 1;
  } else {
    n = (pce.pictureStructure != 3) ? 1 : (pce.repeatFirstField ? 3 : 2);
  }
  BitReader br(p, size);
  if (br.u(4) != kMpeg2ExtPictureDisplay) return false;
  out->numberOfFrameCentreOffsets = n;
  for (int i = 0; i < n; ++i) {
    out->frameCentreHorizontalOffset[i] = br.i(16);
    br.skip(1);
    out->frameCentreVerticalOffset[i] = br.i(16);
    br.skip(1);
  }
  if (br.overrun()) return false;
  out->valid = true;
  return true;
}

bool parseMpeg2CopyrightExtension(const uint8_t* p, size_t size, Mpeg2CopyrightExtension* out) {
  if (!out) return false;
  *out = Mpeg2CopyrightExtension();
  if (!p || size < 11) return false;
  BitReader br(p, size);
  if (br.u(4) != kMpeg2ExtCopyright) return false;
  out->copyrightFlag = br.flag();
  out->copyrightIdentifier = int(br.u(8));
  out->originalOrCopy = br.flag();
  br.skip(7);  // reserved
  br.skip(1);  // marker
  uint64_t n1 = br.u(20);
  br.skip(1);
  uint64_t n2 = br.u(22);
  br.skip(1);
  uint64_t n3 = br.u(22);
  if (br.overrun()) return false;
  out->copyrightNumber = (n1 << 44) | (n2 << 22) | n3;
  out->valid = true;
  return true;
}

bool parseMpeg2UserData(const uint8_t* p, size_t size, Mpeg2UserData* out) {
  if (!out) return false;
  *out = Mpeg2UserData();
  if (!p) return false;
  out->present = true;
  out->size = size;
  if (size >= 5 && p[0] == 'G' && p[1] == 'A' && p[2] == '9' && p[3] == '4') {
    out->atscA53 = true;
    out->cc.present = true;
    out->cc.countryCode = 0xB5;
    out->cc.providerCode = 0x0031;
    parseAtscA53CcData(p, size, &out->cc);
  } else if (size >= 4 && p[0] == 0x43 && p[1] == 0x43 && p[2] == 0x01 && p[3] == 0xF8) {
    out->dvdCaptions = true;
    out->cc.present = true;
    out->cc.kind = "DVD line 21 closed captions";
    if (size >= 5) {
      // byte 4: pattern flag (bit 7) + field count (bits 0..5); then 3 byte triplets (marker, data, data)
      int triplets = int((size - 5) / 3);
      out->cc.ccCount = triplets;
      out->cc.cc608Count = triplets;
      out->cc.hasCcData = triplets > 0;
    }
  } else if (size >= 3 && p[0] == 0x03 && (p[1] & 0x7F) == 0x01) {
    out->scte20 = true;
    out->cc.present = true;
    out->cc.kind = "SCTE 20 closed captions";
    int ccCount = p[2] >> 3;  // 5 bits
    out->cc.ccCount = ccCount;
    out->cc.cc608Count = ccCount;
    out->cc.hasCcData = ccCount > 0;
  } else if (size >= 5 && p[0] == 'D' && p[1] == 'T' && p[2] == 'G' && p[3] == '1') {
    out->cc.kind = "DTG1 active format description";
  }
  out->text = printableText(p, size, 512);
  // drop texts that are mostly non printable
  size_t printable = 0;
  for (char c : out->text) printable += (c != '.') ? 1 : 0;
  if (out->text.size() < 4 || printable * 2 < out->text.size()) out->text.clear();
  return true;
}

// ---------------------------------------------------------------- parser

Mpeg2VideoParser::Mpeg2VideoParser() = default;
Mpeg2VideoParser::~Mpeg2VideoParser() = default;

void Mpeg2VideoParser::reset() { *this = Mpeg2VideoParser(); }

void Mpeg2VideoParser::addError(const std::string& msg) {
  ++parseErrors_;
  lastError_ = msg;
  if (cur_.open) {
    ++cur_.au.errors;
    cur_.au.lastError = msg;
  } else if (pending_.open) {
    ++pending_.errors;
    pending_.lastError = msg;
  }
}

void Mpeg2VideoParser::feed(const uint8_t* data, size_t size) {
  if (!data || size == 0) return;
  buffer_.insert(buffer_.end(), data, data + size);
  bytesFed_ += int64_t(size);
  const uint8_t* d = buffer_.data();
  size_t n = buffer_.size();
  if (!haveStart_) {
    int len = 0;
    size_t p = findStartCode(d, n, 0, &len);
    if (p >= n) {
      size_t keep = n < 3 ? n : 3;
      size_t drop = n - keep;
      if (drop) {
        buffer_.erase(buffer_.begin(), buffer_.begin() + long(drop));
        bufferOffset_ += int64_t(drop);
      }
      return;
    }
    if (p) {
      buffer_.erase(buffer_.begin(), buffer_.begin() + long(p));
      bufferOffset_ += int64_t(p);
    }
    haveStart_ = true;
    scanPos_ = 3;
    d = buffer_.data();
    n = buffer_.size();
  }
  // emit every complete start code unit (from one start code to the next)
  for (;;) {
    int len = 0;
    size_t from = scanPos_ < 3 ? 3 : scanPos_;
    size_t p = findStartCode(d, n, from, &len);
    if (p >= n) {
      scanPos_ = n > from + 3 ? n - 3 : from;
      if (n > (size_t(16) << 20)) {
        // a unit larger than 16 MiB cannot be valid MPEG video: drop it and search for a new start code
        addError("oversized start code unit dropped");
        bufferOffset_ += int64_t(n);
        buffer_.clear();
        haveStart_ = false;
        scanPos_ = 0;
      }
      return;
    }
    if (p >= 4) {
      Unit u;
      u.startCodeOffset = bufferOffset_;
      u.code = d[3];
      u.payload = d + 4;
      u.payloadSize = p - 4;
      onUnit(u);
    }
    buffer_.erase(buffer_.begin(), buffer_.begin() + long(p));
    bufferOffset_ += int64_t(p);
    scanPos_ = 3;
    d = buffer_.data();
    n = buffer_.size();
  }
}

void Mpeg2VideoParser::flush() {
  if (haveStart_ && buffer_.size() >= 4) {
    Unit u;
    u.startCodeOffset = bufferOffset_;
    u.code = buffer_[3];
    u.payload = buffer_.data() + 4;
    u.payloadSize = buffer_.size() - 4;
    onUnit(u);
  }
  bufferOffset_ += int64_t(buffer_.size());
  buffer_.clear();
  haveStart_ = false;
  scanPos_ = 0;
  if (cur_.open) finishPicture(bytesFed_);
  if (haveFirstField_) {
    haveFirstField_ = false;
    emitFrame(std::move(firstField_));
  }
  pending_ = PendingAu();
}

bool Mpeg2VideoParser::popPicture(Mpeg2Picture* out) {
  if (completed_.empty()) return false;
  if (out) *out = std::move(completed_.front());
  completed_.pop_front();
  return true;
}

void Mpeg2VideoParser::startAuIfNeeded(const Unit& u) {
  if (cur_.open || pending_.open) return;
  pending_ = PendingAu();
  pending_.open = true;
  pending_.startOffset = u.startCodeOffset;
}

namespace {
void attachUserData(const Mpeg2UserData& ud, Mpeg2UserData* merged, int* count, bool* hasCc, int* ccPairs) {
  if (*count == 0) {
    *merged = ud;
  } else {
    merged->atscA53 = merged->atscA53 || ud.atscA53;
    merged->dvdCaptions = merged->dvdCaptions || ud.dvdCaptions;
    merged->scte20 = merged->scte20 || ud.scte20;
    if (ud.cc.hasCcData) {
      merged->cc.hasCcData = true;
      merged->cc.ccCount += ud.cc.ccCount;
      merged->cc.cc608Count += ud.cc.cc608Count;
      merged->cc.cc708Count += ud.cc.cc708Count;
      if (!merged->cc.present) merged->cc = ud.cc;
    }
    if (merged->text.empty()) merged->text = ud.text;
    merged->size += ud.size;
  }
  ++*count;
  if (ud.hasCcData()) {
    *hasCc = true;
    *ccPairs += ud.cc.ccCount;
  }
}
}  // namespace

void Mpeg2VideoParser::onUnit(const Unit& u) {
  if (u.code >= kMpeg2ScSliceMin && u.code <= kMpeg2ScSliceMax) {
    handleSlice(u);
    return;
  }
  switch (u.code) {
    case kMpeg2ScSequenceHeader: {
      if (cur_.open) finishPicture(u.startCodeOffset);
      startAuIfNeeded(u);
      ++pending_.unitCount;
      pending_.seqHeader = true;
      Mpeg2SequenceHeader sh;
      if (parseMpeg2SequenceHeader(u.payload, u.payloadSize, &sh)) {
        seq_ = sh;
      } else {
        addError("invalid sequence_header");
      }
      ++seqHeaderCount_;
      seqHeaderSeen_ = true;
      seqExtSeenAfterSeq_ = false;
      break;
    }
    case kMpeg2ScGroup: {
      if (cur_.open) finishPicture(u.startCodeOffset);
      startAuIfNeeded(u);
      ++pending_.unitCount;
      if (seqHeaderSeen_ && !seqExtSeenAfterSeq_ && !seqExt_.valid) mpeg1_ = true;
      Mpeg2GopHeader g;
      if (parseMpeg2GopHeader(u.payload, u.payloadSize, &g)) {
        lastGop_ = g;
        pending_.gopHeader = true;
        pending_.gop = g;
        if (!firstGopSeen_) {
          firstGopSeen_ = true;
          firstGopClosed_ = g.closedGop;
        }
      } else {
        addError("invalid group_of_pictures_header");
      }
      ++gopCount_;
      break;
    }
    case kMpeg2ScPicture: {
      if (cur_.open) finishPicture(u.startCodeOffset);
      startAuIfNeeded(u);
      if (seqHeaderSeen_ && !seqExtSeenAfterSeq_ && !seqExt_.valid) mpeg1_ = true;
      cur_ = CurrentPicture();
      cur_.open = true;
      cur_.au = pending_;
      pending_ = PendingAu();
      ++cur_.au.unitCount;
      ++codedPictures_;
      Mpeg2PictureHeader ph;
      if (parseMpeg2PictureHeader(u.payload, u.payloadSize, &ph)) {
        cur_.header = ph;
        lastPic_ = ph;
      } else {
        cur_.header = ph;
        cur_.header.valid = false;
        addError("invalid picture_header");
      }
      break;
    }
    case kMpeg2ScExtension:
      handleExtension(u);
      break;
    case kMpeg2ScUserData: {
      startAuIfNeeded(u);
      Mpeg2UserData ud;
      parseMpeg2UserData(u.payload, u.payloadSize, &ud);
      lastUserData_ = ud;
      ++userDataCount_;
      PendingAu& au = cur_.open ? cur_.au : pending_;
      ++au.unitCount;
      au.anyUserData = true;
      attachUserData(ud, &au.userData, &au.userDataCount, &au.hasCc, &au.ccPairs);
      if (!ud.text.empty() && !ud.atscA53 && !ud.dvdCaptions && !ud.scte20) {
        EncoderInfo info = parseEncoderInfoText(ud.text);
        if (!encoderInfo_.present || (encoderInfo_.name.empty() && !info.name.empty())) encoderInfo_ = info;
      }
      break;
    }
    case kMpeg2ScSequenceEnd: {
      if (cur_.open) {
        finishPicture(u.startCodeOffset + 4);
      } else if (pending_.open) {
        ++pending_.unitCount;
      }
      break;
    }
    case kMpeg2ScSequenceError: {
      startAuIfNeeded(u);
      PendingAu& au = cur_.open ? cur_.au : pending_;
      ++au.unitCount;
      addError("sequence_error_code");
      break;
    }
    default: {
      // reserved (0xB0, 0xB1, 0xB6) or system start codes (0xB9..0xFF) which must not appear in a video ES
      startAuIfNeeded(u);
      PendingAu& au = cur_.open ? cur_.au : pending_;
      ++au.unitCount;
      addError(strf("unexpected start code 0x%02X (%s)", u.code, mpeg2StartCodeName(u.code)));
      break;
    }
  }
}

void Mpeg2VideoParser::handleExtension(const Unit& u) {
  startAuIfNeeded(u);
  PendingAu& au = cur_.open ? cur_.au : pending_;
  ++au.unitCount;
  int id = mpeg2ExtensionIdentifier(u.payload, u.payloadSize);
  switch (id) {
    case kMpeg2ExtSequence: {
      Mpeg2SequenceExtension e;
      if (parseMpeg2SequenceExtension(u.payload, u.payloadSize, &e)) {
        seqExt_ = e;
        seqExtSeenAfterSeq_ = true;
        mpeg1_ = false;
      } else {
        addError("invalid sequence_extension");
      }
      if (cur_.open) addError("sequence_extension inside picture");
      break;
    }
    case kMpeg2ExtSequenceDisplay: {
      Mpeg2SequenceDisplayExtension e;
      if (parseMpeg2SequenceDisplayExtension(u.payload, u.payloadSize, &e)) seqDisp_ = e;
      else addError("invalid sequence_display_extension");
      break;
    }
    case kMpeg2ExtSequenceScalable: {
      Mpeg2SequenceScalableExtension e;
      if (parseMpeg2SequenceScalableExtension(u.payload, u.payloadSize, &e)) seqScal_ = e;
      else addError("invalid sequence_scalable_extension");
      break;
    }
    case kMpeg2ExtPictureCoding: {
      Mpeg2PictureCodingExtension e;
      bool ok = parseMpeg2PictureCodingExtension(u.payload, u.payloadSize, &e);
      if (!ok) addError("invalid picture_coding_extension");
      if (!cur_.open) {
        addError("picture_coding_extension outside picture");
      } else if (ok) {
        cur_.pce = e;
        cur_.hasPce = true;
        lastPce_ = e;
      }
      break;
    }
    case kMpeg2ExtQuantMatrix: {
      Mpeg2QuantMatrixExtension e;
      if (parseMpeg2QuantMatrixExtension(u.payload, u.payloadSize, &e)) {
        lastQme_ = e;
        if (cur_.open) {
          cur_.qme = e;
          cur_.hasQme = true;
        }
      } else {
        addError("invalid quant_matrix_extension");
      }
      break;
    }
    case kMpeg2ExtPictureDisplay: {
      Mpeg2PictureDisplayExtension e;
      if (!cur_.open) {
        addError("picture_display_extension outside picture");
      } else if (parseMpeg2PictureDisplayExtension(u.payload, u.payloadSize, seqExt_.progressiveSequence,
                                                   cur_.hasPce ? cur_.pce : lastPce_, &e)) {
        cur_.pde = e;
        cur_.hasPde = true;
        lastPde_ = e;
      } else {
        addError("invalid picture_display_extension");
      }
      break;
    }
    case kMpeg2ExtCopyright: {
      Mpeg2CopyrightExtension e;
      if (parseMpeg2CopyrightExtension(u.payload, u.payloadSize, &e)) lastCopyright_ = e;
      else addError("invalid copyright_extension");
      break;
    }
    case kMpeg2ExtPictureSpatialScalable:
    case kMpeg2ExtPictureTemporalScalable:
    case kMpeg2ExtCameraParameters:
    case kMpeg2ExtItuT:
      // recognised but not interpreted
      break;
    case -1:
      addError("empty extension");
      break;
    default:
      addError(strf("reserved extension_start_code_identifier %d", id));
      break;
  }
}

void Mpeg2VideoParser::handleSlice(const Unit& u) {
  if (!cur_.open) {
    addError("slice outside picture");
    return;
  }
  ++cur_.sliceCount;
  int h = height();
  if (h > 0 && cur_.hasPce) {
    int picHeight = cur_.pce.pictureStructure == 3 ? h : (h + 1) / 2;
    int mbRows = (picHeight + 15) / 16;
    if (h <= 2800 && u.code - 1 >= mbRows) addError("slice_vertical_position outside picture");
  }
  BitReader br(u.payload, u.payloadSize);
  if (h > 2800) br.skip(3);  // slice_vertical_position_extension
  if (seqScal_.valid && seqScal_.scalableMode == 0) br.skip(7);  // priority_breakpoint
  int q = int(br.u(5));
  if (br.overrun()) {
    addError("truncated slice header");
    return;
  }
  if (q == 0) {
    addError("quantiser_scale_code 0 (forbidden)");
    return;
  }
  cur_.qsum += q;
  cur_.qscaleSum += mpeg1_ ? q : mpeg2QuantiserScale(q, cur_.hasPce && cur_.pce.qScaleType);
  if (cur_.qmin < 0 || q < cur_.qmin) cur_.qmin = q;
  if (q > cur_.qmax) cur_.qmax = q;
}

void Mpeg2VideoParser::finishPicture(int64_t endOffset) {
  if (!cur_.open) return;
  Mpeg2Picture pic;
  PictureInfo& info = pic.info;
  pic.header = cur_.header;
  pic.codingExt = cur_.pce;
  pic.hasCodingExt = cur_.hasPce;
  pic.sliceCount = cur_.sliceCount;
  int qCount = 0;
  if (cur_.qmin >= 0) {
    // number of slices with a valid quantiser = sliceCount minus errors is not tracked separately; use sum/avg via count
    qCount = cur_.sliceCount;
  }
  pic.quantiserScaleCodeMin = cur_.qmin;
  pic.quantiserScaleCodeMax = cur_.qmax;
  if (cur_.qmin >= 0 && qCount > 0) {
    pic.quantiserScaleCodeAvg = double(cur_.qsum) / double(qCount);
    pic.quantiserScaleAvg = double(cur_.qscaleSum) / double(qCount);
  }
  pic.sequenceHeaderBefore = cur_.au.seqHeader;
  pic.gopHeaderBefore = cur_.au.gopHeader;
  pic.gop = cur_.au.gop;
  pic.hasQuantMatrixExt = cur_.hasQme;
  pic.quantMatrixExt = cur_.qme;
  pic.hasPictureDisplayExt = cur_.hasPde;
  pic.displayExt = cur_.pde;
  pic.userData = cur_.au.userData;
  pic.userDataCount = cur_.au.userDataCount;

  switch (cur_.header.pictureCodingType) {
    case 1: info.type = mats::PictureType::I; break;
    case 2: info.type = mats::PictureType::P; break;
    case 3: info.type = mats::PictureType::B; break;
    default: info.type = mats::PictureType::Unknown; break;
  }
  info.isKeyFrame = cur_.header.pictureCodingType == 1;
  info.isIrap = info.isKeyFrame;
  info.isReference = cur_.header.pictureCodingType == 1 || cur_.header.pictureCodingType == 2 ||
                     cur_.header.pictureCodingType == 4;
  info.isShown = true;
  info.poc = cur_.header.temporalReference;
  info.pocValid = cur_.header.valid;
  info.temporalId = 0;
  if (cur_.hasPce) {
    switch (cur_.pce.pictureStructure) {
      case 1: info.fieldStructure = FieldStructure::TopField; break;
      case 2: info.fieldStructure = FieldStructure::BottomField; break;
      default: info.fieldStructure = FieldStructure::Frame; break;
    }
    if (cur_.pce.repeatFirstField) info.flags |= kPicRepeatFirstField;
    if (cur_.pce.topFieldFirst) info.flags |= kPicTopFieldFirst;
  }
  info.byteOffset = cur_.au.startOffset;
  info.sizeBytes = endOffset > cur_.au.startOffset ? endOffset - cur_.au.startOffset : 0;
  info.nalCount = cur_.au.unitCount + cur_.sliceCount;
  info.sliceCount = cur_.sliceCount;
  info.tileCount = 0;
  info.width = width();
  info.height = height();
  info.qpMin = cur_.qmin;
  info.qpMax = cur_.qmax;
  info.qpAvg = pic.quantiserScaleCodeAvg;
  info.hasSei = cur_.au.anyUserData;
  info.hasCcData = cur_.au.hasCc;
  info.ccPairCount = cur_.au.ccPairs;
  info.hasHdrMetadata = false;
  info.parseErrors = cur_.au.errors;
  info.lastError = cur_.au.lastError;
  if (cur_.au.errors > 0) info.flags |= kPicParseError;
  if (cur_.sliceCount == 0 && cur_.header.valid) {
    ++parseErrors_;
    ++info.parseErrors;
    info.lastError = "picture without slices";
    info.flags |= kPicParseError;
  }
  if (cur_.au.gopHeader) {
    if (cur_.au.gop.closedGop) info.flags |= kPicClosedGopStart;
    else info.flags |= kPicOpenGopStart;
    if (cur_.au.gop.brokenLink) info.flags |= kPicBrokenLink;
  }
  std::string name = mpeg2PictureCodingTypeName(cur_.header.pictureCodingType);
  if (!cur_.header.valid) name = "invalid";
  if (info.fieldStructure != FieldStructure::Frame) name += " field";
  if (cur_.au.gopHeader) name += cur_.au.gop.closedGop ? " (closed GOP)" : " (open GOP)";
  info.codecTypeName = name;

  cur_ = CurrentPicture();

  bool isField = info.fieldStructure == FieldStructure::TopField || info.fieldStructure == FieldStructure::BottomField;
  if (isField) {
    if (haveFirstField_) {
      bool opposite = firstField_.info.fieldStructure != info.fieldStructure;
      bool sameFrame = opposite && !pic.sequenceHeaderBefore && !pic.gopHeaderBefore &&
                       firstField_.header.temporalReference == pic.header.temporalReference;
      if (sameFrame) {
        Mpeg2Picture merged = std::move(firstField_);
        haveFirstField_ = false;
        PictureInfo& mi = merged.info;
        merged.isFieldPair = true;
        merged.secondFieldHeader = pic.header;
        merged.secondFieldCodingExt = pic.codingExt;
        if (mi.fieldStructure == FieldStructure::TopField) mi.flags |= kPicTopFieldFirst;
        else mi.flags &= ~uint32_t(kPicTopFieldFirst);
        mi.fieldStructure = FieldStructure::FieldPair;
        mi.sizeBytes += info.sizeBytes;
        mi.nalCount += info.nalCount;
        mi.sliceCount += info.sliceCount;
        if (info.type == mats::PictureType::I) {
          mi.type = mats::PictureType::I;
          mi.isKeyFrame = true;
          mi.isIrap = true;
        }
        mi.isReference = mi.isReference || info.isReference;
        if (info.qpMin >= 0) {
          if (mi.qpMin < 0 || info.qpMin < mi.qpMin) mi.qpMin = info.qpMin;
          if (info.qpMax > mi.qpMax) mi.qpMax = info.qpMax;
          int n1 = merged.sliceCount, n2 = pic.sliceCount;
          if (mi.qpAvg >= 0 && n1 + n2 > 0) {
            mi.qpAvg = (mi.qpAvg * n1 + info.qpAvg * n2) / double(n1 + n2);
            merged.quantiserScaleAvg = (merged.quantiserScaleAvg * n1 + pic.quantiserScaleAvg * n2) / double(n1 + n2);
          } else {
            mi.qpAvg = info.qpAvg;
            merged.quantiserScaleAvg = pic.quantiserScaleAvg;
          }
          merged.quantiserScaleCodeMin = mi.qpMin;
          merged.quantiserScaleCodeMax = mi.qpMax;
          merged.quantiserScaleCodeAvg = mi.qpAvg;
        }
        merged.sliceCount += pic.sliceCount;
        mi.hasSei = mi.hasSei || info.hasSei;
        mi.hasCcData = mi.hasCcData || info.hasCcData;
        mi.ccPairCount += info.ccPairCount;
        mi.parseErrors += info.parseErrors;
        if (!info.lastError.empty()) mi.lastError = info.lastError;
        mi.flags |= info.flags & (kPicParseError | kPicRepeatFirstField);
        if (pic.userDataCount) {
          bool dummyCc = false;
          int dummyPairs = 0;  // cc flags/pairs were already merged from info above
          attachUserData(pic.userData, &merged.userData, &merged.userDataCount, &dummyCc, &dummyPairs);
        }
        std::string n = mpeg2PictureCodingTypeName(merged.header.pictureCodingType);
        if (merged.secondFieldHeader.pictureCodingType != merged.header.pictureCodingType)
          n += std::string("/") + mpeg2PictureCodingTypeName(merged.secondFieldHeader.pictureCodingType);
        n += " (field pair)";
        if (merged.gopHeaderBefore) n += merged.gop.closedGop ? " (closed GOP)" : " (open GOP)";
        mi.codecTypeName = n;
        emitFrame(std::move(merged));
        return;
      }
      // unpaired first field
      haveFirstField_ = false;
      emitFrame(std::move(firstField_));
    }
    firstField_ = std::move(pic);
    haveFirstField_ = true;
    return;
  }
  if (haveFirstField_) {
    haveFirstField_ = false;
    emitFrame(std::move(firstField_));
  }
  emitFrame(std::move(pic));
}

void Mpeg2VideoParser::emitFrame(Mpeg2Picture&& pic) {
  PictureInfo& info = pic.info;
  info.decodeIndex = pictureCounter_;
  int tr = pic.header.temporalReference;
  if (pic.gopHeaderBefore) {
    trBase_ = pictureCounter_;
    lastTemporalReference_ = -1;
  } else if (gopCount_ == 0 && lastTemporalReference_ >= 0 && tr + 512 < lastTemporalReference_) {
    // temporal_reference wrapped (no GOP headers in the stream)
    trBase_ += 1024;
  }
  if (lastTemporalReference_ < 0 || tr > lastTemporalReference_) lastTemporalReference_ = tr;
  info.displayIndex = pic.header.valid ? trBase_ + tr : -1;
  ++pictureCounter_;
  completed_.push_back(std::move(pic));
}

// ---------------------------------------------------------------- derived info

int Mpeg2VideoParser::width() const {
  if (!seq_.valid) return 0;
  int w = seq_.horizontalSizeValue;
  if (seqExt_.valid) w |= seqExt_.horizontalSizeExtension << 12;
  return w;
}

int Mpeg2VideoParser::height() const {
  if (!seq_.valid) return 0;
  int h = seq_.verticalSizeValue;
  if (seqExt_.valid) h |= seqExt_.verticalSizeExtension << 12;
  return h;
}

double Mpeg2VideoParser::frameRate() const {
  if (!seq_.valid) return 0.0;
  if (seqExt_.valid) return mpeg2FrameRate(seq_.frameRateCode, seqExt_.frameRateExtensionN, seqExt_.frameRateExtensionD);
  return mpeg2FrameRate(seq_.frameRateCode);
}

bool Mpeg2VideoParser::bitRateVariable() const {
  if (!seq_.valid) return false;
  return seq_.bitRateValue == 0x3FFFF && (!seqExt_.valid || seqExt_.bitRateExtension == 0);
}

int64_t Mpeg2VideoParser::bitRateBps() const {
  if (!seq_.valid || bitRateVariable()) return 0;
  int64_t v = int64_t(seq_.bitRateValue);
  if (seqExt_.valid) v |= int64_t(seqExt_.bitRateExtension) << 18;
  return v * 400;
}

int64_t Mpeg2VideoParser::vbvBufferSizeBits() const {
  if (!seq_.valid) return 0;
  int64_t v = seq_.vbvBufferSizeValue;
  if (seqExt_.valid) v |= int64_t(seqExt_.vbvBufferSizeExtension) << 10;
  return v * 16 * 1024;
}

Json Mpeg2VideoParser::headersJson() const {
  Json j = Json::object();
  j.set("standard", mpeg1_ ? "MPEG-1 Video" : "MPEG-2 Video");
  if (seq_.valid) j.set("sequence_header", seq_.toJson());
  if (seqExt_.valid) j.set("sequence_extension", seqExt_.toJson());
  if (seqDisp_.valid) j.set("sequence_display_extension", seqDisp_.toJson());
  if (seqScal_.valid) j.set("sequence_scalable_extension", seqScal_.toJson());
  if (lastGop_.valid) j.set("gop_header", lastGop_.toJson());
  if (lastPic_.valid) j.set("last_picture_header", lastPic_.toJson());
  if (lastPce_.valid) j.set("last_picture_coding_extension", lastPce_.toJson());
  if (lastQme_.valid) j.set("quant_matrix_extension", lastQme_.toJson());
  if (lastPde_.valid) j.set("picture_display_extension", lastPde_.toJson());
  if (lastCopyright_.valid) j.set("copyright_extension", lastCopyright_.toJson());
  if (lastUserData_.present) j.set("user_data", lastUserData_.toJson());
  if (encoderInfo_.present) j.set("encoder", encoderInfo_.toJson());
  Json counts = Json::object();
  counts.set("sequence_headers", Json(double(seqHeaderCount_)));
  counts.set("gop_headers", Json(double(gopCount_)));
  counts.set("coded_pictures", Json(double(codedPictures_)));
  counts.set("frames", Json(double(pictureCounter_)));
  counts.set("user_data", Json(double(userDataCount_)));
  counts.set("parse_errors", Json(double(parseErrors_)));
  j.set("counts", counts);
  return j;
}

void Mpeg2VideoParser::encoderParameters(NameValueList* out) const {
  if (!out) return;
  addParam(*out, "Video standard", mpeg1_ ? "MPEG-1 Video (ISO/IEC 11172-2)" : "MPEG-2 Video (ISO/IEC 13818-2)");
  if (!seq_.valid) return;
  if (seqExt_.valid) addParam(*out, "Profile / Level", seqExt_.profileLevelString());
  addParam(*out, "Resolution", strf("%dx%d", width(), height()));
  if (seqDisp_.valid && (seqDisp_.displayHorizontalSize || seqDisp_.displayVerticalSize))
    addParam(*out, "Display size", strf("%dx%d", seqDisp_.displayHorizontalSize, seqDisp_.displayVerticalSize));
  if (mpeg1_) {
    double par = mpeg1PelAspectRatio(seq_.aspectRatioInformation);
    addParam(*out, "Pel aspect ratio", par > 0 ? strf("%.4f (code %d)", par, seq_.aspectRatioInformation)
                                                : strf("code %d", seq_.aspectRatioInformation));
  } else {
    addParam(*out, "Aspect ratio", mpeg2AspectRatioName(seq_.aspectRatioInformation));
  }
  addParam(*out, "Frame rate", fpsString(frameRate()) + " fps");
  addParam(*out, "Chroma format", seqExt_.valid ? mpeg2ChromaFormatName(seqExt_.chromaFormat) : "4:2:0");
  if (seqExt_.valid) addParam(*out, "Scan type", seqExt_.progressiveSequence ? "progressive" : "interlaced");
  if (bitRateVariable()) addParam(*out, "Bit rate", "variable (bit_rate_value 0x3FFFF)");
  else addParam(*out, "Bit rate", humanBitrate(double(bitRateBps())));
  addParam(*out, "VBV buffer size", strf("%.1f kbit", double(vbvBufferSizeBits()) / 1000.0));
  if (seqExt_.valid) addParam(*out, "Low delay", seqExt_.lowDelay ? "yes" : "no");
  if (mpeg1_) addParam(*out, "Constrained parameters", seq_.constrainedParametersFlag ? "yes" : "no");
  if (seqDisp_.valid) {
    addParam(*out, "Video format", videoFormatName(seqDisp_.videoFormat));
    if (seqDisp_.colourDescription) addParam(*out, "Colour description", seqDisp_.colour().summary());
  }
  if (seqScal_.valid) addParam(*out, "Scalable mode", mpeg2ScalableModeName(seqScal_.scalableMode));
  if (lastPce_.valid) {
    addParam(*out, "Intra DC precision", strf("%d bit", 8 + lastPce_.intraDcPrecision));
    addParam(*out, "Quantiser scale type", lastPce_.qScaleType ? "non-linear" : "linear");
    addParam(*out, "Intra VLC format", lastPce_.intraVlcFormat ? "1 (alternative table)" : "0");
    addParam(*out, "Alternate scan", lastPce_.alternateScan ? "yes" : "no");
  }
  addParam(*out, "Custom quantiser matrices",
           (seq_.loadIntraQuantiserMatrix || seq_.loadNonIntraQuantiserMatrix || lastQme_.valid) ? "yes" : "no (default)");
  if (firstGopSeen_) addParam(*out, "Closed GOP (first GOP)", firstGopClosed_ ? "yes" : "no");
  if (lastGop_.valid) addParam(*out, "GOP time code (last)", lastGop_.timeCodeString());
  if (encoderInfo_.present && !encoderInfo_.text.empty()) addParam(*out, "User data", encoderInfo_.text);
}

}  // namespace codec
}  // namespace mats
