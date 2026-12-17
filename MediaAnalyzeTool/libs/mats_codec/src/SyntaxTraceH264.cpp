// H.264 syntax tracing (ITU-T H.264 7.3): NAL header, SPS (+VUI/HRD/scaling lists), PPS, SEI, AUD and
// slice headers down to the end of the slice header.
#include "SyntaxTraceContext.h"
#include "mats/codec/Nal.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {
namespace trace {

namespace {

bool highProfile(int p) {
  return p == 100 || p == 110 || p == 122 || p == 244 || p == 44 || p == 83 || p == 86 || p == 118 || p == 128 ||
         p == 138 || p == 139 || p == 134 || p == 135;
}

void scalingList(TraceReader& r, int i, int size) {
  Scope sc(r, strf("scaling_list( %d )", i));
  int last = 8, next = 8;
  for (int j = 0; j < size; ++j) {
    if (next != 0) {
      int delta = r.se(idx("delta_scale", j));
      next = (last + delta + 256) % 256;
      if (j == 0 && next == 0) {
        r.info("useDefaultScalingMatrixFlag", 1);
        break;
      }
    }
    last = next == 0 ? last : next;
  }
}

void hrdParameters(TraceReader& r, const char* name) {
  Scope sc(r, name);
  uint32_t cnt = r.ue("cpb_cnt_minus1");
  r.u(4, "bit_rate_scale");
  r.u(4, "cpb_size_scale");
  for (uint32_t i = 0; i <= cnt && i < 32; ++i) {
    r.ue(idx("bit_rate_value_minus1", i));
    r.ue(idx("cpb_size_value_minus1", i));
    r.flag(idx("cbr_flag", i));
  }
  r.u(5, "initial_cpb_removal_delay_length_minus1");
  r.u(5, "cpb_removal_delay_length_minus1");
  r.u(5, "dpb_output_delay_length_minus1");
  r.u(5, "time_offset_length");
}

void vuiParameters(TraceReader& r) {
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
      uint32_t mc = r.u(8, "matrix_coefficients");
      r.annotate(matrixCoefficientsName(int(mc)));
    }
  }
  if (r.flag("chroma_loc_info_present_flag")) {
    r.ue("chroma_sample_loc_type_top_field");
    r.ue("chroma_sample_loc_type_bottom_field");
  }
  if (r.flag("timing_info_present_flag")) {
    uint32_t n = r.u(32, "num_units_in_tick");
    uint32_t t = r.u(32, "time_scale");
    r.flag("fixed_frame_rate_flag");
    if (n) r.info("frame rate", fpsString(double(t) / (2.0 * n)));
  }
  bool nal = r.flag("nal_hrd_parameters_present_flag");
  if (nal) hrdParameters(r, "hrd_parameters() { NAL }");
  bool vcl = r.flag("vcl_hrd_parameters_present_flag");
  if (vcl) hrdParameters(r, "hrd_parameters() { VCL }");
  if (nal || vcl) r.flag("low_delay_hrd_flag");
  r.flag("pic_struct_present_flag");
  if (r.flag("bitstream_restriction_flag")) {
    r.flag("motion_vectors_over_pic_boundaries_flag");
    r.ue("max_bytes_per_pic_denom");
    r.ue("max_bits_per_mb_denom");
    r.ue("log2_max_mv_length_horizontal");
    r.ue("log2_max_mv_length_vertical");
    r.ue("max_num_reorder_frames");
    r.ue("max_dec_frame_buffering");
  }
}

void traceSps(TraceReader& r) {
  uint32_t profile = r.u(8, "profile_idc");
  bool cs[6];
  for (int i = 0; i < 6; ++i) cs[i] = r.flag(strf("constraint_set%d_flag", i));
  r.u(2, "reserved_zero_2bits");
  uint32_t level = r.u(8, "level_idc");
  r.annotate(avcLevelString(int(level), cs[3]));
  r.ue("seq_parameter_set_id");
  // annotate the profile now that the constraint flags are known
  r.info("profile", H264Parser::profileName(int(profile), cs));
  uint32_t chroma = 1;
  if (highProfile(int(profile))) {
    chroma = r.ue("chroma_format_idc");
    r.annotate(chromaFormatName(int(chroma)));
    if (chroma == 3) r.flag("separate_colour_plane_flag");
    r.ue("bit_depth_luma_minus8");
    r.ue("bit_depth_chroma_minus8");
    r.flag("qpprime_y_zero_transform_bypass_flag");
    if (r.flag("seq_scaling_matrix_present_flag")) {
      int n = chroma != 3 ? 8 : 12;
      for (int i = 0; i < n; ++i) {
        if (r.flag(idx("seq_scaling_list_present_flag", i))) scalingList(r, i, i < 6 ? 16 : 64);
      }
    }
  }
  r.ue("log2_max_frame_num_minus4");
  uint32_t pocType = r.ue("pic_order_cnt_type");
  if (pocType == 0) {
    r.ue("log2_max_pic_order_cnt_lsb_minus4");
  } else if (pocType == 1) {
    r.flag("delta_pic_order_always_zero_flag");
    r.se("offset_for_non_ref_pic");
    r.se("offset_for_top_to_bottom_field");
    uint32_t n = r.ue("num_ref_frames_in_pic_order_cnt_cycle");
    for (uint32_t i = 0; i < n && i < 256; ++i) r.se(idx("offset_for_ref_frame", i));
  }
  r.ue("max_num_ref_frames");
  r.flag("gaps_in_frame_num_value_allowed_flag");
  uint32_t w = r.ue("pic_width_in_mbs_minus1");
  uint32_t h = r.ue("pic_height_in_map_units_minus1");
  bool frameMbsOnly = r.flag("frame_mbs_only_flag");
  if (!frameMbsOnly) r.flag("mb_adaptive_frame_field_flag");
  r.flag("direct_8x8_inference_flag");
  r.info("coded size", strf("%ux%u", (w + 1) * 16, (h + 1) * 16 * (frameMbsOnly ? 1 : 2)));
  if (r.flag("frame_cropping_flag")) {
    r.ue("frame_crop_left_offset");
    r.ue("frame_crop_right_offset");
    r.ue("frame_crop_top_offset");
    r.ue("frame_crop_bottom_offset");
  }
  if (r.flag("vui_parameters_present_flag")) vuiParameters(r);
  r.rbspTrailingBits();
}

void tracePps(TraceReader& r, const SyntaxTracer::Context& ctx) {
  r.ue("pic_parameter_set_id");
  uint32_t spsId = r.ue("seq_parameter_set_id");
  r.flag("entropy_coding_mode_flag");
  r.annotate(r.last()->numeric ? "CABAC" : "CAVLC");
  r.flag("bottom_field_pic_order_in_frame_present_flag");
  uint32_t groups = r.ue("num_slice_groups_minus1");
  if (groups > 0) {
    uint32_t type = r.ue("slice_group_map_type");
    if (type == 0) {
      for (uint32_t i = 0; i <= groups && i < 8; ++i) r.ue(idx("run_length_minus1", i));
    } else if (type == 2) {
      for (uint32_t i = 0; i < groups && i < 8; ++i) {
        r.ue(idx("top_left", i));
        r.ue(idx("bottom_right", i));
      }
    } else if (type >= 3 && type <= 5) {
      r.flag("slice_group_change_direction_flag");
      r.ue("slice_group_change_rate_minus1");
    } else if (type == 6) {
      uint32_t n = r.ue("pic_size_in_map_units_minus1");
      int bits = ceilLog2(uint64_t(groups) + 1);
      for (uint32_t i = 0; i <= n && i < 100000 && !r.overrun(); ++i) r.u(bits, idx("slice_group_id", i));
    }
  }
  r.ue("num_ref_idx_l0_default_active_minus1");
  r.ue("num_ref_idx_l1_default_active_minus1");
  r.flag("weighted_pred_flag");
  r.u(2, "weighted_bipred_idc");
  r.se("pic_init_qp_minus26");
  r.se("pic_init_qs_minus26");
  r.se("chroma_qp_index_offset");
  r.flag("deblocking_filter_control_present_flag");
  r.flag("constrained_intra_pred_flag");
  r.flag("redundant_pic_cnt_present_flag");
  if (r.moreRbspData()) {
    bool t8 = r.flag("transform_8x8_mode_flag");
    if (r.flag("pic_scaling_matrix_present_flag")) {
      auto it = ctx.h264Sps.find(int(spsId));
      int chroma = it != ctx.h264Sps.end() ? it->second.chromaFormatIdc : 1;
      int n = 6 + ((chroma != 3) ? 2 : 6) * (t8 ? 1 : 0);
      for (int i = 0; i < n; ++i) {
        if (r.flag(idx("pic_scaling_list_present_flag", i))) scalingList(r, i, i < 6 ? 16 : 64);
      }
    }
    r.se("second_chroma_qp_index_offset");
  }
  r.rbspTrailingBits();
}

void clockTimestamp(TraceReader& r, const H264Sps* sps, int i) {
  Scope sc(r, strf("clock_timestamp( %d )", i));
  r.u(2, "ct_type");
  r.flag("nuit_field_based_flag");
  r.u(5, "counting_type");
  bool full = r.flag("full_timestamp_flag");
  r.flag("discontinuity_flag");
  r.flag("cnt_dropped_flag");
  r.u(8, "n_frames");
  if (full) {
    r.u(6, "seconds_value");
    r.u(6, "minutes_value");
    r.u(5, "hours_value");
  } else if (r.flag("seconds_flag")) {
    r.u(6, "seconds_value");
    if (r.flag("minutes_flag")) {
      r.u(6, "minutes_value");
      if (r.flag("hours_flag")) r.u(5, "hours_value");
    }
  }
  int tol = 24;
  if (sps && sps->vuiPresent) {
    if (sps->vui.nalHrdPresent) tol = sps->vui.nalHrd.timeOffsetLength;
    else if (sps->vui.vclHrdPresent) tol = sps->vui.vclHrd.timeOffsetLength;
  }
  if (tol > 0) r.i(tol, "time_offset");
}

void seiPayload(TraceReader& r, const SyntaxTracer::Context& ctx, int type, size_t size) {
  const H264Sps* sps = nullptr;
  auto spsIt = ctx.h264Sps.find(ctx.h264LastSpsId);
  if (spsIt != ctx.h264Sps.end()) sps = &spsIt->second;
  else if (!ctx.h264Sps.empty()) sps = &ctx.h264Sps.begin()->second;
  size_t start = r.bitPos();
  switch (type) {
    case 0: {  // buffering_period
      uint32_t id = r.ue("seq_parameter_set_id");
      auto it = ctx.h264Sps.find(int(id));
      const H264Sps* s = it != ctx.h264Sps.end() ? &it->second : nullptr;
      if (s && s->vuiPresent) {
        if (s->vui.nalHrdPresent) {
          int len = s->vui.nalHrd.initialCpbRemovalDelayLengthMinus1 + 1;
          for (int i = 0; i < s->vui.nalHrd.cpbCnt; ++i) {
            r.u(len, idx("initial_cpb_removal_delay", i));
            r.u(len, idx("initial_cpb_removal_delay_offset", i));
          }
        }
        if (s->vui.vclHrdPresent) {
          int len = s->vui.vclHrd.initialCpbRemovalDelayLengthMinus1 + 1;
          for (int i = 0; i < s->vui.vclHrd.cpbCnt; ++i) {
            r.u(len, idx("initial_cpb_removal_delay", i));
            r.u(len, idx("initial_cpb_removal_delay_offset", i));
          }
        }
      }
      break;
    }
    case 1: {  // pic_timing
      if (!sps || !sps->vuiPresent) {
        r.info("note", "pic_timing needs the active SPS VUI (not available)");
        break;
      }
      const HrdParameters* hrd = sps->vui.nalHrdPresent ? &sps->vui.nalHrd : (sps->vui.vclHrdPresent ? &sps->vui.vclHrd : nullptr);
      if (hrd) {
        r.u(hrd->auCpbRemovalDelayLengthMinus1 + 1, "cpb_removal_delay");
        r.u(hrd->dpbOutputDelayLengthMinus1 + 1, "dpb_output_delay");
      }
      if (sps->vui.picStructPresent) {
        static const int kNumClockTs[9] = {1, 1, 1, 2, 2, 3, 3, 2, 3};
        uint32_t ps = r.u(4, "pic_struct");
        int n = ps < 9 ? kNumClockTs[ps] : 0;
        for (int i = 0; i < n; ++i) {
          if (r.flag(idx("clock_timestamp_flag", i))) clockTimestamp(r, sps, i);
        }
      }
      break;
    }
    case 4: {  // user_data_registered_itu_t_t35
      uint32_t cc = r.u(8, "itu_t_t35_country_code");
      size_t used = 1;
      if (cc == 0xFF) {
        r.u(8, "itu_t_t35_country_code_extension_byte");
        ++used;
      }
      if (size > used) r.bytes(size - used, "itu_t_t35_payload_byte");
      break;
    }
    case 5: {  // user_data_unregistered
      r.bytes(16, "uuid_iso_iec_11578");
      if (size > 16) r.bytes(size - 16, "user_data_payload_byte", true);
      break;
    }
    case 6: {  // recovery_point
      r.ue("recovery_frame_cnt");
      r.flag("exact_match_flag");
      r.flag("broken_link_flag");
      r.u(2, "changing_slice_group_idc");
      break;
    }
    case 45: {  // frame_packing_arrangement
      r.ue("frame_packing_arrangement_id");
      if (!r.flag("frame_packing_arrangement_cancel_flag")) {
        r.u(7, "frame_packing_arrangement_type");
        r.flag("quincunx_sampling_flag");
        r.u(6, "content_interpretation_type");
      }
      break;
    }
    case 137: {  // mastering_display_colour_volume
      for (int c = 0; c < 3; ++c) {
        r.u(16, idx("display_primaries_x", c));
        r.u(16, idx("display_primaries_y", c));
      }
      r.u(16, "white_point_x");
      r.u(16, "white_point_y");
      r.u(32, "max_display_mastering_luminance");
      r.u(32, "min_display_mastering_luminance");
      break;
    }
    case 144: {  // content_light_level_info
      r.u(16, "max_content_light_level");
      r.u(16, "max_pic_average_light_level");
      break;
    }
    case 147: r.u(8, "preferred_transfer_characteristics"); break;
    default: r.bytes(size, "sei_payload_byte"); break;
  }
  // skip whatever was not traced (payload extension / reserved bits)
  size_t used = r.bitPos() - start;
  if (used < size * 8) r.skipBits(size * 8 - used, "reserved_payload_bits");
  if (used > size * 8) r.error("payload parsing exceeded payloadSize");
  r.seekBit(start + size * 8);
}

void traceSei(TraceReader& r, const SyntaxTracer::Context& ctx) {
  int count = 0;
  while (r.moreRbspData() && !r.failed() && count < 256) {
    size_t start = r.bitPos();
    int type = 0;
    size_t size = 0;
    // peek type/size to name the structure
    {
      BitReader peek = r.br();
      uint32_t b;
      while ((b = peek.u(8)) == 0xFF && !peek.overrun()) type += 255;
      type += int(b);
      while ((b = peek.u(8)) == 0xFF && !peek.overrun()) size += 255;
      size += b;
    }
    Scope sc(r, strf("sei_message() { %s }", h264SeiPayloadTypeName(type)));
    {
      uint32_t b;
      while ((b = r.br().peek(8)) == 0xFF && !r.overrun()) r.fixed(8, "ff_byte");
      r.u(8, "last_payload_type_byte");
      r.info("payloadType", type);
      while ((b = r.br().peek(8)) == 0xFF && !r.overrun()) r.fixed(8, "ff_byte");
      r.u(8, "last_payload_size_byte");
      r.info("payloadSize", int64_t(size));
    }
    if (size * 8 > r.bitsLeft()) {
      r.error("SEI payload exceeds the NAL unit");
      break;
    }
    {
      Scope ps(r, strf("sei_payload( %d, %zu )", type, size));
      seiPayload(r, ctx, type, size);
    }
    (void)start;
    ++count;
  }
  r.rbspTrailingBits();
}

void predWeightTable(TraceReader& r, const H264Sps& sps, int sliceTypeMod5, int numL0, int numL1) {
  Scope sc(r, "pred_weight_table()");
  r.ue("luma_log2_weight_denom");
  bool chroma = sps.chromaArrayType() != 0;
  if (chroma) r.ue("chroma_log2_weight_denom");
  for (int list = 0; list < (sliceTypeMod5 == 1 ? 2 : 1); ++list) {
    int n = list == 0 ? numL0 : numL1;
    const char* lw = list == 0 ? "luma_weight_l0" : "luma_weight_l1";
    const char* lo = list == 0 ? "luma_offset_l0" : "luma_offset_l1";
    const char* cw = list == 0 ? "chroma_weight_l0" : "chroma_weight_l1";
    const char* co = list == 0 ? "chroma_offset_l0" : "chroma_offset_l1";
    for (int i = 0; i < n && i < 32; ++i) {
      if (r.flag(idx(list == 0 ? "luma_weight_l0_flag" : "luma_weight_l1_flag", i))) {
        r.se(idx(lw, i));
        r.se(idx(lo, i));
      }
      if (chroma && r.flag(idx(list == 0 ? "chroma_weight_l0_flag" : "chroma_weight_l1_flag", i))) {
        for (int j = 0; j < 2; ++j) {
          r.se(idx2(cw, i, j));
          r.se(idx2(co, i, j));
        }
      }
    }
  }
}

void refPicListModification(TraceReader& r, int sliceTypeMod5) {
  Scope sc(r, "ref_pic_list_modification()");
  for (int list = 0; list < 2; ++list) {
    if (list == 0 && (sliceTypeMod5 == 2 || sliceTypeMod5 == 4)) continue;
    if (list == 1 && sliceTypeMod5 != 1) continue;
    if (r.flag(list == 0 ? "ref_pic_list_modification_flag_l0" : "ref_pic_list_modification_flag_l1")) {
      for (int i = 0; i < 64 && !r.failed(); ++i) {
        uint32_t idc = r.ue(idx("modification_of_pic_nums_idc", i));
        if (idc == 0 || idc == 1) r.ue(idx("abs_diff_pic_num_minus1", i));
        else if (idc == 2) r.ue(idx("long_term_pic_num", i));
        if (idc == 3 || idc > 5) break;
      }
    }
  }
}

void decRefPicMarking(TraceReader& r, bool idr) {
  Scope sc(r, "dec_ref_pic_marking()");
  if (idr) {
    r.flag("no_output_of_prior_pics_flag");
    r.flag("long_term_reference_flag");
    return;
  }
  if (r.flag("adaptive_ref_pic_marking_mode_flag")) {
    for (int i = 0; i < 66 && !r.failed(); ++i) {
      uint32_t op = r.ue(idx("memory_management_control_operation", i));
      if (op == 0 || op > 6) break;
      if (op == 1 || op == 3) r.ue(idx("difference_of_pic_nums_minus1", i));
      if (op == 2) r.ue(idx("long_term_pic_num", i));
      if (op == 3 || op == 6) r.ue(idx("long_term_frame_idx", i));
      if (op == 4) r.ue(idx("max_long_term_frame_idx_plus1", i));
    }
  }
}

void traceSliceHeader(TraceReader& r, SyntaxTracer::Context& ctx, int nalType, int nalRefIdc) {
  Scope sc(r, "slice_header()");
  r.ue("first_mb_in_slice");
  uint32_t sliceType = r.ue("slice_type");
  static const char* kTypes[5] = {"P", "B", "I", "SP", "SI"};
  r.annotate(kTypes[sliceType % 5]);
  uint32_t ppsId = r.ue("pic_parameter_set_id");
  auto pit = ctx.h264Pps.find(int(ppsId));
  if (pit == ctx.h264Pps.end()) {
    r.error(strf("PPS %u not available", ppsId));
    return;
  }
  const H264Pps& pps = pit->second;
  auto sit = ctx.h264Sps.find(pps.spsId);
  if (sit == ctx.h264Sps.end()) {
    r.error(strf("SPS %d not available", pps.spsId));
    return;
  }
  const H264Sps& sps = sit->second;
  ctx.h264LastSpsId = sps.spsId;
  int t = int(sliceType % 5);
  bool idr = nalType == 5;
  if (sps.separateColourPlane) r.u(2, "colour_plane_id");
  r.u(sps.log2MaxFrameNum, "frame_num");
  bool field = false;
  if (!sps.frameMbsOnly) {
    field = r.flag("field_pic_flag");
    if (field) r.flag("bottom_field_flag");
  }
  if (idr) r.ue("idr_pic_id");
  if (sps.picOrderCntType == 0) {
    r.u(sps.log2MaxPicOrderCntLsb, "pic_order_cnt_lsb");
    if (pps.bottomFieldPicOrderInFramePresent && !field) r.se("delta_pic_order_cnt_bottom");
  }
  if (sps.picOrderCntType == 1 && !sps.deltaPicOrderAlwaysZero) {
    r.se("delta_pic_order_cnt[0]");
    if (pps.bottomFieldPicOrderInFramePresent && !field) r.se("delta_pic_order_cnt[1]");
  }
  if (pps.redundantPicCntPresent) r.ue("redundant_pic_cnt");
  if (t == 1) r.flag("direct_spatial_mv_pred_flag");
  int numL0 = pps.numRefIdxL0DefaultActive, numL1 = pps.numRefIdxL1DefaultActive;
  if (t == 0 || t == 3 || t == 1) {
    if (r.flag("num_ref_idx_active_override_flag")) {
      numL0 = int(r.ue("num_ref_idx_l0_active_minus1")) + 1;
      if (t == 1) numL1 = int(r.ue("num_ref_idx_l1_active_minus1")) + 1;
    }
  }
  if (nalType == 20 || nalType == 21) {
    r.info("note", "ref_pic_list_mvc_modification() not traced");
    return;
  }
  refPicListModification(r, t);
  if ((pps.weightedPred && (t == 0 || t == 3)) || (pps.weightedBipredIdc == 1 && t == 1))
    predWeightTable(r, sps, t, numL0, numL1);
  if (nalRefIdc != 0) decRefPicMarking(r, idr);
  if (pps.entropyCodingMode && t != 2 && t != 4) r.ue("cabac_init_idc");
  int qpDelta = r.se("slice_qp_delta");
  r.info("SliceQPY", pps.picInitQp + qpDelta);
  if (t == 3 || t == 4) {
    if (t == 3) r.flag("sp_for_switch_flag");
    r.se("slice_qs_delta");
  }
  if (pps.deblockingFilterControlPresent) {
    uint32_t d = r.ue("disable_deblocking_filter_idc");
    if (d != 1) {
      r.se("slice_alpha_c0_offset_div2");
      r.se("slice_beta_offset_div2");
    }
  }
  if (pps.numSliceGroups > 1 && pps.sliceGroupMapType >= 3 && pps.sliceGroupMapType <= 5) {
    uint64_t picSizeInMapUnits = uint64_t(sps.picWidthInMbs) * uint64_t(sps.picHeightInMapUnits);
    uint64_t rate = uint64_t(pps.sliceGroupChangeRateMinus1) + 1;
    r.u(ceilLog2(picSizeInMapUnits / rate + 1), "slice_group_change_cycle");
  }
}

}  // namespace

void traceH264(SyntaxTracer::Context& ctx, const SyntaxUnit& unit, const uint8_t* bytes, size_t size,
               SyntaxElement* root, bool observeOnly) {
  size_t ho = unit.headerOffset;
  if (size <= ho) return;
  int type = bytes[ho] & 0x1F;
  if (type == kH264NalSps || type == kH264NalPps) {
    NalUnit nal;
    if (parseNalUnit(NalCodec::AVC, bytes + ho, size - ho, &nal)) {
      if (type == kH264NalSps) {
        H264Sps s;
        H264Parser::parseSps(nal.rbsp.data(), nal.rbsp.size(), &s);
        if (s.valid) {
          ctx.h264Sps[s.spsId] = s;
          ctx.h264LastSpsId = s.spsId;
        }
      } else {
        H264Pps p;
        BitReader peek(nal.rbsp);
        peek.ue();
        uint32_t spsId = peek.ue();
        auto it = ctx.h264Sps.find(int(spsId));
        H264Parser::parsePps(nal.rbsp.data(), nal.rbsp.size(), it != ctx.h264Sps.end() ? &it->second : nullptr, &p);
        if (p.valid) ctx.h264Pps[p.ppsId] = p;
      }
    }
  }
  if (observeOnly || !root) return;

  Rbsp rbsp;
  unescape(bytes, size, 0, &rbsp);
  TraceReader r(rbsp, root);
  traceStartCode(r, ho);
  int refIdc = 0;
  {
    Scope sc(r, "nal_unit_header()");
    r.fixed(1, "forbidden_zero_bit");
    refIdc = int(r.u(2, "nal_ref_idc"));
    r.u(5, "nal_unit_type");
    r.annotate(nalTypeName(NalCodec::AVC, type));
    if (type == 14 || type == 20 || type == 21) {
      bool svc = type != 21 ? r.flag("svc_extension_flag") : false;
      if (type == 21 && !svc) r.flag("avc_3d_extension_flag");
      r.skipBits(type == 21 ? 22 : 23, svc ? "nal_unit_header_svc_extension()" : "nal_unit_header_mvc_extension()");
    }
  }
  switch (type) {
    case kH264NalSps: {
      Scope sc(r, "seq_parameter_set_data()");
      traceSps(r);
      break;
    }
    case kH264NalPps: tracePps(r, ctx); break;
    case kH264NalSei: traceSei(r, ctx); break;
    case kH264NalAud: {
      uint32_t t = r.u(3, "primary_pic_type");
      static const char* kAud[8] = {"I", "I, P", "I, P, B", "SI", "SI, SP", "I, SI", "I, SI, P, SP", "I, SI, P, SP, B"};
      r.annotate(kAud[t & 7]);
      r.rbspTrailingBits();
      break;
    }
    case 1: case 2: case 5: case 19: case 20: case 21: {
      traceSliceHeader(r, ctx, type, refIdc);
      if (!r.failed() && r.bitsLeft() > 0) {
        size_t rest = r.bitsLeft();
        r.skipBits(rest, type == 2 ? "slice_data_partition_a() (not traced)" : "slice_data() (not traced)");
      }
      break;
    }
    case kH264NalFiller: r.bytes(r.bitsLeft() / 8, "ff_byte"); break;
    default:
      if (r.bitsLeft() > 0) r.skipBits(r.bitsLeft(), "rbsp payload (not traced)");
      break;
  }
}

}  // namespace trace
}  // namespace codec
}  // namespace mats
