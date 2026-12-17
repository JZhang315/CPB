// VVC (H.266) syntax tracing: NAL unit header, OPI, DCI, VPS, SPS, PPS, APS (ALF header flags / full LMCS /
// scaling list payload shown as one element), AUD, picture header, slice header (up to byte_alignment(), slice
// data not traced), SEI message framing (+ the payloads understood by VvcParser as derived values).
// The syntax follows ITU-T H.266 (04/2022). Values that depend on state from other NAL units (tile / slice layout,
// NumEntryPoints, RPL entry counts) are taken from the parameter sets kept in the context (parsed with
// VvcParser.h), so tracing a slice needs its SPS / PPS / PH to have been observed first.
#include <algorithm>

#include "SyntaxTraceContext.h"
#include "mats/codec/Nal.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {
namespace trace {

namespace {

class CtxLookup : public VvcParameterSetLookup {
 public:
  explicit CtxLookup(const SyntaxTracer::Context& c) : c_(c) {}
  const VvcSps* lookupSps(int id) const override {
    auto it = c_.vvcSps.find(id);
    return it == c_.vvcSps.end() ? nullptr : &it->second;
  }
  const VvcPps* lookupPps(int id) const override {
    auto it = c_.vvcPps.find(id);
    return it == c_.vvcPps.end() ? nullptr : &it->second;
  }

 private:
  const SyntaxTracer::Context& c_;
};

void rest(TraceReader& r, const char* why) {
  if (r.bitsLeft() > 0 && r.moreRbspData()) {
    size_t stop = r.bitsLeft();
    // keep the rbsp_trailing_bits visible
    BitReader probe = r.br();
    size_t lastOne = probe.bitPos();
    while (probe.moreRbspData()) {
      probe.skip(1);
      lastOne = probe.bitPos();
    }
    size_t n = lastOne > r.bitPos() ? lastOne - r.bitPos() : stop;
    r.skipBits(n, why);
  }
  r.rbspTrailingBits();
}

uint32_t uv(TraceReader& r, int n, const std::string& name) { return n > 0 ? r.u(n, name) : 0; }

// ---------------------------------------------------------------- common structures

void gci(TraceReader& r) {
  Scope sc(r, "general_constraints_info()");
  if (r.flag("gci_present_flag")) {
    r.flag("gci_intra_only_constraint_flag");
    r.flag("gci_all_layers_independent_constraint_flag");
    r.flag("gci_one_au_only_constraint_flag");
    r.u(4, "gci_sixteen_minus_max_bitdepth_constraint_idc");
    r.u(2, "gci_three_minus_max_chroma_format_constraint_idc");
    static const char* const kFlags[] = {
        "gci_no_mixed_nalu_types_in_pic_constraint_flag", "gci_no_trail_constraint_flag", "gci_no_stsa_constraint_flag",
        "gci_no_rasl_constraint_flag", "gci_no_radl_constraint_flag", "gci_no_idr_constraint_flag",
        "gci_no_cra_constraint_flag", "gci_no_gdr_constraint_flag", "gci_no_aps_constraint_flag",
        "gci_no_idr_rpl_constraint_flag", "gci_one_tile_per_pic_constraint_flag",
        "gci_pic_header_in_slice_header_constraint_flag", "gci_one_slice_per_pic_constraint_flag",
        "gci_no_rectangular_slice_constraint_flag", "gci_one_slice_per_subpic_constraint_flag",
        "gci_no_subpic_info_constraint_flag"};
    for (const char* n : kFlags) r.flag(n);
    r.u(2, "gci_three_minus_max_log2_ctu_size_constraint_idc");
    static const char* const kFlags2[] = {
        "gci_no_partition_constraints_override_constraint_flag", "gci_no_mtt_constraint_flag",
        "gci_no_qtbtt_dual_tree_intra_constraint_flag", "gci_no_palette_constraint_flag", "gci_no_ibc_constraint_flag",
        "gci_no_isp_constraint_flag", "gci_no_mrl_constraint_flag", "gci_no_mip_constraint_flag",
        "gci_no_cclm_constraint_flag", "gci_no_ref_pic_resampling_constraint_flag",
        "gci_no_res_change_in_clvs_constraint_flag", "gci_no_weighted_prediction_constraint_flag",
        "gci_no_ref_wraparound_constraint_flag", "gci_no_temporal_mvp_constraint_flag", "gci_no_sbtmvp_constraint_flag",
        "gci_no_amvr_constraint_flag", "gci_no_bdof_constraint_flag", "gci_no_smvd_constraint_flag",
        "gci_no_dmvr_constraint_flag", "gci_no_mmvd_constraint_flag", "gci_no_affine_motion_constraint_flag",
        "gci_no_prof_constraint_flag", "gci_no_bcw_constraint_flag", "gci_no_ciip_constraint_flag",
        "gci_no_gpm_constraint_flag", "gci_no_luma_transform_size_64_constraint_flag",
        "gci_no_transform_skip_constraint_flag", "gci_no_bdpcm_constraint_flag", "gci_no_mts_constraint_flag",
        "gci_no_lfnst_constraint_flag", "gci_no_joint_cbcr_constraint_flag", "gci_no_sbt_constraint_flag",
        "gci_no_act_constraint_flag", "gci_no_explicit_scaling_list_constraint_flag",
        "gci_no_dep_quant_constraint_flag", "gci_no_sign_data_hiding_constraint_flag",
        "gci_no_cu_qp_delta_constraint_flag", "gci_no_chroma_qp_offset_constraint_flag", "gci_no_sao_constraint_flag",
        "gci_no_alf_constraint_flag", "gci_no_ccalf_constraint_flag", "gci_no_lmcs_constraint_flag",
        "gci_no_ladf_constraint_flag", "gci_no_virtual_boundaries_constraint_flag"};
    for (const char* n : kFlags2) r.flag(n);
    uint32_t nAdd = r.u(8, "gci_num_additional_bits");
    uint32_t used = 0;
    if (nAdd > 5) {
      r.flag("gci_all_rap_pictures_constraint_flag");
      r.flag("gci_no_extended_precision_processing_constraint_flag");
      r.flag("gci_no_ts_residual_coding_rice_constraint_flag");
      r.flag("gci_no_rrc_rice_extension_constraint_flag");
      r.flag("gci_no_persistent_rice_adaptation_constraint_flag");
      r.flag("gci_no_reverse_last_sig_coeff_constraint_flag");
      used = 6;
    }
    if (nAdd > used) r.skipBits(nAdd - used, "gci_reserved_bit[]");
  }
  r.byteAlignment("gci_alignment_zero_bit");
}

void ptl(TraceReader& r, bool ptPresent, int maxNumSubLayersMinus1) {
  Scope sc(r, strf("profile_tier_level( %d, %d )", ptPresent ? 1 : 0, maxNumSubLayersMinus1));
  if (ptPresent) {
    uint32_t p = r.u(7, "general_profile_idc");
    r.annotate(vvcProfileName(int(p)));
    r.annotate(vvcTierName(r.flag("general_tier_flag")));
  }
  uint32_t l = r.u(8, "general_level_idc");
  r.annotate("level " + vvcLevelString(int(l)));
  r.flag("ptl_frame_only_constraint_flag");
  r.flag("ptl_multilayer_enabled_flag");
  if (ptPresent) gci(r);
  int n = std::max(0, std::min(maxNumSubLayersMinus1, 6));
  bool present[7] = {false, false, false, false, false, false, false};
  for (int i = n - 1; i >= 0; --i) present[i] = r.flag(idx("ptl_sublayer_level_present_flag", i));
  r.byteAlignment("ptl_reserved_zero_bit");
  for (int i = n - 1; i >= 0; --i)
    if (present[i]) r.u(8, idx("sublayer_level_idc", i));
  if (ptPresent) {
    uint32_t ns = r.u(8, "ptl_num_sub_profiles");
    for (uint32_t i = 0; i < ns && !r.failed(); ++i) r.u(32, idx("general_sub_profile_idc", i));
  }
}

void dpbParameters(TraceReader& r, int maxSubLayersMinus1, bool subLayerInfo) {
  Scope sc(r, strf("dpb_parameters( %d, %d )", maxSubLayersMinus1, subLayerInfo ? 1 : 0));
  for (int i = subLayerInfo ? 0 : maxSubLayersMinus1; i <= maxSubLayersMinus1 && !r.failed(); ++i) {
    r.ue(idx("dpb_max_dec_pic_buffering_minus1", i));
    r.ue(idx("dpb_max_num_reorder_pics", i));
    r.ue(idx("dpb_max_latency_increase_plus1", i));
  }
}

struct GeneralHrd {
  bool nal = false, vcl = false, du = false;
  uint32_t cpbCntMinus1 = 0;
};

GeneralHrd generalTimingHrd(TraceReader& r) {
  Scope sc(r, "general_timing_hrd_parameters()");
  GeneralHrd g;
  r.u(32, "num_units_in_tick");
  r.u(32, "time_scale");
  g.nal = r.flag("general_nal_hrd_params_present_flag");
  g.vcl = r.flag("general_vcl_hrd_params_present_flag");
  if (g.nal || g.vcl) {
    r.flag("general_same_pic_timing_in_all_ols_flag");
    g.du = r.flag("general_du_hrd_params_present_flag");
    if (g.du) r.u(8, "tick_divisor_minus2");
    r.u(4, "bit_rate_scale");
    r.u(4, "cpb_size_scale");
    if (g.du) r.u(4, "cpb_size_du_scale");
    g.cpbCntMinus1 = std::min<uint32_t>(r.ue("hrd_cpb_cnt_minus1"), 31);
  }
  return g;
}

void sublayerHrd(TraceReader& r, const GeneralHrd& g, int sub) {
  Scope sc(r, strf("sublayer_hrd_parameters( %d )", sub));
  for (uint32_t j = 0; j <= g.cpbCntMinus1 && !r.failed(); ++j) {
    r.ue(idx2("bit_rate_value_minus1", sub, j));
    r.ue(idx2("cpb_size_value_minus1", sub, j));
    if (g.du) {
      r.ue(idx2("cpb_size_du_value_minus1", sub, j));
      r.ue(idx2("bit_rate_du_value_minus1", sub, j));
    }
    r.flag(idx2("cbr_flag", sub, j));
  }
}

void olsTimingHrd(TraceReader& r, const GeneralHrd& g, int first, int maxSub) {
  Scope sc(r, strf("ols_timing_hrd_parameters( %d, %d )", first, maxSub));
  for (int i = first; i <= maxSub && !r.failed(); ++i) {
    bool within = true;
    if (!r.flag(idx("fixed_pic_rate_general_flag", i))) within = r.flag(idx("fixed_pic_rate_within_cvs_flag", i));
    if (within) r.ue(idx("elemental_duration_in_tc_minus1", i));
    else if ((g.nal || g.vcl) && g.cpbCntMinus1 == 0) r.flag(idx("low_delay_hrd_flag", i));
    if (g.nal) sublayerHrd(r, g, i);
    if (g.vcl) sublayerHrd(r, g, i);
  }
}

void vuiParameters(TraceReader& r, size_t payloadBits) {
  Scope sc(r, strf("vui_payload( %zu )", payloadBits / 8));
  size_t start = r.bitPos();
  {
    Scope v(r, "vui_parameters()");
    bool prog = r.flag("vui_progressive_source_flag");
    bool inter = r.flag("vui_interlaced_source_flag");
    r.flag("vui_non_packed_constraint_flag");
    r.flag("vui_non_projected_constraint_flag");
    if (r.flag("vui_aspect_ratio_info_present_flag")) {
      r.flag("vui_aspect_ratio_constant_flag");
      uint32_t a = r.u(8, "vui_aspect_ratio_idc");
      r.annotate(aspectRatioIdcName(int(a)));
      if (a == 255) {
        r.u(16, "vui_sar_width");
        r.u(16, "vui_sar_height");
      }
    }
    if (r.flag("vui_overscan_info_present_flag")) r.flag("vui_overscan_appropriate_flag");
    if (r.flag("vui_colour_description_present_flag")) {
      r.annotate(colourPrimariesName(int(r.u(8, "vui_colour_primaries"))));
      r.annotate(transferCharacteristicsName(int(r.u(8, "vui_transfer_characteristics"))));
      r.annotate(matrixCoefficientsName(int(r.u(8, "vui_matrix_coeffs"))));
      r.flag("vui_full_range_flag");
    }
    if (r.flag("vui_chroma_loc_info_present_flag")) {
      if (prog && !inter) {
        r.ue("vui_chroma_sample_loc_type_frame");
      } else {
        r.ue("vui_chroma_sample_loc_type_top_field");
        r.ue("vui_chroma_sample_loc_type_bottom_field");
      }
    }
  }
  size_t used = r.bitPos() - start;
  if (used < payloadBits) r.skipBits(payloadBits - used, "vui_payload_extension / vui_payload_bit_equal_to_one / alignment");
  else if (used > payloadBits) r.error("vui_parameters() longer than sps_vui_payload_size_minus1 + 1 bytes");
}

void refPicListStruct(TraceReader& r, const VvcSps& s, int listIdx, int rplsIdx, int numRpls) {
  Scope sc(r, strf("ref_pic_list_struct( %d, %d )", listIdx, rplsIdx));
  uint32_t n = std::min<uint32_t>(r.ue("num_ref_entries"), 29);
  bool ltrpInHeader = false;
  if (s.longTermRefPics && rplsIdx < numRpls && n > 0) ltrpInHeader = r.flag("ltrp_in_header_flag");
  else if (s.longTermRefPics && rplsIdx == numRpls) ltrpInHeader = true;
  for (uint32_t i = 0; i < n && !r.failed(); ++i) {
    bool ilrp = s.interLayerPredictionEnabled ? r.flag(idx("inter_layer_ref_pic_flag", i)) : false;
    if (!ilrp) {
      bool st = s.longTermRefPics ? r.flag(idx("st_ref_pic_flag", i)) : true;
      if (st) {
        uint32_t a = r.ue(idx("abs_delta_poc_st", i));
        uint32_t absDelta = ((s.weightedPred || s.weightedBipred) && i != 0) ? a : a + 1;
        if (absDelta > 0) r.flag(idx("strp_entry_sign_flag", i));
      } else if (!ltrpInHeader) {
        r.u(s.log2MaxPicOrderCntLsb(), idx("rpls_poc_lsb_lt", i));
      }
    } else {
      r.ue(idx("ilrp_idx", i));
    }
  }
}

// ref_pic_lists(): `parsed` (from VvcParser) gives the resolved lists (entry counts / ltrp_in_header_flag).
void refPicLists(TraceReader& r, const VvcSps& s, const VvcPps& p, const VvcRefPicLists& parsed) {
  Scope sc(r, "ref_pic_lists()");
  bool spsFlag0 = false;
  for (int i = 0; i < 2 && !r.failed(); ++i) {
    int num = s.numRefPicLists[i];
    bool explicitIdx = i == 0 || p.rpl1IdxPresent;
    bool spsFlag = false;
    if (num > 0 && explicitIdx) spsFlag = r.flag(idx("rpl_sps_flag", i));
    else if (num > 0) spsFlag = spsFlag0;
    if (i == 0) spsFlag0 = spsFlag;
    if (spsFlag) {
      if (num > 1 && explicitIdx) r.u(vvcCeilLog2(uint32_t(num)), idx("rpl_idx", i));
    } else {
      refPicListStruct(r, s, i, num, num);
    }
    const VvcRefPicListStruct& l = parsed.rpl[i];
    for (int j = 0; j < l.numLtrpEntries() && !r.failed(); ++j) {
      if (l.ltrpInHeader) r.u(s.log2MaxPicOrderCntLsb(), idx2("poc_lsb_lt", i, j));
      if (r.flag(idx2("delta_poc_msb_cycle_present_flag", i, j))) r.ue(idx2("delta_poc_msb_cycle_lt", i, j));
    }
  }
}

void predWeightTable(TraceReader& r, const VvcSps& s, const VvcPps& p, const VvcPredWeightTable& w, bool list1NotEmpty) {
  Scope sc(r, "pred_weight_table()");
  r.ue("luma_log2_weight_denom");
  if (s.chromaFormatIdc != 0) r.se("delta_chroma_log2_weight_denom");
  if (p.wpInfoInPh) r.ue("num_l0_weights");
  for (int l = 0; l < 2 && !r.failed(); ++l) {
    int n = l == 0 ? w.numL0Weights : w.numL1Weights;
    const char* lw = l == 0 ? "luma_weight_l0_flag" : "luma_weight_l1_flag";
    const char* cw = l == 0 ? "chroma_weight_l0_flag" : "chroma_weight_l1_flag";
    if (l == 1 && p.weightedBipred && p.wpInfoInPh && list1NotEmpty) r.ue("num_l1_weights");
    std::vector<bool> lf(size_t(std::max(n, 0))), cf(size_t(std::max(n, 0)));
    for (int i = 0; i < n; ++i) lf[size_t(i)] = r.flag(idx(lw, i));
    if (s.chromaFormatIdc != 0)
      for (int i = 0; i < n; ++i) cf[size_t(i)] = r.flag(idx(cw, i));
    for (int i = 0; i < n && !r.failed(); ++i) {
      if (lf[size_t(i)]) {
        r.se(idx(l == 0 ? "delta_luma_weight_l0" : "delta_luma_weight_l1", i));
        r.se(idx(l == 0 ? "luma_offset_l0" : "luma_offset_l1", i));
      }
      if (cf[size_t(i)])
        for (int j = 0; j < 2; ++j) {
          r.se(idx2(l == 0 ? "delta_chroma_weight_l0" : "delta_chroma_weight_l1", i, j));
          r.se(idx2(l == 0 ? "delta_chroma_offset_l0" : "delta_chroma_offset_l1", i, j));
        }
    }
  }
}

// ---------------------------------------------------------------- parameter sets

void traceSps(TraceReader& r, const VvcSps& parsed) {
  Scope sc(r, "seq_parameter_set_rbsp()");
  r.u(4, "sps_seq_parameter_set_id");
  uint32_t vpsId = r.u(4, "sps_video_parameter_set_id");
  int maxSub = int(r.u(3, "sps_max_sublayers_minus1"));
  uint32_t cf = r.u(2, "sps_chroma_format_idc");
  r.annotate(chromaFormatName(int(cf)));
  uint32_t ctuM5 = r.u(2, "sps_log2_ctu_size_minus5");
  const int ctbLog2 = int(ctuM5) + 5, ctb = 1 << ctbLog2;
  r.annotate(strf("CtbSizeY %d", ctb));
  bool ptlPresent = r.flag("sps_ptl_dpb_hrd_params_present_flag");
  if (ptlPresent) ptl(r, true, maxSub);
  r.flag("sps_gdr_enabled_flag");
  if (r.flag("sps_ref_pic_resampling_enabled_flag")) r.flag("sps_res_change_in_clvs_allowed_flag");
  uint32_t w = r.ue("sps_pic_width_max_in_luma_samples");
  uint32_t h = r.ue("sps_pic_height_max_in_luma_samples");
  if (r.flag("sps_conformance_window_flag")) {
    r.ue("sps_conf_win_left_offset");
    r.ue("sps_conf_win_right_offset");
    r.ue("sps_conf_win_top_offset");
    r.ue("sps_conf_win_bottom_offset");
  }
  const uint32_t tmpW = (w + uint32_t(ctb) - 1) >> ctbLog2, tmpH = (h + uint32_t(ctb) - 1) >> ctbLog2;
  if (r.flag("sps_subpic_info_present_flag")) {
    Scope sp(r, "subpicture info");
    uint32_t n = std::min<uint32_t>(r.ue("sps_num_subpics_minus1"), 599);
    bool indep = true, same = false;
    if (n > 0) {
      indep = r.flag("sps_independent_subpics_flag");
      same = r.flag("sps_subpic_same_size_flag");
    }
    const int wl = vvcCeilLog2(tmpW), hl = vvcCeilLog2(tmpH);
    for (uint32_t i = 0; n > 0 && i <= n && !r.failed(); ++i) {
      if (!same || i == 0) {
        if (i > 0 && w > uint32_t(ctb)) uv(r, wl, idx("sps_subpic_ctu_top_left_x", i));
        if (i > 0 && h > uint32_t(ctb)) uv(r, hl, idx("sps_subpic_ctu_top_left_y", i));
        if (i < n && w > uint32_t(ctb)) uv(r, wl, idx("sps_subpic_width_minus1", i));
        if (i < n && h > uint32_t(ctb)) uv(r, hl, idx("sps_subpic_height_minus1", i));
      }
      if (!indep) {
        r.flag(idx("sps_subpic_treated_as_pic_flag", i));
        r.flag(idx("sps_loop_filter_across_subpic_enabled_flag", i));
      }
    }
    uint32_t idLen = std::min<uint32_t>(r.ue("sps_subpic_id_len_minus1"), 15) + 1;
    if (r.flag("sps_subpic_id_mapping_explicitly_signalled_flag"))
      if (r.flag("sps_subpic_id_mapping_present_flag"))
        for (uint32_t i = 0; i <= n && !r.failed(); ++i) r.u(int(idLen), idx("sps_subpic_id", i));
  }
  uint32_t bd = r.ue("sps_bitdepth_minus8");
  r.flag("sps_entropy_coding_sync_enabled_flag");
  r.flag("sps_entry_point_offsets_present_flag");
  r.u(4, "sps_log2_max_pic_order_cnt_lsb_minus4");
  if (r.flag("sps_poc_msb_cycle_flag")) r.ue("sps_poc_msb_cycle_len_minus1");
  uint32_t eph = r.u(2, "sps_num_extra_ph_bytes");
  for (uint32_t i = 0; i < eph * 8; ++i) r.flag(idx("sps_extra_ph_bit_present_flag", i));
  uint32_t esh = r.u(2, "sps_num_extra_sh_bytes");
  for (uint32_t i = 0; i < esh * 8; ++i) r.flag(idx("sps_extra_sh_bit_present_flag", i));
  if (ptlPresent) {
    bool subInfo = maxSub > 0 ? r.flag("sps_sublayer_dpb_params_flag") : false;
    dpbParameters(r, maxSub, subInfo);
  }
  r.ue("sps_log2_min_luma_coding_block_size_minus2");
  r.flag("sps_partition_constraints_override_enabled_flag");
  r.ue("sps_log2_diff_min_qt_min_cb_intra_slice_luma");
  if (r.ue("sps_max_mtt_hierarchy_depth_intra_slice_luma") != 0) {
    r.ue("sps_log2_diff_max_bt_min_qt_intra_slice_luma");
    r.ue("sps_log2_diff_max_tt_min_qt_intra_slice_luma");
  }
  bool dual = cf != 0 ? r.flag("sps_qtbtt_dual_tree_intra_flag") : false;
  if (dual) {
    r.ue("sps_log2_diff_min_qt_min_cb_intra_slice_chroma");
    if (r.ue("sps_max_mtt_hierarchy_depth_intra_slice_chroma") != 0) {
      r.ue("sps_log2_diff_max_bt_min_qt_intra_slice_chroma");
      r.ue("sps_log2_diff_max_tt_min_qt_intra_slice_chroma");
    }
  }
  r.ue("sps_log2_diff_min_qt_min_cb_inter_slice");
  if (r.ue("sps_max_mtt_hierarchy_depth_inter_slice") != 0) {
    r.ue("sps_log2_diff_max_bt_min_qt_inter_slice");
    r.ue("sps_log2_diff_max_tt_min_qt_inter_slice");
  }
  bool tb64 = ctb > 32 ? r.flag("sps_max_luma_transform_size_64_flag") : false;
  bool ts = r.flag("sps_transform_skip_enabled_flag");
  if (ts) {
    r.ue("sps_log2_transform_skip_max_size_minus2");
    r.flag("sps_bdpcm_enabled_flag");
  }
  if (r.flag("sps_mts_enabled_flag")) {
    r.flag("sps_explicit_mts_intra_enabled_flag");
    r.flag("sps_explicit_mts_inter_enabled_flag");
  }
  bool lfnst = r.flag("sps_lfnst_enabled_flag");
  bool jcbcr = false;
  if (cf != 0) {
    jcbcr = r.flag("sps_joint_cbcr_enabled_flag");
    bool same = r.flag("sps_same_qp_table_for_chroma_flag");
    int numTables = same ? 1 : (jcbcr ? 3 : 2);
    for (int i = 0; i < numTables && !r.failed(); ++i) {
      r.se(idx("sps_qp_table_start_minus26", i));
      uint32_t np = std::min<uint32_t>(r.ue(idx("sps_num_points_in_qp_table_minus1", i)), 63);
      for (uint32_t j = 0; j <= np && !r.failed(); ++j) {
        r.ue(idx2("sps_delta_qp_in_val_minus1", i, j));
        r.ue(idx2("sps_delta_qp_diff_val", i, j));
      }
    }
  }
  r.flag("sps_sao_enabled_flag");
  if (r.flag("sps_alf_enabled_flag") && cf != 0) r.flag("sps_ccalf_enabled_flag");
  r.flag("sps_lmcs_enabled_flag");
  bool wp = r.flag("sps_weighted_pred_flag");
  bool wbp = r.flag("sps_weighted_bipred_flag");
  bool lt = r.flag("sps_long_term_ref_pics_flag");
  bool ilp = vpsId > 0 ? r.flag("sps_inter_layer_prediction_enabled_flag") : false;
  r.flag("sps_idr_rpl_present_flag");
  bool same = r.flag("sps_rpl1_same_as_rpl0_flag");
  {
    VvcSps tmp;  // the fields ref_pic_list_struct() depends on
    tmp.weightedPred = wp;
    tmp.weightedBipred = wbp;
    tmp.longTermRefPics = lt;
    tmp.interLayerPredictionEnabled = ilp;
    tmp.log2MaxPicOrderCntLsbMinus4 = parsed.log2MaxPicOrderCntLsbMinus4;
    for (int i = 0; i < (same ? 1 : 2) && !r.failed(); ++i) {
      uint32_t n = std::min<uint32_t>(r.ue(idx("sps_num_ref_pic_lists", i)), 64);
      for (uint32_t j = 0; j < n && !r.failed(); ++j) refPicListStruct(r, tmp, i, int(j), int(n));
    }
  }
  r.flag("sps_ref_wraparound_enabled_flag");
  if (r.flag("sps_temporal_mvp_enabled_flag")) r.flag("sps_sbtmvp_enabled_flag");
  bool amvr = r.flag("sps_amvr_enabled_flag");
  if (r.flag("sps_bdof_enabled_flag")) r.flag("sps_bdof_control_present_in_ph_flag");
  r.flag("sps_smvd_enabled_flag");
  if (r.flag("sps_dmvr_enabled_flag")) r.flag("sps_dmvr_control_present_in_ph_flag");
  if (r.flag("sps_mmvd_enabled_flag")) r.flag("sps_mmvd_fullpel_only_enabled_flag");
  uint32_t six = r.ue("sps_six_minus_max_num_merge_cand");
  r.flag("sps_sbt_enabled_flag");
  if (r.flag("sps_affine_enabled_flag")) {
    r.ue("sps_five_minus_max_num_subblock_merge_cand");
    r.flag("sps_6param_affine_enabled_flag");
    if (amvr) r.flag("sps_affine_amvr_enabled_flag");
    if (r.flag("sps_affine_prof_enabled_flag")) r.flag("sps_prof_control_present_in_ph_flag");
  }
  r.flag("sps_bcw_enabled_flag");
  r.flag("sps_ciip_enabled_flag");
  int maxMerge = 6 - int(six);
  if (maxMerge >= 2)
    if (r.flag("sps_gpm_enabled_flag") && maxMerge >= 3) r.ue("sps_max_num_merge_cand_minus_max_num_gpm_cand");
  r.ue("sps_log2_parallel_merge_level_minus2");
  r.flag("sps_isp_enabled_flag");
  r.flag("sps_mrl_enabled_flag");
  r.flag("sps_mip_enabled_flag");
  if (cf != 0) r.flag("sps_cclm_enabled_flag");
  if (cf == 1) {
    r.flag("sps_chroma_horizontal_collocated_flag");
    r.flag("sps_chroma_vertical_collocated_flag");
  }
  bool palette = r.flag("sps_palette_enabled_flag");
  bool act = (cf == 3 && !tb64) ? r.flag("sps_act_enabled_flag") : false;
  if (ts || palette) r.ue("sps_min_qp_prime_ts");
  if (r.flag("sps_ibc_enabled_flag")) r.ue("sps_six_minus_max_num_ibc_merge_cand");
  if (r.flag("sps_ladf_enabled_flag")) {
    uint32_t n = r.u(2, "sps_num_ladf_intervals_minus2");
    r.se("sps_ladf_lowest_interval_qp_offset");
    for (uint32_t i = 0; i < n + 1; ++i) {
      r.se(idx("sps_ladf_qp_offset", i));
      r.ue(idx("sps_ladf_delta_threshold_minus1", i));
    }
  }
  bool esl = r.flag("sps_explicit_scaling_list_enabled_flag");
  if (lfnst && esl) r.flag("sps_scaling_matrix_for_lfnst_disabled_flag");
  bool altDisabled = (act && esl) ? r.flag("sps_scaling_matrix_for_alternative_colour_space_disabled_flag") : false;
  if (altDisabled) r.flag("sps_scaling_matrix_designated_colour_space_flag");
  r.flag("sps_dep_quant_enabled_flag");
  r.flag("sps_sign_data_hiding_enabled_flag");
  if (r.flag("sps_virtual_boundaries_enabled_flag")) {
    if (r.flag("sps_virtual_boundaries_present_flag")) {
      uint32_t nv = std::min<uint32_t>(r.ue("sps_num_ver_virtual_boundaries"), 3);
      for (uint32_t i = 0; i < nv; ++i) r.ue(idx("sps_virtual_boundary_pos_x_minus1", i));
      uint32_t nh = std::min<uint32_t>(r.ue("sps_num_hor_virtual_boundaries"), 3);
      for (uint32_t i = 0; i < nh; ++i) r.ue(idx("sps_virtual_boundary_pos_y_minus1", i));
    }
  }
  if (ptlPresent) {
    if (r.flag("sps_timing_hrd_params_present_flag")) {
      GeneralHrd g = generalTimingHrd(r);
      bool subCpb = maxSub > 0 ? r.flag("sps_sublayer_cpb_params_present_flag") : false;
      olsTimingHrd(r, g, subCpb ? 0 : maxSub, maxSub);
    }
  }
  r.flag("sps_field_seq_flag");
  if (r.flag("sps_vui_parameters_present_flag")) {
    uint32_t sz = std::min<uint32_t>(r.ue("sps_vui_payload_size_minus1"), 1023) + 1;
    r.byteAlignment("sps_vui_alignment_zero_bit");
    vuiParameters(r, size_t(sz) * 8);
  }
  if (r.flag("sps_extension_flag")) {
    bool range = r.flag("sps_range_extension_flag");
    uint32_t ext7 = r.u(7, "sps_extension_7bits");
    if (range) {
      Scope re(r, "sps_range_extension()");
      r.flag("sps_extended_precision_flag");
      if (ts) r.flag("sps_ts_residual_coding_rice_present_in_sh_flag");
      r.flag("sps_rrc_rice_extension_flag");
      r.flag("sps_persistent_rice_adaptation_enabled_flag");
      r.flag("sps_reverse_last_sig_coeff_enabled_flag");
    }
    if (ext7) rest(r, "sps_extension_data_flag (not traced)");
  }
  (void)bd;
  (void)jcbcr;
  r.rbspTrailingBits();
}

void tracePps(TraceReader& r, const VvcPps& parsed) {
  Scope sc(r, "pic_parameter_set_rbsp()");
  r.u(6, "pps_pic_parameter_set_id");
  r.u(4, "pps_seq_parameter_set_id");
  r.flag("pps_mixed_nalu_types_in_pic_flag");
  r.ue("pps_pic_width_in_luma_samples");
  r.ue("pps_pic_height_in_luma_samples");
  if (r.flag("pps_conformance_window_flag")) {
    r.ue("pps_conf_win_left_offset");
    r.ue("pps_conf_win_right_offset");
    r.ue("pps_conf_win_top_offset");
    r.ue("pps_conf_win_bottom_offset");
  }
  if (r.flag("pps_scaling_window_explicit_signalling_flag")) {
    r.se("pps_scaling_win_left_offset");
    r.se("pps_scaling_win_right_offset");
    r.se("pps_scaling_win_top_offset");
    r.se("pps_scaling_win_bottom_offset");
  }
  r.flag("pps_output_flag_present_flag");
  bool noPart = r.flag("pps_no_pic_partition_flag");
  if (r.flag("pps_subpic_id_mapping_present_flag")) {
    uint32_t n = 0;
    if (!noPart) n = std::min<uint32_t>(r.ue("pps_num_subpics_minus1"), 599);
    uint32_t len = std::min<uint32_t>(r.ue("pps_subpic_id_len_minus1"), 15) + 1;
    for (uint32_t i = 0; i <= n && !r.failed(); ++i) r.u(int(len), idx("pps_subpic_id", i));
  }
  if (!noPart) {
    Scope tp(r, "tile / slice partitioning");
    r.u(2, "pps_log2_ctu_size_minus5");
    uint32_t nc = std::min<uint32_t>(r.ue("pps_num_exp_tile_columns_minus1"), 19);
    uint32_t nr = std::min<uint32_t>(r.ue("pps_num_exp_tile_rows_minus1"), 439);
    for (uint32_t i = 0; i <= nc && !r.failed(); ++i) r.ue(idx("pps_tile_column_width_minus1", i));
    for (uint32_t i = 0; i <= nr && !r.failed(); ++i) r.ue(idx("pps_tile_row_height_minus1", i));
    r.info("NumTileColumns", parsed.numTileColumns);
    r.info("NumTileRows", parsed.numTileRows);
    bool rect = true;
    if (parsed.numTilesInPic() > 1) {
      r.flag("pps_loop_filter_across_tiles_enabled_flag");
      rect = r.flag("pps_rect_slice_flag");
    }
    bool single = rect ? r.flag("pps_single_slice_per_subpic_flag") : false;
    uint32_t ns = 0;
    if (rect && !single) {
      ns = std::min<uint32_t>(r.ue("pps_num_slices_in_pic_minus1"), 599);
      bool deltaPresent = ns > 1 ? r.flag("pps_tile_idx_delta_present_flag") : false;
      if (!parsed.sliceLayoutValid || parsed.slices.size() != size_t(ns) + 1) {
        rest(r, "slice layout (not traced: layout could not be derived)");
        return;
      }
      const int cols = parsed.numTileColumns;
      for (int i = 0; i < int(ns) && !r.failed(); ++i) {
        const VvcSliceLayout& sl = parsed.slices[size_t(i)];
        int tileX = sl.topLeftTileIdx % cols, tileY = sl.topLeftTileIdx / cols;
        r.info(idx("SliceTopLeftTileIdx", i), sl.topLeftTileIdx);
        uint32_t wm1 = 0, hm1 = 0;
        if (tileX != cols - 1) wm1 = r.ue(idx("pps_slice_width_in_tiles_minus1", i));
        if (tileY != parsed.numTileRows - 1 && (deltaPresent || tileX == 0)) hm1 = r.ue(idx("pps_slice_height_in_tiles_minus1", i));
        else hm1 = uint32_t(parsed.sliceHeightInTilesMinus1[size_t(i)]);
        if (wm1 == 0 && hm1 == 0 && parsed.rowHeight[size_t(tileY)] > 1) {
          uint32_t ne = r.ue(idx("pps_num_exp_slices_in_tile", i));
          for (uint32_t j = 0; j < ne && !r.failed(); ++j) r.ue(idx2("pps_exp_slice_height_in_ctus_minus1", i, j));
          // NumSlicesInTile: consecutive layout entries with the same top-left tile
          int k = i + 1;
          while (k < int(parsed.slices.size()) && parsed.slices[size_t(k)].topLeftTileIdx == sl.topLeftTileIdx &&
                 parsed.slices[size_t(k)].heightInCtus > 0)
            ++k;
          if (ne > 0) {
            r.info(idx("NumSlicesInTile", i), k - i);
            i = k - 1;
          }
        }
        if (deltaPresent && i < int(ns)) r.se(idx("pps_tile_idx_delta_val", i));
      }
    }
    if (!rect || single || ns > 0) r.flag("pps_loop_filter_across_slices_enabled_flag");
  }
  r.flag("pps_cabac_init_present_flag");
  r.ue("pps_num_ref_idx_default_active_minus1[0]");
  r.ue("pps_num_ref_idx_default_active_minus1[1]");
  r.flag("pps_rpl1_idx_present_flag");
  bool wp = r.flag("pps_weighted_pred_flag");
  bool wbp = r.flag("pps_weighted_bipred_flag");
  if (r.flag("pps_ref_wraparound_enabled_flag")) r.ue("pps_pic_width_minus_wraparound_offset");
  r.se("pps_init_qp_minus26");
  r.flag("pps_cu_qp_delta_enabled_flag");
  bool chroma = r.flag("pps_chroma_tool_offsets_present_flag");
  if (chroma) {
    r.se("pps_cb_qp_offset");
    r.se("pps_cr_qp_offset");
    bool jc = r.flag("pps_joint_cbcr_qp_offset_present_flag");
    if (jc) r.se("pps_joint_cbcr_qp_offset_value");
    r.flag("pps_slice_chroma_qp_offsets_present_flag");
    if (r.flag("pps_cu_chroma_qp_offset_list_enabled_flag")) {
      uint32_t n = std::min<uint32_t>(r.ue("pps_chroma_qp_offset_list_len_minus1"), 5);
      for (uint32_t i = 0; i <= n; ++i) {
        r.se(idx("pps_cb_qp_offset_list", i));
        r.se(idx("pps_cr_qp_offset_list", i));
        if (jc) r.se(idx("pps_joint_cbcr_qp_offset_list", i));
      }
    }
  }
  if (r.flag("pps_deblocking_filter_control_present_flag")) {
    bool ovr = r.flag("pps_deblocking_filter_override_enabled_flag");
    bool dis = r.flag("pps_deblocking_filter_disabled_flag");
    if (!noPart && ovr) r.flag("pps_dbf_info_in_ph_flag");
    if (!dis) {
      r.se("pps_luma_beta_offset_div2");
      r.se("pps_luma_tc_offset_div2");
      if (chroma) {
        r.se("pps_cb_beta_offset_div2");
        r.se("pps_cb_tc_offset_div2");
        r.se("pps_cr_beta_offset_div2");
        r.se("pps_cr_tc_offset_div2");
      }
    }
  }
  if (!noPart) {
    bool rplInPh = r.flag("pps_rpl_info_in_ph_flag");
    r.flag("pps_sao_info_in_ph_flag");
    r.flag("pps_alf_info_in_ph_flag");
    if ((wp || wbp) && rplInPh) r.flag("pps_wp_info_in_ph_flag");
    r.flag("pps_qp_delta_info_in_ph_flag");
  }
  r.flag("pps_picture_header_extension_present_flag");
  r.flag("pps_slice_header_extension_present_flag");
  if (r.flag("pps_extension_flag")) rest(r, "pps_extension_data_flag (not traced)");
  else r.rbspTrailingBits();
}

void traceVps(TraceReader& r, const VvcVps& v) {
  Scope sc(r, "video_parameter_set_rbsp()");
  r.u(4, "vps_video_parameter_set_id");
  uint32_t ml = r.u(6, "vps_max_layers_minus1");
  uint32_t ms = r.u(3, "vps_max_sublayers_minus1");
  bool defTid = true, allIndep = true;
  if (ml > 0 && ms > 0) defTid = r.flag("vps_default_ptl_dpb_hrd_max_tid_flag");
  if (ml > 0) allIndep = r.flag("vps_all_independent_layers_flag");
  for (uint32_t i = 0; i <= ml && !r.failed(); ++i) {
    r.u(6, idx("vps_layer_id", i));
    if (i > 0 && !allIndep) {
      if (!r.flag(idx("vps_independent_layer_flag", i))) {
        bool maxTid = r.flag(idx("vps_max_tid_ref_present_flag", i));
        for (uint32_t j = 0; j < i; ++j)
          if (r.flag(idx2("vps_direct_ref_layer_flag", i, j)) && maxTid) r.u(3, idx2("vps_max_tid_il_ref_pics_plus1", i, j));
      }
    }
  }
  uint32_t numPtls = 0;
  bool eachOls = true;
  if (ml > 0) {
    eachOls = allIndep ? r.flag("vps_each_layer_is_an_ols_flag") : false;
    if (!eachOls) {
      uint32_t mode = !allIndep ? r.u(2, "vps_ols_mode_idc") : 2;
      if (mode == 2) {
        uint32_t n = r.u(8, "vps_num_output_layer_sets_minus2");
        for (uint32_t i = 1; i <= n + 1 && !r.failed(); ++i)
          for (uint32_t j = 0; j <= ml; ++j) r.flag(idx2("vps_ols_output_layer_flag", i, j));
      }
    }
    numPtls = r.u(8, "vps_num_ptls_minus1");
  }
  r.info("TotalNumOlss", v.totalNumOlss);
  r.info("NumMultiLayerOlss", v.numMultiLayerOlss);
  std::vector<bool> pt(numPtls + 1, true);
  std::vector<int> tid(numPtls + 1, int(ms));
  for (uint32_t i = 0; i <= numPtls && !r.failed(); ++i) {
    if (i > 0) pt[i] = r.flag(idx("vps_pt_present_flag", i));
    if (!defTid) tid[i] = int(r.u(3, idx("vps_ptl_max_tid", i)));
  }
  r.byteAlignment("vps_ptl_alignment_zero_bit");
  for (uint32_t i = 0; i <= numPtls && !r.failed(); ++i) ptl(r, pt[i], tid[i]);
  for (int i = 0; i < v.totalNumOlss && !r.failed(); ++i)
    if (numPtls > 0 && int(numPtls) + 1 != v.totalNumOlss) r.u(8, idx("vps_ols_ptl_idx", i));
  if (!eachOls) {
    uint32_t nd = std::min<uint32_t>(r.ue("vps_num_dpb_params_minus1"), 64);
    bool subDpb = ms > 0 ? r.flag("vps_sublayer_dpb_params_present_flag") : false;
    for (uint32_t i = 0; i <= nd && !r.failed(); ++i) {
      int t = defTid ? int(ms) : int(r.u(3, idx("vps_dpb_max_tid", i)));
      dpbParameters(r, t, subDpb);
    }
    for (int i = 0; i < v.numMultiLayerOlss && !r.failed(); ++i) {
      r.ue(idx("vps_ols_dpb_pic_width", i));
      r.ue(idx("vps_ols_dpb_pic_height", i));
      r.u(2, idx("vps_ols_dpb_chroma_format", i));
      r.ue(idx("vps_ols_dpb_bitdepth_minus8", i));
      if (nd + 1 > 1 && int(nd) + 1 != v.numMultiLayerOlss) r.ue(idx("vps_ols_dpb_params_idx", i));
    }
  }
  if (r.flag("vps_timing_hrd_params_present_flag")) {
    GeneralHrd g = generalTimingHrd(r);
    bool subCpb = ms > 0 ? r.flag("vps_sublayer_cpb_params_present_flag") : false;
    uint32_t n = std::min<uint32_t>(r.ue("vps_num_ols_timing_hrd_params_minus1"), 64);
    for (uint32_t i = 0; i <= n && !r.failed(); ++i) {
      int t = defTid ? int(ms) : int(r.u(3, idx("vps_hrd_max_tid", i)));
      olsTimingHrd(r, g, subCpb ? 0 : t, t);
    }
    if (n > 0 && int(n) + 1 != v.numMultiLayerOlss)
      for (int i = 0; i < v.numMultiLayerOlss && !r.failed(); ++i) r.ue(idx("vps_ols_timing_hrd_idx", i));
  }
  if (r.flag("vps_extension_flag")) rest(r, "vps_extension_data_flag (not traced)");
  else r.rbspTrailingBits();
}

void traceAps(TraceReader& r) {
  Scope sc(r, "adaptation_parameter_set_rbsp()");
  uint32_t type = r.u(3, "aps_params_type");
  r.annotate(vvcApsTypeName(int(type)));
  r.u(5, "aps_adaptation_parameter_set_id");
  bool chroma = r.flag("aps_chroma_present_flag");
  if (type == 0) {
    Scope a(r, "alf_data() (header)");
    r.flag("alf_luma_filter_signal_flag");
    if (chroma) {
      r.flag("alf_chroma_filter_signal_flag");
      r.flag("alf_cc_cb_filter_signal_flag");
      r.flag("alf_cc_cr_filter_signal_flag");
    }
    rest(r, "alf filter data + aps_extension_flag (not traced)");
  } else if (type == 1) {
    {
      Scope l(r, "lmcs_data()");
      uint32_t minBin = std::min<uint32_t>(r.ue("lmcs_min_bin_idx"), 15);
      uint32_t dmax = std::min<uint32_t>(r.ue("lmcs_delta_max_bin_idx"), 15);
      uint32_t prec = std::min<uint32_t>(r.ue("lmcs_delta_cw_prec_minus1"), 14) + 1;
      for (uint32_t i = minBin; i <= 15 - dmax && !r.failed(); ++i)
        if (r.u(int(prec), idx("lmcs_delta_abs_cw", i)) > 0) r.flag(idx("lmcs_delta_sign_cw_flag", i));
      if (chroma)
        if (r.u(3, "lmcs_delta_abs_crs") > 0) r.flag("lmcs_delta_sign_crs_flag");
    }
    if (r.flag("aps_extension_flag")) rest(r, "aps_extension_data_flag (not traced)");
    else r.rbspTrailingBits();
  } else {
    rest(r, "scaling_list_data() + aps_extension_flag (not traced)");
  }
}

// ---------------------------------------------------------------- picture header / slice header

void phStructure(TraceReader& r, const VvcSps& s, const VvcPps& p, const VvcPictureHeader& ph) {
  Scope sc(r, "picture_header_structure()");
  bool gi = r.flag("ph_gdr_or_irap_pic_flag");
  bool nonRef = r.flag("ph_non_ref_pic_flag");
  bool gdr = gi ? r.flag("ph_gdr_pic_flag") : false;
  bool inter = r.flag("ph_inter_slice_allowed_flag");
  bool intra = inter ? r.flag("ph_intra_slice_allowed_flag") : true;
  r.ue("ph_pic_parameter_set_id");
  r.u(s.log2MaxPicOrderCntLsb(), "ph_pic_order_cnt_lsb");
  if (gdr) r.ue("ph_recovery_poc_cnt");
  for (size_t i = 0; i < s.extraPhBitPresent.size(); ++i)
    if (s.extraPhBitPresent[i]) r.flag(idx("ph_extra_bit", int64_t(i)));
  if (s.pocMsbCycleFlag)
    if (r.flag("ph_poc_msb_cycle_present_flag")) r.u(s.pocMsbCycleLenMinus1 + 1, "ph_poc_msb_cycle_val");
  if (s.alfEnabled && p.alfInfoInPh) {
    if (r.flag("ph_alf_enabled_flag")) {
      uint32_t n = r.u(3, "ph_num_alf_aps_ids_luma");
      for (uint32_t i = 0; i < n; ++i) r.u(3, idx("ph_alf_aps_id_luma", i));
      bool cb = false, cr = false;
      if (s.chromaFormatIdc != 0) {
        cb = r.flag("ph_alf_cb_enabled_flag");
        cr = r.flag("ph_alf_cr_enabled_flag");
      }
      if (cb || cr) r.u(3, "ph_alf_aps_id_chroma");
      if (s.ccalfEnabled) {
        if (r.flag("ph_alf_cc_cb_enabled_flag")) r.u(3, "ph_alf_cc_cb_aps_id");
        if (r.flag("ph_alf_cc_cr_enabled_flag")) r.u(3, "ph_alf_cc_cr_aps_id");
      }
    }
  }
  if (s.lmcsEnabled)
    if (r.flag("ph_lmcs_enabled_flag")) {
      r.u(2, "ph_lmcs_aps_id");
      if (s.chromaFormatIdc != 0) r.flag("ph_chroma_residual_scale_flag");
    }
  if (s.explicitScalingListEnabled)
    if (r.flag("ph_explicit_scaling_list_enabled_flag")) r.u(3, "ph_scaling_list_aps_id");
  if (s.virtualBoundariesEnabled && !s.virtualBoundariesPresent)
    if (r.flag("ph_virtual_boundaries_present_flag")) {
      uint32_t nv = std::min<uint32_t>(r.ue("ph_num_ver_virtual_boundaries"), 3);
      for (uint32_t i = 0; i < nv; ++i) r.ue(idx("ph_virtual_boundary_pos_x_minus1", i));
      uint32_t nh = std::min<uint32_t>(r.ue("ph_num_hor_virtual_boundaries"), 3);
      for (uint32_t i = 0; i < nh; ++i) r.ue(idx("ph_virtual_boundary_pos_y_minus1", i));
    }
  if (p.outputFlagPresent && !nonRef) r.flag("ph_pic_output_flag");
  if (p.rplInfoInPh) refPicLists(r, s, p, ph.rpl);
  bool ovr = s.partitionConstraintsOverrideEnabled ? r.flag("ph_partition_constraints_override_flag") : false;
  if (intra) {
    if (ovr) {
      r.ue("ph_log2_diff_min_qt_min_cb_intra_slice_luma");
      if (r.ue("ph_max_mtt_hierarchy_depth_intra_slice_luma") != 0) {
        r.ue("ph_log2_diff_max_bt_min_qt_intra_slice_luma");
        r.ue("ph_log2_diff_max_tt_min_qt_intra_slice_luma");
      }
      if (s.qtbttDualTreeIntra) {
        r.ue("ph_log2_diff_min_qt_min_cb_intra_slice_chroma");
        if (r.ue("ph_max_mtt_hierarchy_depth_intra_slice_chroma") != 0) {
          r.ue("ph_log2_diff_max_bt_min_qt_intra_slice_chroma");
          r.ue("ph_log2_diff_max_tt_min_qt_intra_slice_chroma");
        }
      }
    }
    if (p.cuQpDeltaEnabled) r.ue("ph_cu_qp_delta_subdiv_intra_slice");
    if (p.cuChromaQpOffsetListEnabled) r.ue("ph_cu_chroma_qp_offset_subdiv_intra_slice");
  }
  if (inter) {
    if (ovr) {
      r.ue("ph_log2_diff_min_qt_min_cb_inter_slice");
      if (r.ue("ph_max_mtt_hierarchy_depth_inter_slice") != 0) {
        r.ue("ph_log2_diff_max_bt_min_qt_inter_slice");
        r.ue("ph_log2_diff_max_tt_min_qt_inter_slice");
      }
    }
    if (p.cuQpDeltaEnabled) r.ue("ph_cu_qp_delta_subdiv_inter_slice");
    if (p.cuChromaQpOffsetListEnabled) r.ue("ph_cu_chroma_qp_offset_subdiv_inter_slice");
    if (s.temporalMvpEnabled)
      if (r.flag("ph_temporal_mvp_enabled_flag") && p.rplInfoInPh) {
        bool l0 = true;
        if (ph.rpl.rpl[1].numRefEntries > 0) l0 = r.flag("ph_collocated_from_l0_flag");
        if ((l0 && ph.rpl.rpl[0].numRefEntries > 1) || (!l0 && ph.rpl.rpl[1].numRefEntries > 1)) r.ue("ph_collocated_ref_idx");
      }
    if (s.mmvdFullpelOnlyEnabled) r.flag("ph_mmvd_fullpel_only_flag");
    if (!p.rplInfoInPh || ph.rpl.rpl[1].numRefEntries > 0) {
      r.flag("ph_mvd_l1_zero_flag");
      if (s.bdofControlPresentInPh) r.flag("ph_bdof_disabled_flag");
      if (s.dmvrControlPresentInPh) r.flag("ph_dmvr_disabled_flag");
    }
    if (s.profControlPresentInPh) r.flag("ph_prof_disabled_flag");
    if ((p.weightedPred || p.weightedBipred) && p.wpInfoInPh) predWeightTable(r, s, p, ph.predWeightTable, ph.rpl.rpl[1].numRefEntries > 0);
  }
  if (p.qpDeltaInfoInPh) r.se("ph_qp_delta");
  if (s.jointCbcrEnabled) r.flag("ph_joint_cbcr_sign_flag");
  if (s.saoEnabled && p.saoInfoInPh) {
    r.flag("ph_sao_luma_enabled_flag");
    if (s.chromaFormatIdc != 0) r.flag("ph_sao_chroma_enabled_flag");
  }
  if (p.dbfInfoInPh)
    if (r.flag("ph_deblocking_params_present_flag")) {
      bool dis = false;
      if (!p.deblockingFilterDisabled) dis = r.flag("ph_deblocking_filter_disabled_flag");
      if (!dis) {
        r.se("ph_luma_beta_offset_div2");
        r.se("ph_luma_tc_offset_div2");
        if (p.chromaToolOffsetsPresent) {
          r.se("ph_cb_beta_offset_div2");
          r.se("ph_cb_tc_offset_div2");
          r.se("ph_cr_beta_offset_div2");
          r.se("ph_cr_tc_offset_div2");
        }
      }
    }
  if (p.pictureHeaderExtensionPresent) {
    uint32_t n = std::min<uint32_t>(r.ue("ph_extension_length"), 256);
    if (n) r.bytes(n, "ph_extension_data_byte[]");
  }
}

void sliceHeader(TraceReader& r, int nalType, const VvcSps& s, const VvcPps& p, const VvcPictureHeader& ph,
                 const VvcSliceHeader& sh) {
  Scope sc(r, "slice_header()");
  bool phInSh = r.flag("sh_picture_header_in_slice_header_flag");
  if (phInSh) phStructure(r, s, p, ph);
  if (s.subpicInfoPresent) r.u(s.subpicIdLenMinus1 + 1, "sh_subpic_id");
  const int numTiles = p.numTilesInPic();
  int nsSub = sh.subpicIdx < int(p.numSlicesInSubpic.size()) ? p.numSlicesInSubpic[size_t(sh.subpicIdx)] : 1;
  if ((p.rectSliceFlag && nsSub > 1) || (!p.rectSliceFlag && numTiles > 1))
    r.u(vvcCeilLog2(uint32_t(p.rectSliceFlag ? nsSub : numTiles)), "sh_slice_address");
  for (size_t i = 0; i < s.extraShBitPresent.size(); ++i)
    if (s.extraShBitPresent[i]) r.flag(idx("sh_extra_bit", int64_t(i)));
  if (!p.rectSliceFlag && numTiles - sh.sliceAddress > 1) r.ue("sh_num_tiles_in_slice_minus1");
  int type = 2;
  if (ph.interSliceAllowed) {
    type = int(r.ue("sh_slice_type"));
    r.annotate(vvcSliceTypeName(type));
  }
  if (nalType == kVvcNalIdrWRadl || nalType == kVvcNalIdrNLp || nalType == kVvcNalCra || nalType == kVvcNalGdr)
    r.flag("sh_no_output_of_prior_pics_flag");
  if (s.alfEnabled && !p.alfInfoInPh)
    if (r.flag("sh_alf_enabled_flag")) {
      uint32_t n = r.u(3, "sh_num_alf_aps_ids_luma");
      for (uint32_t i = 0; i < n; ++i) r.u(3, idx("sh_alf_aps_id_luma", i));
      bool cb = false, cr = false;
      if (s.chromaFormatIdc != 0) {
        cb = r.flag("sh_alf_cb_enabled_flag");
        cr = r.flag("sh_alf_cr_enabled_flag");
      }
      if (cb || cr) r.u(3, "sh_alf_aps_id_chroma");
      if (s.ccalfEnabled) {
        if (r.flag("sh_alf_cc_cb_enabled_flag")) r.u(3, "sh_alf_cc_cb_aps_id");
        if (r.flag("sh_alf_cc_cr_enabled_flag")) r.u(3, "sh_alf_cc_cr_aps_id");
      }
    }
  if (ph.lmcsEnabled && !phInSh) r.flag("sh_lmcs_used_flag");
  if (ph.explicitScalingListEnabled && !phInSh) r.flag("sh_explicit_scaling_list_used_flag");
  bool idr = nalType == kVvcNalIdrWRadl || nalType == kVvcNalIdrNLp;
  if (!p.rplInfoInPh && (!idr || s.idrRplPresent)) refPicLists(r, s, p, sh.rpl);
  int e0 = sh.rpl.rpl[0].numRefEntries, e1 = sh.rpl.rpl[1].numRefEntries;
  bool isB = type == 0, isP = type == 1;
  if ((type != 2 && e0 > 1) || (isB && e1 > 1))
    if (r.flag("sh_num_ref_idx_active_override_flag"))
      for (int i = 0; i < (isB ? 2 : 1); ++i)
        if ((i == 0 ? e0 : e1) > 1) r.ue(idx("sh_num_ref_idx_active_minus1", i));
  if (type != 2) {
    r.info("NumRefIdxActive[0]", sh.numRefIdxActive[0]);
    r.info("NumRefIdxActive[1]", sh.numRefIdxActive[1]);
    if (p.cabacInitPresent) r.flag("sh_cabac_init_flag");
    if (ph.temporalMvpEnabled && !p.rplInfoInPh) {
      bool l0 = isB ? r.flag("sh_collocated_from_l0_flag") : true;
      if ((l0 && sh.numRefIdxActive[0] > 1) || (!l0 && sh.numRefIdxActive[1] > 1)) r.ue("sh_collocated_ref_idx");
    }
    if (!p.wpInfoInPh && ((p.weightedPred && isP) || (p.weightedBipred && isB))) predWeightTable(r, s, p, sh.predWeightTable, e1 > 0);
  }
  if (!p.qpDeltaInfoInPh) r.se("sh_qp_delta");
  r.info("SliceQpY", sh.sliceQpY);
  if (p.sliceChromaQpOffsetsPresent) {
    r.se("sh_cb_qp_offset");
    r.se("sh_cr_qp_offset");
    if (s.jointCbcrEnabled) r.se("sh_joint_cbcr_qp_offset");
  }
  if (p.cuChromaQpOffsetListEnabled) r.flag("sh_cu_chroma_qp_offset_enabled_flag");
  if (s.saoEnabled && !p.saoInfoInPh) {
    r.flag("sh_sao_luma_used_flag");
    if (s.chromaFormatIdc != 0) r.flag("sh_sao_chroma_used_flag");
  }
  if (p.deblockingFilterOverrideEnabled && !p.dbfInfoInPh)
    if (r.flag("sh_deblocking_params_present_flag")) {
      bool dis = false;
      if (!p.deblockingFilterDisabled) dis = r.flag("sh_deblocking_filter_disabled_flag");
      if (!dis) {
        r.se("sh_luma_beta_offset_div2");
        r.se("sh_luma_tc_offset_div2");
        if (p.chromaToolOffsetsPresent) {
          r.se("sh_cb_beta_offset_div2");
          r.se("sh_cb_tc_offset_div2");
          r.se("sh_cr_beta_offset_div2");
          r.se("sh_cr_tc_offset_div2");
        }
      }
    }
  bool dq = s.depQuantEnabled ? r.flag("sh_dep_quant_used_flag") : false;
  bool sdh = (s.signDataHidingEnabled && !dq) ? r.flag("sh_sign_data_hiding_used_flag") : false;
  bool tsDis = (s.transformSkipEnabled && !dq && !sdh) ? r.flag("sh_ts_residual_coding_disabled_flag") : false;
  if (!tsDis && s.tsResidualCodingRicePresentInSh) r.u(3, "sh_ts_residual_coding_rice_idx_minus1");
  if (s.reverseLastSigCoeff) r.flag("sh_reverse_last_sig_coeff_flag");
  if (p.sliceHeaderExtensionPresent) {
    uint32_t n = std::min<uint32_t>(r.ue("sh_slice_header_extension_length"), 256);
    if (n) r.bytes(n, "sh_slice_header_extension_data_byte[]");
  }
  if (!sh.entryPointsKnown) {
    r.error("slice geometry unknown: entry points not traced");
    return;
  }
  r.info("NumEntryPoints", sh.numEntryPoints);
  if (sh.numEntryPoints > 0) {
    uint32_t len = std::min<uint32_t>(r.ue("sh_entry_offset_len_minus1"), 31) + 1;
    for (int i = 0; i < sh.numEntryPoints && !r.failed(); ++i) r.u(int(len), idx("sh_entry_point_offset_minus1", i));
  }
  r.fixed(1, "alignment_bit_equal_to_one");
  r.byteAlignment("alignment_bit_equal_to_zero");
}

// ---------------------------------------------------------------- SEI

void traceSei(TraceReader& r, const uint8_t* rbsp, size_t size, bool prefix, const VvcSeiContext& sctx) {
  Scope sc(r, "sei_rbsp()");
  const size_t base = r.bitPos() / 8;  // reader byte position of rbsp[0]
  int guard = 0;
  while (r.moreRbspData() && !r.failed() && ++guard < 256) {
    size_t start = r.bitPos() / 8 - base;
    uint32_t type = 0, sz = 0;
    {
      // peek the header to name the structure
      size_t pos = start;
      while (pos < size && rbsp[pos] == 0xFF) {
        type += 255;
        ++pos;
      }
      if (pos < size) type += rbsp[pos];
    }
    Scope ms(r, strf("sei_message() { %s }", vvcSeiPayloadTypeName(int(type), prefix)));
    while (r.br().peek(8) == 0xFF && !r.failed()) r.fixed(8, "ff_byte");
    r.u(8, "last_payload_type_byte");
    while (r.br().peek(8) == 0xFF && !r.failed()) {
      r.fixed(8, "ff_byte");
      sz += 255;
    }
    sz += r.u(8, "last_payload_size_byte");
    r.info("payloadType", type);
    r.info("payloadSize", sz);
    size_t pstart = r.bitPos() / 8 - base;
    if (pstart + sz > size) {
      r.error("SEI payload exceeds the NAL unit");
      return;
    }
    VvcSei one;
    parseVvcSei(rbsp + start, (pstart - start) + sz, prefix, &one, &sctx);
    if (!one.messages.empty() && one.messages[0].fields.isObject()) {
      for (const auto& kv : one.messages[0].fields.asObject()) {
        std::string v = kv.second.isString() ? kv.second.asString() : kv.second.dump();
        if (v.size() > 200) v = v.substr(0, 200) + "...";
        r.info(kv.first, v);
      }
    }
    if (sz) r.bytes(sz, "sei_payload()");
  }
  r.rbspTrailingBits();
}

}  // namespace

void traceVvc(SyntaxTracer::Context& ctx, const SyntaxUnit& unit, const uint8_t* bytes, size_t size,
              SyntaxElement* root, bool observeOnly) {
  size_t ho = unit.headerOffset;
  if (size < ho + 2) return;
  const int type = bytes[ho + 1] >> 3;
  const int tid = std::max(0, int(bytes[ho + 1] & 7) - 1);
  NalUnit nal;
  bool nalOk = parseNalUnit(NalCodec::VVC, bytes + ho, size - ho, &nal);
  CtxLookup lookup(ctx);
  // --- context update (also done when tracing)
  VvcVps vps;
  VvcSps sps;
  VvcPps pps;
  VvcPictureHeader phNal;
  VvcSliceHeader sh;
  bool shOk = false;
  if (nalOk) {
    const uint8_t* rb = nal.rbsp.data();
    size_t rs = nal.rbsp.size();
    switch (type) {
      case kVvcNalVps:
        if (parseVvcVps(rb, rs, &vps) || vps.valid) ctx.vvcVps[vps.vpsId] = vps;
        break;
      case kVvcNalSps:
        if (parseVvcSps(rb, rs, &sps)) {
          ctx.vvcSps[sps.spsId] = sps;
          for (auto& kv : ctx.vvcPps)
            if (kv.second.spsId == sps.spsId) deriveVvcPpsWithSps(&kv.second, sps);
        }
        break;
      case kVvcNalPps:
        if (parseVvcPps(rb, rs, &pps)) {
          auto it = ctx.vvcSps.find(pps.spsId);
          if (it != ctx.vvcSps.end()) deriveVvcPpsWithSps(&pps, it->second);
          ctx.vvcPps[pps.ppsId] = pps;
          ctx.vvcPpsToSps[pps.ppsId] = pps.spsId;
        }
        break;
      case kVvcNalPh:
        parseVvcPictureHeader(rb, rs, lookup, &phNal);
        if (phNal.valid) ctx.vvcLastPh = phNal;
        break;
      case kVvcNalPrefixSei: {
        VvcSei sei;
        VvcSeiContext sctx;
        sctx.bp = ctx.vvcLastBp.present ? &ctx.vvcLastBp : nullptr;
        sctx.temporalId = tid;
        parseVvcSei(rb, rs, true, &sei, &sctx);
        if (sei.bufferingPeriod) ctx.vvcLastBp = sei.bp;
        break;
      }
      default:
        if (type <= 11 && !observeOnly && root) {
          parseVvcSliceHeader(rb, rs, type, lookup, ctx.vvcLastPh.valid ? &ctx.vvcLastPh : nullptr, &sh);
          shOk = sh.valid;
        }
        break;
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
    r.fixed(1, "nuh_reserved_zero_bit");
    r.u(6, "nuh_layer_id");
    r.u(5, "nal_unit_type");
    r.annotate(nalTypeName(NalCodec::VVC, type));
    r.u(3, "nuh_temporal_id_plus1");
  }
  switch (type) {
    case kVvcNalAud: {
      r.flag("aud_irap_or_gdr_flag");
      uint32_t t = r.u(3, "aud_pic_type");
      r.annotate(vvcAudPicTypeName(int(t)));
      r.rbspTrailingBits();
      break;
    }
    case kVvcNalOpi: {
      Scope sc(r, "operating_point_information_rbsp()");
      bool ols = r.flag("opi_ols_info_present_flag");
      bool htid = r.flag("opi_htid_info_present_flag");
      if (ols) r.ue("opi_ols_idx");
      if (htid) r.u(3, "opi_htid_plus1");
      if (r.flag("opi_extension_flag")) rest(r, "opi_extension_data_flag (not traced)");
      else r.rbspTrailingBits();
      break;
    }
    case kVvcNalDci: {
      Scope sc(r, "decoding_capability_information_rbsp()");
      r.u(4, "dci_reserved_zero_4bits");
      uint32_t n = r.u(4, "dci_num_ptls_minus1");
      for (uint32_t i = 0; i <= n && !r.failed(); ++i) ptl(r, true, 0);
      if (r.flag("dci_extension_flag")) rest(r, "dci_extension_data_flag (not traced)");
      else r.rbspTrailingBits();
      break;
    }
    case kVvcNalVps:
      traceVps(r, vps);
      break;
    case kVvcNalSps:
      traceSps(r, sps);
      break;
    case kVvcNalPps:
      if (pps.valid) tracePps(r, pps);
      else rest(r, "PPS could not be parsed");
      break;
    case kVvcNalPrefixAps:
    case kVvcNalSuffixAps:
      traceAps(r);
      break;
    case kVvcNalPh: {
      const VvcPps* p = lookup.lookupPps(phNal.ppsId);
      const VvcSps* s = p ? lookup.lookupSps(p->spsId) : nullptr;
      if (phNal.valid && p && s) {
        Scope sc(r, "picture_header_rbsp()");
        phStructure(r, *s, *p, phNal);
        r.rbspTrailingBits();
      } else {
        r.error("picture header: PPS / SPS unknown (observe the parameter sets first)");
        rest(r, "picture_header_structure() (not traced)");
      }
      break;
    }
    case kVvcNalPrefixSei:
    case kVvcNalSuffixSei: {
      VvcSeiContext sctx;
      sctx.bp = ctx.vvcLastBp.present ? &ctx.vvcLastBp : nullptr;
      sctx.temporalId = tid;
      // the tree is built on the RBSP of the payload (after the 2 byte header)
      traceSei(r, nal.rbsp.data(), nal.rbsp.size(), type == kVvcNalPrefixSei, sctx);
      break;
    }
    case kVvcNalEos:
    case kVvcNalEob:
      break;
    default:
      if (type <= 11) {
        Scope sc(r, strf("slice_layer_rbsp() { %s }", nalTypeName(NalCodec::VVC, type)));
        const VvcPps* p = shOk ? lookup.lookupPps(sh.ppsId) : nullptr;
        const VvcSps* s = p ? lookup.lookupSps(p->spsId) : nullptr;
        if (shOk && p && s) {
          const VvcPictureHeader& ph = sh.pictureHeaderInSliceHeader ? sh.ph : ctx.vvcLastPh;
          VvcPps local;
          const VvcPps* pp = p;
          if (p->numSlicesInSubpic.size() != s->subpics.size()) {
            local = *p;
            deriveVvcPpsWithSps(&local, *s);
            pp = &local;
          }
          sliceHeader(r, type, *s, *pp, ph, sh);
          if (r.bitsLeft() > 0) r.skipBits(r.bitsLeft(), "slice_data() (not traced)");
        } else {
          r.error("slice header: parameter sets / picture header unknown (observe them first)");
          if (r.bitsLeft() > 0) r.skipBits(r.bitsLeft(), "slice_header() + slice_data() (not traced)");
        }
      } else if (r.bitsLeft() > 0) {
        r.skipBits(r.bitsLeft(), "payload");
      }
      break;
  }
}

}  // namespace trace
}  // namespace codec
}  // namespace mats
