// HEVC syntax tracing (ITU-T H.265 7.3): NAL header, VPS, SPS, PPS (+PTL, HRD, VUI, scaling lists,
// st_ref_pic_set, range extensions), SEI, AUD and slice segment headers down to byte_alignment().
#include "SyntaxTraceContext.h"
#include "mats/codec/Nal.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {
namespace trace {

namespace {

const char* kProfileNames[] = {"", "Main", "Main 10", "Main Still Picture", "Format Range Extensions", "High Throughput",
                               "Multiview Main", "Scalable Main", "3D Main", "Screen Content Coding", "Scalable Format Range Extensions",
                               "High Throughput Screen Content Coding"};

void profileTierLevel(TraceReader& r, bool profilePresent, int maxSubLayersMinus1) {
  Scope sc(r, strf("profile_tier_level( %d, %d )", profilePresent ? 1 : 0, maxSubLayersMinus1));
  if (profilePresent) {
    r.u(2, "general_profile_space");
    r.flag("general_tier_flag");
    r.annotate(r.last()->numeric ? "High" : "Main");
    uint32_t profile = r.u(5, "general_profile_idc");
    if (profile < 12) r.annotate(kProfileNames[profile]);
    bool compat[32];
    for (int j = 0; j < 32; ++j) compat[j] = r.flag(idx("general_profile_compatibility_flag", j));
    r.flag("general_progressive_source_flag");
    r.flag("general_interlaced_source_flag");
    r.flag("general_non_packed_constraint_flag");
    r.flag("general_frame_only_constraint_flag");
    auto isP = [&](int p) { return int(profile) == p || compat[p]; };
    if (isP(4) || isP(5) || isP(6) || isP(7) || isP(8) || isP(9) || isP(10) || isP(11)) {
      r.flag("general_max_12bit_constraint_flag");
      r.flag("general_max_10bit_constraint_flag");
      r.flag("general_max_8bit_constraint_flag");
      r.flag("general_max_422chroma_constraint_flag");
      r.flag("general_max_420chroma_constraint_flag");
      r.flag("general_max_monochrome_constraint_flag");
      r.flag("general_intra_constraint_flag");
      r.flag("general_one_picture_only_constraint_flag");
      r.flag("general_lower_bit_rate_constraint_flag");
      if (isP(5) || isP(9) || isP(10) || isP(11)) {
        r.flag("general_max_14bit_constraint_flag");
        r.u64(33, "general_reserved_zero_33bits");
      } else {
        r.u64(34, "general_reserved_zero_34bits");
      }
    } else if (isP(2)) {
      r.u(7, "general_reserved_zero_7bits");
      r.flag("general_one_picture_only_constraint_flag");
      r.u64(35, "general_reserved_zero_35bits");
    } else {
      r.u64(43, "general_reserved_zero_43bits");
    }
    if (isP(1) || isP(2) || isP(3) || isP(4) || isP(5) || isP(9) || isP(11)) r.flag("general_inbld_flag");
    else r.flag("general_reserved_zero_bit");
  }
  uint32_t level = r.u(8, "general_level_idc");
  r.annotate(hevcLevelString(int(level)));
  std::vector<bool> pp(size_t(std::max(0, maxSubLayersMinus1))), lp(size_t(std::max(0, maxSubLayersMinus1)));
  for (int i = 0; i < maxSubLayersMinus1; ++i) {
    pp[size_t(i)] = r.flag(idx("sub_layer_profile_present_flag", i));
    lp[size_t(i)] = r.flag(idx("sub_layer_level_present_flag", i));
  }
  if (maxSubLayersMinus1 > 0)
    for (int i = maxSubLayersMinus1; i < 8; ++i) r.u(2, idx("reserved_zero_2bits", i));
  for (int i = 0; i < maxSubLayersMinus1; ++i) {
    if (pp[size_t(i)]) {
      r.u(2, idx("sub_layer_profile_space", i));
      r.flag(idx("sub_layer_tier_flag", i));
      r.u(5, idx("sub_layer_profile_idc", i));
      r.u(32, idx("sub_layer_profile_compatibility_flags", i));
      r.flag(idx("sub_layer_progressive_source_flag", i));
      r.flag(idx("sub_layer_interlaced_source_flag", i));
      r.flag(idx("sub_layer_non_packed_constraint_flag", i));
      r.flag(idx("sub_layer_frame_only_constraint_flag", i));
      r.u64(43, idx("sub_layer_constraint_bits", i));
      r.flag(idx("sub_layer_inbld_or_reserved_flag", i));
    }
    if (lp[size_t(i)]) r.u(8, idx("sub_layer_level_idc", i));
  }
}

void subLayerHrd(TraceReader& r, int sub, int cpbCnt, bool subPic, const char* kind) {
  Scope sc(r, strf("sub_layer_hrd_parameters( %d ) { %s }", sub, kind));
  for (int i = 0; i < cpbCnt && i < 32; ++i) {
    r.ue(idx("bit_rate_value_minus1", i));
    r.ue(idx("cpb_size_value_minus1", i));
    if (subPic) {
      r.ue(idx("cpb_size_du_value_minus1", i));
      r.ue(idx("bit_rate_du_value_minus1", i));
    }
    r.flag(idx("cbr_flag", i));
  }
}

void hrdParameters(TraceReader& r, bool common, int maxSubLayersMinus1) {
  Scope sc(r, strf("hrd_parameters( %d, %d )", common ? 1 : 0, maxSubLayersMinus1));
  bool nal = false, vcl = false, subPic = false;
  if (common) {
    nal = r.flag("nal_hrd_parameters_present_flag");
    vcl = r.flag("vcl_hrd_parameters_present_flag");
    if (nal || vcl) {
      subPic = r.flag("sub_pic_hrd_params_present_flag");
      if (subPic) {
        r.u(8, "tick_divisor_minus2");
        r.u(5, "du_cpb_removal_delay_increment_length_minus1");
        r.flag("sub_pic_cpb_params_in_pic_timing_sei_flag");
        r.u(5, "dpb_output_delay_du_length_minus1");
      }
      r.u(4, "bit_rate_scale");
      r.u(4, "cpb_size_scale");
      if (subPic) r.u(4, "cpb_size_du_scale");
      r.u(5, "initial_cpb_removal_delay_length_minus1");
      r.u(5, "au_cpb_removal_delay_length_minus1");
      r.u(5, "dpb_output_delay_length_minus1");
    }
  }
  for (int i = 0; i <= maxSubLayersMinus1 && !r.failed(); ++i) {
    bool general = r.flag(idx("fixed_pic_rate_general_flag", i));
    bool withinCvs = true;
    if (!general) withinCvs = r.flag(idx("fixed_pic_rate_within_cvs_flag", i));
    bool lowDelay = false;
    if (withinCvs) r.ue(idx("elemental_duration_in_tc_minus1", i));
    else lowDelay = r.flag(idx("low_delay_hrd_flag", i));
    int cpbCnt = 1;
    if (!lowDelay) cpbCnt = int(r.ue(idx("cpb_cnt_minus1", i))) + 1;
    if (nal) subLayerHrd(r, i, cpbCnt, subPic, "NAL");
    if (vcl) subLayerHrd(r, i, cpbCnt, subPic, "VCL");
  }
}

void scalingListData(TraceReader& r) {
  Scope sc(r, "scaling_list_data()");
  for (int sizeId = 0; sizeId < 4; ++sizeId) {
    for (int matrixId = 0; matrixId < 6; matrixId += (sizeId == 3) ? 3 : 1) {
      if (!r.flag(idx2("scaling_list_pred_mode_flag", sizeId, matrixId))) {
        r.ue(idx2("scaling_list_pred_matrix_id_delta", sizeId, matrixId));
      } else {
        int coefNum = std::min(64, 1 << (4 + (sizeId << 1)));
        if (sizeId > 1) r.se(idx2("scaling_list_dc_coef_minus8", sizeId - 2, matrixId));
        for (int i = 0; i < coefNum && !r.failed(); ++i) r.se(idx3("scaling_list_delta_coef", sizeId, matrixId, i));
      }
    }
  }
}

// st_ref_pic_set(); `sets` holds the already derived sets (SPS list) for inter RPS prediction; the derived
// set is appended to *derived when not null.
void stRefPicSet(TraceReader& r, int stRpsIdx, int numSets, const std::vector<HevcShortTermRps>& sets,
                 HevcShortTermRps* derived) {
  Scope sc(r, strf("st_ref_pic_set( %d )", stRpsIdx));
  HevcShortTermRps out;
  bool inter = false;
  if (stRpsIdx != 0) inter = r.flag("inter_ref_pic_set_prediction_flag");
  if (inter) {
    int deltaIdxMinus1 = 0;
    if (stRpsIdx == numSets) deltaIdxMinus1 = int(r.ue("delta_idx_minus1"));
    bool sign = r.flag("delta_rps_sign");
    int absMinus1 = int(r.ue("abs_delta_rps_minus1"));
    int refIdx = stRpsIdx - (deltaIdxMinus1 + 1);
    if (refIdx < 0 || refIdx >= int(sets.size())) {
      r.error("RefRpsIdx out of range");
      return;
    }
    const HevcShortTermRps& ref = sets[size_t(refIdx)];
    int numDelta = ref.numDeltaPocs();
    std::vector<bool> used(size_t(numDelta) + 1), useDelta(size_t(numDelta) + 1, true);
    for (int j = 0; j <= numDelta; ++j) {
      used[size_t(j)] = r.flag(idx("used_by_curr_pic_flag", j));
      if (!used[size_t(j)]) useDelta[size_t(j)] = r.flag(idx("use_delta_flag", j));
    }
    // 7-61 / 7-62
    int deltaRps = (1 - 2 * (sign ? 1 : 0)) * (absMinus1 + 1);
    int nNeg = ref.numNegativePics(), nPos = ref.numPositivePics();
    for (int j = nPos - 1; j >= 0; --j) {
      int dPoc = ref.deltaPocS1[size_t(j)] + deltaRps;
      if (dPoc < 0 && useDelta[size_t(nNeg + j)]) {
        out.deltaPocS0.push_back(dPoc);
        out.usedByCurrPicS0.push_back(used[size_t(nNeg + j)]);
      }
    }
    if (deltaRps < 0 && useDelta[size_t(numDelta)]) {
      out.deltaPocS0.push_back(deltaRps);
      out.usedByCurrPicS0.push_back(used[size_t(numDelta)]);
    }
    for (int j = 0; j < nNeg; ++j) {
      int dPoc = ref.deltaPocS0[size_t(j)] + deltaRps;
      if (dPoc < 0 && useDelta[size_t(j)]) {
        out.deltaPocS0.push_back(dPoc);
        out.usedByCurrPicS0.push_back(used[size_t(j)]);
      }
    }
    for (int j = nNeg - 1; j >= 0; --j) {
      int dPoc = ref.deltaPocS0[size_t(j)] + deltaRps;
      if (dPoc > 0 && useDelta[size_t(j)]) {
        out.deltaPocS1.push_back(dPoc);
        out.usedByCurrPicS1.push_back(used[size_t(j)]);
      }
    }
    if (deltaRps > 0 && useDelta[size_t(numDelta)]) {
      out.deltaPocS1.push_back(deltaRps);
      out.usedByCurrPicS1.push_back(used[size_t(numDelta)]);
    }
    for (int j = 0; j < nPos; ++j) {
      int dPoc = ref.deltaPocS1[size_t(j)] + deltaRps;
      if (dPoc > 0 && useDelta[size_t(nNeg + j)]) {
        out.deltaPocS1.push_back(dPoc);
        out.usedByCurrPicS1.push_back(used[size_t(nNeg + j)]);
      }
    }
  } else {
    uint32_t nNeg = r.ue("num_negative_pics");
    uint32_t nPos = r.ue("num_positive_pics");
    if (nNeg > 16 || nPos > 16) {
      r.error("num_negative_pics / num_positive_pics out of range");
      return;
    }
    int poc = 0;
    for (uint32_t i = 0; i < nNeg; ++i) {
      poc -= int(r.ue(idx("delta_poc_s0_minus1", i))) + 1;
      out.deltaPocS0.push_back(poc);
      out.usedByCurrPicS0.push_back(r.flag(idx("used_by_curr_pic_s0_flag", i)));
    }
    poc = 0;
    for (uint32_t i = 0; i < nPos; ++i) {
      poc += int(r.ue(idx("delta_poc_s1_minus1", i))) + 1;
      out.deltaPocS1.push_back(poc);
      out.usedByCurrPicS1.push_back(r.flag(idx("used_by_curr_pic_s1_flag", i)));
    }
  }
  std::string s0, s1;
  for (size_t i = 0; i < out.deltaPocS0.size(); ++i) s0 += strf("%s%d%s", i ? " " : "", out.deltaPocS0[i], out.usedByCurrPicS0[i] ? "" : "*");
  for (size_t i = 0; i < out.deltaPocS1.size(); ++i) s1 += strf("%s%d%s", i ? " " : "", out.deltaPocS1[i], out.usedByCurrPicS1[i] ? "" : "*");
  r.info("DeltaPocS0", s0.empty() ? "-" : s0);
  r.info("DeltaPocS1", s1.empty() ? "-" : s1);
  if (derived) *derived = out;
}

void vuiParameters(TraceReader& r, int maxSubLayersMinus1) {
  Scope sc(r, "vui_parameters()");
  if (r.flag("aspect_ratio_info_present_flag")) {
    uint32_t idc = r.u(8, "aspect_ratio_idc");
    r.annotate(aspectRatioIdcName(int(idc)));
    if (idc == 255) {
      r.u(16, "sar_width");
      r.u(16, "sar_height");
    }
  }
  if (r.flag("overscan_info_present_flag")) r.flag("overscan_appropriate_flag");
  if (r.flag("video_signal_type_present_flag")) {
    r.u(3, "video_format");
    r.annotate(videoFormatName(int(r.last()->numeric)));
    r.flag("video_full_range_flag");
    if (r.flag("colour_description_present_flag")) {
      uint32_t cp = r.u(8, "colour_primaries");
      r.annotate(colourPrimariesName(int(cp)));
      uint32_t tc = r.u(8, "transfer_characteristics");
      r.annotate(transferCharacteristicsName(int(tc)));
      uint32_t mc = r.u(8, "matrix_coeffs");
      r.annotate(matrixCoefficientsName(int(mc)));
    }
  }
  if (r.flag("chroma_loc_info_present_flag")) {
    r.ue("chroma_sample_loc_type_top_field");
    r.ue("chroma_sample_loc_type_bottom_field");
  }
  r.flag("neutral_chroma_indication_flag");
  r.flag("field_seq_flag");
  r.flag("frame_field_info_present_flag");
  if (r.flag("default_display_window_flag")) {
    r.ue("def_disp_win_left_offset");
    r.ue("def_disp_win_right_offset");
    r.ue("def_disp_win_top_offset");
    r.ue("def_disp_win_bottom_offset");
  }
  if (r.flag("vui_timing_info_present_flag")) {
    uint32_t n = r.u(32, "vui_num_units_in_tick");
    uint32_t t = r.u(32, "vui_time_scale");
    if (n) r.info("frame rate", fpsString(double(t) / double(n)));
    if (r.flag("vui_poc_proportional_to_timing_flag")) r.ue("vui_num_ticks_poc_diff_one_minus1");
    if (r.flag("vui_hrd_parameters_present_flag")) hrdParameters(r, true, maxSubLayersMinus1);
  }
  if (r.flag("bitstream_restriction_flag")) {
    r.flag("tiles_fixed_structure_flag");
    r.flag("motion_vectors_over_pic_boundaries_flag");
    r.flag("restricted_ref_pic_lists_flag");
    r.ue("min_spatial_segmentation_idc");
    r.ue("max_bytes_per_pic_denom");
    r.ue("max_bits_per_min_cu_denom");
    r.ue("log2_max_mv_length_horizontal");
    r.ue("log2_max_mv_length_vertical");
  }
}

void subLayerOrdering(TraceReader& r, const char* prefix, int maxSubLayersMinus1) {
  bool present = r.flag(strf("%s_sub_layer_ordering_info_present_flag", prefix));
  for (int i = present ? 0 : maxSubLayersMinus1; i <= maxSubLayersMinus1; ++i) {
    r.ue(idx(strf("%s_max_dec_pic_buffering_minus1", prefix).c_str(), i));
    r.ue(idx(strf("%s_max_num_reorder_pics", prefix).c_str(), i));
    r.ue(idx(strf("%s_max_latency_increase_plus1", prefix).c_str(), i));
  }
}

void traceVps(TraceReader& r) {
  r.u(4, "vps_video_parameter_set_id");
  r.flag("vps_base_layer_internal_flag");
  r.flag("vps_base_layer_available_flag");
  r.u(6, "vps_max_layers_minus1");
  int maxSub = int(r.u(3, "vps_max_sub_layers_minus1"));
  r.flag("vps_temporal_id_nesting_flag");
  r.fixed(16, "vps_reserved_0xffff_16bits");
  profileTierLevel(r, true, maxSub);
  subLayerOrdering(r, "vps", maxSub);
  uint32_t maxLayerId = r.u(6, "vps_max_layer_id");
  uint32_t numSets = r.ue("vps_num_layer_sets_minus1");
  for (uint32_t i = 1; i <= numSets && i < 1024 && !r.failed(); ++i)
    for (uint32_t j = 0; j <= maxLayerId; ++j) r.flag(idx2("layer_id_included_flag", i, j));
  if (r.flag("vps_timing_info_present_flag")) {
    r.u(32, "vps_num_units_in_tick");
    r.u(32, "vps_time_scale");
    if (r.flag("vps_poc_proportional_to_timing_flag")) r.ue("vps_num_ticks_poc_diff_one_minus1");
    uint32_t n = r.ue("vps_num_hrd_parameters");
    for (uint32_t i = 0; i < n && i < 1024 && !r.failed(); ++i) {
      r.ue(idx("hrd_layer_set_idx", i));
      bool cprms = true;
      if (i > 0) cprms = r.flag(idx("cprms_present_flag", i));
      hrdParameters(r, cprms, maxSub);
    }
  }
  if (r.flag("vps_extension_flag")) {
    if (r.bitsLeft() > 0) r.skipBits(r.bitsLeft(), "vps_extension (not traced)");
    return;
  }
  r.rbspTrailingBits();
}

void traceSps(TraceReader& r, const HevcSps* parsed) {
  r.u(4, "sps_video_parameter_set_id");
  int maxSub = int(r.u(3, "sps_max_sub_layers_minus1"));
  r.flag("sps_temporal_id_nesting_flag");
  profileTierLevel(r, true, maxSub);
  r.ue("sps_seq_parameter_set_id");
  uint32_t chroma = r.ue("chroma_format_idc");
  r.annotate(chromaFormatName(int(chroma)));
  if (chroma == 3) r.flag("separate_colour_plane_flag");
  r.ue("pic_width_in_luma_samples");
  r.ue("pic_height_in_luma_samples");
  if (r.flag("conformance_window_flag")) {
    r.ue("conf_win_left_offset");
    r.ue("conf_win_right_offset");
    r.ue("conf_win_top_offset");
    r.ue("conf_win_bottom_offset");
  }
  uint32_t bdl = r.ue("bit_depth_luma_minus8");
  r.ue("bit_depth_chroma_minus8");
  int log2PocLsb = int(r.ue("log2_max_pic_order_cnt_lsb_minus4")) + 4;
  subLayerOrdering(r, "sps", maxSub);
  r.ue("log2_min_luma_coding_block_size_minus3");
  r.ue("log2_diff_max_min_luma_coding_block_size");
  r.ue("log2_min_luma_transform_block_size_minus2");
  r.ue("log2_diff_max_min_luma_transform_block_size");
  r.ue("max_transform_hierarchy_depth_inter");
  r.ue("max_transform_hierarchy_depth_intra");
  if (r.flag("scaling_list_enabled_flag")) {
    if (r.flag("sps_scaling_list_data_present_flag")) scalingListData(r);
  }
  r.flag("amp_enabled_flag");
  r.flag("sample_adaptive_offset_enabled_flag");
  if (r.flag("pcm_enabled_flag")) {
    r.u(4, "pcm_sample_bit_depth_luma_minus1");
    r.u(4, "pcm_sample_bit_depth_chroma_minus1");
    r.ue("log2_min_pcm_luma_coding_block_size_minus3");
    r.ue("log2_diff_max_min_pcm_luma_coding_block_size");
    r.flag("pcm_loop_filter_disabled_flag");
  }
  uint32_t numSets = r.ue("num_short_term_ref_pic_sets");
  if (numSets > 64) {
    r.error("num_short_term_ref_pic_sets > 64");
    return;
  }
  std::vector<HevcShortTermRps> sets;
  for (uint32_t i = 0; i < numSets && !r.failed(); ++i) {
    HevcShortTermRps d;
    stRefPicSet(r, int(i), int(numSets), sets, &d);
    sets.push_back(d);
  }
  if (r.flag("long_term_ref_pics_present_flag")) {
    uint32_t n = r.ue("num_long_term_ref_pics_sps");
    for (uint32_t i = 0; i < n && i < 33; ++i) {
      r.u(log2PocLsb, idx("lt_ref_pic_poc_lsb_sps", i));
      r.flag(idx("used_by_curr_pic_lt_sps_flag", i));
    }
  }
  r.flag("sps_temporal_mvp_enabled_flag");
  r.flag("strong_intra_smoothing_enabled_flag");
  if (r.flag("vui_parameters_present_flag")) vuiParameters(r, maxSub);
  if (r.flag("sps_extension_present_flag")) {
    bool range = r.flag("sps_range_extension_flag");
    bool multi = r.flag("sps_multilayer_extension_flag");
    bool ext3d = r.flag("sps_3d_extension_flag");
    bool scc = r.flag("sps_scc_extension_flag");
    uint32_t ext4 = r.u(4, "sps_extension_4bits");
    if (range) {
      Scope sc(r, "sps_range_extension()");
      r.flag("transform_skip_rotation_enabled_flag");
      r.flag("transform_skip_context_enabled_flag");
      r.flag("implicit_rdpcm_enabled_flag");
      r.flag("explicit_rdpcm_enabled_flag");
      r.flag("extended_precision_processing_flag");
      r.flag("intra_smoothing_disabled_flag");
      r.flag("high_precision_offsets_enabled_flag");
      r.flag("persistent_rice_adaptation_enabled_flag");
      r.flag("cabac_bypass_alignment_enabled_flag");
    }
    if (multi) {
      Scope sc(r, "sps_multilayer_extension()");
      r.flag("inter_view_mv_vert_constraint_flag");
    }
    if (ext3d) {
      r.skipBits(r.bitsLeft(), "sps_3d_extension() (not traced)");
      return;
    }
    if (scc) {
      Scope sc(r, "sps_scc_extension()");
      r.flag("sps_curr_pic_ref_enabled_flag");
      if (r.flag("palette_mode_enabled_flag")) {
        r.ue("palette_max_size");
        r.ue("delta_palette_max_predictor_size");
        if (r.flag("sps_palette_predictor_initializers_present_flag")) {
          uint32_t n = r.ue("sps_num_palette_predictor_initializers_minus1") + 1;
          int comps = chroma == 0 ? 1 : 3;
          for (int c = 0; c < comps; ++c)
            for (uint32_t i = 0; i < n && i < 128; ++i)
              r.u(int(bdl) + 8, idx2("sps_palette_predictor_initializer", c, i));
        }
      }
      r.u(2, "motion_vector_resolution_control_idc");
      r.flag("intra_boundary_filtering_disabled_flag");
    }
    if (ext4) {
      if (r.bitsLeft() > 0) r.skipBits(r.bitsLeft(), "sps_extension_data_flag (not traced)");
      return;
    }
  }
  (void)parsed;
  r.rbspTrailingBits();
}

void tracePps(TraceReader& r, const SyntaxTracer::Context& ctx) {
  r.ue("pps_pic_parameter_set_id");
  uint32_t spsId = r.ue("pps_seq_parameter_set_id");
  r.flag("dependent_slice_segments_enabled_flag");
  r.flag("output_flag_present_flag");
  r.u(3, "num_extra_slice_header_bits");
  r.flag("sign_data_hiding_enabled_flag");
  r.flag("cabac_init_present_flag");
  r.ue("num_ref_idx_l0_default_active_minus1");
  r.ue("num_ref_idx_l1_default_active_minus1");
  r.se("init_qp_minus26");
  r.flag("constrained_intra_pred_flag");
  bool tskip = r.flag("transform_skip_enabled_flag");
  if (r.flag("cu_qp_delta_enabled_flag")) r.ue("diff_cu_qp_delta_depth");
  r.se("pps_cb_qp_offset");
  r.se("pps_cr_qp_offset");
  r.flag("pps_slice_chroma_qp_offsets_present_flag");
  r.flag("weighted_pred_flag");
  r.flag("weighted_bipred_flag");
  r.flag("transquant_bypass_enabled_flag");
  bool tiles = r.flag("tiles_enabled_flag");
  r.flag("entropy_coding_sync_enabled_flag");
  if (tiles) {
    uint32_t cols = r.ue("num_tile_columns_minus1");
    uint32_t rows = r.ue("num_tile_rows_minus1");
    if (!r.flag("uniform_spacing_flag")) {
      for (uint32_t i = 0; i < cols && i < 64; ++i) r.ue(idx("column_width_minus1", i));
      for (uint32_t i = 0; i < rows && i < 64; ++i) r.ue(idx("row_height_minus1", i));
    }
    r.flag("loop_filter_across_tiles_enabled_flag");
  }
  r.flag("pps_loop_filter_across_slices_enabled_flag");
  if (r.flag("deblocking_filter_control_present_flag")) {
    r.flag("deblocking_filter_override_enabled_flag");
    if (!r.flag("pps_deblocking_filter_disabled_flag")) {
      r.se("pps_beta_offset_div2");
      r.se("pps_tc_offset_div2");
    }
  }
  if (r.flag("pps_scaling_list_data_present_flag")) scalingListData(r);
  r.flag("lists_modification_present_flag");
  r.ue("log2_parallel_merge_level_minus2");
  r.flag("slice_segment_header_extension_present_flag");
  if (r.flag("pps_extension_present_flag")) {
    bool range = r.flag("pps_range_extension_flag");
    bool multi = r.flag("pps_multilayer_extension_flag");
    bool ext3d = r.flag("pps_3d_extension_flag");
    bool scc = r.flag("pps_scc_extension_flag");
    uint32_t ext4 = r.u(4, "pps_extension_4bits");
    if (range) {
      Scope sc(r, "pps_range_extension()");
      if (tskip) r.ue("log2_max_transform_skip_block_size_minus2");
      r.flag("cross_component_prediction_enabled_flag");
      if (r.flag("chroma_qp_offset_list_enabled_flag")) {
        r.ue("diff_cu_chroma_qp_offset_depth");
        uint32_t n = r.ue("chroma_qp_offset_list_len_minus1");
        for (uint32_t i = 0; i <= n && i < 6; ++i) {
          r.se(idx("cb_qp_offset_list", i));
          r.se(idx("cr_qp_offset_list", i));
        }
      }
      r.ue("log2_sao_offset_scale_luma");
      r.ue("log2_sao_offset_scale_chroma");
    }
    if (multi || ext3d || scc || ext4) {
      if (r.bitsLeft() > 0) r.skipBits(r.bitsLeft(), "pps extensions (not traced)");
      return;
    }
  }
  (void)spsId;
  (void)ctx;
  r.rbspTrailingBits();
}

const HevcSps* findSps(const SyntaxTracer::Context& ctx, int id) {
  auto it = ctx.hevcSps.find(id);
  return it != ctx.hevcSps.end() ? &it->second : nullptr;
}

void seiPayload(TraceReader& r, const SyntaxTracer::Context& ctx, int type, size_t size, bool suffix) {
  const HevcSps* sps = findSps(ctx, ctx.hevcLastSpsId);
  if (!sps && !ctx.hevcSps.empty()) sps = &ctx.hevcSps.begin()->second;
  const HevcHrd* hrd = (sps && sps->vuiPresent && sps->vui.hrdParametersPresent) ? &sps->vui.hrd : nullptr;
  size_t start = r.bitPos();
  if (!suffix && type == 0) {  // buffering_period
    uint32_t id = r.ue("bp_seq_parameter_set_id");
    const HevcSps* s = findSps(ctx, int(id));
    const HevcHrd* h = (s && s->vuiPresent && s->vui.hrdParametersPresent) ? &s->vui.hrd : nullptr;
    if (!h) {
      r.info("note", "HRD parameters of the SPS not available");
    } else {
      bool irapCpb = false;
      if (!h->subPicHrdParamsPresent) irapCpb = r.flag("irap_cpb_params_present_flag");
      if (irapCpb) {
        r.u(h->auCpbRemovalDelayLengthMinus1 + 1, "cpb_delay_offset");
        r.u(h->dpbOutputDelayLengthMinus1 + 1, "dpb_delay_offset");
      }
      r.flag("concatenation_flag");
      r.u(h->auCpbRemovalDelayLengthMinus1 + 1, "au_cpb_removal_delay_delta_minus1");
      int len = h->initialCpbRemovalDelayLengthMinus1 + 1;
      int cpbCnt = h->subLayers.empty() ? 1 : h->subLayers[0].cpbCnt;
      for (int pass = 0; pass < 2; ++pass) {
        bool present = pass == 0 ? h->nalHrdPresent : h->vclHrdPresent;
        if (!present) continue;
        const char* p = pass == 0 ? "nal" : "vcl";
        for (int i = 0; i < cpbCnt; ++i) {
          r.u(len, idx(strf("%s_initial_cpb_removal_delay", p).c_str(), i));
          r.u(len, idx(strf("%s_initial_cpb_removal_offset", p).c_str(), i));
          if (h->subPicHrdParamsPresent || irapCpb) {
            r.u(len, idx(strf("%s_initial_alt_cpb_removal_delay", p).c_str(), i));
            r.u(len, idx(strf("%s_initial_alt_cpb_removal_offset", p).c_str(), i));
          }
        }
      }
    }
  } else if (!suffix && type == 1) {  // pic_timing
    if (sps && sps->vuiPresent && sps->vui.frameFieldInfoPresent) {
      r.u(4, "pic_struct");
      r.u(2, "source_scan_type");
      r.flag("duplicate_flag");
    }
    if (hrd && (hrd->nalHrdPresent || hrd->vclHrdPresent)) {
      r.u(hrd->auCpbRemovalDelayLengthMinus1 + 1, "au_cpb_removal_delay_minus1");
      r.u(hrd->dpbOutputDelayLengthMinus1 + 1, "pic_dpb_output_delay");
      if (hrd->subPicHrdParamsPresent) r.u(hrd->dpbOutputDelayDuLengthMinus1 + 1, "pic_dpb_output_du_delay");
      if (hrd->subPicHrdParamsPresent && hrd->subPicCpbParamsInPicTimingSei) {
        r.info("note", "decoding unit parameters not traced");
      }
    }
  } else if (!suffix && type == 4) {
    uint32_t cc = r.u(8, "itu_t_t35_country_code");
    size_t used = 1;
    if (cc == 0xFF) {
      r.u(8, "itu_t_t35_country_code_extension_byte");
      ++used;
    }
    if (size > used) r.bytes(size - used, "itu_t_t35_payload_byte");
  } else if (type == 5) {
    r.bytes(16, "uuid_iso_iec_11578");
    if (size > 16) r.bytes(size - 16, "user_data_payload_byte", true);
  } else if (!suffix && type == 6) {
    r.se("recovery_poc_cnt");
    r.flag("exact_match_flag");
    r.flag("broken_link_flag");
  } else if (!suffix && type == 129) {
    r.u(4, "active_video_parameter_set_id");
    r.flag("self_contained_cvs_flag");
    r.flag("no_parameter_set_update_flag");
    uint32_t n = r.ue("num_sps_ids_minus1");
    for (uint32_t i = 0; i <= n && i < 16; ++i) r.ue(idx("active_seq_parameter_set_id", i));
  } else if (suffix && type == 132) {
    uint32_t ht = r.u(8, "hash_type");
    r.annotate(ht == 0 ? "MD5" : (ht == 1 ? "CRC" : (ht == 2 ? "checksum" : "reserved")));
    int comps = (sps && sps->chromaFormatIdc == 0) ? 1 : 3;
    for (int c = 0; c < comps && r.bitsLeft() >= 16; ++c) {
      if (ht == 0) r.bytes(16, idx("picture_md5", c));
      else if (ht == 1) r.u(16, idx("picture_crc", c));
      else if (ht == 2) r.u(32, idx("picture_checksum", c));
    }
  } else if (!suffix && type == 137) {
    for (int c = 0; c < 3; ++c) {
      r.u(16, idx("display_primaries_x", c));
      r.u(16, idx("display_primaries_y", c));
    }
    r.u(16, "white_point_x");
    r.u(16, "white_point_y");
    r.u(32, "max_display_mastering_luminance");
    r.u(32, "min_display_mastering_luminance");
  } else if (!suffix && type == 144) {
    r.u(16, "max_content_light_level");
    r.u(16, "max_pic_average_light_level");
  } else if (!suffix && type == 147) {
    r.u(8, "preferred_transfer_characteristics");
  } else {
    r.bytes(size, "sei_payload_byte");
  }
  size_t used = r.bitPos() - start;
  if (used < size * 8) r.skipBits(size * 8 - used, "reserved_payload_extension_data");
  if (used > size * 8) r.error("payload parsing exceeded payloadSize");
  r.seekBit(start + size * 8);
}

void traceSei(TraceReader& r, const SyntaxTracer::Context& ctx, bool suffix) {
  int count = 0;
  while (r.moreRbspData() && !r.failed() && count < 256) {
    int type = 0;
    size_t size = 0;
    {
      BitReader peek = r.br();
      uint32_t b;
      while ((b = peek.u(8)) == 0xFF && !peek.overrun()) type += 255;
      type += int(b);
      while ((b = peek.u(8)) == 0xFF && !peek.overrun()) size += 255;
      size += b;
    }
    Scope sc(r, strf("sei_message() { %s }", hevcSeiPayloadTypeName(type, suffix)));
    while (r.br().peek(8) == 0xFF && !r.overrun()) r.fixed(8, "ff_byte");
    r.u(8, "last_payload_type_byte");
    r.info("payloadType", type);
    while (r.br().peek(8) == 0xFF && !r.overrun()) r.fixed(8, "ff_byte");
    r.u(8, "last_payload_size_byte");
    r.info("payloadSize", int64_t(size));
    if (size * 8 > r.bitsLeft()) {
      r.error("SEI payload exceeds the NAL unit");
      break;
    }
    {
      Scope ps(r, strf("sei_payload( %d, %zu )", type, size));
      seiPayload(r, ctx, type, size, suffix);
    }
    ++count;
  }
  r.rbspTrailingBits();
}

void predWeightTable(TraceReader& r, const HevcSps& sps, int sliceType, int numL0, int numL1) {
  Scope sc(r, "pred_weight_table()");
  r.ue("luma_log2_weight_denom");
  bool chroma = sps.chromaArrayType() != 0;
  if (chroma) r.se("delta_chroma_log2_weight_denom");
  for (int list = 0; list < (sliceType == 0 ? 2 : 1); ++list) {
    int n = std::min(list == 0 ? numL0 : numL1, 16);
    const char* L = list == 0 ? "l0" : "l1";
    std::vector<bool> lf(static_cast<size_t>(n)), cf(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) lf[size_t(i)] = r.flag(idx(strf("luma_weight_%s_flag", L).c_str(), i));
    if (chroma)
      for (int i = 0; i < n; ++i) cf[size_t(i)] = r.flag(idx(strf("chroma_weight_%s_flag", L).c_str(), i));
    for (int i = 0; i < n; ++i) {
      if (lf[size_t(i)]) {
        r.se(idx(strf("delta_luma_weight_%s", L).c_str(), i));
        r.se(idx(strf("luma_offset_%s", L).c_str(), i));
      }
      if (cf[size_t(i)]) {
        for (int j = 0; j < 2; ++j) {
          r.se(idx2(strf("delta_chroma_weight_%s", L).c_str(), i, j));
          r.se(idx2(strf("delta_chroma_offset_%s", L).c_str(), i, j));
        }
      }
    }
  }
}

void traceSliceHeader(TraceReader& r, SyntaxTracer::Context& ctx, int nalType) {
  Scope sc(r, "slice_segment_header()");
  bool first = r.flag("first_slice_segment_in_pic_flag");
  if (nalType >= 16 && nalType <= 23) r.flag("no_output_of_prior_pics_flag");
  uint32_t ppsId = r.ue("slice_pic_parameter_set_id");
  auto pit = ctx.hevcPps.find(int(ppsId));
  if (pit == ctx.hevcPps.end()) {
    r.error(strf("PPS %u not available", ppsId));
    return;
  }
  const HevcPps& pps = pit->second;
  const HevcSps* spsP = findSps(ctx, pps.spsId);
  if (!spsP) {
    r.error(strf("SPS %d not available", pps.spsId));
    return;
  }
  const HevcSps& sps = *spsP;
  ctx.hevcLastSpsId = sps.spsId;
  bool dependent = false;
  if (!first) {
    if (pps.dependentSliceSegmentsEnabled) dependent = r.flag("dependent_slice_segment_flag");
    r.u(ceilLog2(uint64_t(sps.picSizeInCtbs())), "slice_segment_address");
  }
  bool saoLuma = false, saoChroma = false, dbfDisabled = pps.ppsDeblockingFilterDisabled;
  if (!dependent) {
    for (int i = 0; i < pps.numExtraSliceHeaderBits; ++i) r.flag(idx("slice_reserved_flag", i));
    uint32_t st = r.ue("slice_type");
    r.annotate(st == 0 ? "B" : (st == 1 ? "P" : (st == 2 ? "I" : "invalid")));
    if (pps.outputFlagPresent) r.flag("pic_output_flag");
    if (sps.separateColourPlane) r.u(2, "colour_plane_id");
    int numPicTotalCurr = 0;
    bool idr = nalType == kHevcNalIdrWRadl || nalType == kHevcNalIdrNLp;
    bool tmvp = false;
    if (!idr) {
      r.u(sps.log2MaxPicOrderCntLsb, "slice_pic_order_cnt_lsb");
      bool spsFlag = r.flag("short_term_ref_pic_set_sps_flag");
      HevcShortTermRps rps;
      int numSets = int(sps.shortTermRps.size());
      if (!spsFlag) {
        stRefPicSet(r, numSets, numSets, sps.shortTermRps, &rps);
      } else {
        int i = 0;
        if (numSets > 1) i = int(r.u(ceilLog2(uint64_t(numSets)), "short_term_ref_pic_set_idx"));
        if (i < numSets) rps = sps.shortTermRps[size_t(i)];
      }
      numPicTotalCurr = rps.numUsedByCurr();
      if (sps.longTermRefPicsPresent) {
        uint32_t numLtSps = 0;
        int numLtRefSps = int(sps.ltRefPicPocLsbSps.size());
        if (numLtRefSps > 0) numLtSps = r.ue("num_long_term_sps");
        uint32_t numLtPics = r.ue("num_long_term_pics");
        for (uint32_t i = 0; i < numLtSps + numLtPics && i < 64 && !r.failed(); ++i) {
          bool used = false;
          if (i < numLtSps) {
            int ltIdx = 0;
            if (numLtRefSps > 1) ltIdx = int(r.u(ceilLog2(uint64_t(numLtRefSps)), idx("lt_idx_sps", i)));
            if (ltIdx < numLtRefSps) used = sps.usedByCurrPicLtSps[size_t(ltIdx)];
          } else {
            r.u(sps.log2MaxPicOrderCntLsb, idx("poc_lsb_lt", i));
            used = r.flag(idx("used_by_curr_pic_lt_flag", i));
          }
          if (used) ++numPicTotalCurr;
          if (r.flag(idx("delta_poc_msb_present_flag", i))) r.ue(idx("delta_poc_msb_cycle_lt", i));
        }
      }
      if (sps.temporalMvpEnabled) tmvp = r.flag("slice_temporal_mvp_enabled_flag");
    }
    if (pps.ppsCurrPicRefEnabled) ++numPicTotalCurr;
    if (sps.sampleAdaptiveOffsetEnabled) {
      saoLuma = r.flag("slice_sao_luma_flag");
      if (sps.chromaArrayType() != 0) saoChroma = r.flag("slice_sao_chroma_flag");
    }
    int numL0 = 0, numL1 = 0;
    if (st == 0 || st == 1) {
      numL0 = pps.numRefIdxL0DefaultActive;
      numL1 = st == 0 ? pps.numRefIdxL1DefaultActive : 0;
      if (r.flag("num_ref_idx_active_override_flag")) {
        numL0 = int(r.ue("num_ref_idx_l0_active_minus1")) + 1;
        if (st == 0) numL1 = int(r.ue("num_ref_idx_l1_active_minus1")) + 1;
      }
      r.info("NumPicTotalCurr", numPicTotalCurr);
      if (pps.listsModificationPresent && numPicTotalCurr > 1) {
        Scope lm(r, "ref_pic_lists_modification()");
        int bits = ceilLog2(uint64_t(numPicTotalCurr));
        if (r.flag("ref_pic_list_modification_flag_l0"))
          for (int i = 0; i < numL0 && i < 16; ++i) r.u(bits, idx("list_entry_l0", i));
        if (st == 0 && r.flag("ref_pic_list_modification_flag_l1"))
          for (int i = 0; i < numL1 && i < 16; ++i) r.u(bits, idx("list_entry_l1", i));
      }
      if (st == 0) r.flag("mvd_l1_zero_flag");
      if (pps.cabacInitPresent) r.flag("cabac_init_flag");
      if (tmvp) {
        bool fromL0 = true;
        if (st == 0) fromL0 = r.flag("collocated_from_l0_flag");
        if ((fromL0 && numL0 > 1) || (!fromL0 && numL1 > 1)) r.ue("collocated_ref_idx");
      }
      if ((pps.weightedPred && st == 1) || (pps.weightedBipred && st == 0)) predWeightTable(r, sps, int(st), numL0, numL1);
      r.ue("five_minus_max_num_merge_cand");
      if (sps.motionVectorResolutionControlIdc == 2) r.flag("use_integer_mv_flag");
    }
    int qpDelta = r.se("slice_qp_delta");
    r.info("SliceQpY", pps.initQp + qpDelta);
    if (pps.sliceChromaQpOffsetsPresent) {
      r.se("slice_cb_qp_offset");
      r.se("slice_cr_qp_offset");
    }
    if (pps.chromaQpOffsetListEnabled) r.flag("cu_chroma_qp_offset_enabled_flag");
    bool override = false;
    if (pps.deblockingFilterOverrideEnabled) override = r.flag("deblocking_filter_override_flag");
    if (override) {
      dbfDisabled = r.flag("slice_deblocking_filter_disabled_flag");
      if (!dbfDisabled) {
        r.se("slice_beta_offset_div2");
        r.se("slice_tc_offset_div2");
      }
    }
    if (pps.loopFilterAcrossSlicesEnabled && (saoLuma || saoChroma || !dbfDisabled))
      r.flag("slice_loop_filter_across_slices_enabled_flag");
  }
  if (pps.tilesEnabled || pps.entropyCodingSyncEnabled) {
    uint32_t n = r.ue("num_entry_point_offsets");
    if (n > 0) {
      int len = int(r.ue("offset_len_minus1")) + 1;
      for (uint32_t i = 0; i < n && i < 4096 && !r.failed(); ++i) r.u(len, idx("entry_point_offset_minus1", i));
    }
  }
  if (pps.sliceSegmentHeaderExtensionPresent) {
    uint32_t n = r.ue("slice_segment_header_extension_length");
    for (uint32_t i = 0; i < n && i < 256; ++i) r.u(8, idx("slice_segment_header_extension_data_byte", i));
  }
  Scope ba(r, "byte_alignment()");
  r.fixed(1, "alignment_bit_equal_to_one");
  r.byteAlignment("alignment_bit_equal_to_zero");
}

}  // namespace

void traceHevc(SyntaxTracer::Context& ctx, const SyntaxUnit& unit, const uint8_t* bytes, size_t size,
               SyntaxElement* root, bool observeOnly) {
  size_t ho = unit.headerOffset;
  if (size < ho + 2) return;
  int type = (bytes[ho] >> 1) & 0x3F;
  const HevcSps* parsedSps = nullptr;
  if (type == kHevcNalVps || type == kHevcNalSps || type == kHevcNalPps) {
    NalUnit nal;
    if (parseNalUnit(NalCodec::HEVC, bytes + ho, size - ho, &nal)) {
      if (type == kHevcNalVps) {
        HevcVps v;
        HevcParser::parseVps(nal.rbsp.data(), nal.rbsp.size(), &v);
        if (v.valid) ctx.hevcVps[v.vpsId] = v;
      } else if (type == kHevcNalSps) {
        HevcSps s;
        HevcParser::parseSps(nal.rbsp.data(), nal.rbsp.size(), &s);
        if (s.valid) {
          ctx.hevcSps[s.spsId] = s;
          ctx.hevcLastSpsId = s.spsId;
          parsedSps = &ctx.hevcSps[s.spsId];
        }
      } else {
        HevcPps p;
        HevcParser::parsePps(nal.rbsp.data(), nal.rbsp.size(), &p);
        if (p.valid) ctx.hevcPps[p.ppsId] = p;
      }
    }
  }
  if (observeOnly || !root) return;

  Rbsp rbsp;
  unescape(bytes, size, 0, &rbsp);
  TraceReader r(rbsp, root);
  traceStartCode(r, ho);
  {
    Scope sc(r, "nal_unit_header()");
    r.fixed(1, "forbidden_zero_bit");
    r.u(6, "nal_unit_type");
    r.annotate(nalTypeName(NalCodec::HEVC, type));
    r.u(6, "nuh_layer_id");
    r.u(3, "nuh_temporal_id_plus1");
  }
  switch (type) {
    case kHevcNalVps: traceVps(r); break;
    case kHevcNalSps: traceSps(r, parsedSps); break;
    case kHevcNalPps: tracePps(r, ctx); break;
    case kHevcNalPrefixSei: traceSei(r, ctx, false); break;
    case kHevcNalSuffixSei: traceSei(r, ctx, true); break;
    case kHevcNalAud: {
      uint32_t t = r.u(3, "pic_type");
      r.annotate(t == 0 ? "I" : (t == 1 ? "P, I" : (t == 2 ? "B, P, I" : "reserved")));
      r.rbspTrailingBits();
      break;
    }
    case kHevcNalEos:
    case kHevcNalEob: break;
    case kHevcNalFd: r.bytes(r.bitsLeft() / 8, "ff_byte"); break;
    default:
      if (type <= 31) {
        traceSliceHeader(r, ctx, type);
        if (!r.failed() && r.bitsLeft() > 0) r.skipBits(r.bitsLeft(), "slice_segment_data() (not traced)");
      } else if (r.bitsLeft() > 0) {
        r.skipBits(r.bitsLeft(), "rbsp payload (not traced)");
      }
      break;
  }
}

}  // namespace trace
}  // namespace codec
}  // namespace mats
