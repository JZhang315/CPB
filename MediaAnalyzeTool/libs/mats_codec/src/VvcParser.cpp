// H.266 / VVC syntax parser. Syntax references are to ITU-T H.266 (04/2022, v2) clause numbers.
#include "mats/codec/VvcParser.h"

#include <algorithm>
#include <climits>
#include <cstring>

#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

namespace {

constexpr int kMaxSubLayers = 7;
constexpr int kMaxLayers = 64;
constexpr int kMaxRefEntries = 29;       // MaxDpbSize + 13
constexpr int kMaxRplsInSps = 64;
constexpr int kMaxSubpics = 600;
constexpr int kMaxSlices = 600;
constexpr int kMaxTileCols = 20;
constexpr int kMaxTileRows = 440;
constexpr uint32_t kMaxEntryPoints = 4096;

inline int toInt(uint32_t v) { return v > uint32_t(INT_MAX) ? INT_MAX : int(v); }

// Thin reader with range checked Exp-Golomb helpers. `bad` latches on out-of-range values.
struct Rd {
  BitReader br;
  bool bad = false;
  std::string why;
  Rd(const uint8_t* d, size_t n) : br(d, n) {}
  bool f() { return br.flag(); }
  uint32_t u(int n) { return br.u(n); }
  int ui(int n) { return int(br.u(n)); }  // n <= 31
  int ue(uint32_t maxVal = uint32_t(INT_MAX)) {
    uint32_t v = br.ue();
    if (v > maxVal) {
      fail("ue(v) out of range");
      return int(maxVal > uint32_t(INT_MAX) ? uint32_t(INT_MAX) : maxVal);
    }
    return int(v);
  }
  uint32_t ue32() { return br.ue(); }
  int se(int lo = INT_MIN, int hi = INT_MAX) {
    int v = br.se();
    if (v < lo || v > hi) {
      fail("se(v) out of range");
      return v < lo ? lo : hi;
    }
    return v;
  }
  void fail(const char* reason) {
    if (!bad) why = reason;
    bad = true;
  }
  bool ok() const { return !bad && !br.overrun(); }
  void alignZero() {
    while (!br.isByteAligned() && !br.eof()) br.u(1);
  }
};

// Bit position of the rbsp_stop_one_bit (last set bit), or size*8 when none.
size_t rbspStopBitPos(const uint8_t* data, size_t size) {
  size_t last = size;
  while (last > 0 && data[last - 1] == 0) --last;
  if (last == 0) return size * 8;
  uint8_t b = data[last - 1];
  int trailing = 0;
  while (((b >> trailing) & 1) == 0) ++trailing;
  return (last - 1) * 8 + size_t(7 - trailing);
}

// True when the reader sits exactly on the rbsp_stop_one_bit followed by zero bits.
bool atTrailingBits(const BitReader& br, const uint8_t* data, size_t size) {
  return !br.overrun() && br.bitPos() == rbspStopBitPos(data, size);
}

Json intArray(const std::vector<int>& v) {
  Json a = Json::array();
  for (int x : v) a.push_back(x);
  return a;
}
Json boolArray(const std::vector<bool>& v) {
  Json a = Json::array();
  for (bool x : v) a.push_back(Json(x));
  return a;
}
std::string withName(int v, const char* name) { return strf("%d (%s)", v, name); }

const char* vvcPictureTypeChar(int t) {
  switch (t) {
    case 0: return "B";
    case 1: return "P";
    case 2: return "I";
    default: return "?";
  }
}

}  // namespace

// ---------------------------------------------------------------- names

std::string vvcProfileName(int idc) {
  switch (idc) {
    case 0: return "None";
    case 1: return "Main 10";
    case 2: return "Main 12";
    case 10: return "Main 12 Intra";
    case 17: return "Multilayer Main 10";
    case 33: return "Main 10 4:4:4";
    case 34: return "Main 12 4:4:4";
    case 35: return "Main 16 4:4:4";
    case 42: return "Main 12 4:4:4 Intra";
    case 43: return "Main 16 4:4:4 Intra";
    case 49: return "Multilayer Main 10 4:4:4";
    case 65: return "Main 10 Still Picture";
    case 66: return "Main 12 Still Picture";
    case 97: return "Main 10 4:4:4 Still Picture";
    case 98: return "Main 12 4:4:4 Still Picture";
    case 99: return "Main 16 4:4:4 Still Picture";
    default: return strf("Unknown (%d)", idc);
  }
}

std::string vvcLevelString(int idc) {
  if (idc <= 0) return "unspecified";
  return strf("%d.%d", idc / 16, (idc % 16) / 3);
}

const char* vvcTierName(bool tierFlag) { return tierFlag ? "High" : "Main"; }

const char* vvcSliceTypeName(int sliceType) { return vvcPictureTypeChar(sliceType); }

const char* vvcApsTypeName(int t) {
  switch (t) {
    case 0: return "ALF";
    case 1: return "LMCS";
    case 2: return "SCALING";
    default: return "Reserved";
  }
}

const char* vvcAudPicTypeName(int t) {
  switch (t) {
    case 0: return "I";
    case 1: return "P, I";
    case 2: return "B, P, I";
    default: return "Reserved";
  }
}

const char* vvcSeiPayloadTypeName(int type, bool prefix) {
  switch (type) {
    case 0: return "buffering_period";
    case 1: return "pic_timing";
    case 3: return "filler_payload";
    case 4: return "user_data_registered_itu_t_t35";
    case 5: return "user_data_unregistered";
    case 6: return "recovery_point";
    case 19: return "film_grain_characteristics";
    case 45: return "frame_packing_arrangement";
    case 47: return "display_orientation";
    case 56: return "green_metadata";
    case 129: return "parameter_sets_inclusion_indication";
    case 130: return "decoding_unit_info";
    case 132: return prefix ? "decoded_picture_hash (unexpected in prefix SEI)" : "decoded_picture_hash";
    case 133: return "scalable_nesting";
    case 137: return "mastering_display_colour_volume";
    case 144: return "content_light_level_info";
    case 145: return "dependent_rap_indication";
    case 147: return "alternative_transfer_characteristics";
    case 148: return "ambient_viewing_environment";
    case 149: return "content_colour_volume";
    case 150: return "equirectangular_projection";
    case 151: return "cubemap_projection";
    case 154: return "sphere_rotation";
    case 155: return "regionwise_packing";
    case 156: return "omni_viewport";
    case 165: return "alpha_channel_info";
    case 168: return "frame_field_info";
    case 177: return "depth_representation_info";
    case 179: return "multiview_acquisition_info";
    case 180: return "multiview_view_position";
    case 200: return "sei_manifest";
    case 201: return "sei_prefix_indication";
    case 202: return "annotated_regions";
    case 203: return "subpic_level_info";
    case 204: return "sample_aspect_ratio_info";
    case 205: return "scalability_dimension_info";
    case 206: return "extended_drap_indication";
    case 207: return "constrained_rasl_encoding_indication";
    case 208: return "shutter_interval_info";
    case 210: return "nn_post_filter_characteristics";
    case 211: return "nn_post_filter_activation";
    case 212: return "phase_indication";
    default: return "reserved";
  }
}

// ---------------------------------------------------------------- struct helpers / Json

Json VvcGeneralConstraintsInfo::toJson() const {
  Json j = Json::object();
  j.set("gci_present_flag", present);
  if (!present) return j;
  j.set("gci_intra_only_constraint_flag", intraOnlyConstraint);
  j.set("gci_all_layers_independent_constraint_flag", allLayersIndependentConstraint);
  j.set("gci_one_au_only_constraint_flag", oneAuOnlyConstraint);
  j.set("gci_sixteen_minus_max_bitdepth_constraint_idc", sixteenMinusMaxBitDepthIdc);
  j.set("gci_three_minus_max_chroma_format_constraint_idc", threeMinusMaxChromaFormatIdc);
  j.set("gci_no_mixed_nalu_types_in_pic_constraint_flag", noMixedNaluTypesInPic);
  j.set("gci_no_trail_constraint_flag", noTrail);
  j.set("gci_no_stsa_constraint_flag", noStsa);
  j.set("gci_no_rasl_constraint_flag", noRasl);
  j.set("gci_no_radl_constraint_flag", noRadl);
  j.set("gci_no_idr_constraint_flag", noIdr);
  j.set("gci_no_cra_constraint_flag", noCra);
  j.set("gci_no_gdr_constraint_flag", noGdr);
  j.set("gci_no_aps_constraint_flag", noAps);
  j.set("gci_no_idr_rpl_constraint_flag", noIdrRpl);
  j.set("gci_one_tile_per_pic_constraint_flag", oneTilePerPic);
  j.set("gci_pic_header_in_slice_header_constraint_flag", picHeaderInSliceHeader);
  j.set("gci_one_slice_per_pic_constraint_flag", oneSlicePerPic);
  j.set("gci_no_rectangular_slice_constraint_flag", noRectangularSlice);
  j.set("gci_one_slice_per_subpic_constraint_flag", oneSlicePerSubpic);
  j.set("gci_no_subpic_info_constraint_flag", noSubpicInfo);
  j.set("gci_three_minus_max_log2_ctu_size_constraint_idc", threeMinusMaxLog2CtuSizeIdc);
  j.set("gci_no_partition_constraints_override_constraint_flag", noPartitionConstraintsOverride);
  j.set("gci_no_mtt_constraint_flag", noMtt);
  j.set("gci_no_qtbtt_dual_tree_intra_constraint_flag", noQtbttDualTreeIntra);
  j.set("gci_no_palette_constraint_flag", noPalette);
  j.set("gci_no_ibc_constraint_flag", noIbc);
  j.set("gci_no_isp_constraint_flag", noIsp);
  j.set("gci_no_mrl_constraint_flag", noMrl);
  j.set("gci_no_mip_constraint_flag", noMip);
  j.set("gci_no_cclm_constraint_flag", noCclm);
  j.set("gci_no_ref_pic_resampling_constraint_flag", noRefPicResampling);
  j.set("gci_no_res_change_in_clvs_constraint_flag", noResChangeInClvs);
  j.set("gci_no_weighted_prediction_constraint_flag", noWeightedPrediction);
  j.set("gci_no_ref_wraparound_constraint_flag", noRefWraparound);
  j.set("gci_no_temporal_mvp_constraint_flag", noTemporalMvp);
  j.set("gci_no_sbtmvp_constraint_flag", noSbtmvp);
  j.set("gci_no_amvr_constraint_flag", noAmvr);
  j.set("gci_no_bdof_constraint_flag", noBdof);
  j.set("gci_no_smvd_constraint_flag", noSmvd);
  j.set("gci_no_dmvr_constraint_flag", noDmvr);
  j.set("gci_no_mmvd_constraint_flag", noMmvd);
  j.set("gci_no_affine_motion_constraint_flag", noAffineMotion);
  j.set("gci_no_prof_constraint_flag", noProf);
  j.set("gci_no_bcw_constraint_flag", noBcw);
  j.set("gci_no_ciip_constraint_flag", noCiip);
  j.set("gci_no_gpm_constraint_flag", noGpm);
  j.set("gci_no_luma_transform_size_64_constraint_flag", noLumaTransformSize64);
  j.set("gci_no_transform_skip_constraint_flag", noTransformSkip);
  j.set("gci_no_bdpcm_constraint_flag", noBdpcm);
  j.set("gci_no_mts_constraint_flag", noMts);
  j.set("gci_no_lfnst_constraint_flag", noLfnst);
  j.set("gci_no_joint_cbcr_constraint_flag", noJointCbcr);
  j.set("gci_no_sbt_constraint_flag", noSbt);
  j.set("gci_no_act_constraint_flag", noAct);
  j.set("gci_no_explicit_scaling_list_constraint_flag", noExplicitScalingList);
  j.set("gci_no_dep_quant_constraint_flag", noDepQuant);
  j.set("gci_no_sign_data_hiding_constraint_flag", noSignDataHiding);
  j.set("gci_no_cu_qp_delta_constraint_flag", noCuQpDelta);
  j.set("gci_no_chroma_qp_offset_constraint_flag", noChromaQpOffset);
  j.set("gci_no_sao_constraint_flag", noSao);
  j.set("gci_no_alf_constraint_flag", noAlf);
  j.set("gci_no_ccalf_constraint_flag", noCcalf);
  j.set("gci_no_lmcs_constraint_flag", noLmcs);
  j.set("gci_no_ladf_constraint_flag", noLadf);
  j.set("gci_no_virtual_boundaries_constraint_flag", noVirtualBoundaries);
  j.set("gci_num_additional_bits", numAdditionalBits);
  if (numAdditionalBits > 5) {
    j.set("gci_all_rap_pictures_constraint_flag", allRapPicturesConstraint);
    j.set("gci_no_extended_precision_processing_constraint_flag", noExtendedPrecisionProcessing);
    j.set("gci_no_ts_residual_coding_rice_constraint_flag", noTsResidualCodingRice);
    j.set("gci_no_rrc_rice_extension_constraint_flag", noRrcRiceExtension);
    j.set("gci_no_persistent_rice_adaptation_constraint_flag", noPersistentRiceAdaptation);
    j.set("gci_no_reverse_last_sig_coeff_constraint_flag", noReverseLastSigCoeff);
  }
  return j;
}

Json VvcProfileTierLevel::toJson() const {
  Json j = Json::object();
  if (profileTierPresent) {
    j.set("general_profile_idc", withName(generalProfileIdc, profileName().c_str()));
    j.set("general_tier_flag", withName(generalTierFlag ? 1 : 0, tierName()));
  }
  j.set("general_level_idc", withName(generalLevelIdc, levelString().c_str()));
  j.set("ptl_frame_only_constraint_flag", frameOnlyConstraint);
  j.set("ptl_multilayer_enabled_flag", multilayerEnabled);
  if (profileTierPresent) j.set("general_constraints_info", gci.toJson());
  if (!sublayerLevelPresent.empty()) {
    Json a = Json::array();
    for (size_t i = 0; i < sublayerLevelPresent.size(); ++i) {
      Json e = Json::object();
      e.set("sublayer", int(i));
      e.set("ptl_sublayer_level_present_flag", Json(bool(sublayerLevelPresent[i])));
      if (sublayerLevelPresent[i] && i < sublayerLevelIdc.size())
        e.set("sublayer_level_idc", withName(sublayerLevelIdc[i], vvcLevelString(sublayerLevelIdc[i]).c_str()));
      a.push_back(e);
    }
    j.set("sublayers", a);
  }
  if (profileTierPresent) {
    j.set("ptl_num_sub_profiles", int(subProfiles.size()));
    if (!subProfiles.empty()) {
      Json a = Json::array();
      for (uint32_t sp : subProfiles) a.push_back(strf("0x%08x", sp));
      j.set("general_sub_profile_idc", a);
    }
  }
  return j;
}

Json VvcDpbParameters::toJson() const {
  Json a = Json::array();
  for (size_t i = 0; i < maxDecPicBufferingMinus1.size(); ++i) {
    Json e = Json::object();
    e.set("sublayer", int(i));
    e.set("dpb_max_dec_pic_buffering_minus1", maxDecPicBufferingMinus1[i]);
    e.set("dpb_max_num_reorder_pics", i < maxNumReorderPics.size() ? maxNumReorderPics[i] : 0);
    e.set("dpb_max_latency_increase_plus1", i < maxLatencyIncreasePlus1.size() ? maxLatencyIncreasePlus1[i] : 0);
    a.push_back(e);
  }
  return a;
}

double VvcTimingHrd::frameRate() const {
  if (!present || numUnitsInTick == 0 || timeScale == 0) return 0.0;
  double fps = double(timeScale) / double(numUnitsInTick);
  if (!elementalDurationInTcMinus1.empty()) {
    size_t top = elementalDurationInTcMinus1.size() - 1;
    bool fixed = (top < fixedPicRateWithinCvs.size() && fixedPicRateWithinCvs[top]);
    if (fixed) fps /= double(elementalDurationInTcMinus1[top] + 1);
  }
  return fps;
}

Json VvcTimingHrd::toJson() const {
  Json j = Json::object();
  j.set("num_units_in_tick", Json(double(numUnitsInTick)));
  j.set("time_scale", Json(double(timeScale)));
  j.set("general_nal_hrd_params_present_flag", nalHrdParamsPresent);
  j.set("general_vcl_hrd_params_present_flag", vclHrdParamsPresent);
  if (nalHrdParamsPresent || vclHrdParamsPresent) {
    j.set("general_same_pic_timing_in_all_ols_flag", samePicTimingInAllOls);
    j.set("general_du_hrd_params_present_flag", duHrdParamsPresent);
    if (duHrdParamsPresent) j.set("tick_divisor_minus2", tickDivisorMinus2);
    j.set("bit_rate_scale", bitRateScale);
    j.set("cpb_size_scale", cpbSizeScale);
    if (duHrdParamsPresent) j.set("cpb_size_du_scale", cpbSizeDuScale);
    j.set("hrd_cpb_cnt_minus1", hrdCpbCntMinus1);
  }
  Json a = Json::array();
  for (size_t i = 0; i < fixedPicRateGeneral.size(); ++i) {
    Json e = Json::object();
    e.set("sublayer", int(i));
    e.set("fixed_pic_rate_general_flag", Json(bool(fixedPicRateGeneral[i])));
    e.set("fixed_pic_rate_within_cvs_flag", Json(i < fixedPicRateWithinCvs.size() && fixedPicRateWithinCvs[i]));
    if (i < fixedPicRateWithinCvs.size() && fixedPicRateWithinCvs[i] && i < elementalDurationInTcMinus1.size())
      e.set("elemental_duration_in_tc_minus1", elementalDurationInTcMinus1[i]);
    e.set("low_delay_hrd_flag", Json(i < lowDelayHrd.size() && lowDelayHrd[i]));
    a.push_back(e);
  }
  j.set("ols_timing_hrd_parameters", a);
  if (nalHrd.present) j.set("nal_sublayer_hrd_parameters", nalHrd.toJson());
  if (vclHrd.present) j.set("vcl_sublayer_hrd_parameters", vclHrd.toJson());
  double fps = frameRate();
  if (fps > 0) j.set("derived_frame_rate", fps);
  return j;
}

int VvcRefPicListStruct::numLtrpEntries() const {
  int n = 0;
  for (const auto& e : entries)
    if (!e.interLayerRefPic && !e.stRefPic) ++n;
  return n;
}

Json VvcRefPicListStruct::toJson() const {
  Json j = Json::object();
  j.set("num_ref_entries", numRefEntries);
  j.set("ltrp_in_header_flag", ltrpInHeader);
  Json a = Json::array();
  for (const auto& e : entries) {
    Json x = Json::object();
    if (e.interLayerRefPic) {
      x.set("inter_layer_ref_pic_flag", true);
      x.set("ilrp_idx", e.ilrpIdx);
    } else if (e.stRefPic) {
      x.set("st_ref_pic_flag", true);
      x.set("abs_delta_poc_st", e.absDeltaPocSt);
      x.set("strp_entry_sign_flag", e.strpEntrySign);
      x.set("derived_delta_poc_val_st", e.deltaPocValSt);
    } else {
      x.set("st_ref_pic_flag", false);
      if (e.rplsPocLsbLt >= 0) x.set("rpls_poc_lsb_lt", e.rplsPocLsbLt);
    }
    a.push_back(x);
  }
  j.set("entries", a);
  return j;
}

Rational VvcVui::sar() const {
  Rational r;
  if (!aspectRatioInfoPresent) return r;
  if (aspectRatioIdc == 255) {
    if (sarWidth > 0 && sarHeight > 0) {
      r.num = uint32_t(sarWidth);
      r.den = uint32_t(sarHeight);
    }
    return r;
  }
  aspectRatioIdcToSar(aspectRatioIdc, &r);
  return r;
}

Json VvcVui::toJson() const {
  Json j = Json::object();
  j.set("sps_vui_payload_size_minus1", payloadSizeMinus1);
  j.set("vui_progressive_source_flag", progressiveSource);
  j.set("vui_interlaced_source_flag", interlacedSource);
  j.set("vui_non_packed_constraint_flag", nonPackedConstraint);
  j.set("vui_non_projected_constraint_flag", nonProjectedConstraint);
  j.set("vui_aspect_ratio_info_present_flag", aspectRatioInfoPresent);
  if (aspectRatioInfoPresent) {
    j.set("vui_aspect_ratio_constant_flag", aspectRatioConstant);
    j.set("vui_aspect_ratio_idc", withName(aspectRatioIdc, aspectRatioIdcName(aspectRatioIdc)));
    if (aspectRatioIdc == 255) {
      j.set("vui_sar_width", sarWidth);
      j.set("vui_sar_height", sarHeight);
    }
    Rational r = sar();
    if (r.valid()) j.set("derived_sar", r.toString());
  }
  j.set("vui_overscan_info_present_flag", overscanInfoPresent);
  if (overscanInfoPresent) j.set("vui_overscan_appropriate_flag", overscanAppropriate);
  j.set("vui_colour_description_present_flag", colourDescriptionPresent);
  if (colourDescriptionPresent) {
    j.set("vui_colour_primaries", withName(colour.primaries, colourPrimariesName(colour.primaries)));
    j.set("vui_transfer_characteristics", withName(colour.transfer, transferCharacteristicsName(colour.transfer)));
    j.set("vui_matrix_coeffs", withName(colour.matrix, matrixCoefficientsName(colour.matrix)));
    j.set("vui_full_range_flag", colour.fullRange);
  }
  j.set("vui_chroma_loc_info_present_flag", chromaLocInfoPresent);
  if (chromaLocInfoPresent) {
    if (progressiveSource && !interlacedSource) {
      j.set("vui_chroma_sample_loc_type_frame", withName(chromaSampleLocTypeFrame, chromaSampleLocName(chromaSampleLocTypeFrame)));
    } else {
      j.set("vui_chroma_sample_loc_type_top_field", withName(chromaSampleLocTypeTopField, chromaSampleLocName(chromaSampleLocTypeTopField)));
      j.set("vui_chroma_sample_loc_type_bottom_field", withName(chromaSampleLocTypeBottomField, chromaSampleLocName(chromaSampleLocTypeBottomField)));
    }
  }
  if (truncated) j.set("truncated", true);
  return j;
}

Json VvcSubpic::toJson() const {
  Json j = Json::object();
  j.set("sps_subpic_ctu_top_left_x", ctuTopLeftX);
  j.set("sps_subpic_ctu_top_left_y", ctuTopLeftY);
  j.set("sps_subpic_width_minus1", widthInCtus - 1);
  j.set("sps_subpic_height_minus1", heightInCtus - 1);
  j.set("sps_subpic_treated_as_pic_flag", treatedAsPic);
  j.set("sps_loop_filter_across_subpic_enabled_flag", loopFilterAcrossEnabled);
  j.set("derived_subpic_id", subpicId);
  return j;
}

int VvcSps::picWidthInCtbsY() const {
  int c = ctbSizeY();
  return int((picWidthMaxInLumaSamples + uint32_t(c) - 1) / uint32_t(c));
}
int VvcSps::picHeightInCtbsY() const {
  int c = ctbSizeY();
  return int((picHeightMaxInLumaSamples + uint32_t(c) - 1) / uint32_t(c));
}
int VvcSps::croppedWidth() const {
  int64_t w = int64_t(picWidthMaxInLumaSamples) - int64_t(subWidthC()) * (int64_t(confWinLeftOffset) + confWinRightOffset);
  return w > 0 ? int(w) : 0;
}
int VvcSps::croppedHeight() const {
  int64_t h = int64_t(picHeightMaxInLumaSamples) - int64_t(subHeightC()) * (int64_t(confWinTopOffset) + confWinBottomOffset);
  return h > 0 ? int(h) : 0;
}
int VvcSps::numExtraPhBits() const {
  int n = 0;
  for (bool b : extraPhBitPresent)
    if (b) ++n;
  return n;
}
int VvcSps::numExtraShBits() const {
  int n = 0;
  for (bool b : extraShBitPresent)
    if (b) ++n;
  return n;
}

Json VvcSps::toJson() const {
  Json j = Json::object();
  j.set("sps_seq_parameter_set_id", spsId);
  j.set("sps_video_parameter_set_id", vpsId);
  j.set("nuh_layer_id", layerId);
  j.set("sps_max_sublayers_minus1", maxSublayersMinus1);
  j.set("sps_chroma_format_idc", withName(chromaFormatIdc, chromaFormatName(chromaFormatIdc)));
  j.set("sps_log2_ctu_size_minus5", log2CtuSizeMinus5);
  j.set("derived_ctb_size", ctbSizeY());
  j.set("sps_ptl_dpb_hrd_params_present_flag", ptlDpbHrdParamsPresent);
  if (ptlDpbHrdParamsPresent) j.set("profile_tier_level", ptl.toJson());
  j.set("sps_gdr_enabled_flag", gdrEnabled);
  j.set("sps_ref_pic_resampling_enabled_flag", refPicResamplingEnabled);
  j.set("sps_res_change_in_clvs_allowed_flag", resChangeInClvsAllowed);
  j.set("sps_pic_width_max_in_luma_samples", Json(double(picWidthMaxInLumaSamples)));
  j.set("sps_pic_height_max_in_luma_samples", Json(double(picHeightMaxInLumaSamples)));
  j.set("sps_conformance_window_flag", conformanceWindow);
  if (conformanceWindow) {
    j.set("sps_conf_win_left_offset", Json(double(confWinLeftOffset)));
    j.set("sps_conf_win_right_offset", Json(double(confWinRightOffset)));
    j.set("sps_conf_win_top_offset", Json(double(confWinTopOffset)));
    j.set("sps_conf_win_bottom_offset", Json(double(confWinBottomOffset)));
  }
  j.set("derived_size", strf("%dx%d", croppedWidth(), croppedHeight()));
  j.set("sps_subpic_info_present_flag", subpicInfoPresent);
  if (subpicInfoPresent) {
    j.set("sps_num_subpics_minus1", numSubpicsMinus1);
    j.set("sps_independent_subpics_flag", independentSubpics);
    j.set("sps_subpic_same_size_flag", subpicSameSize);
    Json a = Json::array();
    for (const auto& s : subpics) a.push_back(s.toJson());
    j.set("subpics", a);
    j.set("sps_subpic_id_len_minus1", subpicIdLenMinus1);
    j.set("sps_subpic_id_mapping_explicitly_signalled_flag", subpicIdMappingExplicitlySignalled);
    j.set("sps_subpic_id_mapping_present_flag", subpicIdMappingPresent);
  }
  j.set("sps_bitdepth_minus8", bitDepthMinus8);
  j.set("sps_entropy_coding_sync_enabled_flag", entropyCodingSyncEnabled);
  j.set("sps_entry_point_offsets_present_flag", entryPointOffsetsPresent);
  j.set("sps_log2_max_pic_order_cnt_lsb_minus4", log2MaxPicOrderCntLsbMinus4);
  j.set("sps_poc_msb_cycle_flag", pocMsbCycleFlag);
  if (pocMsbCycleFlag) j.set("sps_poc_msb_cycle_len_minus1", pocMsbCycleLenMinus1);
  j.set("sps_num_extra_ph_bytes", numExtraPhBytes);
  if (numExtraPhBytes) j.set("sps_extra_ph_bit_present_flag", boolArray(extraPhBitPresent));
  j.set("sps_num_extra_sh_bytes", numExtraShBytes);
  if (numExtraShBytes) j.set("sps_extra_sh_bit_present_flag", boolArray(extraShBitPresent));
  if (ptlDpbHrdParamsPresent) {
    j.set("sps_sublayer_dpb_params_flag", sublayerDpbParamsFlag);
    j.set("dpb_parameters", dpb.toJson());
  }
  j.set("sps_log2_min_luma_coding_block_size_minus2", log2MinLumaCodingBlockSizeMinus2);
  j.set("derived_min_cb_size", minCbSizeY());
  j.set("sps_partition_constraints_override_enabled_flag", partitionConstraintsOverrideEnabled);
  j.set("sps_log2_diff_min_qt_min_cb_intra_slice_luma", log2DiffMinQtMinCbIntraSliceLuma);
  j.set("sps_max_mtt_hierarchy_depth_intra_slice_luma", maxMttHierarchyDepthIntraSliceLuma);
  j.set("sps_log2_diff_max_bt_min_qt_intra_slice_luma", log2DiffMaxBtMinQtIntraSliceLuma);
  j.set("sps_log2_diff_max_tt_min_qt_intra_slice_luma", log2DiffMaxTtMinQtIntraSliceLuma);
  j.set("sps_qtbtt_dual_tree_intra_flag", qtbttDualTreeIntra);
  if (qtbttDualTreeIntra) {
    j.set("sps_log2_diff_min_qt_min_cb_intra_slice_chroma", log2DiffMinQtMinCbIntraSliceChroma);
    j.set("sps_max_mtt_hierarchy_depth_intra_slice_chroma", maxMttHierarchyDepthIntraSliceChroma);
    j.set("sps_log2_diff_max_bt_min_qt_intra_slice_chroma", log2DiffMaxBtMinQtIntraSliceChroma);
    j.set("sps_log2_diff_max_tt_min_qt_intra_slice_chroma", log2DiffMaxTtMinQtIntraSliceChroma);
  }
  j.set("sps_log2_diff_min_qt_min_cb_inter_slice", log2DiffMinQtMinCbInterSlice);
  j.set("sps_max_mtt_hierarchy_depth_inter_slice", maxMttHierarchyDepthInterSlice);
  j.set("sps_log2_diff_max_bt_min_qt_inter_slice", log2DiffMaxBtMinQtInterSlice);
  j.set("sps_log2_diff_max_tt_min_qt_inter_slice", log2DiffMaxTtMinQtInterSlice);
  j.set("sps_max_luma_transform_size_64_flag", maxLumaTransformSize64);
  j.set("sps_transform_skip_enabled_flag", transformSkipEnabled);
  if (transformSkipEnabled) {
    j.set("sps_log2_transform_skip_max_size_minus2", log2TransformSkipMaxSizeMinus2);
    j.set("sps_bdpcm_enabled_flag", bdpcmEnabled);
  }
  j.set("sps_mts_enabled_flag", mtsEnabled);
  if (mtsEnabled) {
    j.set("sps_explicit_mts_intra_enabled_flag", explicitMtsIntraEnabled);
    j.set("sps_explicit_mts_inter_enabled_flag", explicitMtsInterEnabled);
  }
  j.set("sps_lfnst_enabled_flag", lfnstEnabled);
  if (chromaFormatIdc != 0) {
    j.set("sps_joint_cbcr_enabled_flag", jointCbcrEnabled);
    j.set("sps_same_qp_table_for_chroma_flag", sameQpTableForChroma);
    Json a = Json::array();
    for (const auto& t : chromaQpTables) {
      Json e = Json::object();
      e.set("sps_qp_table_start_minus26", t.qpTableStartMinus26);
      e.set("sps_num_points_in_qp_table_minus1", t.numPointsInQpTableMinus1);
      e.set("sps_delta_qp_in_val_minus1", intArray(t.deltaQpInValMinus1));
      e.set("sps_delta_qp_diff_val", intArray(t.deltaQpDiffVal));
      a.push_back(e);
    }
    j.set("chroma_qp_tables", a);
  }
  j.set("sps_sao_enabled_flag", saoEnabled);
  j.set("sps_alf_enabled_flag", alfEnabled);
  j.set("sps_ccalf_enabled_flag", ccalfEnabled);
  j.set("sps_lmcs_enabled_flag", lmcsEnabled);
  j.set("sps_weighted_pred_flag", weightedPred);
  j.set("sps_weighted_bipred_flag", weightedBipred);
  j.set("sps_long_term_ref_pics_flag", longTermRefPics);
  j.set("sps_inter_layer_prediction_enabled_flag", interLayerPredictionEnabled);
  j.set("sps_idr_rpl_present_flag", idrRplPresent);
  j.set("sps_rpl1_same_as_rpl0_flag", rpl1SameAsRpl0);
  for (int l = 0; l < 2; ++l) {
    j.set(l == 0 ? "sps_num_ref_pic_lists[0]" : "sps_num_ref_pic_lists[1]", numRefPicLists[l]);
    Json a = Json::array();
    for (const auto& r : refPicLists[l]) a.push_back(r.toJson());
    j.set(l == 0 ? "ref_pic_list_struct[0]" : "ref_pic_list_struct[1]", a);
  }
  j.set("sps_ref_wraparound_enabled_flag", refWraparoundEnabled);
  j.set("sps_temporal_mvp_enabled_flag", temporalMvpEnabled);
  j.set("sps_sbtmvp_enabled_flag", sbtmvpEnabled);
  j.set("sps_amvr_enabled_flag", amvrEnabled);
  j.set("sps_bdof_enabled_flag", bdofEnabled);
  j.set("sps_bdof_control_present_in_ph_flag", bdofControlPresentInPh);
  j.set("sps_smvd_enabled_flag", smvdEnabled);
  j.set("sps_dmvr_enabled_flag", dmvrEnabled);
  j.set("sps_dmvr_control_present_in_ph_flag", dmvrControlPresentInPh);
  j.set("sps_mmvd_enabled_flag", mmvdEnabled);
  j.set("sps_mmvd_fullpel_only_enabled_flag", mmvdFullpelOnlyEnabled);
  j.set("sps_six_minus_max_num_merge_cand", sixMinusMaxNumMergeCand);
  j.set("sps_sbt_enabled_flag", sbtEnabled);
  j.set("sps_affine_enabled_flag", affineEnabled);
  if (affineEnabled) {
    j.set("sps_five_minus_max_num_subblock_merge_cand", fiveMinusMaxNumSubblockMergeCand);
    j.set("sps_6param_affine_enabled_flag", sixParamAffineEnabled);
    j.set("sps_affine_amvr_enabled_flag", affineAmvrEnabled);
    j.set("sps_affine_prof_enabled_flag", affineProfEnabled);
    j.set("sps_prof_control_present_in_ph_flag", profControlPresentInPh);
  }
  j.set("sps_bcw_enabled_flag", bcwEnabled);
  j.set("sps_ciip_enabled_flag", ciipEnabled);
  j.set("sps_gpm_enabled_flag", gpmEnabled);
  if (gpmEnabled) j.set("sps_max_num_merge_cand_minus_max_num_gpm_cand", maxNumMergeCandMinusMaxNumGpmCand);
  j.set("sps_log2_parallel_merge_level_minus2", log2ParallelMergeLevelMinus2);
  j.set("sps_isp_enabled_flag", ispEnabled);
  j.set("sps_mrl_enabled_flag", mrlEnabled);
  j.set("sps_mip_enabled_flag", mipEnabled);
  j.set("sps_cclm_enabled_flag", cclmEnabled);
  if (chromaFormatIdc == 1) {
    j.set("sps_chroma_horizontal_collocated_flag", chromaHorizontalCollocated);
    j.set("sps_chroma_vertical_collocated_flag", chromaVerticalCollocated);
  }
  j.set("sps_palette_enabled_flag", paletteEnabled);
  j.set("sps_act_enabled_flag", actEnabled);
  if (transformSkipEnabled || paletteEnabled) j.set("sps_min_qp_prime_ts", minQpPrimeTs);
  j.set("sps_ibc_enabled_flag", ibcEnabled);
  if (ibcEnabled) j.set("sps_six_minus_max_num_ibc_merge_cand", sixMinusMaxNumIbcMergeCand);
  j.set("sps_ladf_enabled_flag", ladfEnabled);
  if (ladfEnabled) {
    j.set("sps_num_ladf_intervals_minus2", numLadfIntervalsMinus2);
    j.set("sps_ladf_lowest_interval_qp_offset", ladfLowestIntervalQpOffset);
    j.set("sps_ladf_qp_offset", intArray(ladfQpOffset));
    j.set("sps_ladf_delta_threshold_minus1", intArray(ladfDeltaThresholdMinus1));
  }
  j.set("sps_explicit_scaling_list_enabled_flag", explicitScalingListEnabled);
  j.set("sps_scaling_matrix_for_lfnst_disabled_flag", scalingMatrixForLfnstDisabled);
  j.set("sps_scaling_matrix_for_alternative_colour_space_disabled_flag", scalingMatrixForAlternativeColourSpaceDisabled);
  j.set("sps_scaling_matrix_designated_colour_space_flag", scalingMatrixDesignatedColourSpace);
  j.set("sps_dep_quant_enabled_flag", depQuantEnabled);
  j.set("sps_sign_data_hiding_enabled_flag", signDataHidingEnabled);
  j.set("sps_virtual_boundaries_enabled_flag", virtualBoundariesEnabled);
  if (virtualBoundariesEnabled) {
    j.set("sps_virtual_boundaries_present_flag", virtualBoundariesPresent);
    if (virtualBoundariesPresent) {
      j.set("sps_virtual_boundary_pos_x_minus1", intArray(virtualBoundaryPosXMinus1));
      j.set("sps_virtual_boundary_pos_y_minus1", intArray(virtualBoundaryPosYMinus1));
    }
  }
  if (ptlDpbHrdParamsPresent) {
    j.set("sps_timing_hrd_params_present_flag", timingHrdParamsPresent);
    if (timingHrdParamsPresent) {
      j.set("sps_sublayer_cpb_params_present_flag", sublayerCpbParamsPresent);
      j.set("timing_hrd_parameters", timingHrd.toJson());
    }
  }
  j.set("sps_field_seq_flag", fieldSeq);
  j.set("sps_vui_parameters_present_flag", vuiParametersPresent);
  if (vuiParametersPresent) j.set("vui_parameters", vui.toJson());
  j.set("sps_extension_flag", extensionPresent);
  if (extensionPresent) {
    j.set("sps_range_extension_flag", rangeExtensionFlag);
    j.set("sps_extension_7bits", extension7bits);
    if (rangeExtensionFlag) {
      Json r = Json::object();
      r.set("sps_extended_precision_flag", extendedPrecisionProcessing);
      r.set("sps_ts_residual_coding_rice_present_in_sh_flag", tsResidualCodingRicePresentInSh);
      r.set("sps_rrc_rice_extension_flag", rrcRiceExtension);
      r.set("sps_persistent_rice_adaptation_enabled_flag", persistentRiceAdaptation);
      r.set("sps_reverse_last_sig_coeff_enabled_flag", reverseLastSigCoeff);
      j.set("sps_range_extension", r);
    }
    if (extension7bits) j.set("sps_extension_data", "present (not parsed)");
  }
  double fps = frameRate();
  if (fps > 0) j.set("derived_frame_rate", fps);
  if (!trailingBitsOk) j.set("warning", "rbsp_trailing_bits not found where expected");
  return j;
}

Json VvcSliceLayout::toJson() const {
  Json j = Json::object();
  j.set("slice_idx", sliceIdx);
  j.set("top_left_tile_idx", topLeftTileIdx);
  j.set("width_in_tiles", widthInTiles);
  j.set("height_in_tiles", heightInTiles);
  if (heightInCtus > 0) j.set("height_in_ctus", heightInCtus);
  j.set("ctb_x", ctbX);
  j.set("ctb_y", ctbY);
  j.set("width_in_ctbs", widthInCtbs);
  j.set("height_in_ctbs", heightInCtbs);
  j.set("num_ctus", numCtus);
  if (subpicIdx >= 0) j.set("subpic_idx", subpicIdx);
  return j;
}

int VvcPps::numSlicesInPic() const {
  if (!rectSliceFlag) return 0;
  if (noPicPartition) return 1;
  if (singleSlicePerSubpic) return slices.empty() ? numSubpicsMinus1 + 1 : int(slices.size());
  return numSlicesInPicMinus1 + 1;
}

int VvcPps::croppedWidth() const {
  int64_t w = int64_t(picWidthInLumaSamples) - 2 * (int64_t(confWinLeftOffset) + confWinRightOffset);
  return w > 0 ? int(w) : 0;
}
int VvcPps::croppedHeight() const {
  int64_t h = int64_t(picHeightInLumaSamples) - 2 * (int64_t(confWinTopOffset) + confWinBottomOffset);
  return h > 0 ? int(h) : 0;
}
int VvcPps::croppedWidth(const VvcSps& s) const {
  int64_t w = int64_t(picWidthInLumaSamples) - int64_t(s.subWidthC()) * (int64_t(confWinLeftOffset) + confWinRightOffset);
  return w > 0 ? int(w) : 0;
}
int VvcPps::croppedHeight(const VvcSps& s) const {
  int64_t h = int64_t(picHeightInLumaSamples) - int64_t(s.subHeightC()) * (int64_t(confWinTopOffset) + confWinBottomOffset);
  return h > 0 ? int(h) : 0;
}

void VvcPps::deriveTileGrid(int ctbLog2SizeY) {
  if (ctbLog2SizeY < 5 || ctbLog2SizeY > 8) ctbLog2SizeY = 7;
  uint32_t ctb = uint32_t(1) << ctbLog2SizeY;
  picWidthInCtbsY = int((picWidthInLumaSamples + ctb - 1) >> ctbLog2SizeY);
  picHeightInCtbsY = int((picHeightInLumaSamples + ctb - 1) >> ctbLog2SizeY);
  auto build = [](int total, const std::vector<int>& explicitMinus1, int maxCount, std::vector<int>* out) {
    out->clear();
    if (total <= 0) return;
    int remaining = total;
    for (int v : explicitMinus1) {
      if (int(out->size()) >= maxCount || remaining <= 0) break;
      int w = std::min(v + 1, remaining);
      out->push_back(w);
      remaining -= w;
    }
    int uniform = explicitMinus1.empty() ? total : explicitMinus1.back() + 1;
    if (uniform <= 0) uniform = 1;
    while (remaining >= uniform && int(out->size()) < maxCount) {
      out->push_back(uniform);
      remaining -= uniform;
    }
    if (remaining > 0) out->push_back(remaining);
  };
  if (noPicPartition) {
    colWidth.assign(1, picWidthInCtbsY);
    rowHeight.assign(1, picHeightInCtbsY);
  } else {
    build(picWidthInCtbsY, tileColumnWidthMinus1, 4096, &colWidth);
    build(picHeightInCtbsY, tileRowHeightMinus1, 4096, &rowHeight);
  }
  if (colWidth.empty()) colWidth.assign(1, std::max(picWidthInCtbsY, 1));
  if (rowHeight.empty()) rowHeight.assign(1, std::max(picHeightInCtbsY, 1));
  numTileColumns = int(colWidth.size());
  numTileRows = int(rowHeight.size());
  colBd.assign(size_t(numTileColumns) + 1, 0);
  rowBd.assign(size_t(numTileRows) + 1, 0);
  for (int i = 0; i < numTileColumns; ++i) colBd[size_t(i) + 1] = colBd[size_t(i)] + colWidth[size_t(i)];
  for (int i = 0; i < numTileRows; ++i) rowBd[size_t(i) + 1] = rowBd[size_t(i)] + rowHeight[size_t(i)];
}

Json VvcPps::toJson() const {
  Json j = Json::object();
  j.set("pps_pic_parameter_set_id", ppsId);
  j.set("pps_seq_parameter_set_id", spsId);
  j.set("nuh_layer_id", layerId);
  j.set("pps_mixed_nalu_types_in_pic_flag", mixedNaluTypesInPic);
  j.set("pps_pic_width_in_luma_samples", Json(double(picWidthInLumaSamples)));
  j.set("pps_pic_height_in_luma_samples", Json(double(picHeightInLumaSamples)));
  j.set("pps_conformance_window_flag", conformanceWindow);
  if (conformanceWindow || confWinInferredFromSps) {
    j.set("pps_conf_win_left_offset", Json(double(confWinLeftOffset)));
    j.set("pps_conf_win_right_offset", Json(double(confWinRightOffset)));
    j.set("pps_conf_win_top_offset", Json(double(confWinTopOffset)));
    j.set("pps_conf_win_bottom_offset", Json(double(confWinBottomOffset)));
    if (confWinInferredFromSps) j.set("conf_win_inferred_from_sps", true);
  }
  j.set("pps_scaling_window_explicit_signalling_flag", scalingWindowExplicitSignalling);
  if (scalingWindowExplicitSignalling) {
    j.set("pps_scaling_win_left_offset", scalingWinLeftOffset);
    j.set("pps_scaling_win_right_offset", scalingWinRightOffset);
    j.set("pps_scaling_win_top_offset", scalingWinTopOffset);
    j.set("pps_scaling_win_bottom_offset", scalingWinBottomOffset);
  }
  j.set("pps_output_flag_present_flag", outputFlagPresent);
  j.set("pps_no_pic_partition_flag", noPicPartition);
  j.set("pps_subpic_id_mapping_present_flag", subpicIdMappingPresent);
  if (subpicIdMappingPresent) {
    j.set("pps_num_subpics_minus1", numSubpicsMinus1);
    j.set("pps_subpic_id_len_minus1", subpicIdLenMinus1);
    j.set("pps_subpic_id", intArray(subpicId));
  }
  if (!noPicPartition) {
    j.set("pps_log2_ctu_size_minus5", log2CtuSizeMinus5);
    j.set("pps_num_exp_tile_columns_minus1", numExpTileColumnsMinus1);
    j.set("pps_num_exp_tile_rows_minus1", numExpTileRowsMinus1);
    j.set("pps_tile_column_width_minus1", intArray(tileColumnWidthMinus1));
    j.set("pps_tile_row_height_minus1", intArray(tileRowHeightMinus1));
    j.set("pps_loop_filter_across_tiles_enabled_flag", loopFilterAcrossTilesEnabled);
    j.set("pps_rect_slice_flag", rectSliceFlag);
    if (rectSliceFlag) j.set("pps_single_slice_per_subpic_flag", singleSlicePerSubpic);
    if (rectSliceFlag && !singleSlicePerSubpic) {
      j.set("pps_num_slices_in_pic_minus1", numSlicesInPicMinus1);
      j.set("pps_tile_idx_delta_present_flag", tileIdxDeltaPresent);
    }
    j.set("pps_loop_filter_across_slices_enabled_flag", loopFilterAcrossSlicesEnabled);
  }
  j.set("derived_pic_size_in_ctbs", strf("%dx%d", picWidthInCtbsY, picHeightInCtbsY));
  j.set("derived_num_tile_columns", numTileColumns);
  j.set("derived_num_tile_rows", numTileRows);
  j.set("derived_tile_column_widths", intArray(colWidth));
  j.set("derived_tile_row_heights", intArray(rowHeight));
  if (!slices.empty()) {
    Json a = Json::array();
    for (const auto& s : slices) a.push_back(s.toJson());
    j.set("derived_rect_slices", a);
  }
  if (!numSlicesInSubpic.empty()) j.set("derived_num_slices_in_subpic", intArray(numSlicesInSubpic));
  j.set("pps_cabac_init_present_flag", cabacInitPresent);
  j.set("pps_num_ref_idx_default_active_minus1[0]", numRefIdxDefaultActiveMinus1[0]);
  j.set("pps_num_ref_idx_default_active_minus1[1]", numRefIdxDefaultActiveMinus1[1]);
  j.set("pps_rpl1_idx_present_flag", rpl1IdxPresent);
  j.set("pps_weighted_pred_flag", weightedPred);
  j.set("pps_weighted_bipred_flag", weightedBipred);
  j.set("pps_ref_wraparound_enabled_flag", refWraparoundEnabled);
  if (refWraparoundEnabled) j.set("pps_pic_width_minus_wraparound_offset", picWidthMinusWraparoundOffset);
  j.set("pps_init_qp_minus26", initQpMinus26);
  j.set("pps_cu_qp_delta_enabled_flag", cuQpDeltaEnabled);
  j.set("pps_chroma_tool_offsets_present_flag", chromaToolOffsetsPresent);
  if (chromaToolOffsetsPresent) {
    j.set("pps_cb_qp_offset", cbQpOffset);
    j.set("pps_cr_qp_offset", crQpOffset);
    j.set("pps_joint_cbcr_qp_offset_present_flag", jointCbcrQpOffsetPresent);
    if (jointCbcrQpOffsetPresent) j.set("pps_joint_cbcr_qp_offset_value", jointCbcrQpOffsetValue);
    j.set("pps_slice_chroma_qp_offsets_present_flag", sliceChromaQpOffsetsPresent);
    j.set("pps_cu_chroma_qp_offset_list_enabled_flag", cuChromaQpOffsetListEnabled);
    if (cuChromaQpOffsetListEnabled) {
      j.set("pps_chroma_qp_offset_list_len_minus1", chromaQpOffsetListLenMinus1);
      j.set("pps_cb_qp_offset_list", intArray(cbQpOffsetList));
      j.set("pps_cr_qp_offset_list", intArray(crQpOffsetList));
      if (jointCbcrQpOffsetPresent) j.set("pps_joint_cbcr_qp_offset_list", intArray(jointCbcrQpOffsetList));
    }
  }
  j.set("pps_deblocking_filter_control_present_flag", deblockingFilterControlPresent);
  if (deblockingFilterControlPresent) {
    j.set("pps_deblocking_filter_override_enabled_flag", deblockingFilterOverrideEnabled);
    j.set("pps_deblocking_filter_disabled_flag", deblockingFilterDisabled);
    j.set("pps_dbf_info_in_ph_flag", dbfInfoInPh);
    if (!deblockingFilterDisabled) {
      j.set("pps_luma_beta_offset_div2", lumaBetaOffsetDiv2);
      j.set("pps_luma_tc_offset_div2", lumaTcOffsetDiv2);
      j.set("pps_cb_beta_offset_div2", cbBetaOffsetDiv2);
      j.set("pps_cb_tc_offset_div2", cbTcOffsetDiv2);
      j.set("pps_cr_beta_offset_div2", crBetaOffsetDiv2);
      j.set("pps_cr_tc_offset_div2", crTcOffsetDiv2);
    }
  }
  if (!noPicPartition) {
    j.set("pps_rpl_info_in_ph_flag", rplInfoInPh);
    j.set("pps_sao_info_in_ph_flag", saoInfoInPh);
    j.set("pps_alf_info_in_ph_flag", alfInfoInPh);
    j.set("pps_wp_info_in_ph_flag", wpInfoInPh);
    j.set("pps_qp_delta_info_in_ph_flag", qpDeltaInfoInPh);
  }
  j.set("pps_picture_header_extension_present_flag", pictureHeaderExtensionPresent);
  j.set("pps_slice_header_extension_present_flag", sliceHeaderExtensionPresent);
  j.set("pps_extension_flag", extensionFlag);
  return j;
}

Json VvcRefPicLists::toJson() const {
  Json j = Json::object();
  for (int i = 0; i < 2; ++i) {
    Json l = Json::object();
    l.set("rpl_sps_flag", rplSpsFlag[i]);
    if (rplSpsFlag[i]) l.set("rpl_idx", rplIdx[i]);
    l.set("ref_pic_list_struct", rpl[i].toJson());
    if (!ltrp[i].empty()) {
      Json a = Json::array();
      for (const auto& e : ltrp[i]) {
        Json x = Json::object();
        if (e.pocLsbLt >= 0) x.set("poc_lsb_lt", e.pocLsbLt);
        x.set("delta_poc_msb_cycle_present_flag", e.deltaPocMsbCyclePresent);
        if (e.deltaPocMsbCyclePresent) x.set("delta_poc_msb_cycle_lt", e.deltaPocMsbCycleLt);
        a.push_back(x);
      }
      l.set("long_term", a);
    }
    j.set(i == 0 ? "list0" : "list1", l);
  }
  return j;
}

Json VvcPredWeightTable::toJson() const {
  Json j = Json::object();
  j.set("luma_log2_weight_denom", lumaLog2WeightDenom);
  j.set("delta_chroma_log2_weight_denom", deltaChromaLog2WeightDenom);
  j.set("derived_num_weights_l0", numL0Weights);
  j.set("derived_num_weights_l1", numL1Weights);
  auto listJson = [](const std::vector<Entry>& l) {
    Json a = Json::array();
    for (const auto& e : l) {
      Json x = Json::object();
      x.set("luma_weight_flag", e.lumaWeightFlag);
      if (e.lumaWeightFlag) {
        x.set("delta_luma_weight", e.deltaLumaWeight);
        x.set("luma_offset", e.lumaOffset);
      }
      x.set("chroma_weight_flag", e.chromaWeightFlag);
      if (e.chromaWeightFlag) {
        x.set("delta_chroma_weight", Json::array({e.deltaChromaWeight[0], e.deltaChromaWeight[1]}));
        x.set("delta_chroma_offset", Json::array({e.deltaChromaOffset[0], e.deltaChromaOffset[1]}));
      }
      a.push_back(x);
    }
    return a;
  };
  j.set("l0", listJson(l0));
  j.set("l1", listJson(l1));
  return j;
}

Json VvcPictureHeader::toJson() const {
  Json j = Json::object();
  j.set("ph_gdr_or_irap_pic_flag", gdrOrIrapPic);
  j.set("ph_non_ref_pic_flag", nonRefPic);
  if (gdrOrIrapPic) j.set("ph_gdr_pic_flag", gdrPic);
  j.set("ph_inter_slice_allowed_flag", interSliceAllowed);
  j.set("ph_intra_slice_allowed_flag", intraSliceAllowed);
  j.set("ph_pic_parameter_set_id", ppsId);
  j.set("ph_pic_order_cnt_lsb", picOrderCntLsb);
  if (gdrPic) j.set("ph_recovery_poc_cnt", recoveryPocCnt);
  if (!extraBits.empty()) j.set("ph_extra_bit", boolArray(extraBits));
  if (pocMsbCyclePresent) j.set("ph_poc_msb_cycle_val", pocMsbCycleVal);
  j.set("ph_alf_enabled_flag", alfEnabled);
  if (alfEnabled) {
    j.set("ph_num_alf_aps_ids_luma", numAlfApsIdsLuma);
    j.set("ph_alf_aps_id_luma", intArray(alfApsIdLuma));
    j.set("ph_alf_cb_enabled_flag", alfCbEnabled);
    j.set("ph_alf_cr_enabled_flag", alfCrEnabled);
    if (alfCbEnabled || alfCrEnabled) j.set("ph_alf_aps_id_chroma", alfApsIdChroma);
    j.set("ph_alf_cc_cb_enabled_flag", alfCcCbEnabled);
    if (alfCcCbEnabled) j.set("ph_alf_cc_cb_aps_id", alfCcCbApsId);
    j.set("ph_alf_cc_cr_enabled_flag", alfCcCrEnabled);
    if (alfCcCrEnabled) j.set("ph_alf_cc_cr_aps_id", alfCcCrApsId);
  }
  j.set("ph_lmcs_enabled_flag", lmcsEnabled);
  if (lmcsEnabled) {
    j.set("ph_lmcs_aps_id", lmcsApsId);
    j.set("ph_chroma_residual_scale_flag", chromaResidualScale);
  }
  j.set("ph_explicit_scaling_list_enabled_flag", explicitScalingListEnabled);
  if (explicitScalingListEnabled) j.set("ph_scaling_list_aps_id", scalingListApsId);
  if (virtualBoundariesPresent) {
    j.set("ph_virtual_boundary_pos_x_minus1", intArray(virtualBoundaryPosXMinus1));
    j.set("ph_virtual_boundary_pos_y_minus1", intArray(virtualBoundaryPosYMinus1));
  }
  j.set("ph_pic_output_flag", picOutputFlag);
  if (rpl.present) j.set("ref_pic_lists", rpl.toJson());
  j.set("ph_partition_constraints_override_flag", partitionConstraintsOverride);
  if (partitionConstraintsOverride) {
    j.set("ph_log2_diff_min_qt_min_cb_intra_slice_luma", log2DiffMinQtMinCbIntraSliceLuma);
    j.set("ph_max_mtt_hierarchy_depth_intra_slice_luma", maxMttHierarchyDepthIntraSliceLuma);
    j.set("ph_log2_diff_min_qt_min_cb_inter_slice", log2DiffMinQtMinCbInterSlice);
    j.set("ph_max_mtt_hierarchy_depth_inter_slice", maxMttHierarchyDepthInterSlice);
  }
  if (intraSliceAllowed) {
    j.set("ph_cu_qp_delta_subdiv_intra_slice", cuQpDeltaSubdivIntraSlice);
    j.set("ph_cu_chroma_qp_offset_subdiv_intra_slice", cuChromaQpOffsetSubdivIntraSlice);
  }
  if (interSliceAllowed) {
    j.set("ph_cu_qp_delta_subdiv_inter_slice", cuQpDeltaSubdivInterSlice);
    j.set("ph_cu_chroma_qp_offset_subdiv_inter_slice", cuChromaQpOffsetSubdivInterSlice);
    j.set("ph_temporal_mvp_enabled_flag", temporalMvpEnabled);
    if (temporalMvpEnabled) {
      j.set("ph_collocated_from_l0_flag", collocatedFromL0);
      j.set("ph_collocated_ref_idx", collocatedRefIdx);
    }
    j.set("ph_mmvd_fullpel_only_flag", mmvdFullpelOnly);
    j.set("ph_mvd_l1_zero_flag", mvdL1Zero);
    j.set("ph_bdof_disabled_flag", bdofDisabled);
    j.set("ph_dmvr_disabled_flag", dmvrDisabled);
    j.set("ph_prof_disabled_flag", profDisabled);
  }
  if (predWeightTable.present) j.set("pred_weight_table", predWeightTable.toJson());
  if (qpDeltaPresent) j.set("ph_qp_delta", qpDelta);
  j.set("ph_joint_cbcr_sign_flag", jointCbcrSign);
  j.set("ph_sao_luma_enabled_flag", saoLumaEnabled);
  j.set("ph_sao_chroma_enabled_flag", saoChromaEnabled);
  j.set("ph_deblocking_params_present_flag", deblockingParamsPresent);
  j.set("ph_deblocking_filter_disabled_flag", deblockingFilterDisabled);
  if (deblockingParamsPresent && !deblockingFilterDisabled) {
    j.set("ph_luma_beta_offset_div2", lumaBetaOffsetDiv2);
    j.set("ph_luma_tc_offset_div2", lumaTcOffsetDiv2);
    j.set("ph_cb_beta_offset_div2", cbBetaOffsetDiv2);
    j.set("ph_cb_tc_offset_div2", cbTcOffsetDiv2);
    j.set("ph_cr_beta_offset_div2", crBetaOffsetDiv2);
    j.set("ph_cr_tc_offset_div2", crTcOffsetDiv2);
  }
  if (extensionLength) j.set("ph_extension_length", extensionLength);
  j.set("derived_header_bits", Json(double(headerBits)));
  return j;
}

Json VvcSliceHeader::toJson() const {
  Json j = Json::object();
  j.set("nal_unit_type", withName(nalUnitType, nalTypeName(NalCodec::VVC, nalUnitType)));
  j.set("sh_picture_header_in_slice_header_flag", pictureHeaderInSliceHeader);
  if (pictureHeaderInSliceHeader) j.set("picture_header_structure", ph.toJson());
  j.set("derived_pps_id", ppsId);
  j.set("sh_subpic_id", subpicId);
  j.set("derived_curr_subpic_idx", subpicIdx);
  j.set("sh_slice_address", sliceAddress);
  if (sliceIdx >= 0) j.set("derived_slice_idx", sliceIdx);
  if (!extraBits.empty()) j.set("sh_extra_bit", boolArray(extraBits));
  j.set("sh_num_tiles_in_slice_minus1", numTilesInSliceMinus1);
  j.set("sh_slice_type", withName(sliceType, sliceTypeName()));
  j.set("sh_no_output_of_prior_pics_flag", noOutputOfPriorPics);
  j.set("sh_alf_enabled_flag", alfEnabled);
  if (alfEnabled) {
    j.set("sh_num_alf_aps_ids_luma", numAlfApsIdsLuma);
    j.set("sh_alf_aps_id_luma", intArray(alfApsIdLuma));
    j.set("sh_alf_cb_enabled_flag", alfCbEnabled);
    j.set("sh_alf_cr_enabled_flag", alfCrEnabled);
    if (alfCbEnabled || alfCrEnabled) j.set("sh_alf_aps_id_chroma", alfApsIdChroma);
    j.set("sh_alf_cc_cb_enabled_flag", alfCcCbEnabled);
    j.set("sh_alf_cc_cr_enabled_flag", alfCcCrEnabled);
  }
  j.set("sh_lmcs_used_flag", lmcsUsed);
  j.set("sh_explicit_scaling_list_used_flag", explicitScalingListUsed);
  if (rpl.present) j.set("ref_pic_lists", rpl.toJson());
  if (sliceType != 2) {
    j.set("sh_num_ref_idx_active_override_flag", numRefIdxActiveOverride);
    j.set("derived_num_ref_idx_active", Json::array({numRefIdxActive[0], numRefIdxActive[1]}));
    j.set("sh_cabac_init_flag", cabacInit);
    j.set("sh_collocated_from_l0_flag", collocatedFromL0);
    j.set("sh_collocated_ref_idx", collocatedRefIdx);
    if (predWeightTable.present) j.set("pred_weight_table", predWeightTable.toJson());
  }
  j.set("sh_qp_delta", qpDelta);
  j.set("derived_slice_qp_y", sliceQpY);
  j.set("sh_cb_qp_offset", cbQpOffset);
  j.set("sh_cr_qp_offset", crQpOffset);
  j.set("sh_joint_cbcr_qp_offset", jointCbcrQpOffset);
  j.set("sh_cu_chroma_qp_offset_enabled_flag", cuChromaQpOffsetEnabled);
  j.set("sh_sao_luma_used_flag", saoLumaUsed);
  j.set("sh_sao_chroma_used_flag", saoChromaUsed);
  j.set("sh_deblocking_params_present_flag", deblockingParamsPresent);
  j.set("sh_deblocking_filter_disabled_flag", deblockingFilterDisabled);
  if (!deblockingFilterDisabled) {
    j.set("sh_luma_beta_offset_div2", lumaBetaOffsetDiv2);
    j.set("sh_luma_tc_offset_div2", lumaTcOffsetDiv2);
    j.set("sh_cb_beta_offset_div2", cbBetaOffsetDiv2);
    j.set("sh_cb_tc_offset_div2", cbTcOffsetDiv2);
    j.set("sh_cr_beta_offset_div2", crBetaOffsetDiv2);
    j.set("sh_cr_tc_offset_div2", crTcOffsetDiv2);
  }
  j.set("sh_dep_quant_used_flag", depQuantUsed);
  j.set("sh_sign_data_hiding_used_flag", signDataHidingUsed);
  j.set("sh_ts_residual_coding_disabled_flag", tsResidualCodingDisabled);
  if (tsResidualCodingRiceIdxMinus1) j.set("sh_ts_residual_coding_rice_idx_minus1", tsResidualCodingRiceIdxMinus1);
  if (reverseLastSigCoeff) j.set("sh_reverse_last_sig_coeff_flag", true);
  if (sliceHeaderExtensionLength) j.set("sh_slice_header_extension_length", sliceHeaderExtensionLength);
  if (numCtusInSlice > 0) j.set("derived_num_ctus_in_slice", numCtusInSlice);
  j.set("derived_num_entry_points", numEntryPoints);
  if (!entryPointsKnown) j.set("entry_points", "unknown (slice geometry not derivable)");
  if (numEntryPoints > 0) {
    j.set("sh_entry_offset_len_minus1", entryOffsetLenMinus1);
    Json a = Json::array();
    for (uint32_t v : entryPointOffsetMinus1) a.push_back(Json(double(v)));
    j.set("sh_entry_point_offset_minus1", a);
  }
  j.set("derived_header_bits", Json(double(headerBits)));
  return j;
}

Json VvcFrameFieldInfo::toJson() const {
  Json j = Json::object();
  j.set("ffi_field_pic_flag", fieldPic);
  if (fieldPic) {
    j.set("ffi_bottom_field_flag", bottomField);
    j.set("ffi_pairing_indicated_flag", pairingIndicated);
    if (pairingIndicated) j.set("ffi_paired_with_next_field_flag", pairedWithNextField);
  } else {
    j.set("ffi_display_fields_from_frame_flag", displayFieldsFromFrame);
    if (displayFieldsFromFrame) j.set("ffi_top_field_first_flag", topFieldFirst);
    j.set("ffi_display_elemental_periods_minus1", displayElementalPeriodsMinus1);
  }
  static const char* kScan[] = {"interlaced", "progressive", "unknown", "reserved"};
  j.set("ffi_source_scan_type", withName(sourceScanType, kScan[sourceScanType & 3]));
  j.set("ffi_duplicate_flag", duplicate);
  return j;
}

const char* VvcDecodedPictureHash::hashTypeName() const {
  switch (hashType) {
    case 0: return "MD5";
    case 1: return "CRC";
    case 2: return "checksum";
    default: return "reserved";
  }
}

Json VvcDecodedPictureHash::toJson() const {
  Json j = Json::object();
  j.set("dph_sei_hash_type", withName(hashType, hashTypeName()));
  j.set("dph_sei_single_component_flag", singleComponent);
  Json a = Json::array();
  for (const auto& v : values) a.push_back(v);
  j.set("values", a);
  return j;
}

Json VvcBufferingPeriod::toJson() const {
  Json j = Json::object();
  j.set("bp_nal_hrd_params_present_flag", nalHrdParamsPresent);
  j.set("bp_vcl_hrd_params_present_flag", vclHrdParamsPresent);
  j.set("bp_cpb_initial_removal_delay_length_minus1", cpbInitialRemovalDelayLengthMinus1);
  j.set("bp_cpb_removal_delay_length_minus1", cpbRemovalDelayLengthMinus1);
  j.set("bp_dpb_output_delay_length_minus1", dpbOutputDelayLengthMinus1);
  j.set("bp_du_hrd_params_present_flag", duHrdParamsPresent);
  if (duHrdParamsPresent) {
    j.set("bp_du_cpb_removal_delay_increment_length_minus1", duCpbRemovalDelayIncrementLengthMinus1);
    j.set("bp_dpb_output_delay_du_length_minus1", dpbOutputDelayDuLengthMinus1);
    j.set("bp_du_cpb_params_in_pic_timing_sei_flag", duCpbParamsInPicTimingSei);
    j.set("bp_du_dpb_params_in_pic_timing_sei_flag", duDpbParamsInPicTimingSei);
  }
  j.set("bp_concatenation_flag", concatenation);
  j.set("bp_additional_concatenation_info_present_flag", additionalConcatenationInfoPresent);
  if (additionalConcatenationInfoPresent)
    j.set("bp_max_initial_removal_delay_for_concatenation", Json(double(maxInitialRemovalDelayForConcatenation)));
  j.set("bp_cpb_removal_delay_delta_minus1", Json(double(cpbRemovalDelayDeltaMinus1)));
  j.set("bp_max_sublayers_minus1", maxSublayersMinus1);
  j.set("bp_cpb_removal_delay_deltas_present_flag", cpbRemovalDelayDeltasPresent);
  if (cpbRemovalDelayDeltasPresent) {
    Json a = Json::array();
    for (uint32_t v : cpbRemovalDelayDeltaVal) a.push_back(Json(double(v)));
    j.set("bp_cpb_removal_delay_delta_val", a);
  }
  j.set("bp_cpb_cnt_minus1", cpbCntMinus1);
  j.set("bp_sublayer_initial_cpb_removal_delay_present_flag", sublayerInitialCpbRemovalDelayPresent);
  auto arr = [](const std::vector<uint32_t>& v) {
    Json a = Json::array();
    for (uint32_t x : v) a.push_back(Json(double(x)));
    return a;
  };
  if (nalHrdParamsPresent) {
    j.set("bp_nal_initial_cpb_removal_delay", arr(nalInitialCpbRemovalDelay));
    j.set("bp_nal_initial_cpb_removal_offset", arr(nalInitialCpbRemovalOffset));
  }
  if (vclHrdParamsPresent) {
    j.set("bp_vcl_initial_cpb_removal_delay", arr(vclInitialCpbRemovalDelay));
    j.set("bp_vcl_initial_cpb_removal_offset", arr(vclInitialCpbRemovalOffset));
  }
  j.set("bp_sublayer_dpb_output_offsets_present_flag", sublayerDpbOutputOffsetsPresent);
  j.set("bp_alt_cpb_params_present_flag", altCpbParamsPresent);
  if (altCpbParamsPresent) j.set("bp_use_alt_cpb_params_flag", useAltCpbParams);
  if (!complete) j.set("truncated", true);
  return j;
}

Json VvcPicTiming::toJson() const {
  Json j = Json::object();
  if (!parsed) {
    j.set("note", "not interpreted: no preceding buffering period SEI");
    return j;
  }
  j.set("pt_cpb_removal_delay_minus1", Json(double(cpbRemovalDelayMinus1)));
  j.set("pt_dpb_output_delay", Json(double(dpbOutputDelay)));
  j.set("note", "fields after pt_dpb_output_delay not parsed");
  return j;
}

bool VvcSei::hasCcData() const {
  for (const auto& t : t35)
    if (t.hasCcData) return true;
  return false;
}
int VvcSei::ccPairCount() const {
  int n = 0;
  for (const auto& t : t35) n += t.ccCount;
  return n;
}
bool VvcSei::hasHdrMetadata() const {
  if (mdcv.present || cll.present) return true;
  for (const auto& t : t35)
    if (t.hdr10Plus || t.dolbyVisionRpu) return true;
  return false;
}

void VvcSei::merge(const VvcSei& o) {
  for (const auto& m : o.messages) messages.push_back(m);
  if (o.bufferingPeriod) {
    bufferingPeriod = true;
    bp = o.bp;
  }
  if (o.picTiming) {
    picTiming = true;
    pt = o.pt;
  }
  decodingUnitInfo |= o.decodingUnitInfo;
  if (o.frameFieldInfo.present) frameFieldInfo = o.frameFieldInfo;
  if (o.decodedPictureHash.present) decodedPictureHash = o.decodedPictureHash;
  if (o.userDataUnregistered) {
    userDataUnregistered = true;
    userDataUnregisteredUuid = o.userDataUnregisteredUuid;
    userDataUnregisteredText = o.userDataUnregisteredText;
  }
  if (o.encoder.present) encoder = o.encoder;
  for (const auto& t : o.t35) t35.push_back(t);
  if (o.mdcv.present) mdcv = o.mdcv;
  if (o.cll.present) cll = o.cll;
  if (o.alternativeTransferCharacteristicsPresent) {
    alternativeTransferCharacteristicsPresent = true;
    preferredTransferCharacteristics = o.preferredTransferCharacteristics;
  }
  if (o.recoveryPoint) {
    recoveryPoint = true;
    recoveryPocCnt = o.recoveryPocCnt;
    exactMatch = o.exactMatch;
    brokenLink = o.brokenLink;
  }
  dependentRapIndication |= o.dependentRapIndication;
  scalableNesting |= o.scalableNesting;
  filmGrain |= o.filmGrain;
  subpictureLevelInfo |= o.subpictureLevelInfo;
}

Json VvcSei::toJson() const {
  Json j = Json::object();
  Json a = Json::array();
  for (const auto& m : messages) {
    Json x = Json::object();
    x.set("payload_type", m.payloadType);
    x.set("name", m.name);
    x.set("payload_size", Json(double(m.payloadSize)));
    x.set("prefix", m.prefix);
    if (!m.fields.empty()) x.set("fields", m.fields);
    a.push_back(x);
  }
  j.set("messages", a);
  if (mdcv.present) j.set("mastering_display_colour_volume", mdcv.toJson());
  if (cll.present) j.set("content_light_level_info", cll.toJson());
  if (decodedPictureHash.present) j.set("decoded_picture_hash", decodedPictureHash.toJson());
  if (encoder.present) j.set("encoder", encoder.toJson());
  return j;
}

Json VvcVps::toJson() const {
  Json j = Json::object();
  j.set("vps_video_parameter_set_id", vpsId);
  j.set("vps_max_layers_minus1", maxLayersMinus1);
  j.set("vps_max_sublayers_minus1", maxSublayersMinus1);
  j.set("vps_default_ptl_dpb_hrd_max_tid_flag", defaultPtlDpbHrdMaxTid);
  j.set("vps_all_independent_layers_flag", allIndependentLayers);
  j.set("vps_layer_id", intArray(layerId));
  j.set("vps_independent_layer_flag", boolArray(independentLayer));
  j.set("vps_each_layer_is_an_ols_flag", eachLayerIsAnOls);
  j.set("vps_ols_mode_idc", olsModeIdc);
  if (olsModeIdc == 2 && !eachLayerIsAnOls) j.set("vps_num_output_layer_sets_minus2", numOutputLayerSetsMinus2);
  j.set("vps_num_ptls_minus1", numPtlsMinus1);
  Json p = Json::array();
  for (size_t i = 0; i < ptl.size(); ++i) {
    Json e = ptl[i].toJson();
    if (i < ptlMaxTid.size()) e.set("vps_ptl_max_tid", ptlMaxTid[i]);
    p.push_back(e);
  }
  j.set("profile_tier_level", p);
  j.set("derived_total_num_olss", totalNumOlss);
  j.set("derived_num_multi_layer_olss", numMultiLayerOlss);
  if (!olsPtlIdx.empty()) j.set("vps_ols_ptl_idx", intArray(olsPtlIdx));
  if (!eachLayerIsAnOls) {
    j.set("vps_num_dpb_params_minus1", numDpbParamsMinus1);
    j.set("vps_sublayer_dpb_params_present_flag", sublayerDpbParamsPresent);
    Json d = Json::array();
    for (const auto& x : dpb) d.push_back(x.toJson());
    j.set("dpb_parameters", d);
  }
  j.set("vps_timing_hrd_params_present_flag", timingHrdParamsPresent);
  if (timingHrdParamsPresent) {
    j.set("vps_sublayer_cpb_params_present_flag", sublayerCpbParamsPresent);
    j.set("vps_num_ols_timing_hrd_params_minus1", numOlsTimingHrdParamsMinus1);
    j.set("timing_hrd_parameters", timingHrd.toJson());
  }
  j.set("vps_extension_flag", extensionFlag);
  if (partial) j.set("partial", "parsing stopped early; later fields unreliable");
  return j;
}

Json VvcDci::toJson() const {
  Json j = Json::object();
  j.set("dci_num_ptls_minus1", numPtlsMinus1);
  Json a = Json::array();
  for (const auto& p : ptl) a.push_back(p.toJson());
  j.set("profile_tier_level", a);
  j.set("dci_extension_flag", extensionFlag);
  return j;
}

Json VvcOpi::toJson() const {
  Json j = Json::object();
  j.set("opi_ols_info_present_flag", olsInfoPresent);
  j.set("opi_htid_info_present_flag", htidInfoPresent);
  if (olsInfoPresent) j.set("opi_ols_idx", olsIdx);
  if (htidInfoPresent) j.set("opi_htid_plus1", htidPlus1);
  return j;
}

Json VvcAps::toJson() const {
  Json j = Json::object();
  j.set("nal_unit_type", prefix ? "PREFIX_APS_NUT" : "SUFFIX_APS_NUT");
  j.set("aps_params_type", withName(apsParamsType, vvcApsTypeName(apsParamsType)));
  j.set("aps_adaptation_parameter_set_id", apsId);
  j.set("aps_chroma_present_flag", chromaPresent);
  j.set("payload_bits", Json(double(payloadBits)));
  j.set("payload_bytes", Json(double(payloadBytes)));
  if (apsParamsType == 0) {
    j.set("alf_luma_filter_signal_flag", alfLumaFilterSignal);
    j.set("alf_chroma_filter_signal_flag", alfChromaFilterSignal);
    j.set("alf_cc_cb_filter_signal_flag", alfCcCbFilterSignal);
    j.set("alf_cc_cr_filter_signal_flag", alfCcCrFilterSignal);
    j.set("note", "ALF filter coefficients not parsed");
  } else if (apsParamsType == 1) {
    j.set("lmcs_min_bin_idx", lmcsMinBinIdx);
    j.set("lmcs_delta_max_bin_idx", lmcsDeltaMaxBinIdx);
    j.set("lmcs_delta_cw_prec_minus1", lmcsDeltaCwPrecMinus1);
    j.set("derived_lmcs_delta_cw", intArray(lmcsDeltaCw));
    if (chromaPresent) j.set("derived_lmcs_delta_crs", lmcsDeltaCrs);
  } else if (apsParamsType == 2) {
    j.set("note", "scaling_list_data() not parsed");
  }
  return j;
}

Json VvcAud::toJson() const {
  Json j = Json::object();
  j.set("aud_irap_or_gdr_flag", irapOrGdr);
  j.set("aud_pic_type", withName(picType, vvcAudPicTypeName(picType)));
  return j;
}

Json VvcPicture::toJson() const {
  Json j = info.toJson();
  j.set("layer_id", layerId);
  j.set("poc", poc);
  j.set("pic_order_cnt_msb", picOrderCntMsb);
  j.set("sps_id", spsId);
  j.set("pps_id", ppsId);
  j.set("first_vcl_nal_type", nalTypeName(NalCodec::VVC, firstVclNalType));
  j.set("clvs_start", clvsStart);
  j.set("no_output_before_recovery", noOutputBeforeRecovery);
  j.set("mixed_nal_types", mixedNalTypes);
  j.set("has_ph_nal", hasPhNal);
  j.set("has_aud", hasAud);
  j.set("has_eos", hasEos);
  if (otherLayerNalCount) j.set("other_layer_nal_count", otherLayerNalCount);
  Json t = Json::array();
  for (int x : nalTypes) t.push_back(nalTypeName(NalCodec::VVC, x));
  j.set("nal_types", t);
  j.set("picture_header", ph.toJson());
  Json s = Json::array();
  for (const auto& x : slices) s.push_back(x.toJson());
  j.set("slices", s);
  if (!sei.messages.empty()) j.set("sei", sei.toJson());
  return j;
}

const VvcSps* VvcParameterSetMap::lookupSps(int id) const {
  auto it = sps.find(id);
  return it == sps.end() ? nullptr : &it->second;
}
const VvcPps* VvcParameterSetMap::lookupPps(int id) const {
  auto it = pps.find(id);
  return it == pps.end() ? nullptr : &it->second;
}

// ---------------------------------------------------------------- common syntax structures

namespace {

// general_constraints_info() (7.3.3.2)
void parseGci(Rd& r, VvcGeneralConstraintsInfo* g) {
  g->present = r.f();
  if (g->present) {
    g->intraOnlyConstraint = r.f();
    g->allLayersIndependentConstraint = r.f();
    g->oneAuOnlyConstraint = r.f();
    g->sixteenMinusMaxBitDepthIdc = r.ui(4);
    g->threeMinusMaxChromaFormatIdc = r.ui(2);
    g->noMixedNaluTypesInPic = r.f();
    g->noTrail = r.f();
    g->noStsa = r.f();
    g->noRasl = r.f();
    g->noRadl = r.f();
    g->noIdr = r.f();
    g->noCra = r.f();
    g->noGdr = r.f();
    g->noAps = r.f();
    g->noIdrRpl = r.f();
    g->oneTilePerPic = r.f();
    g->picHeaderInSliceHeader = r.f();
    g->oneSlicePerPic = r.f();
    g->noRectangularSlice = r.f();
    g->oneSlicePerSubpic = r.f();
    g->noSubpicInfo = r.f();
    g->threeMinusMaxLog2CtuSizeIdc = r.ui(2);
    g->noPartitionConstraintsOverride = r.f();
    g->noMtt = r.f();
    g->noQtbttDualTreeIntra = r.f();
    g->noPalette = r.f();
    g->noIbc = r.f();
    g->noIsp = r.f();
    g->noMrl = r.f();
    g->noMip = r.f();
    g->noCclm = r.f();
    g->noRefPicResampling = r.f();
    g->noResChangeInClvs = r.f();
    g->noWeightedPrediction = r.f();
    g->noRefWraparound = r.f();
    g->noTemporalMvp = r.f();
    g->noSbtmvp = r.f();
    g->noAmvr = r.f();
    g->noBdof = r.f();
    g->noSmvd = r.f();
    g->noDmvr = r.f();
    g->noMmvd = r.f();
    g->noAffineMotion = r.f();
    g->noProf = r.f();
    g->noBcw = r.f();
    g->noCiip = r.f();
    g->noGpm = r.f();
    g->noLumaTransformSize64 = r.f();
    g->noTransformSkip = r.f();
    g->noBdpcm = r.f();
    g->noMts = r.f();
    g->noLfnst = r.f();
    g->noJointCbcr = r.f();
    g->noSbt = r.f();
    g->noAct = r.f();
    g->noExplicitScalingList = r.f();
    g->noDepQuant = r.f();
    g->noSignDataHiding = r.f();
    g->noCuQpDelta = r.f();
    g->noChromaQpOffset = r.f();
    g->noSao = r.f();
    g->noAlf = r.f();
    g->noCcalf = r.f();
    g->noLmcs = r.f();
    g->noLadf = r.f();
    g->noVirtualBoundaries = r.f();
    g->numAdditionalBits = r.ui(8);
    int used = 0;
    if (g->numAdditionalBits > 5) {
      g->allRapPicturesConstraint = r.f();
      g->noExtendedPrecisionProcessing = r.f();
      g->noTsResidualCodingRice = r.f();
      g->noRrcRiceExtension = r.f();
      g->noPersistentRiceAdaptation = r.f();
      g->noReverseLastSigCoeff = r.f();
      used = 6;
    }
    r.br.skip(size_t(g->numAdditionalBits - used));
  }
  r.alignZero();
}

// profile_tier_level() (7.3.3.1)
void parsePtl(Rd& r, bool profileTierPresent, int maxNumSubLayersMinus1, VvcProfileTierLevel* p) {
  p->profileTierPresent = profileTierPresent;
  if (profileTierPresent) {
    p->generalProfileIdc = r.ui(7);
    p->generalTierFlag = r.f();
  }
  p->generalLevelIdc = r.ui(8);
  p->frameOnlyConstraint = r.f();
  p->multilayerEnabled = r.f();
  if (profileTierPresent) parseGci(r, &p->gci);
  int n = std::max(0, std::min(maxNumSubLayersMinus1, kMaxSubLayers - 1));
  p->sublayerLevelPresent.assign(size_t(n), false);
  p->sublayerLevelIdc.assign(size_t(n), -1);
  for (int i = n - 1; i >= 0; --i) p->sublayerLevelPresent[size_t(i)] = r.f();
  r.alignZero();
  for (int i = n - 1; i >= 0; --i)
    if (p->sublayerLevelPresent[size_t(i)]) p->sublayerLevelIdc[size_t(i)] = r.ui(8);
  // inference (7.4.4.1): missing sublayer levels take the value of the next higher sublayer
  for (int i = n - 1; i >= 0; --i)
    if (!p->sublayerLevelPresent[size_t(i)])
      p->sublayerLevelIdc[size_t(i)] = (i == n - 1) ? p->generalLevelIdc : p->sublayerLevelIdc[size_t(i) + 1];
  p->subProfiles.clear();
  if (profileTierPresent) {
    int ns = r.ui(8);
    for (int i = 0; i < ns && !r.br.overrun(); ++i) p->subProfiles.push_back(r.u(32));
  }
}

// dpb_parameters() (7.3.4)
void parseDpb(Rd& r, int maxSubLayersMinus1, bool subLayerInfoFlag, VvcDpbParameters* d) {
  int n = std::max(0, std::min(maxSubLayersMinus1, kMaxSubLayers - 1));
  d->maxDecPicBufferingMinus1.assign(size_t(n) + 1, 0);
  d->maxNumReorderPics.assign(size_t(n) + 1, 0);
  d->maxLatencyIncreasePlus1.assign(size_t(n) + 1, 0);
  for (int i = subLayerInfoFlag ? 0 : n; i <= n; ++i) {
    d->maxDecPicBufferingMinus1[size_t(i)] = r.ue(255);
    d->maxNumReorderPics[size_t(i)] = r.ue(255);
    d->maxLatencyIncreasePlus1[size_t(i)] = toInt(r.ue32());
  }
  if (!subLayerInfoFlag) {
    for (int i = 0; i < n; ++i) {
      d->maxDecPicBufferingMinus1[size_t(i)] = d->maxDecPicBufferingMinus1[size_t(n)];
      d->maxNumReorderPics[size_t(i)] = d->maxNumReorderPics[size_t(n)];
      d->maxLatencyIncreasePlus1[size_t(i)] = d->maxLatencyIncreasePlus1[size_t(n)];
    }
  }
}

// general_timing_hrd_parameters() (7.3.5.1)
void parseGeneralTimingHrd(Rd& r, VvcTimingHrd* h) {
  h->present = true;
  h->numUnitsInTick = r.u(32);
  h->timeScale = r.u(32);
  h->nalHrdParamsPresent = r.f();
  h->vclHrdParamsPresent = r.f();
  if (h->nalHrdParamsPresent || h->vclHrdParamsPresent) {
    h->samePicTimingInAllOls = r.f();
    h->duHrdParamsPresent = r.f();
    if (h->duHrdParamsPresent) h->tickDivisorMinus2 = r.ui(8);
    h->bitRateScale = r.ui(4);
    h->cpbSizeScale = r.ui(4);
    if (h->duHrdParamsPresent) h->cpbSizeDuScale = r.ui(4);
    h->hrdCpbCntMinus1 = r.ue(31);
  }
}

// sublayer_hrd_parameters() (7.3.5.3)
void parseSublayerHrd(Rd& r, const VvcTimingHrd& g, HrdParameters* out) {
  out->present = true;
  out->cpbCnt = g.hrdCpbCntMinus1 + 1;
  out->bitRateScale = g.bitRateScale;
  out->cpbSizeScale = g.cpbSizeScale;
  out->cpbSizeDuScale = g.cpbSizeDuScale;
  out->cpb.clear();
  for (int j = 0; j <= g.hrdCpbCntMinus1 && !r.br.overrun(); ++j) {
    HrdCpb c;
    c.bitRateValueMinus1 = r.ue32();
    c.cpbSizeValueMinus1 = r.ue32();
    if (g.duHrdParamsPresent) {
      c.cpbSizeDuValueMinus1 = r.ue32();
      c.bitRateDuValueMinus1 = r.ue32();
    }
    c.cbrFlag = r.f();
    out->cpb.push_back(c);
  }
}

// ols_timing_hrd_parameters() (7.3.5.2). Keeps the HRD of the highest sublayer in nalHrd / vclHrd.
void parseOlsTimingHrd(Rd& r, int firstSubLayer, int maxSubLayersVal, VvcTimingHrd* h) {
  int n = std::max(0, std::min(maxSubLayersVal, kMaxSubLayers - 1));
  h->fixedPicRateGeneral.assign(size_t(n) + 1, false);
  h->fixedPicRateWithinCvs.assign(size_t(n) + 1, false);
  h->elementalDurationInTcMinus1.assign(size_t(n) + 1, 0);
  h->lowDelayHrd.assign(size_t(n) + 1, false);
  for (int i = std::max(0, firstSubLayer); i <= n && !r.br.overrun(); ++i) {
    size_t k = size_t(i);
    h->fixedPicRateGeneral[k] = r.f();
    h->fixedPicRateWithinCvs[k] = h->fixedPicRateGeneral[k] ? true : r.f();
    if (h->fixedPicRateWithinCvs[k])
      h->elementalDurationInTcMinus1[k] = r.ue(2047);
    else if ((h->nalHrdParamsPresent || h->vclHrdParamsPresent) && h->hrdCpbCntMinus1 == 0)
      h->lowDelayHrd[k] = r.f();
    HrdParameters nal, vcl;
    if (h->nalHrdParamsPresent) parseSublayerHrd(r, *h, &nal);
    if (h->vclHrdParamsPresent) parseSublayerHrd(r, *h, &vcl);
    if (h->nalHrdParamsPresent) h->nalHrd = nal;
    if (h->vclHrdParamsPresent) h->vclHrd = vcl;
  }
  // lower sublayers not signalled take the values of the highest one
  for (int i = 0; i < std::max(0, firstSubLayer) && i < n; ++i) {
    size_t k = size_t(i);
    h->fixedPicRateGeneral[k] = h->fixedPicRateGeneral[size_t(n)];
    h->fixedPicRateWithinCvs[k] = h->fixedPicRateWithinCvs[size_t(n)];
    h->elementalDurationInTcMinus1[k] = h->elementalDurationInTcMinus1[size_t(n)];
    h->lowDelayHrd[k] = h->lowDelayHrd[size_t(n)];
  }
}

// vui_parameters() (H.274 / H.266 D.8)
void parseVuiParameters(Rd& r, VvcVui* v) {
  v->progressiveSource = r.f();
  v->interlacedSource = r.f();
  v->nonPackedConstraint = r.f();
  v->nonProjectedConstraint = r.f();
  v->aspectRatioInfoPresent = r.f();
  if (v->aspectRatioInfoPresent) {
    v->aspectRatioConstant = r.f();
    v->aspectRatioIdc = r.ui(8);
    if (v->aspectRatioIdc == 255) {
      v->sarWidth = r.ui(16);
      v->sarHeight = r.ui(16);
    }
  }
  v->overscanInfoPresent = r.f();
  if (v->overscanInfoPresent) v->overscanAppropriate = r.f();
  v->colourDescriptionPresent = r.f();
  v->colour.present = v->colourDescriptionPresent;
  if (v->colourDescriptionPresent) {
    v->colour.primaries = r.ui(8);
    v->colour.transfer = r.ui(8);
    v->colour.matrix = r.ui(8);
    v->colour.fullRange = r.f();
    v->colour.fullRangeKnown = true;
  }
  v->chromaLocInfoPresent = r.f();
  if (v->chromaLocInfoPresent) {
    if (v->progressiveSource && !v->interlacedSource) {
      v->chromaSampleLocTypeFrame = r.ue(6);
      v->chromaSampleLocTypeTopField = v->chromaSampleLocTypeBottomField = v->chromaSampleLocTypeFrame;
    } else {
      v->chromaSampleLocTypeTopField = r.ue(6);
      v->chromaSampleLocTypeBottomField = r.ue(6);
      v->chromaSampleLocTypeFrame = v->chromaSampleLocTypeTopField;
    }
  }
}

// ref_pic_list_struct(listIdx, rplsIdx) (7.3.10). `numRplsInSps` = sps_num_ref_pic_lists[listIdx].
void parseRefPicListStruct(Rd& r, const VvcSps& sps, int rplsIdx, int numRplsInSps, VvcRefPicListStruct* s) {
  s->numRefEntries = r.ue(kMaxRefEntries);
  s->entries.clear();
  s->ltrpInHeader = false;
  if (sps.longTermRefPics && rplsIdx < numRplsInSps && s->numRefEntries > 0)
    s->ltrpInHeader = r.f();
  else if (sps.longTermRefPics && rplsIdx == numRplsInSps)
    s->ltrpInHeader = true;
  int lsbBits = sps.log2MaxPicOrderCntLsb();
  for (int i = 0; i < s->numRefEntries && !r.br.overrun(); ++i) {
    VvcRefPicListEntry e;
    if (sps.interLayerPredictionEnabled) e.interLayerRefPic = r.f();
    if (!e.interLayerRefPic) {
      e.stRefPic = sps.longTermRefPics ? r.f() : true;
      if (e.stRefPic) {
        e.absDeltaPocSt = r.ue(32767);
        int absDelta = ((sps.weightedPred || sps.weightedBipred) && i != 0) ? e.absDeltaPocSt : e.absDeltaPocSt + 1;
        if (absDelta > 0) e.strpEntrySign = r.f();
        e.deltaPocValSt = e.strpEntrySign ? -absDelta : absDelta;
      } else if (!s->ltrpInHeader) {
        e.rplsPocLsbLt = r.ui(lsbBits);
      }
    } else {
      e.stRefPic = false;
      e.ilrpIdx = r.ue(kMaxLayers);
    }
    s->entries.push_back(e);
  }
}

}  // namespace

// ---------------------------------------------------------------- OPI / DCI / VPS

bool parseVvcOpi(const uint8_t* rbsp, size_t size, VvcOpi* out) {
  if (!rbsp || !out) return false;
  *out = VvcOpi();
  Rd r(rbsp, size);
  out->olsInfoPresent = r.f();
  out->htidInfoPresent = r.f();
  if (out->olsInfoPresent) out->olsIdx = r.ue(256);
  if (out->htidInfoPresent) out->htidPlus1 = r.ui(3);
  r.f();  // opi_extension_flag
  out->valid = r.ok();
  return out->valid;
}

bool parseVvcDci(const uint8_t* rbsp, size_t size, VvcDci* out) {
  if (!rbsp || !out) return false;
  *out = VvcDci();
  Rd r(rbsp, size);
  r.u(4);  // dci_reserved_zero_4bits
  out->numPtlsMinus1 = r.ui(4);
  for (int i = 0; i <= out->numPtlsMinus1 && !r.br.overrun(); ++i) {
    VvcProfileTierLevel p;
    parsePtl(r, true, 0, &p);
    out->ptl.push_back(p);
  }
  out->extensionFlag = r.f();
  out->valid = r.ok();
  return out->valid;
}

bool parseVvcVps(const uint8_t* rbsp, size_t size, VvcVps* out) {
  if (!rbsp || !out) return false;
  *out = VvcVps();
  VvcVps& v = *out;
  Rd r(rbsp, size);
  v.vpsId = r.ui(4);
  v.maxLayersMinus1 = r.ui(6);
  v.maxSublayersMinus1 = r.ui(3);
  if (v.maxSublayersMinus1 > kMaxSubLayers - 1) r.fail("vps_max_sublayers_minus1 > 6");
  v.defaultPtlDpbHrdMaxTid = (v.maxLayersMinus1 > 0 && v.maxSublayersMinus1 > 0) ? r.f() : true;
  v.allIndependentLayers = v.maxLayersMinus1 > 0 ? r.f() : true;
  int nl = v.maxLayersMinus1 + 1;
  v.layerId.assign(size_t(nl), 0);
  v.independentLayer.assign(size_t(nl), true);
  v.directRefLayer.assign(size_t(nl), std::vector<bool>(size_t(nl), false));
  for (int i = 0; i < nl && !r.br.overrun(); ++i) {
    v.layerId[size_t(i)] = r.ui(6);
    if (i > 0 && !v.allIndependentLayers) {
      v.independentLayer[size_t(i)] = r.f();
      if (!v.independentLayer[size_t(i)]) {
        bool maxTidRefPresent = r.f();
        for (int j = 0; j < i; ++j) {
          bool direct = r.f();
          v.directRefLayer[size_t(i)][size_t(j)] = direct;
          if (maxTidRefPresent && direct) r.u(3);  // vps_max_tid_il_ref_pics_plus1
        }
      }
    }
  }
  std::vector<std::vector<bool>> outputLayer;  // vps_ols_output_layer_flag[i][j]
  if (v.maxLayersMinus1 > 0) {
    v.eachLayerIsAnOls = v.allIndependentLayers ? r.f() : false;
    if (!v.eachLayerIsAnOls) {
      v.olsModeIdc = !v.allIndependentLayers ? r.ui(2) : 2;
      if (v.olsModeIdc == 2) {
        v.numOutputLayerSetsMinus2 = r.ui(8);
        outputLayer.assign(size_t(v.numOutputLayerSetsMinus2) + 2, std::vector<bool>(size_t(nl), false));
        for (int i = 1; i <= v.numOutputLayerSetsMinus2 + 1; ++i)
          for (int j = 0; j < nl; ++j) outputLayer[size_t(i)][size_t(j)] = r.f();
      }
    }
    v.numPtlsMinus1 = r.ui(8);
  } else {
    v.eachLayerIsAnOls = true;
  }
  // TotalNumOlss / NumLayersInOls / NumMultiLayerOlss (7.4.3.3)
  if (v.maxLayersMinus1 == 0) v.totalNumOlss = 1;
  else if (v.eachLayerIsAnOls || v.olsModeIdc == 0 || v.olsModeIdc == 1) v.totalNumOlss = nl;
  else if (v.olsModeIdc == 2) v.totalNumOlss = v.numOutputLayerSetsMinus2 + 2;
  else v.totalNumOlss = nl;  // reserved mode 3
  {
    // dependency closure (Warshall): dep[i][j] = layer j is a direct or indirect reference of layer i
    std::vector<std::vector<bool>> dep = v.directRefLayer;
    for (int k = 0; k < nl; ++k)
      for (int i = 0; i < nl; ++i)
        if (dep[size_t(i)][size_t(k)])
          for (int j = 0; j < nl; ++j)
            if (dep[size_t(k)][size_t(j)]) dep[size_t(i)][size_t(j)] = true;
    v.numMultiLayerOlss = 0;
    for (int i = 1; i < v.totalNumOlss; ++i) {
      int numLayers = 1;
      if (v.eachLayerIsAnOls) {
        numLayers = 1;
      } else if (v.olsModeIdc == 0 || v.olsModeIdc == 1) {
        numLayers = i + 1;
      } else if (v.olsModeIdc == 2 && size_t(i) < outputLayer.size()) {
        std::vector<bool> inc(size_t(nl), false);
        for (int k = 0; k < nl; ++k)
          if (outputLayer[size_t(i)][size_t(k)]) {
            inc[size_t(k)] = true;
            for (int m = 0; m < nl; ++m)
              if (dep[size_t(k)][size_t(m)]) inc[size_t(m)] = true;
          }
        numLayers = int(std::count(inc.begin(), inc.end(), true));
      }
      if (numLayers > 1) ++v.numMultiLayerOlss;
    }
  }
  v.ptPresent.assign(size_t(v.numPtlsMinus1) + 1, true);
  v.ptlMaxTid.assign(size_t(v.numPtlsMinus1) + 1, v.maxSublayersMinus1);
  for (int i = 0; i <= v.numPtlsMinus1 && !r.br.overrun(); ++i) {
    if (i > 0) v.ptPresent[size_t(i)] = r.f();
    if (!v.defaultPtlDpbHrdMaxTid) v.ptlMaxTid[size_t(i)] = r.ui(3);
  }
  r.alignZero();
  for (int i = 0; i <= v.numPtlsMinus1 && !r.br.overrun(); ++i) {
    VvcProfileTierLevel p;
    parsePtl(r, v.ptPresent[size_t(i)], v.ptlMaxTid[size_t(i)], &p);
    if (!v.ptPresent[size_t(i)] && i > 0) {
      // profile/tier inferred from the previous PTL
      p.generalProfileIdc = v.ptl.back().generalProfileIdc;
      p.generalTierFlag = v.ptl.back().generalTierFlag;
      p.gci = v.ptl.back().gci;
    }
    v.ptl.push_back(p);
  }
  for (int i = 0; i < v.totalNumOlss && !r.br.overrun(); ++i) {
    if (v.numPtlsMinus1 > 0 && v.numPtlsMinus1 + 1 != v.totalNumOlss) v.olsPtlIdx.push_back(r.ui(8));
    else v.olsPtlIdx.push_back(v.numPtlsMinus1 == 0 ? 0 : i);
  }
  if (!v.eachLayerIsAnOls) {
    v.numDpbParamsMinus1 = r.ue(uint32_t(std::max(v.numMultiLayerOlss, 1)) + 64);
    v.sublayerDpbParamsPresent = v.maxSublayersMinus1 > 0 ? r.f() : false;
    for (int i = 0; i <= v.numDpbParamsMinus1 && !r.br.overrun(); ++i) {
      int maxTid = v.defaultPtlDpbHrdMaxTid ? v.maxSublayersMinus1 : r.ui(3);
      VvcDpbParameters d;
      parseDpb(r, maxTid, v.sublayerDpbParamsPresent, &d);
      v.dpb.push_back(d);
    }
    int numDpb = v.numDpbParamsMinus1 + 1;
    for (int i = 0; i < v.numMultiLayerOlss && !r.br.overrun(); ++i) {
      r.ue32();  // vps_ols_dpb_pic_width
      r.ue32();  // vps_ols_dpb_pic_height
      r.u(2);    // vps_ols_dpb_chroma_format
      r.ue(8);   // vps_ols_dpb_bitdepth_minus8
      if (numDpb > 1 && numDpb != v.numMultiLayerOlss) r.ue(uint32_t(numDpb));  // vps_ols_dpb_params_idx
    }
  }
  v.timingHrdParamsPresent = r.f();
  if (v.timingHrdParamsPresent) {
    parseGeneralTimingHrd(r, &v.timingHrd);
    v.sublayerCpbParamsPresent = v.maxSublayersMinus1 > 0 ? r.f() : false;
    v.numOlsTimingHrdParamsMinus1 = r.ue(uint32_t(std::max(v.numMultiLayerOlss, 1)) + 64);
    for (int i = 0; i <= v.numOlsTimingHrdParamsMinus1 && !r.br.overrun(); ++i) {
      int maxTid = v.defaultPtlDpbHrdMaxTid ? v.maxSublayersMinus1 : r.ui(3);
      int first = v.sublayerCpbParamsPresent ? 0 : maxTid;
      if (i == 0) {
        parseOlsTimingHrd(r, first, maxTid, &v.timingHrd);
      } else {
        VvcTimingHrd tmp = v.timingHrd;
        parseOlsTimingHrd(r, first, maxTid, &tmp);
      }
    }
    if (v.numOlsTimingHrdParamsMinus1 > 0 && v.numOlsTimingHrdParamsMinus1 + 1 != v.numMultiLayerOlss)
      for (int i = 0; i < v.numMultiLayerOlss && !r.br.overrun(); ++i) r.ue32();  // vps_ols_timing_hrd_idx
  }
  v.extensionFlag = r.f();
  v.valid = !v.ptl.empty();
  v.partial = !r.ok();
  return r.ok();
}

// ---------------------------------------------------------------- SPS (7.3.2.4)

bool parseVvcSps(const uint8_t* rbsp, size_t size, VvcSps* out) {
  if (!rbsp || !out) return false;
  *out = VvcSps();
  VvcSps& s = *out;
  Rd r(rbsp, size);
  s.spsId = r.ui(4);
  s.vpsId = r.ui(4);
  s.maxSublayersMinus1 = r.ui(3);
  if (s.maxSublayersMinus1 > kMaxSubLayers - 1) r.fail("sps_max_sublayers_minus1 > 6");
  s.chromaFormatIdc = r.ui(2);
  s.log2CtuSizeMinus5 = r.ui(2);
  if (s.log2CtuSizeMinus5 > 2) r.fail("sps_log2_ctu_size_minus5 > 2");
  s.ptlDpbHrdParamsPresent = r.f();
  if (s.ptlDpbHrdParamsPresent) parsePtl(r, true, s.maxSublayersMinus1, &s.ptl);
  s.gdrEnabled = r.f();
  s.refPicResamplingEnabled = r.f();
  if (s.refPicResamplingEnabled) s.resChangeInClvsAllowed = r.f();
  s.picWidthMaxInLumaSamples = r.ue32();
  s.picHeightMaxInLumaSamples = r.ue32();
  if (s.picWidthMaxInLumaSamples == 0 || s.picHeightMaxInLumaSamples == 0 || s.picWidthMaxInLumaSamples > 65536 ||
      s.picHeightMaxInLumaSamples > 65536)
    r.fail("invalid sps_pic_width/height_max_in_luma_samples");
  s.conformanceWindow = r.f();
  if (s.conformanceWindow) {
    s.confWinLeftOffset = r.ue32();
    s.confWinRightOffset = r.ue32();
    s.confWinTopOffset = r.ue32();
    s.confWinBottomOffset = r.ue32();
  }
  if (!r.ok()) return false;
  const int ctbLog2 = s.ctbLog2SizeY();
  const int ctb = s.ctbSizeY();
  const int tmpWidthVal = int((s.picWidthMaxInLumaSamples + uint32_t(ctb) - 1) >> ctbLog2);
  const int tmpHeightVal = int((s.picHeightMaxInLumaSamples + uint32_t(ctb) - 1) >> ctbLog2);
  s.subpicInfoPresent = r.f();
  if (s.subpicInfoPresent) {
    s.numSubpicsMinus1 = r.ue(kMaxSubpics - 1);
    int ns = s.numSubpicsMinus1 + 1;
    s.subpics.assign(size_t(ns), VvcSubpic());
    if (s.numSubpicsMinus1 > 0) {
      s.independentSubpics = r.f();
      s.subpicSameSize = r.f();
    }
    const int wlen = vvcCeilLog2(uint32_t(tmpWidthVal));
    const int hlen = vvcCeilLog2(uint32_t(tmpHeightVal));
    for (int i = 0; s.numSubpicsMinus1 > 0 && i < ns && !r.br.overrun(); ++i) {
      VvcSubpic& sp = s.subpics[size_t(i)];
      if (!s.subpicSameSize || i == 0) {
        sp.ctuTopLeftX = (i > 0 && int(s.picWidthMaxInLumaSamples) > ctb) ? r.ui(wlen) : 0;
        sp.ctuTopLeftY = (i > 0 && int(s.picHeightMaxInLumaSamples) > ctb) ? r.ui(hlen) : 0;
        if (i < s.numSubpicsMinus1 && int(s.picWidthMaxInLumaSamples) > ctb) sp.widthInCtus = r.ui(wlen) + 1;
        else sp.widthInCtus = tmpWidthVal - sp.ctuTopLeftX;
        if (i < s.numSubpicsMinus1 && int(s.picHeightMaxInLumaSamples) > ctb) sp.heightInCtus = r.ui(hlen) + 1;
        else sp.heightInCtus = tmpHeightVal - sp.ctuTopLeftY;
      } else {
        const VvcSubpic& s0 = s.subpics[0];
        int numSubpicCols = s0.widthInCtus > 0 ? tmpWidthVal / s0.widthInCtus : 1;
        if (numSubpicCols <= 0) numSubpicCols = 1;
        sp.ctuTopLeftX = (i % numSubpicCols) * s0.widthInCtus;
        sp.ctuTopLeftY = (i / numSubpicCols) * s0.heightInCtus;
        sp.widthInCtus = s0.widthInCtus;
        sp.heightInCtus = s0.heightInCtus;
      }
      if (!s.independentSubpics) {
        sp.treatedAsPic = r.f();
        sp.loopFilterAcrossEnabled = r.f();
      } else {
        sp.treatedAsPic = true;
        sp.loopFilterAcrossEnabled = false;
      }
    }
    if (s.numSubpicsMinus1 == 0) {
      s.subpics[0].widthInCtus = tmpWidthVal;
      s.subpics[0].heightInCtus = tmpHeightVal;
    }
    s.subpicIdLenMinus1 = r.ue(15);
    s.subpicIdMappingExplicitlySignalled = r.f();
    if (s.subpicIdMappingExplicitlySignalled) {
      s.subpicIdMappingPresent = r.f();
      if (s.subpicIdMappingPresent)
        for (int i = 0; i < ns && !r.br.overrun(); ++i) s.subpics[size_t(i)].subpicId = r.ui(s.subpicIdLenMinus1 + 1);
    }
    if (!s.subpicIdMappingPresent)
      for (int i = 0; i < ns; ++i) s.subpics[size_t(i)].subpicId = i;
  } else {
    s.subpics.assign(1, VvcSubpic());
    s.subpics[0].widthInCtus = tmpWidthVal;
    s.subpics[0].heightInCtus = tmpHeightVal;
  }
  s.bitDepthMinus8 = r.ue(8);
  s.entropyCodingSyncEnabled = r.f();
  s.entryPointOffsetsPresent = r.f();
  s.log2MaxPicOrderCntLsbMinus4 = r.ui(4);
  if (s.log2MaxPicOrderCntLsbMinus4 > 12) r.fail("sps_log2_max_pic_order_cnt_lsb_minus4 > 12");
  s.pocMsbCycleFlag = r.f();
  if (s.pocMsbCycleFlag) s.pocMsbCycleLenMinus1 = r.ue(27);
  s.numExtraPhBytes = r.ui(2);
  s.extraPhBitPresent.assign(size_t(s.numExtraPhBytes) * 8, false);
  for (size_t i = 0; i < s.extraPhBitPresent.size(); ++i) s.extraPhBitPresent[i] = r.f();
  s.numExtraShBytes = r.ui(2);
  s.extraShBitPresent.assign(size_t(s.numExtraShBytes) * 8, false);
  for (size_t i = 0; i < s.extraShBitPresent.size(); ++i) s.extraShBitPresent[i] = r.f();
  if (s.ptlDpbHrdParamsPresent) {
    s.sublayerDpbParamsFlag = s.maxSublayersMinus1 > 0 ? r.f() : false;
    parseDpb(r, s.maxSublayersMinus1, s.sublayerDpbParamsFlag, &s.dpb);
  }
  s.log2MinLumaCodingBlockSizeMinus2 = r.ue(4);
  s.partitionConstraintsOverrideEnabled = r.f();
  s.log2DiffMinQtMinCbIntraSliceLuma = r.ue(6);
  s.maxMttHierarchyDepthIntraSliceLuma = r.ue(16);
  if (s.maxMttHierarchyDepthIntraSliceLuma != 0) {
    s.log2DiffMaxBtMinQtIntraSliceLuma = r.ue(6);
    s.log2DiffMaxTtMinQtIntraSliceLuma = r.ue(6);
  }
  if (s.chromaFormatIdc != 0) s.qtbttDualTreeIntra = r.f();
  if (s.qtbttDualTreeIntra) {
    s.log2DiffMinQtMinCbIntraSliceChroma = r.ue(6);
    s.maxMttHierarchyDepthIntraSliceChroma = r.ue(16);
    if (s.maxMttHierarchyDepthIntraSliceChroma != 0) {
      s.log2DiffMaxBtMinQtIntraSliceChroma = r.ue(6);
      s.log2DiffMaxTtMinQtIntraSliceChroma = r.ue(6);
    }
  }
  s.log2DiffMinQtMinCbInterSlice = r.ue(6);
  s.maxMttHierarchyDepthInterSlice = r.ue(16);
  if (s.maxMttHierarchyDepthInterSlice != 0) {
    s.log2DiffMaxBtMinQtInterSlice = r.ue(6);
    s.log2DiffMaxTtMinQtInterSlice = r.ue(6);
  }
  if (ctb > 32) s.maxLumaTransformSize64 = r.f();
  s.transformSkipEnabled = r.f();
  if (s.transformSkipEnabled) {
    s.log2TransformSkipMaxSizeMinus2 = r.ue(3);
    s.bdpcmEnabled = r.f();
  }
  s.mtsEnabled = r.f();
  if (s.mtsEnabled) {
    s.explicitMtsIntraEnabled = r.f();
    s.explicitMtsInterEnabled = r.f();
  }
  s.lfnstEnabled = r.f();
  if (s.chromaFormatIdc != 0) {
    s.jointCbcrEnabled = r.f();
    s.sameQpTableForChroma = r.f();
    int numQpTables = s.sameQpTableForChroma ? 1 : (s.jointCbcrEnabled ? 3 : 2);
    for (int i = 0; i < numQpTables && !r.br.overrun(); ++i) {
      VvcSps::ChromaQpTable t;
      t.qpTableStartMinus26 = r.se(-26 - 6 * s.bitDepthMinus8, 36);
      t.numPointsInQpTableMinus1 = r.ue(63);
      for (int j = 0; j <= t.numPointsInQpTableMinus1 && !r.br.overrun(); ++j) {
        t.deltaQpInValMinus1.push_back(r.ue(127));
        t.deltaQpDiffVal.push_back(r.ue(127));
      }
      s.chromaQpTables.push_back(t);
    }
  }
  s.saoEnabled = r.f();
  s.alfEnabled = r.f();
  if (s.alfEnabled && s.chromaFormatIdc != 0) s.ccalfEnabled = r.f();
  s.lmcsEnabled = r.f();
  s.weightedPred = r.f();
  s.weightedBipred = r.f();
  s.longTermRefPics = r.f();
  if (s.vpsId > 0) s.interLayerPredictionEnabled = r.f();
  s.idrRplPresent = r.f();
  s.rpl1SameAsRpl0 = r.f();
  for (int i = 0; i < (s.rpl1SameAsRpl0 ? 1 : 2) && r.ok(); ++i) {
    s.numRefPicLists[i] = r.ue(kMaxRplsInSps);
    s.refPicLists[i].clear();
    for (int j = 0; j < s.numRefPicLists[i] && r.ok(); ++j) {
      VvcRefPicListStruct rps;
      parseRefPicListStruct(r, s, j, s.numRefPicLists[i], &rps);
      s.refPicLists[i].push_back(rps);
    }
  }
  if (s.rpl1SameAsRpl0) {
    s.numRefPicLists[1] = s.numRefPicLists[0];
    s.refPicLists[1] = s.refPicLists[0];
  }
  if (!r.ok()) return false;
  s.refWraparoundEnabled = r.f();
  s.temporalMvpEnabled = r.f();
  if (s.temporalMvpEnabled) s.sbtmvpEnabled = r.f();
  s.amvrEnabled = r.f();
  s.bdofEnabled = r.f();
  if (s.bdofEnabled) s.bdofControlPresentInPh = r.f();
  s.smvdEnabled = r.f();
  s.dmvrEnabled = r.f();
  if (s.dmvrEnabled) s.dmvrControlPresentInPh = r.f();
  s.mmvdEnabled = r.f();
  if (s.mmvdEnabled) s.mmvdFullpelOnlyEnabled = r.f();
  s.sixMinusMaxNumMergeCand = r.ue(5);
  s.sbtEnabled = r.f();
  s.affineEnabled = r.f();
  if (s.affineEnabled) {
    s.fiveMinusMaxNumSubblockMergeCand = r.ue(5);
    s.sixParamAffineEnabled = r.f();
    if (s.amvrEnabled) s.affineAmvrEnabled = r.f();
    s.affineProfEnabled = r.f();
    if (s.affineProfEnabled) s.profControlPresentInPh = r.f();
  }
  s.bcwEnabled = r.f();
  s.ciipEnabled = r.f();
  if (s.maxNumMergeCand() >= 2) {
    s.gpmEnabled = r.f();
    if (s.gpmEnabled && s.maxNumMergeCand() >= 3) s.maxNumMergeCandMinusMaxNumGpmCand = r.ue(4);
  }
  s.log2ParallelMergeLevelMinus2 = r.ue(6);
  s.ispEnabled = r.f();
  s.mrlEnabled = r.f();
  s.mipEnabled = r.f();
  if (s.chromaFormatIdc != 0) s.cclmEnabled = r.f();
  if (s.chromaFormatIdc == 1) {
    s.chromaHorizontalCollocated = r.f();
    s.chromaVerticalCollocated = r.f();
  }
  s.paletteEnabled = r.f();
  if (s.chromaFormatIdc == 3 && !s.maxLumaTransformSize64) s.actEnabled = r.f();
  if (s.transformSkipEnabled || s.paletteEnabled) s.minQpPrimeTs = r.ue(8);
  s.ibcEnabled = r.f();
  if (s.ibcEnabled) s.sixMinusMaxNumIbcMergeCand = r.ue(5);
  s.ladfEnabled = r.f();
  if (s.ladfEnabled) {
    s.numLadfIntervalsMinus2 = r.ui(2);
    s.ladfLowestIntervalQpOffset = r.se(-63, 63);
    for (int i = 0; i < s.numLadfIntervalsMinus2 + 1; ++i) {
      s.ladfQpOffset.push_back(r.se(-63, 63));
      s.ladfDeltaThresholdMinus1.push_back(toInt(r.ue32()));
    }
  }
  s.explicitScalingListEnabled = r.f();
  if (s.lfnstEnabled && s.explicitScalingListEnabled) s.scalingMatrixForLfnstDisabled = r.f();
  if (s.actEnabled && s.explicitScalingListEnabled) s.scalingMatrixForAlternativeColourSpaceDisabled = r.f();
  if (s.scalingMatrixForAlternativeColourSpaceDisabled) s.scalingMatrixDesignatedColourSpace = r.f();
  s.depQuantEnabled = r.f();
  s.signDataHidingEnabled = r.f();
  s.virtualBoundariesEnabled = r.f();
  if (s.virtualBoundariesEnabled) {
    s.virtualBoundariesPresent = r.f();
    if (s.virtualBoundariesPresent) {
      int nv = r.ue(3);
      for (int i = 0; i < nv; ++i) s.virtualBoundaryPosXMinus1.push_back(toInt(r.ue32()));
      int nh = r.ue(3);
      for (int i = 0; i < nh; ++i) s.virtualBoundaryPosYMinus1.push_back(toInt(r.ue32()));
    }
  }
  if (s.ptlDpbHrdParamsPresent) {
    s.timingHrdParamsPresent = r.f();
    if (s.timingHrdParamsPresent) {
      parseGeneralTimingHrd(r, &s.timingHrd);
      s.sublayerCpbParamsPresent = s.maxSublayersMinus1 > 0 ? r.f() : false;
      int first = s.sublayerCpbParamsPresent ? 0 : s.maxSublayersMinus1;
      parseOlsTimingHrd(r, first, s.maxSublayersMinus1, &s.timingHrd);
    }
  }
  s.fieldSeq = r.f();
  s.vuiParametersPresent = r.f();
  if (s.vuiParametersPresent) {
    s.vui.present = true;
    s.vui.payloadSizeMinus1 = r.ue(1023);
    r.alignZero();
    size_t vuiStart = r.br.bitPos();
    size_t vuiBits = size_t(s.vui.payloadSizeMinus1 + 1) * 8;
    if (vuiStart + vuiBits > r.br.sizeBits()) {
      r.fail("VUI payload exceeds the SPS");
    } else {
      // parse inside a bounded reader so a malformed VUI cannot desynchronise the rest of the SPS
      Rd vr(rbsp + vuiStart / 8, vuiBits / 8);
      parseVuiParameters(vr, &s.vui);
      s.vui.truncated = vr.br.overrun();
      r.br.seekBit(vuiStart + vuiBits);
    }
  }
  s.extensionPresent = r.f();
  if (s.extensionPresent) {
    s.rangeExtensionFlag = r.f();
    s.extension7bits = r.ui(7);
    if (s.rangeExtensionFlag) {
      s.extendedPrecisionProcessing = r.f();
      if (s.transformSkipEnabled) s.tsResidualCodingRicePresentInSh = r.f();
      s.rrcRiceExtension = r.f();
      s.persistentRiceAdaptation = r.f();
      s.reverseLastSigCoeff = r.f();
    }
  }
  s.trailingBitsOk = s.extension7bits != 0 ? true : atTrailingBits(r.br, rbsp, size);
  s.valid = r.ok();
  return s.valid;
}

// ---------------------------------------------------------------- PPS (7.3.2.5) + slice layout (6.5.1)

namespace {

// Fills the CTB rectangle / CTU count of a rectangular slice from the tile grid.
void finishSliceRect(const VvcPps& p, VvcSliceLayout* sl, int ctbYStart) {
  int tileX = p.numTileColumns > 0 ? sl->topLeftTileIdx % p.numTileColumns : 0;
  int tileY = p.numTileColumns > 0 ? sl->topLeftTileIdx / p.numTileColumns : 0;
  tileX = std::min(tileX, p.numTileColumns - 1);
  tileY = std::min(tileY, p.numTileRows - 1);
  int x1 = std::min(tileX + sl->widthInTiles, p.numTileColumns);
  int y1 = std::min(tileY + sl->heightInTiles, p.numTileRows);
  sl->ctbX = p.colBd[size_t(tileX)];
  sl->widthInCtbs = p.colBd[size_t(x1)] - sl->ctbX;
  if (sl->heightInCtus > 0) {
    sl->ctbY = ctbYStart;
    sl->heightInCtbs = sl->heightInCtus;
  } else {
    sl->ctbY = p.rowBd[size_t(tileY)];
    sl->heightInCtbs = p.rowBd[size_t(y1)] - sl->ctbY;
  }
  sl->numCtus = sl->widthInCtbs * sl->heightInCtbs;
}

}  // namespace

bool parseVvcPps(const uint8_t* rbsp, size_t size, VvcPps* out) {
  if (!rbsp || !out) return false;
  *out = VvcPps();
  VvcPps& p = *out;
  Rd r(rbsp, size);
  p.ppsId = r.ui(6);
  p.spsId = r.ui(4);
  p.mixedNaluTypesInPic = r.f();
  p.picWidthInLumaSamples = r.ue32();
  p.picHeightInLumaSamples = r.ue32();
  if (p.picWidthInLumaSamples == 0 || p.picHeightInLumaSamples == 0 || p.picWidthInLumaSamples > 65536 ||
      p.picHeightInLumaSamples > 65536)
    r.fail("invalid pps_pic_width/height_in_luma_samples");
  p.conformanceWindow = r.f();
  if (p.conformanceWindow) {
    p.confWinLeftOffset = r.ue32();
    p.confWinRightOffset = r.ue32();
    p.confWinTopOffset = r.ue32();
    p.confWinBottomOffset = r.ue32();
  }
  p.scalingWindowExplicitSignalling = r.f();
  if (p.scalingWindowExplicitSignalling) {
    p.scalingWinLeftOffset = r.se();
    p.scalingWinRightOffset = r.se();
    p.scalingWinTopOffset = r.se();
    p.scalingWinBottomOffset = r.se();
  }
  p.outputFlagPresent = r.f();
  p.noPicPartition = r.f();
  p.subpicIdMappingPresent = r.f();
  if (p.subpicIdMappingPresent) {
    if (!p.noPicPartition) p.numSubpicsMinus1 = r.ue(kMaxSubpics - 1);
    p.subpicIdLenMinus1 = r.ue(15);
    for (int i = 0; i <= p.numSubpicsMinus1 && !r.br.overrun(); ++i) p.subpicId.push_back(r.ui(p.subpicIdLenMinus1 + 1));
  }
  if (!r.ok()) return false;
  if (!p.noPicPartition) {
    p.log2CtuSizePresent = true;
    p.log2CtuSizeMinus5 = r.ui(2);
    if (p.log2CtuSizeMinus5 > 2) r.fail("pps_log2_ctu_size_minus5 > 2");
    p.numExpTileColumnsMinus1 = r.ue(kMaxTileCols - 1);
    p.numExpTileRowsMinus1 = r.ue(kMaxTileRows - 1);
    for (int i = 0; i <= p.numExpTileColumnsMinus1 && !r.br.overrun(); ++i) p.tileColumnWidthMinus1.push_back(r.ue(4095));
    for (int i = 0; i <= p.numExpTileRowsMinus1 && !r.br.overrun(); ++i) p.tileRowHeightMinus1.push_back(r.ue(4095));
    if (!r.ok()) return false;
    p.deriveTileGrid(p.log2CtuSizeMinus5 + 5);
    const int numTiles = p.numTilesInPic();
    if (numTiles > 1) {
      p.loopFilterAcrossTilesEnabled = r.f();
      p.rectSliceFlag = r.f();
    } else {
      p.rectSliceFlag = true;
    }
    if (p.rectSliceFlag) p.singleSlicePerSubpic = r.f();
    if (p.rectSliceFlag && !p.singleSlicePerSubpic) {
      p.numSlicesInPicMinus1 = r.ue(kMaxSlices - 1);
      if (p.numSlicesInPicMinus1 > 1) p.tileIdxDeltaPresent = r.f();
      const int ns = p.numSlicesInPicMinus1 + 1;
      p.sliceWidthInTilesMinus1.assign(size_t(ns), 0);
      p.sliceHeightInTilesMinus1.assign(size_t(ns), 0);
      p.numExpSlicesInTile.assign(size_t(ns), 0);
      p.expSliceHeightInCtusMinus1.assign(size_t(ns), std::vector<int>());
      p.tileIdxDeltaVal.assign(size_t(ns), 0);
      p.slices.assign(size_t(ns), VvcSliceLayout());
      const int cols = p.numTileColumns;
      int tileIdx = 0;
      bool layoutOk = true;
      int i = 0;
      for (; i < p.numSlicesInPicMinus1 && r.ok(); ++i) {
        if (tileIdx < 0 || tileIdx >= numTiles) {
          layoutOk = false;
          r.fail("slice top-left tile index outside the picture");
          break;
        }
        const int tileX = tileIdx % cols;
        const int tileY = tileIdx / cols;
        VvcSliceLayout& sl = p.slices[size_t(i)];
        sl.sliceIdx = i;
        sl.topLeftTileIdx = tileIdx;
        if (tileX != cols - 1) p.sliceWidthInTilesMinus1[size_t(i)] = r.ue(uint32_t(cols - 1 - tileX));
        if (tileY != p.numTileRows - 1 && (p.tileIdxDeltaPresent || tileX == 0))
          p.sliceHeightInTilesMinus1[size_t(i)] = r.ue(uint32_t(p.numTileRows - 1 - tileY));
        else
          p.sliceHeightInTilesMinus1[size_t(i)] =
              (tileY == p.numTileRows - 1 || i == 0) ? 0 : p.sliceHeightInTilesMinus1[size_t(i) - 1];
        sl.widthInTiles = p.sliceWidthInTilesMinus1[size_t(i)] + 1;
        sl.heightInTiles = p.sliceHeightInTilesMinus1[size_t(i)] + 1;
        const int rowH = p.rowHeight[size_t(tileY)];
        if (sl.widthInTiles == 1 && sl.heightInTiles == 1 && rowH > 1) {
          int numExp = r.ue(uint32_t(rowH - 1));
          p.numExpSlicesInTile[size_t(i)] = numExp;
          std::vector<int> heights;
          int remaining = rowH;
          for (int j = 0; j < numExp && r.ok(); ++j) {
            int hMinus1 = r.ue(uint32_t(rowH - 1));
            p.expSliceHeightInCtusMinus1[size_t(i)].push_back(hMinus1);
            heights.push_back(hMinus1 + 1);
            remaining -= hMinus1 + 1;
          }
          if (remaining < 0) {
            layoutOk = false;
            r.fail("explicit slice heights exceed the tile row height");
            break;
          }
          if (numExp == 0) {
            heights.push_back(rowH);
            remaining = 0;
          } else {
            int uniform = heights.back();
            while (remaining >= uniform && uniform > 0) {
              heights.push_back(uniform);
              remaining -= uniform;
            }
            if (remaining > 0) heights.push_back(remaining);
          }
          int numSlicesInTile = int(heights.size());
          if (i + numSlicesInTile > ns) {
            layoutOk = false;
            r.fail("NumSlicesInTile exceeds pps_num_slices_in_pic_minus1");
            break;
          }
          int ctbY = p.rowBd[size_t(tileY)];
          for (int j = 0; j < numSlicesInTile; ++j) {
            VvcSliceLayout& t = p.slices[size_t(i + j)];
            t.sliceIdx = i + j;
            t.topLeftTileIdx = tileIdx;
            t.widthInTiles = 1;
            t.heightInTiles = 1;
            t.heightInCtus = heights[size_t(j)];
            finishSliceRect(p, &t, ctbY);
            ctbY += heights[size_t(j)];
          }
          i += numSlicesInTile - 1;
        } else {
          finishSliceRect(p, &sl, 0);
        }
        if (p.tileIdxDeltaPresent && i < p.numSlicesInPicMinus1) {
          p.tileIdxDeltaVal[size_t(i)] = r.se(-numTiles + 1, numTiles - 1);
          tileIdx += p.tileIdxDeltaVal[size_t(i)];
        } else {
          const VvcSliceLayout& cur = p.slices[size_t(i)];
          tileIdx += cur.widthInTiles;
          if (tileIdx % cols == 0) tileIdx += (cur.heightInTiles - 1) * cols;
        }
      }
      if (layoutOk && r.ok() && i == p.numSlicesInPicMinus1) {
        // last slice: the remaining tiles
        if (tileIdx < 0 || tileIdx >= numTiles) {
          layoutOk = false;
        } else {
          VvcSliceLayout& sl = p.slices[size_t(i)];
          sl.sliceIdx = i;
          sl.topLeftTileIdx = tileIdx;
          sl.widthInTiles = cols - tileIdx % cols;
          sl.heightInTiles = p.numTileRows - tileIdx / cols;
          p.sliceWidthInTilesMinus1[size_t(i)] = sl.widthInTiles - 1;
          p.sliceHeightInTilesMinus1[size_t(i)] = sl.heightInTiles - 1;
          finishSliceRect(p, &sl, 0);
        }
      }
      p.sliceLayoutValid = layoutOk && r.ok();
      if (!p.sliceLayoutValid) p.slices.clear();
    }
    if (!p.rectSliceFlag || p.singleSlicePerSubpic || p.numSlicesInPicMinus1 > 0)
      p.loopFilterAcrossSlicesEnabled = r.f();
  } else {
    // one tile; the CTB grid is completed when the SPS is known (deriveVvcPpsWithSps)
    p.deriveTileGrid(7);
    p.rectSliceFlag = true;
  }
  if (!r.ok()) return false;
  p.cabacInitPresent = r.f();
  p.numRefIdxDefaultActiveMinus1[0] = r.ue(14);
  p.numRefIdxDefaultActiveMinus1[1] = r.ue(14);
  p.rpl1IdxPresent = r.f();
  p.weightedPred = r.f();
  p.weightedBipred = r.f();
  p.refWraparoundEnabled = r.f();
  if (p.refWraparoundEnabled) p.picWidthMinusWraparoundOffset = toInt(r.ue32());
  p.initQpMinus26 = r.se(-(26 + 48), 37);
  p.cuQpDeltaEnabled = r.f();
  p.chromaToolOffsetsPresent = r.f();
  if (p.chromaToolOffsetsPresent) {
    p.cbQpOffset = r.se(-12, 12);
    p.crQpOffset = r.se(-12, 12);
    p.jointCbcrQpOffsetPresent = r.f();
    if (p.jointCbcrQpOffsetPresent) p.jointCbcrQpOffsetValue = r.se(-12, 12);
    p.sliceChromaQpOffsetsPresent = r.f();
    p.cuChromaQpOffsetListEnabled = r.f();
    if (p.cuChromaQpOffsetListEnabled) {
      p.chromaQpOffsetListLenMinus1 = r.ue(5);
      for (int i = 0; i <= p.chromaQpOffsetListLenMinus1; ++i) {
        p.cbQpOffsetList.push_back(r.se(-12, 12));
        p.crQpOffsetList.push_back(r.se(-12, 12));
        p.jointCbcrQpOffsetList.push_back(p.jointCbcrQpOffsetPresent ? r.se(-12, 12) : 0);
      }
    }
  }
  p.deblockingFilterControlPresent = r.f();
  if (p.deblockingFilterControlPresent) {
    p.deblockingFilterOverrideEnabled = r.f();
    p.deblockingFilterDisabled = r.f();
    if (!p.noPicPartition && p.deblockingFilterOverrideEnabled) p.dbfInfoInPh = r.f();
    if (!p.deblockingFilterDisabled) {
      p.lumaBetaOffsetDiv2 = r.se(-12, 12);
      p.lumaTcOffsetDiv2 = r.se(-12, 12);
      if (p.chromaToolOffsetsPresent) {
        p.cbBetaOffsetDiv2 = r.se(-12, 12);
        p.cbTcOffsetDiv2 = r.se(-12, 12);
        p.crBetaOffsetDiv2 = r.se(-12, 12);
        p.crTcOffsetDiv2 = r.se(-12, 12);
      } else {
        p.cbBetaOffsetDiv2 = p.crBetaOffsetDiv2 = p.lumaBetaOffsetDiv2;
        p.cbTcOffsetDiv2 = p.crTcOffsetDiv2 = p.lumaTcOffsetDiv2;
      }
    }
  }
  if (!p.noPicPartition) {
    p.rplInfoInPh = r.f();
    p.saoInfoInPh = r.f();
    p.alfInfoInPh = r.f();
    if ((p.weightedPred || p.weightedBipred) && p.rplInfoInPh) p.wpInfoInPh = r.f();
    p.qpDeltaInfoInPh = r.f();
  }
  p.pictureHeaderExtensionPresent = r.f();
  p.sliceHeaderExtensionPresent = r.f();
  p.extensionFlag = r.f();
  p.valid = r.ok();
  return p.valid;
}

void deriveVvcPpsWithSps(VvcPps* pps, const VvcSps& sps) {
  if (!pps) return;
  VvcPps& p = *pps;
  // conformance window inference (7.4.3.5)
  if (!p.conformanceWindow) {
    bool same = p.picWidthInLumaSamples == sps.picWidthMaxInLumaSamples &&
                p.picHeightInLumaSamples == sps.picHeightMaxInLumaSamples;
    p.confWinInferredFromSps = same && sps.conformanceWindow;
    p.confWinLeftOffset = same ? sps.confWinLeftOffset : 0;
    p.confWinRightOffset = same ? sps.confWinRightOffset : 0;
    p.confWinTopOffset = same ? sps.confWinTopOffset : 0;
    p.confWinBottomOffset = same ? sps.confWinBottomOffset : 0;
  }
  if (p.noPicPartition) {
    p.log2CtuSizeMinus5 = sps.log2CtuSizeMinus5;
    p.deriveTileGrid(sps.ctbLog2SizeY());
    VvcSliceLayout sl;
    sl.widthInCtbs = p.picWidthInCtbsY;
    sl.heightInCtbs = p.picHeightInCtbsY;
    sl.numCtus = sl.widthInCtbs * sl.heightInCtbs;
    sl.subpicIdx = 0;
    p.slices.assign(1, sl);
    p.sliceLayoutValid = true;
  } else if (p.rectSliceFlag && p.singleSlicePerSubpic) {
    p.slices.clear();
    for (int i = 0; i < int(sps.subpics.size()); ++i) {
      const VvcSubpic& sp = sps.subpics[size_t(i)];
      VvcSliceLayout sl;
      sl.sliceIdx = i;
      sl.ctbX = sp.ctuTopLeftX;
      sl.ctbY = sp.ctuTopLeftY;
      sl.widthInCtbs = std::max(0, std::min(sp.widthInCtus, p.picWidthInCtbsY - sp.ctuTopLeftX));
      sl.heightInCtbs = std::max(0, std::min(sp.heightInCtus, p.picHeightInCtbsY - sp.ctuTopLeftY));
      sl.numCtus = sl.widthInCtbs * sl.heightInCtbs;
      // top-left tile
      int tx = 0, ty = 0;
      while (tx + 1 < p.numTileColumns && p.colBd[size_t(tx) + 1] <= sl.ctbX) ++tx;
      while (ty + 1 < p.numTileRows && p.rowBd[size_t(ty) + 1] <= sl.ctbY) ++ty;
      sl.topLeftTileIdx = ty * p.numTileColumns + tx;
      p.slices.push_back(sl);
    }
    p.sliceLayoutValid = true;
  }
  // NumSlicesInSubpic / SliceSubpicToPicIdx (6.5.1, equation 26)
  int numSubpics = int(sps.subpics.size());
  if (numSubpics <= 0) numSubpics = 1;
  p.numSlicesInSubpic.assign(size_t(numSubpics), 0);
  p.sliceSubpicToPicIdx.assign(size_t(numSubpics), std::vector<int>());
  for (int j = 0; j < int(p.slices.size()); ++j) {
    VvcSliceLayout& sl = p.slices[size_t(j)];
    sl.subpicIdx = -1;
    for (int i = 0; i < int(sps.subpics.size()); ++i) {
      const VvcSubpic& sp = sps.subpics[size_t(i)];
      if (sl.ctbX >= sp.ctuTopLeftX && sl.ctbX < sp.ctuTopLeftX + sp.widthInCtus && sl.ctbY >= sp.ctuTopLeftY &&
          sl.ctbY < sp.ctuTopLeftY + sp.heightInCtus) {
        sl.subpicIdx = i;
        p.numSlicesInSubpic[size_t(i)]++;
        p.sliceSubpicToPicIdx[size_t(i)].push_back(j);
        break;
      }
    }
  }
}

// ---------------------------------------------------------------- APS / AUD

bool parseVvcAps(const uint8_t* rbsp, size_t size, VvcAps* out) {
  if (!rbsp || !out) return false;
  bool prefix = out->prefix;
  *out = VvcAps();
  out->prefix = prefix;
  Rd r(rbsp, size);
  out->apsParamsType = r.ui(3);
  out->apsId = r.ui(5);
  out->chromaPresent = r.f();
  size_t stop = rbspStopBitPos(rbsp, size);
  size_t start = r.br.bitPos();
  out->payloadBits = stop > start ? stop - start : 0;
  out->payloadBytes = (out->payloadBits + 7) / 8;
  if (out->apsParamsType == 0) {
    out->alfLumaFilterSignal = r.f();
    if (out->chromaPresent) {
      out->alfChromaFilterSignal = r.f();
      out->alfCcCbFilterSignal = r.f();
      out->alfCcCrFilterSignal = r.f();
    }
  } else if (out->apsParamsType == 1) {
    out->lmcsMinBinIdx = r.ue(15);
    out->lmcsDeltaMaxBinIdx = r.ue(15);
    out->lmcsDeltaCwPrecMinus1 = r.ue(14);
    int maxBin = 15 - out->lmcsDeltaMaxBinIdx;
    for (int i = out->lmcsMinBinIdx; i <= maxBin; ++i) {
      int a = r.ui(out->lmcsDeltaCwPrecMinus1 + 1);
      bool neg = a > 0 ? r.f() : false;
      out->lmcsDeltaCw.push_back(neg ? -a : a);
    }
    if (out->chromaPresent) {
      int a = r.ui(3);
      bool neg = a > 0 ? r.f() : false;
      out->lmcsDeltaCrs = neg ? -a : a;
    }
    out->payloadParsed = r.ok();
  }
  out->valid = !r.br.overrun() && out->apsParamsType <= 2;
  return out->valid;
}

bool parseVvcAud(const uint8_t* rbsp, size_t size, VvcAud* out) {
  if (!rbsp || !out) return false;
  *out = VvcAud();
  Rd r(rbsp, size);
  out->irapOrGdr = r.f();
  out->picType = r.ui(3);
  out->valid = !r.br.overrun();
  return out->valid;
}

// ---------------------------------------------------------------- ref_pic_lists / pred_weight_table / PH / SH

namespace {

// ref_pic_lists() (7.3.9)
void parseRefPicLists(Rd& r, const VvcSps& sps, const VvcPps& pps, VvcRefPicLists* out) {
  out->present = true;
  const int lsbBits = sps.log2MaxPicOrderCntLsb();
  for (int i = 0; i < 2 && r.ok(); ++i) {
    const int numRpls = sps.numRefPicLists[i];
    const bool explicitIdx = (i == 0 || pps.rpl1IdxPresent);
    if (numRpls > 0 && explicitIdx) out->rplSpsFlag[i] = r.f();
    else if (numRpls == 0) out->rplSpsFlag[i] = false;
    else out->rplSpsFlag[i] = out->rplSpsFlag[0];
    if (out->rplSpsFlag[i]) {
      if (numRpls > 1 && explicitIdx) out->rplIdx[i] = r.ui(vvcCeilLog2(uint32_t(numRpls)));
      else if (numRpls == 1) out->rplIdx[i] = 0;
      else out->rplIdx[i] = out->rplIdx[0];
      if (out->rplIdx[i] < 0 || out->rplIdx[i] >= int(sps.refPicLists[i].size())) {
        r.fail("rpl_idx out of range");
        return;
      }
      out->rpl[i] = sps.refPicLists[i][size_t(out->rplIdx[i])];
    } else {
      parseRefPicListStruct(r, sps, numRpls, numRpls, &out->rpl[i]);
    }
    out->ltrp[i].clear();
    const int nlt = out->rpl[i].numLtrpEntries();
    for (int j = 0; j < nlt && !r.br.overrun(); ++j) {
      VvcRefPicLists::LtrpInfo e;
      if (out->rpl[i].ltrpInHeader) e.pocLsbLt = r.ui(lsbBits);
      e.deltaPocMsbCyclePresent = r.f();
      if (e.deltaPocMsbCyclePresent) e.deltaPocMsbCycleLt = toInt(r.ue32());
      out->ltrp[i].push_back(e);
    }
  }
}

// pred_weight_table() (7.3.8)
void parsePredWeightTable(Rd& r, const VvcSps& sps, const VvcPps& pps, const VvcRefPicLists& rpls,
                          const int numRefIdxActive[2], VvcPredWeightTable* w) {
  w->present = true;
  w->lumaLog2WeightDenom = r.ue(7);
  if (sps.chromaFormatIdc != 0) w->deltaChromaLog2WeightDenom = r.se(-7, 7);
  w->numL0Weights = pps.wpInfoInPh ? r.ue(15) : numRefIdxActive[0];
  const bool chroma = sps.chromaFormatIdc != 0;
  auto readList = [&](int n, std::vector<VvcPredWeightTable::Entry>* l) {
    l->assign(size_t(std::max(n, 0)), VvcPredWeightTable::Entry());
    for (auto& e : *l) e.lumaWeightFlag = r.f();
    if (chroma)
      for (auto& e : *l) e.chromaWeightFlag = r.f();
    for (auto& e : *l) {
      if (e.lumaWeightFlag) {
        e.deltaLumaWeight = r.se(-128, 127);
        e.lumaOffset = r.se(-128, 127);
      }
      if (e.chromaWeightFlag)
        for (int c = 0; c < 2; ++c) {
          e.deltaChromaWeight[c] = r.se(-128, 127);
          e.deltaChromaOffset[c] = r.se(-512, 511);
        }
    }
  };
  readList(w->numL0Weights, &w->l0);
  if (pps.weightedBipred && pps.wpInfoInPh && rpls.rpl[1].numRefEntries > 0)
    w->numL1Weights = r.ue(15);
  else if (!pps.weightedBipred || (pps.wpInfoInPh && rpls.rpl[1].numRefEntries == 0))
    w->numL1Weights = 0;
  else
    w->numL1Weights = numRefIdxActive[1];
  readList(w->numL1Weights, &w->l1);
}

// picture_header_structure() (7.3.2.8)
bool parsePhStructure(Rd& r, const VvcParameterSetLookup& ps, VvcPictureHeader* ph, const VvcSps** spsOut,
                      const VvcPps** ppsOut) {
  size_t startBit = r.br.bitPos();
  *ph = VvcPictureHeader();
  ph->gdrOrIrapPic = r.f();
  ph->nonRefPic = r.f();
  if (ph->gdrOrIrapPic) ph->gdrPic = r.f();
  ph->interSliceAllowed = r.f();
  ph->intraSliceAllowed = ph->interSliceAllowed ? r.f() : true;
  ph->ppsId = r.ue(63);
  if (!r.ok()) return false;
  const VvcPps* pps = ps.lookupPps(ph->ppsId);
  const VvcSps* sps = pps ? ps.lookupSps(pps->spsId) : nullptr;
  if (!pps || !sps) {
    r.fail(!pps ? "picture header references an unknown PPS" : "PPS references an unknown SPS");
    return false;
  }
  ph->spsId = sps->spsId;
  *spsOut = sps;
  *ppsOut = pps;
  ph->picOrderCntLsb = r.ui(sps->log2MaxPicOrderCntLsb());
  if (ph->gdrPic) ph->recoveryPocCnt = r.ue(uint32_t(1) << sps->log2MaxPicOrderCntLsb());
  for (bool present : sps->extraPhBitPresent)
    if (present) ph->extraBits.push_back(r.f());
  if (sps->pocMsbCycleFlag) {
    ph->pocMsbCyclePresent = r.f();
    if (ph->pocMsbCyclePresent) ph->pocMsbCycleVal = r.ui(std::min(sps->pocMsbCycleLenMinus1 + 1, 31));
  }
  if (sps->alfEnabled && pps->alfInfoInPh) {
    ph->alfEnabled = r.f();
    if (ph->alfEnabled) {
      ph->numAlfApsIdsLuma = r.ui(3);
      for (int i = 0; i < ph->numAlfApsIdsLuma; ++i) ph->alfApsIdLuma.push_back(r.ui(3));
      if (sps->chromaFormatIdc != 0) {
        ph->alfCbEnabled = r.f();
        ph->alfCrEnabled = r.f();
      }
      if (ph->alfCbEnabled || ph->alfCrEnabled) ph->alfApsIdChroma = r.ui(3);
      if (sps->ccalfEnabled) {
        ph->alfCcCbEnabled = r.f();
        if (ph->alfCcCbEnabled) ph->alfCcCbApsId = r.ui(3);
        ph->alfCcCrEnabled = r.f();
        if (ph->alfCcCrEnabled) ph->alfCcCrApsId = r.ui(3);
      }
    }
  }
  if (sps->lmcsEnabled) {
    ph->lmcsEnabled = r.f();
    if (ph->lmcsEnabled) {
      ph->lmcsApsId = r.ui(2);
      if (sps->chromaFormatIdc != 0) ph->chromaResidualScale = r.f();
    }
  }
  if (sps->explicitScalingListEnabled) {
    ph->explicitScalingListEnabled = r.f();
    if (ph->explicitScalingListEnabled) ph->scalingListApsId = r.ui(3);
  }
  if (sps->virtualBoundariesEnabled && !sps->virtualBoundariesPresent) {
    ph->virtualBoundariesPresent = r.f();
    if (ph->virtualBoundariesPresent) {
      int nv = r.ue(3);
      for (int i = 0; i < nv; ++i) ph->virtualBoundaryPosXMinus1.push_back(toInt(r.ue32()));
      int nh = r.ue(3);
      for (int i = 0; i < nh; ++i) ph->virtualBoundaryPosYMinus1.push_back(toInt(r.ue32()));
    }
  }
  if (pps->outputFlagPresent && !ph->nonRefPic) ph->picOutputFlag = r.f();
  if (pps->rplInfoInPh) parseRefPicLists(r, *sps, *pps, &ph->rpl);
  if (!r.ok()) return false;
  if (sps->partitionConstraintsOverrideEnabled) ph->partitionConstraintsOverride = r.f();
  // defaults from the SPS
  ph->log2DiffMinQtMinCbIntraSliceLuma = sps->log2DiffMinQtMinCbIntraSliceLuma;
  ph->maxMttHierarchyDepthIntraSliceLuma = sps->maxMttHierarchyDepthIntraSliceLuma;
  ph->log2DiffMaxBtMinQtIntraSliceLuma = sps->log2DiffMaxBtMinQtIntraSliceLuma;
  ph->log2DiffMaxTtMinQtIntraSliceLuma = sps->log2DiffMaxTtMinQtIntraSliceLuma;
  ph->log2DiffMinQtMinCbIntraSliceChroma = sps->log2DiffMinQtMinCbIntraSliceChroma;
  ph->maxMttHierarchyDepthIntraSliceChroma = sps->maxMttHierarchyDepthIntraSliceChroma;
  ph->log2DiffMaxBtMinQtIntraSliceChroma = sps->log2DiffMaxBtMinQtIntraSliceChroma;
  ph->log2DiffMaxTtMinQtIntraSliceChroma = sps->log2DiffMaxTtMinQtIntraSliceChroma;
  ph->log2DiffMinQtMinCbInterSlice = sps->log2DiffMinQtMinCbInterSlice;
  ph->maxMttHierarchyDepthInterSlice = sps->maxMttHierarchyDepthInterSlice;
  ph->log2DiffMaxBtMinQtInterSlice = sps->log2DiffMaxBtMinQtInterSlice;
  ph->log2DiffMaxTtMinQtInterSlice = sps->log2DiffMaxTtMinQtInterSlice;
  if (ph->intraSliceAllowed) {
    if (ph->partitionConstraintsOverride) {
      ph->log2DiffMinQtMinCbIntraSliceLuma = r.ue(6);
      ph->maxMttHierarchyDepthIntraSliceLuma = r.ue(16);
      if (ph->maxMttHierarchyDepthIntraSliceLuma != 0) {
        ph->log2DiffMaxBtMinQtIntraSliceLuma = r.ue(6);
        ph->log2DiffMaxTtMinQtIntraSliceLuma = r.ue(6);
      } else {
        ph->log2DiffMaxBtMinQtIntraSliceLuma = ph->log2DiffMaxTtMinQtIntraSliceLuma = 0;
      }
      if (sps->qtbttDualTreeIntra) {
        ph->log2DiffMinQtMinCbIntraSliceChroma = r.ue(6);
        ph->maxMttHierarchyDepthIntraSliceChroma = r.ue(16);
        if (ph->maxMttHierarchyDepthIntraSliceChroma != 0) {
          ph->log2DiffMaxBtMinQtIntraSliceChroma = r.ue(6);
          ph->log2DiffMaxTtMinQtIntraSliceChroma = r.ue(6);
        } else {
          ph->log2DiffMaxBtMinQtIntraSliceChroma = ph->log2DiffMaxTtMinQtIntraSliceChroma = 0;
        }
      }
    }
    if (pps->cuQpDeltaEnabled) ph->cuQpDeltaSubdivIntraSlice = r.ue(64);
    if (pps->cuChromaQpOffsetListEnabled) ph->cuChromaQpOffsetSubdivIntraSlice = r.ue(64);
  }
  if (ph->interSliceAllowed) {
    if (ph->partitionConstraintsOverride) {
      ph->log2DiffMinQtMinCbInterSlice = r.ue(6);
      ph->maxMttHierarchyDepthInterSlice = r.ue(16);
      if (ph->maxMttHierarchyDepthInterSlice != 0) {
        ph->log2DiffMaxBtMinQtInterSlice = r.ue(6);
        ph->log2DiffMaxTtMinQtInterSlice = r.ue(6);
      } else {
        ph->log2DiffMaxBtMinQtInterSlice = ph->log2DiffMaxTtMinQtInterSlice = 0;
      }
    }
    if (pps->cuQpDeltaEnabled) ph->cuQpDeltaSubdivInterSlice = r.ue(64);
    if (pps->cuChromaQpOffsetListEnabled) ph->cuChromaQpOffsetSubdivInterSlice = r.ue(64);
    if (sps->temporalMvpEnabled) {
      ph->temporalMvpEnabled = r.f();
      if (ph->temporalMvpEnabled && pps->rplInfoInPh) {
        ph->collocatedFromL0 = ph->rpl.rpl[1].numRefEntries > 0 ? r.f() : true;
        if ((ph->collocatedFromL0 && ph->rpl.rpl[0].numRefEntries > 1) ||
            (!ph->collocatedFromL0 && ph->rpl.rpl[1].numRefEntries > 1))
          ph->collocatedRefIdx = r.ue(kMaxRefEntries);
      }
    }
    if (sps->mmvdFullpelOnlyEnabled) ph->mmvdFullpelOnly = r.f();
    bool presenceFlag = !pps->rplInfoInPh || ph->rpl.rpl[1].numRefEntries > 0;
    ph->bdofDisabled = !sps->bdofEnabled;
    ph->dmvrDisabled = !sps->dmvrEnabled;
    if (presenceFlag) {
      ph->mvdL1Zero = r.f();
      if (sps->bdofControlPresentInPh) ph->bdofDisabled = r.f();
      if (sps->dmvrControlPresentInPh) ph->dmvrDisabled = r.f();
    } else {
      ph->mvdL1Zero = true;
      ph->bdofDisabled = true;
      ph->dmvrDisabled = true;
    }
    ph->profDisabled = sps->profControlPresentInPh ? r.f() : !sps->affineProfEnabled;
    if ((pps->weightedPred || pps->weightedBipred) && pps->wpInfoInPh) {
      int dummy[2] = {0, 0};
      parsePredWeightTable(r, *sps, *pps, ph->rpl, dummy, &ph->predWeightTable);
    }
  }
  ph->qpDeltaPresent = pps->qpDeltaInfoInPh;
  if (pps->qpDeltaInfoInPh) ph->qpDelta = r.se(-(26 + pps->initQpMinus26) - 6 * sps->bitDepthMinus8, 37 - pps->initQpMinus26);
  if (sps->jointCbcrEnabled) ph->jointCbcrSign = r.f();
  if (sps->saoEnabled && pps->saoInfoInPh) {
    ph->saoLumaEnabled = r.f();
    if (sps->chromaFormatIdc != 0) ph->saoChromaEnabled = r.f();
  }
  if (pps->dbfInfoInPh) ph->deblockingParamsPresent = r.f();
  if (ph->deblockingParamsPresent) {
    ph->deblockingFilterDisabled = !pps->deblockingFilterDisabled ? r.f() : false;
    if (!ph->deblockingFilterDisabled) {
      ph->lumaBetaOffsetDiv2 = r.se(-12, 12);
      ph->lumaTcOffsetDiv2 = r.se(-12, 12);
      if (pps->chromaToolOffsetsPresent) {
        ph->cbBetaOffsetDiv2 = r.se(-12, 12);
        ph->cbTcOffsetDiv2 = r.se(-12, 12);
        ph->crBetaOffsetDiv2 = r.se(-12, 12);
        ph->crTcOffsetDiv2 = r.se(-12, 12);
      } else {
        ph->cbBetaOffsetDiv2 = ph->crBetaOffsetDiv2 = ph->lumaBetaOffsetDiv2;
        ph->cbTcOffsetDiv2 = ph->crTcOffsetDiv2 = ph->lumaTcOffsetDiv2;
      }
    }
  } else {
    ph->deblockingFilterDisabled = pps->deblockingFilterDisabled;
    ph->lumaBetaOffsetDiv2 = pps->lumaBetaOffsetDiv2;
    ph->lumaTcOffsetDiv2 = pps->lumaTcOffsetDiv2;
    ph->cbBetaOffsetDiv2 = pps->cbBetaOffsetDiv2;
    ph->cbTcOffsetDiv2 = pps->cbTcOffsetDiv2;
    ph->crBetaOffsetDiv2 = pps->crBetaOffsetDiv2;
    ph->crTcOffsetDiv2 = pps->crTcOffsetDiv2;
  }
  if (pps->pictureHeaderExtensionPresent) {
    ph->extensionLength = r.ue(256);
    r.br.skipBytes(size_t(ph->extensionLength));
  }
  ph->headerBits = r.br.bitPos() - startBit;
  ph->valid = r.ok();
  return ph->valid;
}

// Entry points of a rectangular CTB region (7.4.8, NumEntryPoints): one per tile change and, with WPP,
// one per CTU row change inside a tile.
int regionEntryPoints(const VvcPps& p, int x0, int y0, int w, int h, bool wpp, int* numTiles) {
  int n = 0, tiles = 0;
  for (int ty = 0; ty < p.numTileRows; ++ty) {
    int r0 = std::max(p.rowBd[size_t(ty)], y0);
    int r1 = std::min(p.rowBd[size_t(ty) + 1], y0 + h);
    if (r1 <= r0) continue;
    for (int tx = 0; tx < p.numTileColumns; ++tx) {
      int c0 = std::max(p.colBd[size_t(tx)], x0);
      int c1 = std::min(p.colBd[size_t(tx) + 1], x0 + w);
      if (c1 <= c0) continue;
      ++tiles;
      n += wpp ? (r1 - r0) : 1;
    }
  }
  if (numTiles) *numTiles = tiles;
  return n > 0 ? n - 1 : 0;
}

}  // namespace

bool parseVvcPictureHeader(const uint8_t* rbsp, size_t size, const VvcParameterSetLookup& ps, VvcPictureHeader* out) {
  if (!rbsp || !out) return false;
  Rd r(rbsp, size);
  const VvcSps* sps = nullptr;
  const VvcPps* pps = nullptr;
  bool ok = parsePhStructure(r, ps, out, &sps, &pps);
  if (!ok) return false;
  // rbsp_trailing_bits() must follow: a mismatch means the syntax was not followed correctly
  return atTrailingBits(r.br, rbsp, size);
}

bool parseVvcSliceHeader(const uint8_t* rbsp, size_t size, int nalUnitType, const VvcParameterSetLookup& ps,
                         const VvcPictureHeader* phFromNal, VvcSliceHeader* out) {
  if (!rbsp || !out) return false;
  *out = VvcSliceHeader();
  VvcSliceHeader& sh = *out;
  sh.nalUnitType = nalUnitType;
  Rd r(rbsp, size);
  sh.pictureHeaderInSliceHeader = r.f();
  const VvcSps* sps = nullptr;
  const VvcPps* pps = nullptr;
  const VvcPictureHeader* ph = nullptr;
  if (sh.pictureHeaderInSliceHeader) {
    if (!parsePhStructure(r, ps, &sh.ph, &sps, &pps)) {
      sh.ppsId = sh.ph.ppsId;
      return false;
    }
    ph = &sh.ph;
  } else {
    if (!phFromNal || !phFromNal->valid) return false;
    ph = phFromNal;
    pps = ps.lookupPps(ph->ppsId);
    sps = pps ? ps.lookupSps(pps->spsId) : nullptr;
    if (!pps || !sps) {
      sh.ppsId = ph->ppsId;
      return false;
    }
  }
  sh.ppsId = pps->ppsId;
  sh.spsId = sps->spsId;
  // SPS dependent PPS derivations (VvcParser stores them pre-derived; plain lookups may not)
  VvcPps localPps;
  if (pps->numSlicesInSubpic.size() != sps->subpics.size() || (pps->noPicPartition && pps->slices.empty())) {
    localPps = *pps;
    deriveVvcPpsWithSps(&localPps, *sps);
    pps = &localPps;
  }
  const int numTiles = pps->numTilesInPic();
  // subpicture
  sh.subpicIdx = 0;
  if (sps->subpicInfoPresent) {
    sh.subpicId = r.ui(sps->subpicIdLenMinus1 + 1);
    bool found = false;
    for (int i = 0; i < int(sps->subpics.size()); ++i) {
      int idVal = (pps->subpicIdMappingPresent && i < int(pps->subpicId.size())) ? pps->subpicId[size_t(i)]
                                                                                 : sps->subpics[size_t(i)].subpicId;
      if (idVal == sh.subpicId) {
        sh.subpicIdx = i;
        found = true;
        break;
      }
    }
    if (!found) r.fail("sh_subpic_id does not match any subpicture");
  }
  const int numSlicesInSubpic =
      sh.subpicIdx < int(pps->numSlicesInSubpic.size()) ? pps->numSlicesInSubpic[size_t(sh.subpicIdx)] : 1;
  if ((pps->rectSliceFlag && numSlicesInSubpic > 1) || (!pps->rectSliceFlag && numTiles > 1)) {
    int bits = pps->rectSliceFlag ? vvcCeilLog2(uint32_t(numSlicesInSubpic)) : vvcCeilLog2(uint32_t(numTiles));
    sh.sliceAddress = r.ui(bits);
  }
  for (bool present : sps->extraShBitPresent)
    if (present) sh.extraBits.push_back(r.f());
  if (!pps->rectSliceFlag && numTiles - sh.sliceAddress > 1)
    sh.numTilesInSliceMinus1 = r.ue(uint32_t(numTiles - 1 - sh.sliceAddress));
  sh.sliceType = ph->interSliceAllowed ? r.ue(2) : 2;
  if (!ph->intraSliceAllowed && sh.sliceType == 2) r.fail("I slice in a picture with ph_intra_slice_allowed_flag = 0");
  const bool isB = sh.sliceType == 0, isP = sh.sliceType == 1, isI = sh.sliceType == 2;
  if (nalUnitType == kVvcNalIdrWRadl || nalUnitType == kVvcNalIdrNLp || nalUnitType == kVvcNalCra ||
      nalUnitType == kVvcNalGdr)
    sh.noOutputOfPriorPics = r.f();
  if (sps->alfEnabled && !pps->alfInfoInPh) {
    sh.alfEnabled = r.f();
    if (sh.alfEnabled) {
      sh.numAlfApsIdsLuma = r.ui(3);
      for (int i = 0; i < sh.numAlfApsIdsLuma; ++i) sh.alfApsIdLuma.push_back(r.ui(3));
      if (sps->chromaFormatIdc != 0) {
        sh.alfCbEnabled = r.f();
        sh.alfCrEnabled = r.f();
      }
      if (sh.alfCbEnabled || sh.alfCrEnabled) sh.alfApsIdChroma = r.ui(3);
      if (sps->ccalfEnabled) {
        sh.alfCcCbEnabled = r.f();
        if (sh.alfCcCbEnabled) sh.alfCcCbApsId = r.ui(3);
        sh.alfCcCrEnabled = r.f();
        if (sh.alfCcCrEnabled) sh.alfCcCrApsId = r.ui(3);
      }
    }
  } else {
    sh.alfEnabled = ph->alfEnabled;
    sh.numAlfApsIdsLuma = ph->numAlfApsIdsLuma;
    sh.alfApsIdLuma = ph->alfApsIdLuma;
    sh.alfCbEnabled = ph->alfCbEnabled;
    sh.alfCrEnabled = ph->alfCrEnabled;
    sh.alfApsIdChroma = ph->alfApsIdChroma;
    sh.alfCcCbEnabled = ph->alfCcCbEnabled;
    sh.alfCcCrEnabled = ph->alfCcCrEnabled;
    sh.alfCcCbApsId = ph->alfCcCbApsId;
    sh.alfCcCrApsId = ph->alfCcCrApsId;
  }
  if (sh.pictureHeaderInSliceHeader) {
    sh.lmcsUsed = ph->lmcsEnabled;
    sh.explicitScalingListUsed = ph->explicitScalingListEnabled;
  } else {
    if (ph->lmcsEnabled) sh.lmcsUsed = r.f();
    if (ph->explicitScalingListEnabled) sh.explicitScalingListUsed = r.f();
  }
  const bool idr = nalUnitType == kVvcNalIdrWRadl || nalUnitType == kVvcNalIdrNLp;
  if (!pps->rplInfoInPh && (!idr || sps->idrRplPresent)) parseRefPicLists(r, *sps, *pps, &sh.rpl);
  else if (pps->rplInfoInPh) sh.rpl = ph->rpl;
  if (!r.ok()) {
    sh.valid = false;
    return false;
  }
  const int e0 = sh.rpl.rpl[0].numRefEntries, e1 = sh.rpl.rpl[1].numRefEntries;
  if ((!isI && e0 > 1) || (isB && e1 > 1)) {
    sh.numRefIdxActiveOverride = r.f();
    if (sh.numRefIdxActiveOverride)
      for (int i = 0; i < (isB ? 2 : 1); ++i)
        if (sh.rpl.rpl[i].numRefEntries > 1) sh.numRefIdxActiveMinus1[i] = r.ue(14);
  } else {
    sh.numRefIdxActiveOverride = true;  // inferred (7.4.8)
  }
  for (int i = 0; i < 2; ++i) {
    if (isB || (isP && i == 0)) {
      if (sh.numRefIdxActiveOverride) {
        sh.numRefIdxActive[i] = sh.numRefIdxActiveMinus1[i] + 1;
      } else {
        int def = pps->numRefIdxDefaultActiveMinus1[i] + 1;
        sh.numRefIdxActive[i] = sh.rpl.rpl[i].numRefEntries >= def ? def : sh.rpl.rpl[i].numRefEntries;
      }
    } else {
      sh.numRefIdxActive[i] = 0;
    }
  }
  if (!isI) {
    if (pps->cabacInitPresent) sh.cabacInit = r.f();
    if (ph->temporalMvpEnabled) {
      if (!pps->rplInfoInPh) {
        sh.collocatedFromL0 = isB ? r.f() : true;
        if ((sh.collocatedFromL0 && sh.numRefIdxActive[0] > 1) || (!sh.collocatedFromL0 && sh.numRefIdxActive[1] > 1))
          sh.collocatedRefIdx = r.ue(14);
      } else {
        sh.collocatedFromL0 = isB ? ph->collocatedFromL0 : true;
        sh.collocatedRefIdx = ph->collocatedRefIdx;
      }
    }
    if (!pps->wpInfoInPh && ((pps->weightedPred && isP) || (pps->weightedBipred && isB)))
      parsePredWeightTable(r, *sps, *pps, sh.rpl, sh.numRefIdxActive, &sh.predWeightTable);
  }
  if (!pps->qpDeltaInfoInPh) sh.qpDelta = r.se(-(26 + pps->initQpMinus26) - 6 * sps->bitDepthMinus8, 37 - pps->initQpMinus26);
  sh.sliceQpY = 26 + pps->initQpMinus26 + (pps->qpDeltaInfoInPh ? ph->qpDelta : sh.qpDelta);
  if (pps->sliceChromaQpOffsetsPresent) {
    sh.cbQpOffset = r.se(-12, 12);
    sh.crQpOffset = r.se(-12, 12);
    if (sps->jointCbcrEnabled) sh.jointCbcrQpOffset = r.se(-12, 12);
  }
  if (pps->cuChromaQpOffsetListEnabled) sh.cuChromaQpOffsetEnabled = r.f();
  if (sps->saoEnabled && !pps->saoInfoInPh) {
    sh.saoLumaUsed = r.f();
    if (sps->chromaFormatIdc != 0) sh.saoChromaUsed = r.f();
  } else {
    sh.saoLumaUsed = ph->saoLumaEnabled;
    sh.saoChromaUsed = ph->saoChromaEnabled;
  }
  if (pps->deblockingFilterOverrideEnabled && !pps->dbfInfoInPh) sh.deblockingParamsPresent = r.f();
  if (sh.deblockingParamsPresent) {
    sh.deblockingFilterDisabled = !pps->deblockingFilterDisabled ? r.f() : false;
    if (!sh.deblockingFilterDisabled) {
      sh.lumaBetaOffsetDiv2 = r.se(-12, 12);
      sh.lumaTcOffsetDiv2 = r.se(-12, 12);
      if (pps->chromaToolOffsetsPresent) {
        sh.cbBetaOffsetDiv2 = r.se(-12, 12);
        sh.cbTcOffsetDiv2 = r.se(-12, 12);
        sh.crBetaOffsetDiv2 = r.se(-12, 12);
        sh.crTcOffsetDiv2 = r.se(-12, 12);
      } else {
        sh.cbBetaOffsetDiv2 = sh.crBetaOffsetDiv2 = sh.lumaBetaOffsetDiv2;
        sh.cbTcOffsetDiv2 = sh.crTcOffsetDiv2 = sh.lumaTcOffsetDiv2;
      }
    }
  } else {
    sh.deblockingFilterDisabled = ph->deblockingFilterDisabled;
    sh.lumaBetaOffsetDiv2 = ph->lumaBetaOffsetDiv2;
    sh.lumaTcOffsetDiv2 = ph->lumaTcOffsetDiv2;
    sh.cbBetaOffsetDiv2 = ph->cbBetaOffsetDiv2;
    sh.cbTcOffsetDiv2 = ph->cbTcOffsetDiv2;
    sh.crBetaOffsetDiv2 = ph->crBetaOffsetDiv2;
    sh.crTcOffsetDiv2 = ph->crTcOffsetDiv2;
  }
  if (sps->depQuantEnabled) sh.depQuantUsed = r.f();
  if (sps->signDataHidingEnabled && !sh.depQuantUsed) sh.signDataHidingUsed = r.f();
  if (sps->transformSkipEnabled && !sh.depQuantUsed && !sh.signDataHidingUsed) sh.tsResidualCodingDisabled = r.f();
  if (!sh.tsResidualCodingDisabled && sps->tsResidualCodingRicePresentInSh) sh.tsResidualCodingRiceIdxMinus1 = r.ui(3);
  if (sps->reverseLastSigCoeff) sh.reverseLastSigCoeff = r.f();
  if (pps->sliceHeaderExtensionPresent) {
    sh.sliceHeaderExtensionLength = r.ue(256);
    r.br.skipBytes(size_t(sh.sliceHeaderExtensionLength));
  }
  if (!r.ok()) return false;
  sh.valid = true;  // all fields up to the entry points are known from here on
  // slice geometry and NumEntryPoints (7.4.8)
  const bool wpp = sps->entropyCodingSyncEnabled;
  bool geometryKnown = true;
  if (pps->rectSliceFlag) {
    int sliceIdx = -1;
    if (sh.subpicIdx < int(pps->sliceSubpicToPicIdx.size())) {
      const std::vector<int>& lst = pps->sliceSubpicToPicIdx[size_t(sh.subpicIdx)];
      if (sh.sliceAddress < int(lst.size())) sliceIdx = lst[size_t(sh.sliceAddress)];
    }
    if (sliceIdx >= 0 && sliceIdx < int(pps->slices.size())) {
      const VvcSliceLayout& sl = pps->slices[size_t(sliceIdx)];
      sh.sliceIdx = sliceIdx;
      sh.numCtusInSlice = sl.numCtus;
      sh.numEntryPoints = regionEntryPoints(*pps, sl.ctbX, sl.ctbY, sl.widthInCtbs, sl.heightInCtbs, wpp, nullptr);
    } else {
      geometryKnown = false;
    }
  } else {
    int n = 0, ctus = 0;
    const int cols = std::max(pps->numTileColumns, 1);
    for (int t = sh.sliceAddress; t <= sh.sliceAddress + sh.numTilesInSliceMinus1 && t < numTiles; ++t) {
      int tileY = t / cols;
      int rowH = pps->rowHeight[size_t(tileY)];
      n += wpp ? rowH : 1;
      ctus += pps->colWidth[size_t(t % cols)] * rowH;
    }
    sh.numCtusInSlice = ctus;
    sh.numEntryPoints = n > 0 ? n - 1 : 0;
  }
  if (!sps->entryPointOffsetsPresent) sh.numEntryPoints = 0;
  if (!geometryKnown && sps->entryPointOffsetsPresent) {
    // the number of sh_entry_point_offset_minus1[] is unknown: stop before them
    sh.entryPointsKnown = false;
    sh.numEntryPoints = 0;
    sh.headerBits = 0;
    return false;
  }
  if (sh.numEntryPoints > 0) {
    if (uint32_t(sh.numEntryPoints) > kMaxEntryPoints * 16) {
      r.fail("too many entry points");
      return false;
    }
    sh.entryOffsetLenMinus1 = r.ue(31);
    for (int i = 0; i < sh.numEntryPoints && !r.br.overrun(); ++i) {
      uint32_t v = r.u(sh.entryOffsetLenMinus1 + 1);
      if (sh.entryPointOffsetMinus1.size() < kMaxEntryPoints) sh.entryPointOffsetMinus1.push_back(v);
    }
  }
  // byte_alignment(): alignment_bit_equal_to_one + zero bits
  bool one = r.f();
  r.alignZero();
  sh.headerBits = r.br.bitPos();
  return one && r.ok();
}

// ---------------------------------------------------------------- SEI (H.266 Annex D / H.274)

namespace {

void parseBufferingPeriod(Rd& r, VvcBufferingPeriod* bp) {
  *bp = VvcBufferingPeriod();
  bp->present = true;
  bp->nalHrdParamsPresent = r.f();
  bp->vclHrdParamsPresent = r.f();
  bp->cpbInitialRemovalDelayLengthMinus1 = r.ui(5);
  bp->cpbRemovalDelayLengthMinus1 = r.ui(5);
  bp->dpbOutputDelayLengthMinus1 = r.ui(5);
  bp->duHrdParamsPresent = r.f();
  if (bp->duHrdParamsPresent) {
    bp->duCpbRemovalDelayIncrementLengthMinus1 = r.ui(5);
    bp->dpbOutputDelayDuLengthMinus1 = r.ui(5);
    bp->duCpbParamsInPicTimingSei = r.f();
    bp->duDpbParamsInPicTimingSei = r.f();
  }
  bp->concatenation = r.f();
  bp->additionalConcatenationInfoPresent = r.f();
  if (bp->additionalConcatenationInfoPresent)
    bp->maxInitialRemovalDelayForConcatenation = r.u(bp->cpbInitialRemovalDelayLengthMinus1 + 1);
  bp->cpbRemovalDelayDeltaMinus1 = r.u(bp->cpbRemovalDelayLengthMinus1 + 1);
  bp->maxSublayersMinus1 = r.ui(3);
  if (bp->maxSublayersMinus1 > 0) bp->cpbRemovalDelayDeltasPresent = r.f();
  if (bp->cpbRemovalDelayDeltasPresent) {
    bp->numCpbRemovalDelayDeltasMinus1 = r.ue(15);
    for (int i = 0; i <= bp->numCpbRemovalDelayDeltasMinus1; ++i)
      bp->cpbRemovalDelayDeltaVal.push_back(r.u(bp->cpbRemovalDelayLengthMinus1 + 1));
  }
  bp->cpbCntMinus1 = r.ue(31);
  if (bp->maxSublayersMinus1 > 0) bp->sublayerInitialCpbRemovalDelayPresent = r.f();
  const int len = bp->cpbInitialRemovalDelayLengthMinus1 + 1;
  for (int i = bp->sublayerInitialCpbRemovalDelayPresent ? 0 : bp->maxSublayersMinus1;
       i <= bp->maxSublayersMinus1 && !r.br.overrun(); ++i) {
    const bool top = i == bp->maxSublayersMinus1;
    for (int hrd = 0; hrd < 2; ++hrd) {
      bool present = hrd == 0 ? bp->nalHrdParamsPresent : bp->vclHrdParamsPresent;
      if (!present) continue;
      std::vector<uint32_t>& d = hrd == 0 ? bp->nalInitialCpbRemovalDelay : bp->vclInitialCpbRemovalDelay;
      std::vector<uint32_t>& o = hrd == 0 ? bp->nalInitialCpbRemovalOffset : bp->vclInitialCpbRemovalOffset;
      if (top) {
        d.clear();
        o.clear();
      }
      for (int j = 0; j <= bp->cpbCntMinus1 && !r.br.overrun(); ++j) {
        uint32_t delay = r.u(len);
        uint32_t offset = r.u(len);
        if (bp->duHrdParamsPresent) {
          r.u(len);  // bp_*_initial_alt_cpb_removal_delay
          r.u(len);  // bp_*_initial_alt_cpb_removal_offset
        }
        if (top) {
          d.push_back(delay);
          o.push_back(offset);
        }
      }
    }
  }
  if (bp->maxSublayersMinus1 > 0) bp->sublayerDpbOutputOffsetsPresent = r.f();
  if (bp->sublayerDpbOutputOffsetsPresent)
    for (int i = 0; i < bp->maxSublayersMinus1; ++i) r.ue32();  // bp_dpb_output_tid_offset
  bp->altCpbParamsPresent = r.f();
  if (bp->altCpbParamsPresent) bp->useAltCpbParams = r.f();
  bp->complete = !r.br.overrun();
}

void parsePicTiming(Rd& r, const VvcBufferingPeriod& bp, int temporalId, VvcPicTiming* pt) {
  *pt = VvcPicTiming();
  pt->present = true;
  pt->parsed = true;
  const int len = bp.cpbRemovalDelayLengthMinus1 + 1;
  pt->cpbRemovalDelayMinus1 = r.u(len);
  for (int i = std::max(temporalId, 0); i < bp.maxSublayersMinus1 && !r.br.overrun(); ++i) {
    bool delaysPresent = r.f();
    if (delaysPresent) {
      bool deltaEnabled = bp.cpbRemovalDelayDeltasPresent ? r.f() : false;
      if (deltaEnabled) {
        if (bp.numCpbRemovalDelayDeltasMinus1 > 0) r.u(vvcCeilLog2(uint32_t(bp.numCpbRemovalDelayDeltasMinus1 + 1)));
      } else {
        r.u(len);  // pt_cpb_removal_delay_minus1[i]
      }
    }
  }
  pt->dpbOutputDelay = r.u(bp.dpbOutputDelayLengthMinus1 + 1);
}

void parseSeiPayload(int type, bool prefix, const uint8_t* p, size_t size, const VvcSeiContext* ctx, VvcSei* out,
                     VvcSeiMessage* msg) {
  Rd r(p, size);
  Json& f = msg->fields;
  f = Json::object();
  switch (type) {
    case 0: {  // buffering_period
      parseBufferingPeriod(r, &out->bp);
      out->bufferingPeriod = true;
      f = out->bp.toJson();
      break;
    }
    case 1: {  // pic_timing
      out->picTiming = true;
      if (ctx && ctx->bp && ctx->bp->present) {
        parsePicTiming(r, *ctx->bp, ctx->temporalId, &out->pt);
      } else if (out->bp.present) {
        parsePicTiming(r, out->bp, ctx ? ctx->temporalId : 0, &out->pt);
      } else {
        out->pt = VvcPicTiming();
        out->pt.present = true;
      }
      f = out->pt.toJson();
      break;
    }
    case 4: {  // user_data_registered_itu_t_t35
      T35UserData t = parseT35UserData(p, size);
      out->t35.push_back(t);
      f = t.toJson();
      break;
    }
    case 5: {  // user_data_unregistered
      if (size < 16) {
        f.set("truncated", true);
        break;
      }
      out->userDataUnregistered = true;
      out->userDataUnregisteredUuid = toHex(p, 16);
      out->userDataUnregisteredText = printableText(p + 16, size - 16);
      f.set("uuid_iso_iec_11578", out->userDataUnregisteredUuid);
      f.set("text", out->userDataUnregisteredText);
      EncoderInfo e = parseEncoderInfoText(out->userDataUnregisteredText);
      if (!e.name.empty()) {
        e.present = true;
        out->encoder = e;
        f.set("encoder", e.name);
      }
      break;
    }
    case 6: {  // recovery_point (H.274)
      out->recoveryPoint = true;
      out->recoveryPocCnt = r.se();
      out->exactMatch = r.f();
      out->brokenLink = r.f();
      f.set("recovery_poc_cnt", out->recoveryPocCnt);
      f.set("exact_match_flag", out->exactMatch);
      f.set("broken_link_flag", out->brokenLink);
      break;
    }
    case 19:
      out->filmGrain = true;
      f.set("film_grain_characteristics_cancel_flag", r.f());
      break;
    case 130:
      out->decodingUnitInfo = true;
      f.set("dui_decoding_unit_idx", int(r.ue32()));
      break;
    case 132: {  // decoded_picture_hash
      VvcDecodedPictureHash h;
      h.present = true;
      h.hashType = r.ui(8);
      h.singleComponent = r.f();
      r.u(7);
      int comps = h.singleComponent ? 1 : 3;
      for (int c = 0; c < comps && !r.br.overrun(); ++c) {
        if (h.hashType == 0) {
          if (r.br.bitsLeft() < 128) break;
          std::string hex;
          for (int k = 0; k < 16; ++k) hex += strf("%02x", r.u(8));
          h.values.push_back(hex);
        } else if (h.hashType == 1) {
          h.values.push_back(strf("%04x", r.u(16)));
        } else if (h.hashType == 2) {
          h.values.push_back(strf("%08x", r.u(32)));
        }
      }
      out->decodedPictureHash = h;
      f = h.toJson();
      if (prefix) f.set("warning", "decoded_picture_hash in a prefix SEI NAL unit");
      break;
    }
    case 133:
      out->scalableNesting = true;
      f.set("sn_ols_flag", r.f());
      f.set("sn_subpic_flag", r.f());
      f.set("note", "nested SEI messages not parsed");
      break;
    case 137: {
      MasteringDisplayColourVolume m;
      m.present = true;
      for (int i = 0; i < 3; ++i) {
        m.primariesX[i] = uint16_t(r.u(16));
        m.primariesY[i] = uint16_t(r.u(16));
      }
      m.whitePointX = uint16_t(r.u(16));
      m.whitePointY = uint16_t(r.u(16));
      m.maxLuminance = r.u(32);
      m.minLuminance = r.u(32);
      out->mdcv = m;
      f = m.toJson();
      break;
    }
    case 144: {
      ContentLightLevel c;
      c.present = true;
      c.maxContentLightLevel = uint16_t(r.u(16));
      c.maxPicAverageLightLevel = uint16_t(r.u(16));
      out->cll = c;
      f = c.toJson();
      break;
    }
    case 145:
      out->dependentRapIndication = true;
      break;
    case 147: {
      int t = r.ui(8);
      out->alternativeTransferCharacteristicsPresent = true;
      out->preferredTransferCharacteristics = t;
      f.set("preferred_transfer_characteristics", withName(t, transferCharacteristicsName(t)));
      break;
    }
    case 168: {  // frame_field_info
      VvcFrameFieldInfo& ffi = out->frameFieldInfo;
      ffi = VvcFrameFieldInfo();
      ffi.present = true;
      ffi.fieldPic = r.f();
      if (ffi.fieldPic) {
        ffi.bottomField = r.f();
        ffi.pairingIndicated = r.f();
        if (ffi.pairingIndicated) ffi.pairedWithNextField = r.f();
      } else {
        ffi.displayFieldsFromFrame = r.f();
        if (ffi.displayFieldsFromFrame) ffi.topFieldFirst = r.f();
        ffi.displayElementalPeriodsMinus1 = r.ui(8);
      }
      ffi.sourceScanType = r.ui(2);
      ffi.duplicate = r.f();
      f = ffi.toJson();
      break;
    }
    case 203:
      out->subpictureLevelInfo = true;
      f.set("sli_num_ref_levels_minus1", r.ui(3));
      break;
    case 3:
      break;
    default:
      if (size > 0) f.set("payload_hex", toHex(p, size < 32 ? size : 32) + (size > 32 ? "..." : ""));
      f.set("note", "payload not parsed");
      return;
  }
  if (r.br.overrun()) f.set("truncated", true);
}

}  // namespace

bool parseVvcSei(const uint8_t* rbsp, size_t size, bool prefix, VvcSei* out, const VvcSeiContext* ctx) {
  if (!out || !rbsp) return false;
  size_t pos = 0;
  bool ok = true;
  int guard = 0;
  while (pos < size && ++guard < 1024) {
    // more_rbsp_data(): stop at the rbsp_trailing_bits
    if (rbsp[pos] == 0x80) {
      bool rest = false;
      for (size_t k = pos + 1; k < size; ++k)
        if (rbsp[k] != 0) {
          rest = true;
          break;
        }
      if (!rest) break;
    }
    uint32_t payloadType = 0;
    while (pos < size && rbsp[pos] == 0xFF) {
      payloadType += 255;
      ++pos;
    }
    if (pos >= size) {
      ok = false;
      break;
    }
    payloadType += rbsp[pos++];
    uint32_t payloadSize = 0;
    while (pos < size && rbsp[pos] == 0xFF) {
      payloadSize += 255;
      ++pos;
    }
    if (pos >= size) {
      ok = false;
      break;
    }
    payloadSize += rbsp[pos++];
    VvcSeiMessage msg;
    msg.payloadType = int(payloadType);
    msg.payloadSize = payloadSize;
    msg.prefix = prefix;
    msg.name = vvcSeiPayloadTypeName(int(payloadType), prefix);
    size_t avail = size - pos;
    bool truncated = payloadSize > avail;
    size_t n = truncated ? avail : size_t(payloadSize);
    parseSeiPayload(int(payloadType), prefix, rbsp + pos, n, ctx, out, &msg);
    if (truncated) {
      msg.fields.set("truncated", true);
      ok = false;
    }
    out->messages.push_back(std::move(msg));
    pos += n;
    if (truncated) break;
  }
  return ok;
}

// ---------------------------------------------------------------- picture unit / access unit assembly

struct VvcParser::AuState {
  VvcPicture pic;
  int64_t firstOffset = -1;
  bool hasVcl = false;
  bool havePh = false;  // PH_NUT received for this picture
  int qpMin = INT_MAX, qpMax = INT_MIN;
  double qpSum = 0;
  int qpCount = 0;

  void addNal(const NalUnit& nal) {
    int64_t start = nal.streamOffset >= 0 ? nal.streamOffset - nal.startCodeLen : -1;
    if (firstOffset < 0 && start >= 0) firstOffset = start;
    pic.info.sizeBytes += int64_t(nal.rawSize) + nal.startCodeLen;
    pic.info.nalCount++;
    pic.nalTypes.push_back(nal.type);
  }
};

VvcParser::VvcParser() = default;
VvcParser::~VvcParser() = default;

void VvcParser::reset() {
  vps_.clear();
  sps_.clear();
  pps_.clear();
  aps_.clear();
  dci_ = VvcDci();
  opi_ = VvcOpi();
  lastAud_ = VvcAud();
  lastSei_ = VvcSei();
  lastBp_ = VvcBufferingPeriod();
  lastPh_ = VvcPictureHeader();
  lastSlice_ = VvcSliceHeader();
  haveLastSlice_ = false;
  activeSpsId_ = activePpsId_ = -1;
  baseLayerId_ = -1;
  encoderInfo_ = EncoderInfo();
  au_.reset();
  prefix_.reset();
  pictures_.clear();
  parseErrors_ = 0;
  pictureCount_ = 0;
  nalCount_ = 0;
  lastError_.clear();
  havePrevTid0_ = false;
  prevTid0PocLsb_ = prevTid0PocMsb_ = 0;
  firstPictureInSequence_ = true;
}

const VvcSps* VvcParser::sps(int id) const {
  auto it = sps_.find(id);
  return it == sps_.end() ? nullptr : &it->second;
}
const VvcPps* VvcParser::pps(int id) const {
  auto it = pps_.find(id);
  return it == pps_.end() ? nullptr : &it->second;
}
const VvcVps* VvcParser::vps(int id) const {
  auto it = vps_.find(id);
  return it == vps_.end() ? nullptr : &it->second;
}
const VvcAps* VvcParser::aps(int type, int id) const {
  auto it = aps_.find(type * 32 + id);
  return it == aps_.end() ? nullptr : &it->second;
}
const VvcSps* VvcParser::activeSps() const {
  if (activeSpsId_ >= 0) {
    const VvcSps* s = sps(activeSpsId_);
    if (s) return s;
  }
  return sps_.empty() ? nullptr : &sps_.begin()->second;
}
const VvcPps* VvcParser::activePps() const {
  if (activePpsId_ >= 0) {
    const VvcPps* p = pps(activePpsId_);
    if (p) return p;
  }
  return pps_.empty() ? nullptr : &pps_.begin()->second;
}

void VvcParser::error(const std::string& msg) {
  ++parseErrors_;
  lastError_ = msg;
  AuState* a = au_ ? au_.get() : prefix_.get();
  if (a) {
    a->pic.info.parseErrors++;
    a->pic.info.lastError = msg;
    a->pic.info.flags |= kPicParseError;
  }
}

void VvcParser::addNalToPrefix(const NalUnit& nal) {
  if (!prefix_) prefix_.reset(new AuState());
  prefix_->addNal(nal);
}

void VvcParser::addNalToAu(const NalUnit& nal) {
  if (au_) au_->addNal(nal);
  else addNalToPrefix(nal);
}

void VvcParser::deriveSliceSubpics(VvcPps* p, const VvcSps& s) const { deriveVvcPpsWithSps(p, s); }

void VvcParser::onSps(const VvcSps& s) {
  // re-derive the SPS dependent parts of the PPSs that reference this SPS
  for (auto& kv : pps_)
    if (kv.second.spsId == s.spsId) deriveSliceSubpics(&kv.second, s);
}

void VvcParser::startAu(const NalUnit& nal, const VvcSliceHeader& sh) {
  std::unique_ptr<AuState> a = prefix_ ? std::move(prefix_) : std::unique_ptr<AuState>(new AuState());
  prefix_.reset();
  a->hasVcl = true;
  VvcPicture& pic = a->pic;
  const int t = nal.type;
  if (sh.pictureHeaderInSliceHeader && sh.ph.valid) pic.ph = sh.ph;
  pic.spsId = sh.spsId;
  pic.ppsId = sh.ppsId;
  pic.firstVclNalType = t;
  pic.layerId = nal.layerId;
  pic.info.temporalId = nal.temporalId;
  const bool idr = t == kVvcNalIdrWRadl || t == kVvcNalIdrNLp;
  const bool cra = t == kVvcNalCra;
  pic.gdr = t == kVvcNalGdr;
  pic.irap = idr || cra;
  pic.noOutputBeforeRecovery = idr || ((cra || pic.gdr) && firstPictureInSequence_);
  pic.clvsStart = (pic.irap || pic.gdr) && pic.noOutputBeforeRecovery;
  const VvcSps* s = sps(sh.spsId);
  const VvcPps* p = pps(sh.ppsId);
  if (pic.ph.valid && s) {
    // PicOrderCntVal (8.3.1)
    const int32_t maxLsb = int32_t(1) << s->log2MaxPicOrderCntLsb();
    const int32_t lsb = pic.ph.picOrderCntLsb;
    int32_t msb = 0;
    if (pic.ph.pocMsbCyclePresent) {
      msb = pic.ph.pocMsbCycleVal * maxLsb;
    } else if (pic.clvsStart || !havePrevTid0_) {
      msb = 0;
    } else if (lsb < prevTid0PocLsb_ && (prevTid0PocLsb_ - lsb) >= maxLsb / 2) {
      msb = prevTid0PocMsb_ + maxLsb;
    } else if (lsb > prevTid0PocLsb_ && (lsb - prevTid0PocLsb_) > maxLsb / 2) {
      msb = prevTid0PocMsb_ - maxLsb;
    } else {
      msb = prevTid0PocMsb_;
    }
    pic.picOrderCntMsb = msb;
    pic.poc = msb + lsb;
    pic.info.poc = pic.poc;
    pic.info.pocValid = true;
    const bool rasl = t == kVvcNalRasl, radl = t == kVvcNalRadl;
    if (nal.temporalId == 0 && !rasl && !radl && !pic.ph.nonRefPic) {
      prevTid0PocLsb_ = lsb;
      prevTid0PocMsb_ = msb;
      havePrevTid0_ = true;
    }
  }
  if (pic.irap || pic.gdr) firstPictureInSequence_ = false;
  if (s && p) {
    pic.info.width = p->croppedWidth(*s);
    pic.info.height = p->croppedHeight(*s);
  } else if (s) {
    pic.info.width = s->croppedWidth();
    pic.info.height = s->croppedHeight();
  }
  au_ = std::move(a);
}

void VvcParser::finishAu() {
  if (!au_) return;
  std::unique_ptr<AuState> a = std::move(au_);
  VvcPicture& pic = a->pic;
  PictureInfo& info = pic.info;
  info.byteOffset = a->firstOffset;
  bool anyB = false, anyP = false, allI = true, anyValid = false;
  for (const auto& sl : pic.slices) {
    if (!sl.valid) continue;
    anyValid = true;
    if (sl.sliceType == 0) anyB = true;
    if (sl.sliceType == 1) anyP = true;
    if (sl.sliceType != 2) allI = false;
  }
  if (!anyValid) info.type = mats::PictureType::Unknown;
  else if (allI) info.type = mats::PictureType::I;
  else if (anyB) info.type = mats::PictureType::B;
  else if (anyP) info.type = mats::PictureType::P;
  info.sliceCount = int(pic.slices.size());
  const int t = pic.firstVclNalType;
  const bool idr = t == kVvcNalIdrWRadl || t == kVvcNalIdrNLp;
  const bool cra = t == kVvcNalCra;
  info.isIrap = pic.irap || pic.gdr;
  info.isKeyFrame = pic.irap || pic.gdr;
  info.isReference = !(pic.ph.valid && pic.ph.nonRefPic);
  if (idr) info.flags |= kPicIdr | kPicClosedGopStart;
  if (cra) info.flags |= kPicCra;
  if (pic.gdr) info.flags |= kPicGdr;
  if (t == kVvcNalRasl) info.flags |= kPicRasl;
  if (t == kVvcNalRadl) info.flags |= kPicRadl;
  if (!info.isReference) info.flags |= kPicSubLayerNonRef;
  if ((pic.irap || pic.gdr) && !pic.slices.empty() && pic.slices.front().noOutputOfPriorPics)
    info.flags |= kPicNoOutputOfPriorPics;
  if (a->qpCount > 0) {
    info.qpMin = a->qpMin;
    info.qpMax = a->qpMax;
    info.qpAvg = a->qpSum / a->qpCount;
  }
  const VvcPps* p = pps(pic.ppsId);
  info.tileCount = p ? p->numTilesInPic() : 1;
  info.hasSei = !pic.sei.messages.empty();
  info.hasPicTiming = pic.sei.picTiming;
  info.hasCcData = pic.sei.hasCcData();
  info.ccPairCount = pic.sei.ccPairCount();
  info.hasHdrMetadata = pic.sei.hasHdrMetadata();
  info.hasRecoveryPointSei = pic.sei.recoveryPoint;
  if (pic.sei.recoveryPoint) info.flags |= kPicRecoveryPoint;
  const VvcSps* s = sps(pic.spsId);
  if (pic.sei.frameFieldInfo.present) {
    const VvcFrameFieldInfo& f = pic.sei.frameFieldInfo;
    if (f.fieldPic) info.fieldStructure = f.bottomField ? FieldStructure::BottomField : FieldStructure::TopField;
    else if (f.displayFieldsFromFrame && f.topFieldFirst) info.flags |= kPicTopFieldFirst;
  } else if (s && s->fieldSeq && info.pocValid) {
    info.fieldStructure = (pic.poc % 2 == 0) ? FieldStructure::TopField : FieldStructure::BottomField;
  }
  info.codecTypeName = t >= 0 ? nalTypeName(NalCodec::VVC, t) : "?";
  if (pic.mixedNalTypes) info.codecTypeName += " (mixed NAL types)";
  if (pic.gdr && pic.ph.valid) info.codecTypeName += strf(" (recovery_poc_cnt %d)", pic.ph.recoveryPocCnt);
  if (pic.sei.encoder.present && (!encoderInfo_.present || !pic.sei.encoder.options.empty())) encoderInfo_ = pic.sei.encoder;
  if (info.hasSei) lastSei_ = pic.sei;
  if (pic.ph.valid) lastPh_ = pic.ph;
  pictures_.push_back(std::move(pic));
  ++pictureCount_;
}

void VvcParser::feedNal(const NalUnit& nal) {
  ++nalCount_;
  if (nal.type < 0) {
    error("invalid NAL unit header");
    return;
  }
  if (nal.forbiddenZeroBit) error("forbidden_zero_bit set");
  const int t = nal.type;
  const bool vcl = t >= 0 && t <= 11;
  if (vcl && (baseLayerId_ < 0 || nal.layerId < baseLayerId_)) baseLayerId_ = nal.layerId;
  const bool otherLayer = baseLayerId_ >= 0 && nal.layerId > baseLayerId_;
  const uint8_t* rb = nal.rbsp.data();
  const size_t rbSize = nal.rbsp.size();

  if (!vcl) {
    // 7.4.2.4.3 / 7.4.2.4.4: these NAL units following the last VCL NAL unit of a picture start a new PU / AU
    const bool layerAgnostic = t == kVvcNalAud || t == kVvcNalOpi || t == kVvcNalDci || t == kVvcNalVps || t == kVvcNalEob;
    const bool startsPu = t == kVvcNalOpi || t == kVvcNalDci || t == kVvcNalVps || t == kVvcNalSps || t == kVvcNalPps ||
                          t == kVvcNalPrefixAps || t == kVvcNalPh || t == kVvcNalAud || t == kVvcNalPrefixSei ||
                          t == 26 || t == 28 || t == 29;
    if (startsPu && au_ && (!otherLayer || layerAgnostic)) finishAu();
    switch (t) {
      case kVvcNalEos:
      case kVvcNalEob: {
        if (au_) {
          au_->addNal(nal);
          au_->pic.hasEos = true;
          finishAu();
        } else {
          addNalToPrefix(nal);
        }
        if (t == kVvcNalEob || !otherLayer) firstPictureInSequence_ = true;
        return;
      }
      case kVvcNalOpi: {
        addNalToAu(nal);
        VvcOpi o;
        if (parseVvcOpi(rb, rbSize, &o)) opi_ = o;
        else error("OPI parse failed");
        return;
      }
      case kVvcNalDci: {
        addNalToAu(nal);
        VvcDci d;
        if (parseVvcDci(rb, rbSize, &d)) dci_ = d;
        else error("DCI parse failed");
        return;
      }
      case kVvcNalVps: {
        addNalToAu(nal);
        VvcVps v;
        bool ok = parseVvcVps(rb, rbSize, &v);
        if (v.valid) vps_[v.vpsId] = v;
        if (!ok) error(v.valid ? "VPS partially parsed" : "VPS parse failed");
        return;
      }
      case kVvcNalSps: {
        addNalToAu(nal);
        VvcSps s;
        bool ok = parseVvcSps(rb, rbSize, &s);
        if (ok) {
          s.layerId = nal.layerId;
          sps_[s.spsId] = s;
          onSps(s);
          if (!s.trailingBitsOk) error("SPS: rbsp_trailing_bits not at the expected position");
        } else {
          error("SPS parse failed");
        }
        return;
      }
      case kVvcNalPps: {
        addNalToAu(nal);
        VvcPps p;
        bool ok = parseVvcPps(rb, rbSize, &p);
        if (ok) {
          p.layerId = nal.layerId;
          const VvcSps* s = sps(p.spsId);
          if (s) deriveSliceSubpics(&p, *s);
          pps_[p.ppsId] = p;
        } else {
          error("PPS parse failed");
        }
        return;
      }
      case kVvcNalPrefixAps:
      case kVvcNalSuffixAps: {
        addNalToAu(nal);
        VvcAps ap;
        ap.prefix = t == kVvcNalPrefixAps;
        if (parseVvcAps(rb, rbSize, &ap)) aps_[ap.apsParamsType * 32 + ap.apsId] = ap;
        else error("APS parse failed");
        AuState* a = au_ ? au_.get() : prefix_.get();
        if (a) a->pic.apsCount++;
        return;
      }
      case kVvcNalPh: {
        addNalToAu(nal);
        if (otherLayer) return;
        AuState* a = au_ ? au_.get() : prefix_.get();
        VvcPictureHeader ph;
        bool ok = parseVvcPictureHeader(rb, rbSize, *this, &ph);
        if (!ph.valid) {
          error(pps(ph.ppsId) ? "picture header parse failed" : "picture header references an unknown PPS/SPS");
        } else if (!ok) {
          error("picture header: rbsp_trailing_bits not at the expected position");
        }
        if (a) {
          a->pic.ph = ph;
          a->havePh = ph.valid;
          a->pic.hasPhNal = true;
        }
        return;
      }
      case kVvcNalAud: {
        addNalToAu(nal);
        VvcAud aud;
        if (parseVvcAud(rb, rbSize, &aud)) {
          lastAud_ = aud;
          AuState* a = au_ ? au_.get() : prefix_.get();
          if (a) {
            a->pic.hasAud = true;
            a->pic.audPicType = aud.picType;
          }
        } else {
          error("AUD parse failed");
        }
        return;
      }
      case kVvcNalPrefixSei:
      case kVvcNalSuffixSei: {
        addNalToAu(nal);
        VvcSei sei;
        VvcSeiContext ctx;
        ctx.bp = lastBp_.present ? &lastBp_ : nullptr;
        ctx.temporalId = nal.temporalId;
        bool prefixSei = t == kVvcNalPrefixSei;
        if (!parseVvcSei(rb, rbSize, prefixSei, &sei, &ctx))
          error(prefixSei ? "prefix SEI malformed/truncated" : "suffix SEI malformed/truncated");
        if (sei.bufferingPeriod) lastBp_ = sei.bp;
        if (sei.encoder.present) encoderInfo_ = sei.encoder;
        AuState* a = au_ ? au_.get() : prefix_.get();
        if (a) a->pic.sei.merge(sei);
        return;
      }
      default:
        // FD, reserved and unspecified non-VCL NAL units
        addNalToAu(nal);
        return;
    }
  }

  // ---- VCL
  if (otherLayer) {
    addNalToAu(nal);
    AuState* a = au_ ? au_.get() : prefix_.get();
    if (a) a->pic.otherLayerNalCount++;
    return;
  }
  if (t >= 4 && t <= 6) {  // RSV_VCL_4..6 / RSV_IRAP_11 handled below as opaque
    addNalToAu(nal);
    error(strf("reserved VCL NAL unit type %d", t));
    return;
  }
  if (t == 11) {
    addNalToAu(nal);
    error("reserved IRAP VCL NAL unit type 11");
    return;
  }
  const bool phPending = prefix_ && prefix_->havePh;
  const VvcPictureHeader* phNal = phPending ? &prefix_->pic.ph : ((au_ && au_->pic.hasPhNal) ? &au_->pic.ph : nullptr);
  VvcSliceHeader sh;
  bool complete = parseVvcSliceHeader(rb, rbSize, t, *this, phNal, &sh);
  bool newPicture = !au_ || phPending || sh.pictureHeaderInSliceHeader;
  if (newPicture) {
    finishAu();
    startAu(nal, sh);
  }
  au_->addNal(nal);
  VvcPicture& pic = au_->pic;
  if (!pic.slices.empty() && t != pic.firstVclNalType) pic.mixedNalTypes = true;
  pic.slices.push_back(sh);
  if (!sh.valid) {
    if (!phNal && !sh.pictureHeaderInSliceHeader) error("slice without picture header (PH_NUT missing)");
    else if (!pps(sh.ppsId)) error("slice references an unknown PPS/SPS");
    else error("slice header parse failed");
    return;
  }
  if (!complete) {
    if (!sh.entryPointsKnown) error("slice header: slice geometry unknown, entry points not parsed");
    else error("slice header: byte_alignment() mismatch (header syntax inconsistent)");
  }
  activePpsId_ = sh.ppsId;
  activeSpsId_ = sh.spsId;
  au_->qpMin = std::min(au_->qpMin, sh.sliceQpY);
  au_->qpMax = std::max(au_->qpMax, sh.sliceQpY);
  au_->qpSum += sh.sliceQpY;
  au_->qpCount++;
  lastSlice_ = sh;
  haveLastSlice_ = true;
}

void VvcParser::flush() {
  finishAu();
  if (prefix_ && prefix_->pic.info.nalCount > 0 && !pictures_.empty()) {
    pictures_.back().info.sizeBytes += prefix_->pic.info.sizeBytes;
    pictures_.back().info.nalCount += prefix_->pic.info.nalCount;
    for (int nt : prefix_->pic.nalTypes) pictures_.back().nalTypes.push_back(nt);
  }
  prefix_.reset();
}

bool VvcParser::popPicture(VvcPicture* out) {
  if (pictures_.empty()) return false;
  if (out) *out = std::move(pictures_.front());
  pictures_.pop_front();
  return true;
}

// ---------------------------------------------------------------- summaries

double VvcParser::frameRate() const {
  const VvcSps* s = activeSps();
  if (s && s->frameRate() > 0) return s->frameRate();
  if (s) {
    const VvcVps* v = vps(s->vpsId);
    if (v && v->timingHrdParamsPresent) return v->timingHrd.frameRate();
  }
  for (const auto& kv : vps_)
    if (kv.second.timingHrdParamsPresent && kv.second.timingHrd.frameRate() > 0) return kv.second.timingHrd.frameRate();
  return 0.0;
}

int VvcParser::width() const {
  const VvcSps* s = activeSps();
  const VvcPps* p = activePps();
  if (s && p && p->spsId == s->spsId) return p->croppedWidth(*s);
  return s ? s->croppedWidth() : 0;
}

int VvcParser::height() const {
  const VvcSps* s = activeSps();
  const VvcPps* p = activePps();
  if (s && p && p->spsId == s->spsId) return p->croppedHeight(*s);
  return s ? s->croppedHeight() : 0;
}

Json VvcParser::headersJson() const {
  Json j = Json::object();
  if (opi_.valid) j.set("opi", opi_.toJson());
  if (dci_.valid) j.set("dci", dci_.toJson());
  Json a = Json::array();
  for (const auto& kv : vps_) a.push_back(kv.second.toJson());
  j.set("vps", a);
  Json b = Json::array();
  for (const auto& kv : sps_) b.push_back(kv.second.toJson());
  j.set("sps", b);
  Json c = Json::array();
  for (const auto& kv : pps_) c.push_back(kv.second.toJson());
  j.set("pps", c);
  Json d = Json::array();
  for (const auto& kv : aps_) d.push_back(kv.second.toJson());
  j.set("aps", d);
  if (lastAud_.valid) j.set("last_aud", lastAud_.toJson());
  if (!lastSei_.messages.empty()) j.set("sei", lastSei_.toJson());
  if (lastPh_.valid) j.set("last_picture_header", lastPh_.toJson());
  if (haveLastSlice_) j.set("last_slice_header", lastSlice_.toJson());
  if (encoderInfo_.present) j.set("encoder", encoderInfo_.toJson());
  return j;
}

void VvcParser::encoderParameters(NameValueList* out) const {
  if (!out) return;
  const VvcSps* s = activeSps();
  const VvcPps* p = activePps();
  if (!s) {
    addParam(*out, "SPS", "not found");
    return;
  }
  auto onOff = [](bool b) { return std::string(b ? "enabled" : "disabled"); };
  if (s->ptlDpbHrdParamsPresent) {
    addParam(*out, "Profile", strf("%s (general_profile_idc %d)", s->ptl.profileName().c_str(), s->ptl.generalProfileIdc));
    addParam(*out, "Tier / Level", strf("%s @ L%s", s->ptl.tierName(), s->ptl.levelString().c_str()));
    if (!s->ptl.subProfiles.empty()) addParam(*out, "Sub-profiles", strf("%d", int(s->ptl.subProfiles.size())));
    if (s->ptl.frameOnlyConstraint) addParam(*out, "Frame only constraint", "yes");
    if (s->ptl.gci.present) {
      const VvcGeneralConstraintsInfo& g = s->ptl.gci;
      std::string gc = strf("max bit depth %d, max chroma %s", 16 - g.sixteenMinusMaxBitDepthIdc,
                            chromaFormatName(3 - g.threeMinusMaxChromaFormatIdc));
      if (g.intraOnlyConstraint) gc += ", intra only";
      if (g.oneSlicePerPic) gc += ", one slice per picture";
      if (g.picHeaderInSliceHeader) gc += ", PH in slice header";
      addParam(*out, "General constraints", gc);
    }
  } else {
    addParam(*out, "Profile", "not signalled in SPS (sps_ptl_dpb_hrd_params_present_flag = 0)");
  }
  int w = width(), h = height();
  addParam(*out, "Resolution", strf("%dx%d (coded max %ux%u)", w, h, s->picWidthMaxInLumaSamples, s->picHeightMaxInLumaSamples));
  addParam(*out, "Chroma format", chromaFormatName(s->chromaFormatIdc));
  addParam(*out, "Bit depth", strf("%d", s->bitDepth()));
  double fps = frameRate();
  if (fps > 0) addParam(*out, "Frame rate", strf("%s fps (%s timing HRD)", fpsString(fps).c_str(), s->frameRate() > 0 ? "SPS" : "VPS"));
  else addParam(*out, "Frame rate", "not signalled");
  if (s->vuiParametersPresent) {
    const VvcVui& v = s->vui;
    std::string scan = v.progressiveSource && !v.interlacedSource ? "progressive"
                       : (v.interlacedSource && !v.progressiveSource ? "interlaced" : "unspecified");
    if (s->fieldSeq) scan += " (sps_field_seq_flag=1: field coded)";
    addParam(*out, "Source scan", scan);
    Rational sar = v.sar();
    if (sar.valid() && w > 0 && h > 0) {
      Rational dar = reduceRational(uint64_t(w) * sar.num, uint64_t(h) * sar.den);
      addParam(*out, "Sample aspect ratio", strf("%u:%u (DAR %u:%u)", sar.num, sar.den, dar.num, dar.den));
    }
    if (v.colourDescriptionPresent) addParam(*out, "Colour", v.colour.summary());
    if (v.chromaLocInfoPresent) addParam(*out, "Chroma sample location", chromaSampleLocName(v.chromaSampleLocTypeFrame));
  } else {
    addParam(*out, "VUI", "absent");
    if (s->fieldSeq) addParam(*out, "Source scan", "field coded (sps_field_seq_flag=1)");
  }
  if (s->timingHrdParamsPresent && (s->timingHrd.nalHrdParamsPresent || s->timingHrd.vclHrdParamsPresent)) {
    const HrdParameters& hp = s->timingHrd.nalHrdParamsPresent ? s->timingHrd.nalHrd : s->timingHrd.vclHrd;
    addParam(*out, "HRD", strf("%s, max bitrate %.0f kbit/s, CPB %.0f kbit%s", hp.isCbr() ? "CBR" : "VBR",
                              double(hp.bitRateBps()) / 1000.0, double(hp.cpbSizeBits()) / 1000.0,
                              s->timingHrd.duHrdParamsPresent ? ", DU HRD" : ""));
  }
  if (lastSei_.mdcv.present) addParam(*out, "Mastering display (SMPTE ST 2086)", lastSei_.mdcv.summary());
  if (lastSei_.cll.present)
    addParam(*out, "Content light level", strf("MaxCLL %d cd/m2, MaxFALL %d cd/m2", lastSei_.cll.maxContentLightLevel,
                                               lastSei_.cll.maxPicAverageLightLevel));
  if (lastSei_.alternativeTransferCharacteristicsPresent)
    addParam(*out, "Alternative transfer", transferCharacteristicsName(lastSei_.preferredTransferCharacteristics));
  if (lastSei_.decodedPictureHash.present) addParam(*out, "Decoded picture hash SEI", lastSei_.decodedPictureHash.hashTypeName());
  if (!s->dpb.maxDecPicBufferingMinus1.empty()) {
    size_t k = s->dpb.maxDecPicBufferingMinus1.size() - 1;
    addParam(*out, "DPB", strf("max_dec_pic_buffering %d, max_num_reorder_pics %d, max_latency_increase_plus1 %d",
                               s->dpb.maxDecPicBufferingMinus1[k] + 1, s->dpb.maxNumReorderPics[k], s->dpb.maxLatencyIncreasePlus1[k]));
  }
  addParam(*out, "Sub-layers (temporal)", strf("%d", s->maxSublayersMinus1 + 1));
  addParam(*out, "CTU size", strf("%dx%d (min CB %d)", s->ctbSizeY(), s->ctbSizeY(), s->minCbSizeY()));
  addParam(*out, "Max transform size", strf("%d", s->maxTbSizeY()));
  addParam(*out, "Partitioning (MTT depth intra/inter)",
           strf("%d / %d%s%s", s->maxMttHierarchyDepthIntraSliceLuma, s->maxMttHierarchyDepthInterSlice,
                s->qtbttDualTreeIntra ? ", dual tree intra" : "", s->partitionConstraintsOverrideEnabled ? ", PH override allowed" : ""));
  addParam(*out, "Transform skip", s->transformSkipEnabled ? strf("enabled (max %d)", 1 << (s->log2TransformSkipMaxSizeMinus2 + 2)) : "disabled");
  addParam(*out, "MTS", s->mtsEnabled ? strf("enabled (explicit intra %s, inter %s)", s->explicitMtsIntraEnabled ? "on" : "off",
                                             s->explicitMtsInterEnabled ? "on" : "off")
                                      : "disabled");
  addParam(*out, "LFNST", onOff(s->lfnstEnabled));
  addParam(*out, "SBT", onOff(s->sbtEnabled));
  addParam(*out, "BDPCM", onOff(s->bdpcmEnabled));
  addParam(*out, "Joint CbCr", onOff(s->jointCbcrEnabled));
  addParam(*out, "Intra tools", strf("ISP %s, MRL %s, MIP %s, CCLM %s", s->ispEnabled ? "on" : "off", s->mrlEnabled ? "on" : "off",
                                     s->mipEnabled ? "on" : "off", s->cclmEnabled ? "on" : "off"));
  addParam(*out, "IBC / Palette / ACT", strf("%s / %s / %s", s->ibcEnabled ? "on" : "off", s->paletteEnabled ? "on" : "off",
                                             s->actEnabled ? "on" : "off"));
  addParam(*out, "Temporal MVP", s->temporalMvpEnabled ? (s->sbtmvpEnabled ? "enabled (+SbTMVP)" : "enabled") : "disabled");
  addParam(*out, "Inter tools", strf("AMVR %s, BDOF %s, DMVR %s, MMVD %s, SMVD %s, BCW %s, CIIP %s, GPM %s",
                                     s->amvrEnabled ? "on" : "off", s->bdofEnabled ? "on" : "off", s->dmvrEnabled ? "on" : "off",
                                     s->mmvdEnabled ? "on" : "off", s->smvdEnabled ? "on" : "off", s->bcwEnabled ? "on" : "off",
                                     s->ciipEnabled ? "on" : "off", s->gpmEnabled ? "on" : "off"));
  addParam(*out, "Affine", s->affineEnabled ? strf("enabled (%s, PROF %s)", s->sixParamAffineEnabled ? "6-param" : "4-param",
                                                  s->affineProfEnabled ? "on" : "off")
                                            : "disabled");
  addParam(*out, "Max merge candidates", strf("%d", s->maxNumMergeCand()));
  addParam(*out, "SAO", onOff(s->saoEnabled));
  addParam(*out, "ALF / CC-ALF", strf("%s / %s", s->alfEnabled ? "on" : "off", s->ccalfEnabled ? "on" : "off"));
  addParam(*out, "LMCS", onOff(s->lmcsEnabled));
  addParam(*out, "Dependent quantization", onOff(s->depQuantEnabled));
  addParam(*out, "Sign data hiding", onOff(s->signDataHidingEnabled));
  addParam(*out, "Scaling lists", s->explicitScalingListEnabled ? "explicit (APS)" : "flat");
  if (s->ladfEnabled) addParam(*out, "LADF", strf("%d intervals", s->numLadfIntervalsMinus2 + 2));
  if (s->virtualBoundariesEnabled) addParam(*out, "Virtual boundaries", s->virtualBoundariesPresent ? "in SPS" : "in PH");
  addParam(*out, "Weighted prediction", strf("P: %s, B: %s", s->weightedPred ? "on" : "off", s->weightedBipred ? "on" : "off"));
  addParam(*out, "Reference picture lists in SPS", strf("L0 %d / L1 %d%s", s->numRefPicLists[0], s->numRefPicLists[1],
                                                       s->rpl1SameAsRpl0 ? " (L1 same as L0)" : ""));
  addParam(*out, "Long-term reference pictures", onOff(s->longTermRefPics));
  addParam(*out, "Reference picture resampling", s->refPicResamplingEnabled ? (s->resChangeInClvsAllowed ? "enabled (resolution change in CLVS allowed)" : "enabled") : "disabled");
  addParam(*out, "GDR", onOff(s->gdrEnabled));
  addParam(*out, "POC LSB bits", strf("%d", s->log2MaxPicOrderCntLsb()));
  if (s->subpicInfoPresent) addParam(*out, "Subpictures", strf("%d%s", s->numSubpics(), s->independentSubpics ? " (independent)" : ""));
  addParam(*out, "Wavefront parallel processing (WPP)", onOff(s->entropyCodingSyncEnabled));
  addParam(*out, "Entry point offsets", s->entryPointOffsetsPresent ? "present" : "absent");
  if (p) {
    if (p->numTilesInPic() > 1) {
      std::string grid;
      for (size_t i = 0; i < p->colWidth.size(); ++i) grid += strf("%s%d", i ? "," : "", p->colWidth[i]);
      grid += " x ";
      for (size_t i = 0; i < p->rowHeight.size(); ++i) grid += strf("%s%d", i ? "," : "", p->rowHeight[i]);
      addParam(*out, "Tiles", strf("%dx%d (%s CTBs)", p->numTileColumns, p->numTileRows, grid.c_str()));
    } else {
      addParam(*out, "Tiles", "1 (no tiling)");
    }
    if (p->noPicPartition) addParam(*out, "Slices", "1 per picture (pps_no_pic_partition_flag)");
    else if (!p->rectSliceFlag) addParam(*out, "Slices", "raster-scan slices");
    else if (p->singleSlicePerSubpic) addParam(*out, "Slices", "rectangular, one per subpicture");
    else addParam(*out, "Slices", strf("rectangular, %d per picture", p->numSlicesInPicMinus1 + 1));
    addParam(*out, "init_qp", strf("%d", p->initQp()));
    addParam(*out, "CU QP delta", onOff(p->cuQpDeltaEnabled));
    if (p->chromaToolOffsetsPresent) addParam(*out, "Chroma QP offsets", strf("cb %d / cr %d", p->cbQpOffset, p->crQpOffset));
    std::string dbf = !p->deblockingFilterControlPresent ? "enabled (default)"
                      : (p->deblockingFilterDisabled ? "disabled in PPS"
                                                     : strf("enabled (beta %d, tc %d)", p->lumaBetaOffsetDiv2 * 2, p->lumaTcOffsetDiv2 * 2));
    if (p->deblockingFilterOverrideEnabled) dbf += p->dbfInfoInPh ? ", PH override" : ", slice override allowed";
    addParam(*out, "Deblocking", dbf);
    addParam(*out, "Default ref idx active", strf("L0 %d / L1 %d", p->numRefIdxDefaultActiveMinus1[0] + 1, p->numRefIdxDefaultActiveMinus1[1] + 1));
    std::string inPh;
    if (p->rplInfoInPh) inPh += "RPL ";
    if (p->saoInfoInPh) inPh += "SAO ";
    if (p->alfInfoInPh) inPh += "ALF ";
    if (p->wpInfoInPh) inPh += "WP ";
    if (p->qpDeltaInfoInPh) inPh += "QP ";
    if (p->dbfInfoInPh) inPh += "DBF ";
    addParam(*out, "Tool info in picture header", inPh.empty() ? "none (slice level)" : trim(inPh));
  }
  if (lastPh_.valid || haveLastSlice_)
    addParam(*out, "Picture header", haveLastSlice_ && lastSlice_.pictureHeaderInSliceHeader ? "in slice header" : "PH NAL unit");
  int alf = 0, lmcs = 0, sl = 0;
  for (const auto& kv : aps_) {
    if (kv.second.apsParamsType == 0) ++alf;
    else if (kv.second.apsParamsType == 1) ++lmcs;
    else if (kv.second.apsParamsType == 2) ++sl;
  }
  addParam(*out, "Parameter sets", strf("%d VPS, %d SPS, %d PPS, APS: %d ALF / %d LMCS / %d scaling%s%s", int(vps_.size()),
                                        int(sps_.size()), int(pps_.size()), alf, lmcs, sl, dci_.valid ? ", DCI" : "",
                                        opi_.valid ? ", OPI" : ""));
}

}  // namespace codec
}  // namespace mats
