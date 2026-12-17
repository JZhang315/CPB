#include "mats/codec/H264Parser.h"

#include <algorithm>
#include <cstring>

#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

namespace {

constexpr uint8_t kX264Uuid[16] = {0xdc, 0x45, 0xe9, 0xbd, 0xe6, 0xd9, 0x48, 0xb7,
                                   0x96, 0x2c, 0xd8, 0x20, 0xd9, 0x23, 0xee, 0xef};

int ceilLog2(uint32_t v) {
  int r = 0;
  while ((uint64_t(1) << r) < v) ++r;
  return r;
}

void parseScalingList(BitReader& br, uint8_t* list, int size, bool* useDefault) {
  int lastScale = 8, nextScale = 8;
  *useDefault = false;
  for (int j = 0; j < size; ++j) {
    if (nextScale != 0) {
      int delta = br.se();
      nextScale = (lastScale + delta + 256) % 256;
      *useDefault = (j == 0 && nextScale == 0);
    }
    list[j] = uint8_t(nextScale == 0 ? lastScale : nextScale);
    lastScale = list[j];
    if (br.overrun()) return;
  }
}

bool parseHrd(BitReader& br, HrdParameters* h) {
  h->present = true;
  uint32_t cpbCntMinus1 = br.ue();
  if (cpbCntMinus1 > 31) return false;
  h->cpbCnt = int(cpbCntMinus1) + 1;
  h->bitRateScale = int(br.u(4));
  h->cpbSizeScale = int(br.u(4));
  h->cpb.clear();
  for (int i = 0; i < h->cpbCnt; ++i) {
    HrdCpb c;
    c.bitRateValueMinus1 = br.ue();
    c.cpbSizeValueMinus1 = br.ue();
    c.cbrFlag = br.flag();
    h->cpb.push_back(c);
    if (br.overrun()) return false;
  }
  h->initialCpbRemovalDelayLengthMinus1 = int(br.u(5));
  h->auCpbRemovalDelayLengthMinus1 = int(br.u(5));
  h->dpbOutputDelayLengthMinus1 = int(br.u(5));
  h->timeOffsetLength = int(br.u(5));
  return !br.overrun();
}

bool parseVui(BitReader& br, H264Vui* v) {
  v->aspectRatioInfoPresent = br.flag();
  if (v->aspectRatioInfoPresent) {
    v->aspectRatioIdc = int(br.u(8));
    if (v->aspectRatioIdc == 255) {
      v->sarWidth = int(br.u(16));
      v->sarHeight = int(br.u(16));
    }
  }
  v->overscanInfoPresent = br.flag();
  if (v->overscanInfoPresent) v->overscanAppropriate = br.flag();
  v->videoSignalTypePresent = br.flag();
  if (v->videoSignalTypePresent) {
    v->videoFormat = int(br.u(3));
    v->videoFullRange = br.flag();
    v->colour.fullRange = v->videoFullRange;
    v->colour.fullRangeKnown = true;
    v->colour.present = br.flag();
    if (v->colour.present) {
      v->colour.primaries = int(br.u(8));
      v->colour.transfer = int(br.u(8));
      v->colour.matrix = int(br.u(8));
    }
  }
  v->chromaLocInfoPresent = br.flag();
  if (v->chromaLocInfoPresent) {
    v->chromaSampleLocTypeTopField = int(br.ue());
    v->chromaSampleLocTypeBottomField = int(br.ue());
  }
  v->timingInfoPresent = br.flag();
  if (v->timingInfoPresent) {
    v->numUnitsInTick = br.u(32);
    v->timeScale = br.u(32);
    v->fixedFrameRate = br.flag();
  }
  if (br.overrun()) return false;
  v->nalHrdPresent = br.flag();
  if (v->nalHrdPresent && !parseHrd(br, &v->nalHrd)) return false;
  v->vclHrdPresent = br.flag();
  if (v->vclHrdPresent && !parseHrd(br, &v->vclHrd)) return false;
  if (v->nalHrdPresent || v->vclHrdPresent) v->lowDelayHrd = br.flag();
  v->picStructPresent = br.flag();
  v->bitstreamRestriction = br.flag();
  if (v->bitstreamRestriction) {
    v->motionVectorsOverPicBoundaries = br.flag();
    v->maxBytesPerPicDenom = int(br.ue());
    v->maxBitsPerMbDenom = int(br.ue());
    v->log2MaxMvLengthHorizontal = int(br.ue());
    v->log2MaxMvLengthVertical = int(br.ue());
    v->maxNumReorderFrames = int(br.ue());
    v->maxDecFrameBuffering = int(br.ue());
  }
  return !br.overrun();
}

Json scalingListJson(const uint8_t* l, int n) {
  Json a = Json::array();
  for (int i = 0; i < n; ++i) a.push_back(int(l[i]));
  return a;
}

const char* picStructNames[] = {"frame", "top field", "bottom field", "top field, bottom field",
                                "bottom field, top field", "top, bottom, top", "bottom, top, bottom",
                                "frame doubling", "frame tripling"};

}  // namespace

// ---------------------------------------------------------------- Json of structures

Json H264ScalingLists::toJson() const {
  Json j = Json::object();
  j.set("scaling_matrix_present_flag", matrixPresent);
  if (!matrixPresent) return j;
  static const char* kNames[12] = {"Sl_4x4_Intra_Y", "Sl_4x4_Intra_Cb", "Sl_4x4_Intra_Cr", "Sl_4x4_Inter_Y",
                                   "Sl_4x4_Inter_Cb", "Sl_4x4_Inter_Cr", "Sl_8x8_Intra_Y", "Sl_8x8_Inter_Y",
                                   "Sl_8x8_Intra_Cb", "Sl_8x8_Inter_Cb", "Sl_8x8_Intra_Cr", "Sl_8x8_Inter_Cr"};
  for (int i = 0; i < 12; ++i) {
    if (!listPresent[i]) continue;
    Json e = Json::object();
    e.set("use_default_scaling_matrix_flag", useDefault[i]);
    if (!useDefault[i]) e.set("list", i < 6 ? scalingListJson(list4x4[i], 16) : scalingListJson(list8x8[i - 6], 64));
    j.set(kNames[i], e);
  }
  return j;
}

Rational H264Vui::sar() const {
  Rational r;
  if (!aspectRatioInfoPresent) return r;
  if (aspectRatioIdc == 255) {
    r.num = uint32_t(sarWidth);
    r.den = uint32_t(sarHeight);
    return r;
  }
  aspectRatioIdcToSar(aspectRatioIdc, &r);
  return r;
}

double H264Vui::frameRate() const {
  if (!timingInfoPresent || numUnitsInTick == 0 || timeScale == 0) return 0.0;
  return double(timeScale) / (2.0 * double(numUnitsInTick));
}

Json H264Vui::toJson() const {
  Json j = Json::object();
  j.set("aspect_ratio_info_present_flag", aspectRatioInfoPresent);
  if (aspectRatioInfoPresent) {
    j.set("aspect_ratio_idc", Json(strf("%d (%s)", aspectRatioIdc, aspectRatioIdcName(aspectRatioIdc))));
    if (aspectRatioIdc == 255) {
      j.set("sar_width", sarWidth);
      j.set("sar_height", sarHeight);
    }
  }
  j.set("overscan_info_present_flag", overscanInfoPresent);
  if (overscanInfoPresent) j.set("overscan_appropriate_flag", overscanAppropriate);
  j.set("video_signal_type_present_flag", videoSignalTypePresent);
  if (videoSignalTypePresent) {
    j.set("video_format", Json(strf("%d (%s)", videoFormat, videoFormatName(videoFormat))));
    j.set("video_full_range_flag", videoFullRange);
    j.set("colour_description_present_flag", colour.present);
    if (colour.present) {
      j.set("colour_primaries", Json(strf("%d (%s)", colour.primaries, colourPrimariesName(colour.primaries))));
      j.set("transfer_characteristics", Json(strf("%d (%s)", colour.transfer, transferCharacteristicsName(colour.transfer))));
      j.set("matrix_coefficients", Json(strf("%d (%s)", colour.matrix, matrixCoefficientsName(colour.matrix))));
    }
  }
  j.set("chroma_loc_info_present_flag", chromaLocInfoPresent);
  if (chromaLocInfoPresent) {
    j.set("chroma_sample_loc_type_top_field", chromaSampleLocTypeTopField);
    j.set("chroma_sample_loc_type_bottom_field", chromaSampleLocTypeBottomField);
  }
  j.set("timing_info_present_flag", timingInfoPresent);
  if (timingInfoPresent) {
    j.set("num_units_in_tick", Json(double(numUnitsInTick)));
    j.set("time_scale", Json(double(timeScale)));
    j.set("fixed_frame_rate_flag", fixedFrameRate);
    j.set("derived_frame_rate", fpsString(frameRate()));
  }
  j.set("nal_hrd_parameters_present_flag", nalHrdPresent);
  if (nalHrdPresent) j.set("nal_hrd_parameters", nalHrd.toJson());
  j.set("vcl_hrd_parameters_present_flag", vclHrdPresent);
  if (vclHrdPresent) j.set("vcl_hrd_parameters", vclHrd.toJson());
  if (nalHrdPresent || vclHrdPresent) j.set("low_delay_hrd_flag", lowDelayHrd);
  j.set("pic_struct_present_flag", picStructPresent);
  j.set("bitstream_restriction_flag", bitstreamRestriction);
  if (bitstreamRestriction) {
    j.set("motion_vectors_over_pic_boundaries_flag", motionVectorsOverPicBoundaries);
    j.set("max_bytes_per_pic_denom", maxBytesPerPicDenom);
    j.set("max_bits_per_mb_denom", maxBitsPerMbDenom);
    j.set("log2_max_mv_length_horizontal", log2MaxMvLengthHorizontal);
    j.set("log2_max_mv_length_vertical", log2MaxMvLengthVertical);
    j.set("max_num_reorder_frames", maxNumReorderFrames);
    j.set("max_dec_frame_buffering", maxDecFrameBuffering);
  }
  return j;
}

int H264Sps::width() const {
  int cropUnitX = 1;
  if (chromaArrayType() != 0) cropUnitX = (chromaFormatIdc == 1 || chromaFormatIdc == 2) ? 2 : 1;
  int w = codedWidth() - cropUnitX * (cropLeft + cropRight);
  return w > 0 ? w : 0;
}

int H264Sps::height() const {
  int cropUnitY = (2 - (frameMbsOnly ? 1 : 0));
  if (chromaArrayType() != 0) cropUnitY *= (chromaFormatIdc == 1) ? 2 : 1;
  int h = codedHeight() - cropUnitY * (cropTop + cropBottom);
  return h > 0 ? h : 0;
}

std::string H264Parser::profileName(int profileIdc, const bool cs[6]) {
  switch (profileIdc) {
    case 66: return cs[1] ? "Constrained Baseline" : "Baseline";
    case 77: return "Main";
    case 88: return "Extended";
    case 100:
      if (cs[4] && cs[5]) return "Constrained High";
      if (cs[4]) return "Progressive High";
      return "High";
    case 110:
      if (cs[3]) return "High 10 Intra";
      if (cs[4]) return "Progressive High 10";
      return "High 10";
    case 122: return cs[3] ? "High 4:2:2 Intra" : "High 4:2:2";
    case 244: return cs[3] ? "High 4:4:4 Intra" : "High 4:4:4 Predictive";
    case 44: return "CAVLC 4:4:4 Intra";
    case 83: return cs[5] ? "Scalable Constrained Baseline" : "Scalable Baseline";
    case 86:
      if (cs[3]) return "Scalable High Intra";
      if (cs[5]) return "Scalable Constrained High";
      return "Scalable High";
    case 118: return "Multiview High";
    case 128: return "Stereo High";
    case 134: return "MFC High";
    case 135: return "MFC Depth High";
    case 138: return "Multiview Depth High";
    case 139: return "Enhanced Multiview Depth High";
    default: return strf("Unknown (%d)", profileIdc);
  }
}

std::string H264Sps::profileName() const { return H264Parser::profileName(profileIdc, constraintSet); }

std::string H264Sps::levelName() const {
  bool cs3Level1b = constraintSet[3] && (profileIdc == 66 || profileIdc == 77 || profileIdc == 88);
  return avcLevelString(levelIdc, cs3Level1b);
}

Json H264Sps::toJson() const {
  Json j = Json::object();
  j.set("profile_idc", Json(strf("%d (%s)", profileIdc, profileName().c_str())));
  for (int i = 0; i < 6; ++i) j.set(strf("constraint_set%d_flag", i), constraintSet[i]);
  j.set("level_idc", Json(strf("%d (%s)", levelIdc, levelName().c_str())));
  j.set("seq_parameter_set_id", spsId);
  j.set("chroma_format_idc", Json(strf("%d (%s)", chromaFormatIdc, chromaFormatName(chromaFormatIdc))));
  if (chromaFormatIdc == 3) j.set("separate_colour_plane_flag", separateColourPlane);
  j.set("bit_depth_luma_minus8", bitDepthLuma - 8);
  j.set("bit_depth_chroma_minus8", bitDepthChroma - 8);
  j.set("qpprime_y_zero_transform_bypass_flag", qpprimeYZeroTransformBypass);
  j.set("seq_scaling_matrix_present_flag", scaling.matrixPresent);
  if (scaling.matrixPresent) j.set("seq_scaling_lists", scaling.toJson());
  j.set("log2_max_frame_num_minus4", log2MaxFrameNum - 4);
  j.set("pic_order_cnt_type", picOrderCntType);
  if (picOrderCntType == 0) j.set("log2_max_pic_order_cnt_lsb_minus4", log2MaxPicOrderCntLsb - 4);
  if (picOrderCntType == 1) {
    j.set("delta_pic_order_always_zero_flag", deltaPicOrderAlwaysZero);
    j.set("offset_for_non_ref_pic", offsetForNonRefPic);
    j.set("offset_for_top_to_bottom_field", offsetForTopToBottomField);
    j.set("num_ref_frames_in_pic_order_cnt_cycle", int(offsetForRefFrame.size()));
    Json a = Json::array();
    for (int o : offsetForRefFrame) a.push_back(o);
    j.set("offset_for_ref_frame", a);
  }
  j.set("max_num_ref_frames", maxNumRefFrames);
  j.set("gaps_in_frame_num_value_allowed_flag", gapsInFrameNumValueAllowed);
  j.set("pic_width_in_mbs_minus1", picWidthInMbs - 1);
  j.set("pic_height_in_map_units_minus1", picHeightInMapUnits - 1);
  j.set("frame_mbs_only_flag", frameMbsOnly);
  if (!frameMbsOnly) j.set("mb_adaptive_frame_field_flag", mbAdaptiveFrameField);
  j.set("direct_8x8_inference_flag", direct8x8Inference);
  j.set("frame_cropping_flag", frameCropping);
  if (frameCropping) {
    j.set("frame_crop_left_offset", cropLeft);
    j.set("frame_crop_right_offset", cropRight);
    j.set("frame_crop_top_offset", cropTop);
    j.set("frame_crop_bottom_offset", cropBottom);
  }
  j.set("derived_coded_size", Json(strf("%dx%d", codedWidth(), codedHeight())));
  j.set("derived_size", Json(strf("%dx%d", width(), height())));
  j.set("vui_parameters_present_flag", vuiPresent);
  if (vuiPresent) j.set("vui_parameters", vui.toJson());
  return j;
}

Json H264Pps::toJson() const {
  Json j = Json::object();
  j.set("pic_parameter_set_id", ppsId);
  j.set("seq_parameter_set_id", spsId);
  j.set("entropy_coding_mode_flag", Json(strf("%d (%s)", entropyCodingMode ? 1 : 0, entropyCodingMode ? "CABAC" : "CAVLC")));
  j.set("bottom_field_pic_order_in_frame_present_flag", bottomFieldPicOrderInFramePresent);
  j.set("num_slice_groups_minus1", numSliceGroups - 1);
  if (numSliceGroups > 1) {
    j.set("slice_group_map_type", sliceGroupMapType);
    if (sliceGroupMapType == 0) {
      Json a = Json::array();
      for (uint32_t v : runLengthMinus1) a.push_back(Json(double(v)));
      j.set("run_length_minus1", a);
    } else if (sliceGroupMapType == 2) {
      Json a = Json::array();
      for (size_t i = 0; i < topLeft.size(); ++i) a.push_back(Json(strf("%u-%u", topLeft[i], i < bottomRight.size() ? bottomRight[i] : 0u)));
      j.set("top_left/bottom_right", a);
    } else if (sliceGroupMapType >= 3 && sliceGroupMapType <= 5) {
      j.set("slice_group_change_direction_flag", sliceGroupChangeDirection);
      j.set("slice_group_change_rate_minus1", Json(double(sliceGroupChangeRateMinus1)));
    } else if (sliceGroupMapType == 6) {
      j.set("pic_size_in_map_units_minus1", Json(double(picSizeInMapUnits > 0 ? picSizeInMapUnits - 1 : 0)));
    }
  }
  j.set("num_ref_idx_l0_default_active_minus1", numRefIdxL0DefaultActive - 1);
  j.set("num_ref_idx_l1_default_active_minus1", numRefIdxL1DefaultActive - 1);
  j.set("weighted_pred_flag", weightedPred);
  const char* bipred = weightedBipredIdc == 0 ? "default" : (weightedBipredIdc == 1 ? "explicit" : "implicit");
  j.set("weighted_bipred_idc", Json(strf("%d (%s)", weightedBipredIdc, bipred)));
  j.set("pic_init_qp_minus26", picInitQp - 26);
  j.set("pic_init_qs_minus26", picInitQs - 26);
  j.set("chroma_qp_index_offset", chromaQpIndexOffset);
  j.set("deblocking_filter_control_present_flag", deblockingFilterControlPresent);
  j.set("constrained_intra_pred_flag", constrainedIntraPred);
  j.set("redundant_pic_cnt_present_flag", redundantPicCntPresent);
  if (hasExtendedFields) {
    j.set("transform_8x8_mode_flag", transform8x8Mode);
    j.set("pic_scaling_matrix_present_flag", scaling.matrixPresent);
    if (scaling.matrixPresent) j.set("pic_scaling_lists", scaling.toJson());
    j.set("second_chroma_qp_index_offset", secondChromaQpIndexOffset);
  }
  return j;
}

std::string H264ClockTimestamp::toString() const {
  return strf("%02d:%02d:%02d:%02d", hours, minutes, seconds, nFrames);
}

Json H264ClockTimestamp::toJson() const {
  Json j = Json::object();
  j.set("clock_timestamp_flag", present);
  if (!present) return j;
  j.set("ct_type", ctType);
  j.set("nuit_field_based_flag", nuitFieldBased);
  j.set("counting_type", countingType);
  j.set("full_timestamp_flag", fullTimestamp);
  j.set("discontinuity_flag", discontinuity);
  j.set("cnt_dropped_flag", cntDropped);
  j.set("n_frames", nFrames);
  j.set("seconds_value", seconds);
  j.set("minutes_value", minutes);
  j.set("hours_value", hours);
  j.set("time_offset", timeOffset);
  j.set("timecode", toString());
  return j;
}

const char* H264PicTiming::picStructName() const {
  if (picStruct >= 0 && picStruct <= 8) return picStructNames[picStruct];
  return "reserved";
}

Json H264PicTiming::toJson() const {
  Json j = Json::object();
  if (hasDelays) {
    j.set("cpb_removal_delay", Json(double(cpbRemovalDelay)));
    j.set("dpb_output_delay", Json(double(dpbOutputDelay)));
  }
  if (hasPicStruct) {
    j.set("pic_struct", Json(strf("%d (%s)", picStruct, picStructName())));
    Json a = Json::array();
    for (int i = 0; i < numClockTs && i < 3; ++i) a.push_back(clockTs[i].toJson());
    j.set("clock_timestamps", a);
  }
  return j;
}

Json H264BufferingPeriod::toJson() const {
  Json j = Json::object();
  j.set("seq_parameter_set_id", spsId);
  Json n = Json::array(), v = Json::array();
  for (const auto& d : nal) {
    Json e = Json::object();
    e.set("initial_cpb_removal_delay", Json(double(d.initialCpbRemovalDelay)));
    e.set("initial_cpb_removal_delay_offset", Json(double(d.initialCpbRemovalDelayOffset)));
    n.push_back(e);
  }
  for (const auto& d : vcl) {
    Json e = Json::object();
    e.set("initial_cpb_removal_delay", Json(double(d.initialCpbRemovalDelay)));
    e.set("initial_cpb_removal_delay_offset", Json(double(d.initialCpbRemovalDelayOffset)));
    v.push_back(e);
  }
  j.set("nal", n);
  j.set("vcl", v);
  return j;
}

Json H264RecoveryPoint::toJson() const {
  Json j = Json::object();
  j.set("recovery_frame_cnt", recoveryFrameCnt);
  j.set("exact_match_flag", exactMatch);
  j.set("broken_link_flag", brokenLink);
  j.set("changing_slice_group_idc", changingSliceGroupIdc);
  return j;
}

bool H264Sei::hasCcData() const {
  for (const auto& t : t35)
    if (t.hasCcData) return true;
  return false;
}
int H264Sei::ccPairCount() const {
  int n = 0;
  for (const auto& t : t35) n += t.ccCount;
  return n;
}

Json H264Sei::toJson() const {
  Json j = Json::object();
  for (const auto& m : messages) {
    std::string key = m.name;
    if (j.contains(key)) {
      int k = 2;
      while (j.contains(key + strf("#%d", k))) ++k;
      key += strf("#%d", k);
    }
    Json e = m.fields.isObject() ? m.fields : Json::object();
    e.set("payload_type", m.payloadType);
    e.set("payload_size", Json(double(m.payloadSize)));
    j.set(key, e);
  }
  return j;
}

const char* h264SeiPayloadTypeName(int type) {
  switch (type) {
    case 0: return "buffering_period";
    case 1: return "pic_timing";
    case 2: return "pan_scan_rect";
    case 3: return "filler_payload";
    case 4: return "user_data_registered_itu_t_t35";
    case 5: return "user_data_unregistered";
    case 6: return "recovery_point";
    case 7: return "dec_ref_pic_marking_repetition";
    case 8: return "spare_pic";
    case 9: return "scene_info";
    case 10: return "sub_seq_info";
    case 11: return "sub_seq_layer_characteristics";
    case 12: return "sub_seq_characteristics";
    case 13: return "full_frame_freeze";
    case 14: return "full_frame_freeze_release";
    case 15: return "full_frame_snapshot";
    case 16: return "progressive_refinement_segment_start";
    case 17: return "progressive_refinement_segment_end";
    case 18: return "motion_constrained_slice_group_set";
    case 19: return "film_grain_characteristics";
    case 20: return "deblocking_filter_display_preference";
    case 21: return "stereo_video_info";
    case 22: return "post_filter_hint";
    case 23: return "tone_mapping_info";
    case 24: return "scalability_info";
    case 25: return "sub_pic_scalable_layer";
    case 26: return "non_required_layer_rep";
    case 27: return "priority_layer_info";
    case 28: return "layers_not_present";
    case 29: return "layer_dependency_change";
    case 30: return "scalable_nesting";
    case 31: return "base_layer_temporal_hrd";
    case 32: return "quality_layer_integrity_check";
    case 33: return "redundant_pic_property";
    case 34: return "tl0_dep_rep_index";
    case 35: return "tl_switching_point";
    case 36: return "parallel_decoding_info";
    case 37: return "mvc_scalable_nesting";
    case 38: return "view_scalability_info";
    case 39: return "multiview_scene_info";
    case 40: return "multiview_acquisition_info";
    case 41: return "non_required_view_component";
    case 42: return "view_dependency_change";
    case 43: return "operation_points_not_present";
    case 44: return "base_view_temporal_hrd";
    case 45: return "frame_packing_arrangement";
    case 46: return "multiview_view_position";
    case 47: return "display_orientation";
    case 48: return "mvcd_scalable_nesting";
    case 49: return "mvcd_view_scalability_info";
    case 50: return "depth_representation_info";
    case 51: return "three_dimensional_reference_displays_info";
    case 52: return "depth_timing";
    case 53: return "depth_sampling_info";
    case 54: return "constrained_depth_parameter_set_identifier";
    case 56: return "green_metadata";
    case 137: return "mastering_display_colour_volume";
    case 142: return "colour_remapping_info";
    case 144: return "content_light_level_info";
    case 147: return "alternative_transfer_characteristics";
    case 148: return "ambient_viewing_environment";
    case 149: return "content_colour_volume";
    case 150: return "equirectangular_projection";
    case 151: return "cubemap_projection";
    case 154: return "sphere_rotation";
    case 155: return "regionwise_packing";
    case 156: return "omni_viewport";
    case 181: return "alternative_depth_info";
    case 200: return "sei_manifest";
    case 201: return "sei_prefix_indication";
    case 202: return "annotated_regions";
    case 205: return "shutter_interval_info";
    default: return "reserved_sei_message";
  }
}

Json H264PredWeightTable::toJson() const {
  Json j = Json::object();
  j.set("luma_log2_weight_denom", lumaLog2WeightDenom);
  j.set("chroma_log2_weight_denom", chromaLog2WeightDenom);
  auto listJson = [](const std::vector<H264WeightEntry>& l) {
    Json a = Json::array();
    for (const auto& e : l) {
      Json w = Json::object();
      w.set("luma_weight_flag", e.lumaWeightFlag);
      if (e.lumaWeightFlag) {
        w.set("luma_weight", e.lumaWeight);
        w.set("luma_offset", e.lumaOffset);
      }
      w.set("chroma_weight_flag", e.chromaWeightFlag);
      if (e.chromaWeightFlag) {
        w.set("chroma_weight", Json(strf("%d,%d", e.chromaWeight[0], e.chromaWeight[1])));
        w.set("chroma_offset", Json(strf("%d,%d", e.chromaOffset[0], e.chromaOffset[1])));
      }
      a.push_back(w);
    }
    return a;
  };
  j.set("l0", listJson(l0));
  if (!l1.empty()) j.set("l1", listJson(l1));
  return j;
}

bool H264DecRefPicMarking::hasMmco5() const {
  for (const auto& m : mmco)
    if (m.op == 5) return true;
  return false;
}

Json H264DecRefPicMarking::toJson() const {
  Json j = Json::object();
  j.set("no_output_of_prior_pics_flag", noOutputOfPriorPics);
  j.set("long_term_reference_flag", longTermReference);
  j.set("adaptive_ref_pic_marking_mode_flag", adaptiveRefPicMarkingMode);
  if (!mmco.empty()) {
    Json a = Json::array();
    for (const auto& m : mmco) {
      Json e = Json::object();
      e.set("memory_management_control_operation", Json(double(m.op)));
      if (m.op == 1 || m.op == 3) e.set("difference_of_pic_nums_minus1", Json(double(m.differenceOfPicNumsMinus1)));
      if (m.op == 2) e.set("long_term_pic_num", Json(double(m.longTermPicNum)));
      if (m.op == 3 || m.op == 6) e.set("long_term_frame_idx", Json(double(m.longTermFrameIdx)));
      if (m.op == 4) e.set("max_long_term_frame_idx_plus1", Json(double(m.maxLongTermFrameIdxPlus1)));
      a.push_back(e);
    }
    j.set("mmco", a);
  }
  return j;
}

const char* H264SliceHeader::sliceTypeName() const {
  switch (sliceTypeMod5()) {
    case 0: return "P";
    case 1: return "B";
    case 2: return "I";
    case 3: return "SP";
    case 4: return "SI";
  }
  return "?";
}

mats::PictureType H264SliceHeader::pictureType() const {
  switch (sliceTypeMod5()) {
    case 0: return mats::PictureType::P;
    case 1: return mats::PictureType::B;
    case 2: return mats::PictureType::I;
    case 3: return mats::PictureType::SP;
    case 4: return mats::PictureType::SI;
  }
  return mats::PictureType::Unknown;
}

Json H264SliceHeader::toJson() const {
  Json j = Json::object();
  j.set("nal_unit_type", Json(strf("%d (%s)", nalType, nalTypeName(NalCodec::AVC, nalType))));
  j.set("nal_ref_idc", nalRefIdc);
  j.set("first_mb_in_slice", Json(double(firstMbInSlice)));
  j.set("slice_type", Json(strf("%d (%s)", sliceType, sliceTypeName())));
  j.set("pic_parameter_set_id", ppsId);
  j.set("colour_plane_id", colourPlaneId);
  j.set("frame_num", Json(double(frameNum)));
  j.set("field_pic_flag", fieldPic);
  if (fieldPic) j.set("bottom_field_flag", bottomField);
  if (idr) j.set("idr_pic_id", Json(double(idrPicId)));
  j.set("pic_order_cnt_lsb", Json(double(picOrderCntLsb)));
  j.set("delta_pic_order_cnt_bottom", deltaPicOrderCntBottom);
  j.set("delta_pic_order_cnt", Json(strf("%d,%d", deltaPicOrderCnt[0], deltaPicOrderCnt[1])));
  j.set("redundant_pic_cnt", Json(double(redundantPicCnt)));
  if (sliceTypeMod5() == 1) j.set("direct_spatial_mv_pred_flag", directSpatialMvPred);
  j.set("num_ref_idx_active_override_flag", numRefIdxActiveOverride);
  j.set("num_ref_idx_l0_active", numRefIdxL0Active);
  j.set("num_ref_idx_l1_active", numRefIdxL1Active);
  j.set("ref_pic_list_modification_flag_l0", refPicListModificationL0);
  j.set("ref_pic_list_modification_flag_l1", refPicListModificationL1);
  j.set("ref_pic_list_modification_count", int(rplmL0.size() + rplmL1.size()));
  if (predWeightTable.present) j.set("pred_weight_table", predWeightTable.toJson());
  if (decRefPicMarking.present) j.set("dec_ref_pic_marking", decRefPicMarking.toJson());
  j.set("cabac_init_idc", cabacInitIdc);
  j.set("slice_qp_delta", sliceQpDelta);
  j.set("derived_slice_qp", sliceQp);
  if (sliceTypeMod5() == 3) j.set("sp_for_switch_flag", spForSwitch);
  if (sliceTypeMod5() >= 3) j.set("slice_qs_delta", sliceQsDelta);
  j.set("disable_deblocking_filter_idc", disableDeblockingFilterIdc);
  j.set("slice_alpha_c0_offset_div2", sliceAlphaC0OffsetDiv2);
  j.set("slice_beta_offset_div2", sliceBetaOffsetDiv2);
  j.set("header_bits", Json(double(headerBits)));
  return j;
}

// ---------------------------------------------------------------- SPS / PPS parsing

bool H264Parser::parseSps(const uint8_t* rbsp, size_t size, H264Sps* out) {
  if (!out) return false;
  *out = H264Sps();
  if (!rbsp || size < 4) return false;
  BitReader br(rbsp, size);
  out->profileIdc = int(br.u(8));
  for (int i = 0; i < 6; ++i) out->constraintSet[i] = br.flag();
  br.skip(2);
  out->levelIdc = int(br.u(8));
  uint32_t spsId = br.ue();
  if (spsId > 31) return false;
  out->spsId = int(spsId);
  int p = out->profileIdc;
  if (p == 100 || p == 110 || p == 122 || p == 244 || p == 44 || p == 83 || p == 86 || p == 118 || p == 128 ||
      p == 138 || p == 139 || p == 134 || p == 135) {
    uint32_t cf = br.ue();
    if (cf > 3) return false;
    out->chromaFormatIdc = int(cf);
    if (cf == 3) out->separateColourPlane = br.flag();
    uint32_t bdl = br.ue(), bdc = br.ue();
    if (bdl > 6 || bdc > 6) return false;
    out->bitDepthLuma = 8 + int(bdl);
    out->bitDepthChroma = 8 + int(bdc);
    out->qpprimeYZeroTransformBypass = br.flag();
    out->scaling.matrixPresent = br.flag();
    if (out->scaling.matrixPresent) {
      int n = (cf != 3) ? 8 : 12;
      for (int i = 0; i < n; ++i) {
        out->scaling.listPresent[i] = br.flag();
        if (out->scaling.listPresent[i]) {
          if (i < 6) parseScalingList(br, out->scaling.list4x4[i], 16, &out->scaling.useDefault[i]);
          else parseScalingList(br, out->scaling.list8x8[i - 6], 64, &out->scaling.useDefault[i]);
        }
        if (br.overrun()) return false;
      }
    }
  }
  uint32_t l2fn = br.ue();
  if (l2fn > 12) return false;
  out->log2MaxFrameNum = int(l2fn) + 4;
  uint32_t pocType = br.ue();
  if (pocType > 2) return false;
  out->picOrderCntType = int(pocType);
  if (pocType == 0) {
    uint32_t l2 = br.ue();
    if (l2 > 12) return false;
    out->log2MaxPicOrderCntLsb = int(l2) + 4;
  } else if (pocType == 1) {
    out->deltaPicOrderAlwaysZero = br.flag();
    out->offsetForNonRefPic = br.se();
    out->offsetForTopToBottomField = br.se();
    uint32_t n = br.ue();
    if (n > 255) return false;
    out->offsetForRefFrame.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
      out->offsetForRefFrame[i] = br.se();
      if (br.overrun()) return false;
    }
  }
  uint32_t maxRef = br.ue();
  if (maxRef > 16) return false;
  out->maxNumRefFrames = int(maxRef);
  out->gapsInFrameNumValueAllowed = br.flag();
  uint32_t wm1 = br.ue(), hm1 = br.ue();
  if (wm1 > 1023 || hm1 > 1023) return false;
  out->picWidthInMbs = int(wm1) + 1;
  out->picHeightInMapUnits = int(hm1) + 1;
  out->frameMbsOnly = br.flag();
  if (!out->frameMbsOnly) out->mbAdaptiveFrameField = br.flag();
  out->direct8x8Inference = br.flag();
  out->frameCropping = br.flag();
  if (out->frameCropping) {
    uint32_t l = br.ue(), r = br.ue(), t = br.ue(), b = br.ue();
    if (l > 8192 || r > 8192 || t > 8192 || b > 8192) return false;
    out->cropLeft = int(l);
    out->cropRight = int(r);
    out->cropTop = int(t);
    out->cropBottom = int(b);
  }
  if (br.overrun()) return false;
  out->valid = true;  // mandatory part complete
  out->vuiPresent = br.flag();
  if (out->vuiPresent) {
    if (!parseVui(br, &out->vui)) {
      // keep what was parsed; VUI truncated (common with some encoders) -> non fatal but reported
      return false;
    }
  }
  return !br.overrun();
}

bool H264Parser::parsePps(const uint8_t* rbsp, size_t size, const H264Sps* sps, H264Pps* out) {
  if (!out) return false;
  *out = H264Pps();
  if (!rbsp || size < 1) return false;
  BitReader br(rbsp, size);
  uint32_t ppsId = br.ue();
  uint32_t spsId = br.ue();
  if (ppsId > 255 || spsId > 31) return false;
  out->ppsId = int(ppsId);
  out->spsId = int(spsId);
  out->entropyCodingMode = br.flag();
  out->bottomFieldPicOrderInFramePresent = br.flag();
  uint32_t nsg = br.ue();
  if (nsg > 7) return false;
  out->numSliceGroups = int(nsg) + 1;
  if (out->numSliceGroups > 1) {
    out->sliceGroupMapType = int(br.ue());
    if (out->sliceGroupMapType > 6) return false;
    if (out->sliceGroupMapType == 0) {
      for (int i = 0; i < out->numSliceGroups; ++i) out->runLengthMinus1.push_back(br.ue());
    } else if (out->sliceGroupMapType == 2) {
      for (int i = 0; i < out->numSliceGroups - 1; ++i) {
        out->topLeft.push_back(br.ue());
        out->bottomRight.push_back(br.ue());
      }
    } else if (out->sliceGroupMapType >= 3 && out->sliceGroupMapType <= 5) {
      out->sliceGroupChangeDirection = br.flag();
      out->sliceGroupChangeRateMinus1 = br.ue();
    } else if (out->sliceGroupMapType == 6) {
      uint32_t n = br.ue();
      if (n > 139263) return false;  // 8192x8192 / 256... generous cap: level 6.2 max 139264 MBs
      out->picSizeInMapUnits = n + 1;
      int bits = ceilLog2(uint32_t(out->numSliceGroups));
      // slice_group_id for every map unit: skip (store only if small)
      if (out->picSizeInMapUnits <= 8192) {
        out->sliceGroupId.resize(out->picSizeInMapUnits);
        for (uint32_t i = 0; i < out->picSizeInMapUnits; ++i) out->sliceGroupId[i] = br.u(bits);
      } else {
        br.skip(size_t(out->picSizeInMapUnits) * size_t(bits));
      }
    }
    if (br.overrun()) return false;
  }
  uint32_t l0 = br.ue(), l1 = br.ue();
  if (l0 > 31 || l1 > 31) return false;
  out->numRefIdxL0DefaultActive = int(l0) + 1;
  out->numRefIdxL1DefaultActive = int(l1) + 1;
  out->weightedPred = br.flag();
  out->weightedBipredIdc = int(br.u(2));
  out->picInitQp = 26 + br.se();
  out->picInitQs = 26 + br.se();
  out->chromaQpIndexOffset = br.se();
  out->deblockingFilterControlPresent = br.flag();
  out->constrainedIntraPred = br.flag();
  out->redundantPicCntPresent = br.flag();
  if (br.overrun()) return false;
  out->valid = true;
  if (br.moreRbspData()) {
    out->hasExtendedFields = true;
    out->transform8x8Mode = br.flag();
    out->scaling.matrixPresent = br.flag();
    if (out->scaling.matrixPresent) {
      int chromaFormatIdc = sps ? sps->chromaFormatIdc : 1;
      int n = 6 + ((chromaFormatIdc != 3) ? 2 : 6) * (out->transform8x8Mode ? 1 : 0);
      for (int i = 0; i < n; ++i) {
        out->scaling.listPresent[i] = br.flag();
        if (out->scaling.listPresent[i]) {
          if (i < 6) parseScalingList(br, out->scaling.list4x4[i], 16, &out->scaling.useDefault[i]);
          else parseScalingList(br, out->scaling.list8x8[i - 6], 64, &out->scaling.useDefault[i]);
        }
        if (br.overrun()) return false;
      }
    }
    out->secondChromaQpIndexOffset = br.se();
  } else {
    out->secondChromaQpIndexOffset = out->chromaQpIndexOffset;
  }
  return !br.overrun();
}

// ---------------------------------------------------------------- SEI parsing

namespace {

void parseDecRefPicMarking(BitReader& br, bool idr, H264DecRefPicMarking* m) {
  m->present = true;
  if (idr) {
    m->noOutputOfPriorPics = br.flag();
    m->longTermReference = br.flag();
  } else {
    m->adaptiveRefPicMarkingMode = br.flag();
    if (m->adaptiveRefPicMarkingMode) {
      for (int guard = 0; guard < 66; ++guard) {
        H264Mmco op;
        op.op = br.ue();
        if (op.op == 0 || br.overrun()) break;
        if (op.op > 6) {
          br.skip(br.bitsLeft());  // invalid -> force overrun
          break;
        }
        if (op.op == 1 || op.op == 3) op.differenceOfPicNumsMinus1 = br.ue();
        if (op.op == 2) op.longTermPicNum = br.ue();
        if (op.op == 3 || op.op == 6) op.longTermFrameIdx = br.ue();
        if (op.op == 4) op.maxLongTermFrameIdxPlus1 = br.ue();
        m->mmco.push_back(op);
      }
    }
  }
}

void parseSeiPayload(int type, const uint8_t* p, size_t size, const H264Sps* sps, H264Sei* out, H264SeiMessage* msg) {
  BitReader br(p, size);
  Json& f = msg->fields;
  f = Json::object();
  switch (type) {
    case 0: {  // buffering_period
      H264BufferingPeriod bp;
      bp.present = true;
      bp.spsId = int(br.ue());
      const H264Sps* s = sps;
      if (s && s->vuiPresent) {
        if (s->vui.nalHrdPresent) {
          int len = s->vui.nalHrd.initialCpbRemovalDelayLengthMinus1 + 1;
          for (int i = 0; i < s->vui.nalHrd.cpbCnt; ++i) {
            H264BufferingPeriod::Delay d;
            d.initialCpbRemovalDelay = br.u(len);
            d.initialCpbRemovalDelayOffset = br.u(len);
            bp.nal.push_back(d);
          }
        }
        if (s->vui.vclHrdPresent) {
          int len = s->vui.vclHrd.initialCpbRemovalDelayLengthMinus1 + 1;
          for (int i = 0; i < s->vui.vclHrd.cpbCnt; ++i) {
            H264BufferingPeriod::Delay d;
            d.initialCpbRemovalDelay = br.u(len);
            d.initialCpbRemovalDelayOffset = br.u(len);
            bp.vcl.push_back(d);
          }
        }
      }
      out->bufferingPeriod = bp;
      f = bp.toJson();
      break;
    }
    case 1: {  // pic_timing
      H264PicTiming pt;
      pt.present = true;
      if (sps && sps->vuiPresent) {
        const H264Vui& v = sps->vui;
        if (v.nalHrdPresent || v.vclHrdPresent) {
          const HrdParameters& h = v.nalHrdPresent ? v.nalHrd : v.vclHrd;
          pt.hasDelays = true;
          pt.cpbRemovalDelay = br.u(h.auCpbRemovalDelayLengthMinus1 + 1);
          pt.dpbOutputDelay = br.u(h.dpbOutputDelayLengthMinus1 + 1);
        }
        if (v.picStructPresent) {
          pt.hasPicStruct = true;
          pt.picStruct = int(br.u(4));
          static const int kNumClockTs[9] = {1, 1, 1, 2, 2, 3, 3, 2, 3};
          pt.numClockTs = pt.picStruct <= 8 ? kNumClockTs[pt.picStruct] : 0;
          int timeOffsetLength = (v.nalHrdPresent ? v.nalHrd : v.vclHrd).timeOffsetLength;
          if (!(v.nalHrdPresent || v.vclHrdPresent)) timeOffsetLength = 24;
          for (int i = 0; i < pt.numClockTs; ++i) {
            H264ClockTimestamp& c = pt.clockTs[i];
            c.present = br.flag();
            if (!c.present) continue;
            c.ctType = int(br.u(2));
            c.nuitFieldBased = br.flag();
            c.countingType = int(br.u(5));
            c.fullTimestamp = br.flag();
            c.discontinuity = br.flag();
            c.cntDropped = br.flag();
            c.nFrames = int(br.u(8));
            if (c.fullTimestamp) {
              c.secondsPresent = c.minutesPresent = c.hoursPresent = true;
              c.seconds = int(br.u(6));
              c.minutes = int(br.u(6));
              c.hours = int(br.u(5));
            } else {
              c.secondsPresent = br.flag();
              if (c.secondsPresent) {
                c.seconds = int(br.u(6));
                c.minutesPresent = br.flag();
                if (c.minutesPresent) {
                  c.minutes = int(br.u(6));
                  c.hoursPresent = br.flag();
                  if (c.hoursPresent) c.hours = int(br.u(5));
                }
              }
            }
            if (timeOffsetLength > 0) c.timeOffset = br.i(timeOffsetLength);
          }
        }
      }
      out->picTiming = pt;
      f = pt.toJson();
      if (!sps) f.set("note", "active SPS unknown: fields not decoded");
      break;
    }
    case 2: {  // pan_scan_rect
      out->hasPanScanRect = true;
      f.set("pan_scan_rect_id", Json(double(br.ue())));
      bool cancel = br.flag();
      f.set("pan_scan_rect_cancel_flag", cancel);
      if (!cancel) {
        uint32_t cnt = br.ue();
        if (cnt > 2) cnt = 2;
        Json rects = Json::array();
        for (uint32_t i = 0; i <= cnt; ++i) {
          Json r = Json::object();
          r.set("left_offset", br.se());
          r.set("right_offset", br.se());
          r.set("top_offset", br.se());
          r.set("bottom_offset", br.se());
          rects.push_back(r);
        }
        f.set("rects", rects);
        f.set("pan_scan_rect_repetition_period", Json(double(br.ue())));
      }
      break;
    }
    case 4: {  // T.35
      T35UserData t = parseT35UserData(p, size);
      out->t35.push_back(t);
      f = t.toJson();
      break;
    }
    case 5: {  // user_data_unregistered
      if (size >= 16) {
        std::string uuid = toHex(p, 16);
        out->unregisteredUuids.push_back(uuid);
        f.set("uuid_iso_iec_11578", uuid);
        std::string text = printableText(p + 16, size - 16);
        f.set("user_data_payload", text);
        bool isX264 = std::memcmp(p, kX264Uuid, 16) == 0;
        if (isX264 || text.find("options:") != std::string::npos || (!out->encoder.present && text.size() > 8)) {
          EncoderInfo info = parseEncoderInfoText(text);
          if (isX264 && info.name.empty()) info.name = "x264";
          if (isX264 || !out->encoder.present || !info.options.empty()) out->encoder = info;
        }
      } else {
        f.set("note", "payload shorter than UUID");
      }
      break;
    }
    case 6: {  // recovery_point
      H264RecoveryPoint rp;
      rp.present = true;
      rp.recoveryFrameCnt = int(br.ue());
      rp.exactMatch = br.flag();
      rp.brokenLink = br.flag();
      rp.changingSliceGroupIdc = int(br.u(2));
      out->recoveryPoint = rp;
      f = rp.toJson();
      break;
    }
    case 7: {  // dec_ref_pic_marking_repetition
      out->hasDecRefPicMarkingRepetition = true;
      bool originalIdr = br.flag();
      f.set("original_idr_flag", originalIdr);
      f.set("original_frame_num", Json(double(br.ue())));
      if (sps && !sps->frameMbsOnly) {
        bool fieldPic = br.flag();
        f.set("original_field_pic_flag", fieldPic);
        if (fieldPic) f.set("original_bottom_field_flag", br.flag());
      }
      H264DecRefPicMarking m;
      parseDecRefPicMarking(br, originalIdr, &m);
      f.set("dec_ref_pic_marking", m.toJson());
      break;
    }
    case 45: {  // frame_packing_arrangement
      out->hasFramePackingArrangement = true;
      f.set("frame_packing_arrangement_id", Json(double(br.ue())));
      bool cancel = br.flag();
      f.set("frame_packing_arrangement_cancel_flag", cancel);
      if (!cancel) {
        int fpType = int(br.u(7));
        out->framePackingArrangementType = fpType;
        static const char* kFpNames[] = {"checkerboard", "column interleaving", "row interleaving", "side by side",
                                         "top-bottom", "temporal interleaving", "2D"};
        f.set("frame_packing_arrangement_type", Json(strf("%d (%s)", fpType, fpType <= 6 ? kFpNames[fpType] : "reserved")));
        bool quincunx = br.flag();
        f.set("quincunx_sampling_flag", quincunx);
        f.set("content_interpretation_type", int(br.u(6)));
        f.set("spatial_flipping_flag", br.flag());
        f.set("frame0_flipped_flag", br.flag());
        f.set("field_views_flag", br.flag());
        f.set("current_frame_is_frame0_flag", br.flag());
        f.set("frame0_self_contained_flag", br.flag());
        f.set("frame1_self_contained_flag", br.flag());
        if (!quincunx && fpType != 5) {
          f.set("frame0_grid_position_x", int(br.u(4)));
          f.set("frame0_grid_position_y", int(br.u(4)));
          f.set("frame1_grid_position_x", int(br.u(4)));
          f.set("frame1_grid_position_y", int(br.u(4)));
        }
        f.set("frame_packing_arrangement_reserved_byte", int(br.u(8)));
        f.set("frame_packing_arrangement_repetition_period", Json(double(br.ue())));
      }
      f.set("frame_packing_arrangement_extension_flag", br.flag());
      break;
    }
    case 47: {  // display_orientation
      out->hasDisplayOrientation = true;
      bool cancel = br.flag();
      f.set("display_orientation_cancel_flag", cancel);
      if (!cancel) {
        f.set("hor_flip", br.flag());
        f.set("ver_flip", br.flag());
        f.set("anticlockwise_rotation", Json(double(br.u(16)) * 360.0 / 65536.0));
        f.set("display_orientation_repetition_period", Json(double(br.ue())));
        f.set("display_orientation_extension_flag", br.flag());
      }
      break;
    }
    case 56: {  // green_metadata (ISO/IEC 23001-11) minimal
      out->hasGreenMetadata = true;
      int gmType = int(br.u(8));
      f.set("green_metadata_type", gmType);
      if (gmType == 0) {
        f.set("period_type", int(br.u(8)));
      } else if (gmType == 1) {
        f.set("xsd_metric_type", int(br.u(8)));
        f.set("xsd_metric_value", int(br.u(16)));
      }
      break;
    }
    case 137: {  // mastering_display_colour_volume
      MasteringDisplayColourVolume m;
      m.present = true;
      for (int i = 0; i < 3; ++i) {
        m.primariesX[i] = uint16_t(br.u(16));
        m.primariesY[i] = uint16_t(br.u(16));
      }
      m.whitePointX = uint16_t(br.u(16));
      m.whitePointY = uint16_t(br.u(16));
      m.maxLuminance = br.u(32);
      m.minLuminance = br.u(32);
      out->mdcv = m;
      f = m.toJson();
      break;
    }
    case 144: {  // content_light_level_info
      ContentLightLevel c;
      c.present = true;
      c.maxContentLightLevel = uint16_t(br.u(16));
      c.maxPicAverageLightLevel = uint16_t(br.u(16));
      out->cll = c;
      f = c.toJson();
      break;
    }
    case 147: {
      int t = int(br.u(8));
      out->alternativeTransferCharacteristics = t;
      f.set("preferred_transfer_characteristics", Json(strf("%d (%s)", t, transferCharacteristicsName(t))));
      break;
    }
    case 3:  // filler
      break;
    default:
      if (size > 0) f.set("payload_hex", toHex(p, size < 32 ? size : 32) + (size > 32 ? "..." : ""));
      break;
  }
  if (br.overrun()) f.set("truncated", true);
}

}  // namespace

bool H264Parser::parseSei(const uint8_t* rbsp, size_t size, const H264Sps* activeSps, H264Sei* out) {
  if (!out || !rbsp) return false;
  size_t pos = 0;
  bool ok = true;
  int guard = 0;
  while (pos < size && ++guard < 1024) {
    // stop at rbsp_trailing_bits: a lone 0x80 (or zero bytes) at the end
    if (rbsp[pos] == 0x80 && pos + 1 == size) break;
    if (rbsp[pos] == 0x00) {
      // zero bytes before trailing bits (cabac_zero_words / padding)
      bool allZero = true;
      for (size_t k = pos; k < size; ++k)
        if (rbsp[k] != 0 && rbsp[k] != 0x80) { allZero = false; break; }
      if (allZero) break;
    }
    uint32_t payloadType = 0;
    while (pos < size && rbsp[pos] == 0xFF) { payloadType += 255; ++pos; }
    if (pos >= size) { ok = false; break; }
    payloadType += rbsp[pos++];
    uint32_t payloadSize = 0;
    while (pos < size && rbsp[pos] == 0xFF) { payloadSize += 255; ++pos; }
    if (pos >= size) { ok = false; break; }
    payloadSize += rbsp[pos++];
    H264SeiMessage msg;
    msg.payloadType = int(payloadType);
    msg.payloadSize = payloadSize;
    msg.name = h264SeiPayloadTypeName(int(payloadType));
    size_t avail = size - pos;
    bool truncated = payloadSize > avail;
    size_t n = truncated ? avail : payloadSize;
    parseSeiPayload(int(payloadType), rbsp + pos, n, activeSps, out, &msg);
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

// ---------------------------------------------------------------- slice header

bool H264Parser::parseSliceHeader(const NalUnit& nal, const H264Sps& sps, const H264Pps& pps, H264SliceHeader* out) {
  return parseSliceHeader(nal, [&sps](int) { return &sps; }, [&pps](int) { return &pps; }, out);
}

bool H264Parser::parseSliceHeader(const NalUnit& nal, const std::function<const H264Sps*(int)>& spsLookup,
                                  const std::function<const H264Pps*(int)>& ppsLookup, H264SliceHeader* out) {
  if (!out) return false;
  *out = H264SliceHeader();
  out->nalType = nal.type;
  out->nalRefIdc = nal.refIdc;
  out->idr = nal.type == kH264NalSliceIdr;
  if (nal.rbsp.empty()) return false;
  BitReader br(nal.rbsp);
  out->firstMbInSlice = br.ue();
  uint32_t st = br.ue();
  if (st > 9) return false;
  out->sliceType = int(st);
  uint32_t ppsId = br.ue();
  if (ppsId > 255) return false;
  out->ppsId = int(ppsId);
  const H264Pps* pps = ppsLookup ? ppsLookup(int(ppsId)) : nullptr;
  if (!pps || !pps->valid) return false;
  const H264Sps* sps = spsLookup ? spsLookup(pps->spsId) : nullptr;
  if (!sps || !sps->valid) return false;
  out->spsId = pps->spsId;
  if (sps->separateColourPlane) out->colourPlaneId = int(br.u(2));
  out->frameNum = br.u(sps->log2MaxFrameNum);
  if (!sps->frameMbsOnly) {
    out->fieldPic = br.flag();
    if (out->fieldPic) out->bottomField = br.flag();
  }
  out->mbaffFrame = sps->mbAdaptiveFrameField && !out->fieldPic;
  if (out->idr) out->idrPicId = br.ue();
  if (sps->picOrderCntType == 0) {
    out->picOrderCntLsb = br.u(sps->log2MaxPicOrderCntLsb);
    if (pps->bottomFieldPicOrderInFramePresent && !out->fieldPic) out->deltaPicOrderCntBottom = br.se();
  }
  if (sps->picOrderCntType == 1 && !sps->deltaPicOrderAlwaysZero) {
    out->deltaPicOrderCnt[0] = br.se();
    if (pps->bottomFieldPicOrderInFramePresent && !out->fieldPic) out->deltaPicOrderCnt[1] = br.se();
  }
  if (pps->redundantPicCntPresent) out->redundantPicCnt = br.ue();
  int t = out->sliceTypeMod5();
  bool isP = t == 0, isB = t == 1, isSp = t == 3;
  if (isB) out->directSpatialMvPred = br.flag();
  out->numRefIdxL0Active = pps->numRefIdxL0DefaultActive;
  out->numRefIdxL1Active = isB ? pps->numRefIdxL1DefaultActive : 0;
  if (isP || isSp || isB) {
    out->numRefIdxActiveOverride = br.flag();
    if (out->numRefIdxActiveOverride) {
      uint32_t l0 = br.ue();
      if (l0 > 31) return false;
      out->numRefIdxL0Active = int(l0) + 1;
      if (isB) {
        uint32_t l1 = br.ue();
        if (l1 > 31) return false;
        out->numRefIdxL1Active = int(l1) + 1;
      }
    }
  }
  if (br.overrun()) return false;
  if (nal.type == 20 || nal.type == 21) {
    // ref_pic_list_mvc_modification(): same syntax as ref_pic_list_modification for our purposes
  }
  // ref_pic_list_modification()
  if (t != 2 && t != 4) {
    out->refPicListModificationL0 = br.flag();
    if (out->refPicListModificationL0) {
      for (int guard = 0; guard < 64; ++guard) {
        H264RefPicListModification m;
        m.modificationOfPicNumsIdc = br.ue();
        if (m.modificationOfPicNumsIdc == 3 || br.overrun()) break;
        if (m.modificationOfPicNumsIdc > 5) return false;
        m.value = br.ue();
        out->rplmL0.push_back(m);
      }
    }
  }
  if (isB) {
    out->refPicListModificationL1 = br.flag();
    if (out->refPicListModificationL1) {
      for (int guard = 0; guard < 64; ++guard) {
        H264RefPicListModification m;
        m.modificationOfPicNumsIdc = br.ue();
        if (m.modificationOfPicNumsIdc == 3 || br.overrun()) break;
        if (m.modificationOfPicNumsIdc > 5) return false;
        m.value = br.ue();
        out->rplmL1.push_back(m);
      }
    }
  }
  if (br.overrun()) return false;
  // pred_weight_table()
  if ((pps->weightedPred && (isP || isSp)) || (pps->weightedBipredIdc == 1 && isB)) {
    H264PredWeightTable& w = out->predWeightTable;
    w.present = true;
    w.lumaLog2WeightDenom = int(br.ue());
    if (sps->chromaArrayType() != 0) w.chromaLog2WeightDenom = int(br.ue());
    if (w.lumaLog2WeightDenom > 7 || w.chromaLog2WeightDenom > 7) return false;
    auto readList = [&](int count, std::vector<H264WeightEntry>& list) {
      for (int i = 0; i < count; ++i) {
        H264WeightEntry e;
        e.lumaWeightFlag = br.flag();
        if (e.lumaWeightFlag) {
          e.lumaWeight = br.se();
          e.lumaOffset = br.se();
        }
        if (sps->chromaArrayType() != 0) {
          e.chromaWeightFlag = br.flag();
          if (e.chromaWeightFlag) {
            for (int j = 0; j < 2; ++j) {
              e.chromaWeight[j] = br.se();
              e.chromaOffset[j] = br.se();
            }
          }
        }
        list.push_back(e);
        if (br.overrun()) return false;
      }
      return true;
    };
    if (!readList(out->numRefIdxL0Active, w.l0)) return false;
    if (isB && !readList(out->numRefIdxL1Active, w.l1)) return false;
  }
  if (nal.refIdc != 0) parseDecRefPicMarking(br, out->idr, &out->decRefPicMarking);
  if (br.overrun()) return false;
  if (pps->entropyCodingMode && t != 2 && t != 4) {
    uint32_t c = br.ue();
    if (c > 2) return false;
    out->cabacInitIdc = int(c);
  }
  out->sliceQpDelta = br.se();
  out->sliceQp = pps->picInitQp + out->sliceQpDelta;
  if (isSp || t == 4) {
    if (isSp) out->spForSwitch = br.flag();
    out->sliceQsDelta = br.se();
    out->sliceQs = pps->picInitQs + out->sliceQsDelta;
  }
  if (pps->deblockingFilterControlPresent) {
    uint32_t idc = br.ue();
    if (idc > 2) return false;
    out->disableDeblockingFilterIdc = int(idc);
    if (idc != 1) {
      out->sliceAlphaC0OffsetDiv2 = br.se();
      out->sliceBetaOffsetDiv2 = br.se();
    }
  }
  if (pps->numSliceGroups > 1 && pps->sliceGroupMapType >= 3 && pps->sliceGroupMapType <= 5) {
    uint32_t picSizeInMapUnits = uint32_t(sps->picWidthInMbs) * uint32_t(sps->picHeightInMapUnits);
    uint32_t rate = pps->sliceGroupChangeRateMinus1 + 1;
    uint32_t v = picSizeInMapUnits / rate + 1;
    out->sliceGroupChangeCycle = br.u(ceilLog2(v));
  }
  out->headerBits = br.bitPos();
  if (br.overrun()) return false;
  if (out->sliceQp < -6 * (sps->bitDepthLuma - 8) - 1 || out->sliceQp > 51) return false;
  out->valid = true;
  return true;
}

// ---------------------------------------------------------------- access unit assembly

struct H264Parser::Pending {
  H264Picture pic;
  int64_t firstOffset = -1;
  int64_t endOffset = -1;
  bool hasVcl = false;
  H264SliceHeader firstSlice;
  int qpMin = 1000, qpMax = -1000;
  double qpSum = 0;
  int qpCount = 0;

  void addNal(const NalUnit& nal) {
    int64_t start = nal.streamOffset >= 0 ? nal.streamOffset - nal.startCodeLen : -1;
    if (firstOffset < 0 && start >= 0) firstOffset = start;
    int64_t bytes = int64_t(nal.rawSize) + nal.startCodeLen;
    if (nal.streamOffset >= 0) endOffset = nal.streamOffset + int64_t(nal.rawSize);
    pic.info.sizeBytes += bytes;
    pic.info.nalCount++;
    pic.nalTypes.push_back(nal.type);
  }
  void merge(Pending& prefix) {
    // prefix NALs (SPS/PPS/SEI/AUD) precede this picture
    if (prefix.firstOffset >= 0) firstOffset = prefix.firstOffset;
    pic.info.sizeBytes += prefix.pic.info.sizeBytes;
    pic.info.nalCount += prefix.pic.info.nalCount;
    std::vector<int> types = prefix.pic.nalTypes;
    types.insert(types.end(), pic.nalTypes.begin(), pic.nalTypes.end());
    pic.nalTypes = std::move(types);
    for (auto& m : prefix.pic.sei.messages) pic.sei.messages.push_back(m);
    if (prefix.pic.sei.bufferingPeriod.present) pic.sei.bufferingPeriod = prefix.pic.sei.bufferingPeriod;
    if (prefix.pic.sei.picTiming.present) pic.sei.picTiming = prefix.pic.sei.picTiming;
    if (prefix.pic.sei.recoveryPoint.present) pic.sei.recoveryPoint = prefix.pic.sei.recoveryPoint;
    pic.sei.hasPanScanRect |= prefix.pic.sei.hasPanScanRect;
    pic.sei.hasDecRefPicMarkingRepetition |= prefix.pic.sei.hasDecRefPicMarkingRepetition;
    pic.sei.hasFramePackingArrangement |= prefix.pic.sei.hasFramePackingArrangement;
    if (prefix.pic.sei.framePackingArrangementType >= 0) pic.sei.framePackingArrangementType = prefix.pic.sei.framePackingArrangementType;
    pic.sei.hasDisplayOrientation |= prefix.pic.sei.hasDisplayOrientation;
    pic.sei.hasGreenMetadata |= prefix.pic.sei.hasGreenMetadata;
    if (prefix.pic.sei.alternativeTransferCharacteristics >= 0) pic.sei.alternativeTransferCharacteristics = prefix.pic.sei.alternativeTransferCharacteristics;
    if (prefix.pic.sei.mdcv.present) pic.sei.mdcv = prefix.pic.sei.mdcv;
    if (prefix.pic.sei.cll.present) pic.sei.cll = prefix.pic.sei.cll;
    for (auto& t : prefix.pic.sei.t35) pic.sei.t35.push_back(t);
    for (auto& u : prefix.pic.sei.unregisteredUuids) pic.sei.unregisteredUuids.push_back(u);
    if (prefix.pic.sei.encoder.present) pic.sei.encoder = prefix.pic.sei.encoder;
    pic.hasAud |= prefix.pic.hasAud;
    if (prefix.pic.audPrimaryPicType >= 0) pic.audPrimaryPicType = prefix.pic.audPrimaryPicType;
    pic.info.parseErrors += prefix.pic.info.parseErrors;
    if (!prefix.pic.info.lastError.empty()) pic.info.lastError = prefix.pic.info.lastError;
  }
};

H264Parser::H264Parser() = default;
H264Parser::~H264Parser() = default;

void H264Parser::reset() {
  sps_.clear();
  pps_.clear();
  activeSpsId_ = activePpsId_ = -1;
  pending_.reset();
  prefix_.reset();
  ready_.clear();
  readyPos_ = 0;
  lastField_ = nullptr;
  lastFieldPending_ = false;
  lastSei_.clear();
  lastSlice_ = H264SliceHeader();
  haveLastSlice_ = false;
  encoderInfo_ = EncoderInfo();
  parseErrors_ = 0;
  pictureCount_ = 0;
  nalCount_ = 0;
  lastError_.clear();
  prevPicOrderCntMsb_ = 0;
  prevPicOrderCntLsb_ = 0;
  prevFrameNumOffset_ = 0;
  prevFrameNum_ = 0;
  prevRefHadMmco5_ = false;
  prevRefTempPicOrderCnt_ = 0;
  prevRefWasBottomField_ = false;
  pocStateValid_ = false;
}

const H264Sps* H264Parser::sps(int id) const {
  auto it = sps_.find(id);
  return it == sps_.end() ? nullptr : &it->second;
}
const H264Pps* H264Parser::pps(int id) const {
  auto it = pps_.find(id);
  return it == pps_.end() ? nullptr : &it->second;
}
const H264Sps* H264Parser::activeSps() const {
  if (activeSpsId_ >= 0) return sps(activeSpsId_);
  return sps_.empty() ? nullptr : &sps_.begin()->second;
}
const H264Pps* H264Parser::activePps() const {
  if (activePpsId_ >= 0) return pps(activePpsId_);
  return pps_.empty() ? nullptr : &pps_.begin()->second;
}

void H264Parser::error(const std::string& msg) {
  ++parseErrors_;
  lastError_ = msg;
  Pending* p = pending_ ? pending_.get() : prefix_.get();
  if (p) {
    p->pic.info.parseErrors++;
    p->pic.info.lastError = msg;
    p->pic.info.flags |= kPicParseError;
  }
}

void H264Parser::addPendingNonVcl(const NalUnit& nal) {
  if (!prefix_) prefix_.reset(new Pending());
  prefix_->addNal(nal);
}

bool H264Parser::isFirstVclOfNewPicture(const H264SliceHeader& sh) const {
  if (!pending_ || !pending_->hasVcl) return true;
  const H264SliceHeader& f = pending_->firstSlice;
  if (sh.redundantPicCnt > 0) return false;  // redundant coded picture belongs to the same AU
  if (sh.frameNum != f.frameNum) return true;
  if (sh.ppsId != f.ppsId) return true;
  if (sh.fieldPic != f.fieldPic) return true;
  if (sh.fieldPic && sh.bottomField != f.bottomField) return true;
  if ((sh.nalRefIdc == 0) != (f.nalRefIdc == 0)) return true;
  const H264Sps* s = sps(f.spsId);
  int pocType = s ? s->picOrderCntType : 0;
  if (pocType == 0 && (sh.picOrderCntLsb != f.picOrderCntLsb || sh.deltaPicOrderCntBottom != f.deltaPicOrderCntBottom)) return true;
  if (pocType == 1 && (sh.deltaPicOrderCnt[0] != f.deltaPicOrderCnt[0] || sh.deltaPicOrderCnt[1] != f.deltaPicOrderCnt[1])) return true;
  if (sh.idr != f.idr) return true;
  if (sh.idr && f.idr && sh.idrPicId != f.idrPicId) return true;
  // heuristic: a slice starting at MB 0 after other slices of the same picture indicates a new picture
  // (ASO is only allowed in Baseline; accept it there)
  if (sh.firstMbInSlice == 0 && s && s->profileIdc != 66) return true;
  return false;
}

void H264Parser::derivePoc(const H264SliceHeader& sh, const H264Sps& sps, int32_t* top, int32_t* bottom) {
  int32_t topPoc = 0, bottomPoc = 0;
  bool isRef = sh.nalRefIdc != 0;
  bool mmco5 = isRef && sh.decRefPicMarking.hasMmco5();
  if (sps.picOrderCntType == 0) {
    int32_t prevMsb;
    uint32_t prevLsb;
    if (sh.idr) {
      prevMsb = 0;
      prevLsb = 0;
    } else if (prevRefHadMmco5_) {
      prevMsb = 0;
      prevLsb = prevRefWasBottomField_ ? 0u : uint32_t(prevRefTempPicOrderCnt_);
    } else {
      prevMsb = prevPicOrderCntMsb_;
      prevLsb = prevPicOrderCntLsb_;
    }
    int32_t maxLsb = sps.maxPicOrderCntLsb();
    int32_t lsb = int32_t(sh.picOrderCntLsb);
    int32_t msb;
    if (lsb < int32_t(prevLsb) && (int32_t(prevLsb) - lsb) >= maxLsb / 2) msb = prevMsb + maxLsb;
    else if (lsb > int32_t(prevLsb) && (lsb - int32_t(prevLsb)) > maxLsb / 2) msb = prevMsb - maxLsb;
    else msb = prevMsb;
    if (!sh.fieldPic) {
      topPoc = msb + lsb;
      bottomPoc = topPoc + sh.deltaPicOrderCntBottom;
    } else if (!sh.bottomField) {
      topPoc = msb + lsb;
      bottomPoc = topPoc;
    } else {
      bottomPoc = msb + lsb;
      topPoc = bottomPoc;
    }
    if (isRef) {
      prevPicOrderCntMsb_ = msb;
      prevPicOrderCntLsb_ = uint32_t(lsb);
      prevRefHadMmco5_ = mmco5;
      prevRefWasBottomField_ = sh.fieldPic && sh.bottomField;
      if (mmco5) {
        int32_t temp = !sh.fieldPic ? std::min(topPoc, bottomPoc) : (sh.bottomField ? bottomPoc : topPoc);
        prevRefTempPicOrderCnt_ = topPoc - temp;
      }
    }
  } else {
    int32_t maxFrameNum = sps.maxFrameNum();
    int32_t frameNumOffset;
    if (sh.idr) frameNumOffset = 0;
    else {
      int32_t prevOffset = prevRefHadMmco5_ ? 0 : prevFrameNumOffset_;
      if (prevFrameNum_ > sh.frameNum) frameNumOffset = prevOffset + maxFrameNum;
      else frameNumOffset = prevOffset;
    }
    if (sps.picOrderCntType == 1) {
      int cycle = int(sps.offsetForRefFrame.size());
      int32_t absFrameNum = cycle != 0 ? frameNumOffset + int32_t(sh.frameNum) : 0;
      if (!isRef && absFrameNum > 0) --absFrameNum;
      int32_t expectedPoc = 0;
      if (absFrameNum > 0) {
        int32_t cycleCnt = (absFrameNum - 1) / cycle;
        int32_t inCycle = (absFrameNum - 1) % cycle;
        int32_t expectedDelta = 0;
        for (int i = 0; i < cycle; ++i) expectedDelta += sps.offsetForRefFrame[size_t(i)];
        expectedPoc = cycleCnt * expectedDelta;
        for (int i = 0; i <= inCycle; ++i) expectedPoc += sps.offsetForRefFrame[size_t(i)];
      }
      if (!isRef) expectedPoc += sps.offsetForNonRefPic;
      if (!sh.fieldPic) {
        topPoc = expectedPoc + sh.deltaPicOrderCnt[0];
        bottomPoc = topPoc + sps.offsetForTopToBottomField + sh.deltaPicOrderCnt[1];
      } else if (!sh.bottomField) {
        topPoc = expectedPoc + sh.deltaPicOrderCnt[0];
        bottomPoc = topPoc;
      } else {
        bottomPoc = expectedPoc + sps.offsetForTopToBottomField + sh.deltaPicOrderCnt[0];
        topPoc = bottomPoc;
      }
    } else {  // type 2
      int32_t temp;
      if (sh.idr) temp = 0;
      else if (!isRef) temp = 2 * (frameNumOffset + int32_t(sh.frameNum)) - 1;
      else temp = 2 * (frameNumOffset + int32_t(sh.frameNum));
      topPoc = bottomPoc = temp;
    }
    prevFrameNumOffset_ = mmco5 ? 0 : frameNumOffset;
    prevFrameNum_ = mmco5 ? 0 : sh.frameNum;
    prevRefHadMmco5_ = mmco5;  // used as "previous picture had mmco5" for types 1/2
  }
  pocStateValid_ = true;
  *top = topPoc;
  *bottom = bottomPoc;
}

void H264Parser::startNewPicture(const NalUnit& nal, const H264SliceHeader& sh) {
  std::unique_ptr<Pending> p(new Pending());
  if (prefix_) {
    p->merge(*prefix_);
    prefix_.reset();
  }
  p->hasVcl = true;
  p->firstSlice = sh;
  p->pic.spsId = sh.spsId;
  p->pic.ppsId = sh.ppsId;
  p->pic.idr = sh.idr;
  p->pic.idrPicId = sh.idrPicId;
  p->pic.frameNum = sh.frameNum;
  p->pic.nalRefIdc = sh.nalRefIdc;
  p->pic.mbaff = sh.mbaffFrame;
  const H264Sps* s = sps(sh.spsId);
  if (s) {
    derivePoc(sh, *s, &p->pic.topFieldOrderCnt, &p->pic.bottomFieldOrderCnt);
    p->pic.picOrderCnt = sh.fieldPic ? (sh.bottomField ? p->pic.bottomFieldOrderCnt : p->pic.topFieldOrderCnt)
                                     : std::min(p->pic.topFieldOrderCnt, p->pic.bottomFieldOrderCnt);
    p->pic.info.poc = p->pic.picOrderCnt;
    p->pic.info.pocValid = true;
    p->pic.info.width = s->width();
    p->pic.info.height = s->height();
  }
  p->pic.info.fieldStructure = sh.fieldPic ? (sh.bottomField ? FieldStructure::BottomField : FieldStructure::TopField)
                                           : FieldStructure::Frame;
  pending_ = std::move(p);
  (void)nal;
}

void H264Parser::finishPicture() {
  if (!pending_) return;
  std::unique_ptr<Pending> p = std::move(pending_);
  H264Picture& pic = p->pic;
  PictureInfo& info = pic.info;
  info.byteOffset = p->firstOffset;
  // type from slices
  bool anyB = false, anyP = false, allI = true;
  for (const auto& s : pic.slices) {
    int t = s.sliceTypeMod5();
    if (t == 1) anyB = true;
    if (t == 0 || t == 3) anyP = true;
    if (!(t == 2 || t == 4)) allI = false;
  }
  if (pic.slices.empty()) info.type = mats::PictureType::Unknown;
  else if (allI) info.type = pic.slices.front().sliceTypeMod5() == 4 ? mats::PictureType::SI : mats::PictureType::I;
  else if (anyB) info.type = mats::PictureType::B;
  else if (anyP) info.type = pic.slices.front().sliceTypeMod5() == 3 && !anyB ? mats::PictureType::SP : mats::PictureType::P;
  // SP slices mixed with P -> P
  if (info.type == mats::PictureType::SP) {
    bool allSp = true;
    for (const auto& s : pic.slices)
      if (s.sliceTypeMod5() != 3) allSp = false;
    if (!allSp) info.type = mats::PictureType::P;
  }
  pic.mixedSliceTypes = false;
  for (const auto& s : pic.slices)
    if (s.sliceTypeMod5() != pic.slices.front().sliceTypeMod5()) pic.mixedSliceTypes = true;
  info.sliceCount = int(pic.slices.size());
  info.isReference = pic.nalRefIdc != 0;
  info.isKeyFrame = pic.idr;
  if (pic.idr) {
    info.flags |= kPicIdr | kPicClosedGopStart;
    if (!pic.slices.empty() && pic.slices.front().decRefPicMarking.noOutputOfPriorPics) info.flags |= kPicNoOutputOfPriorPics;
  }
  if (pic.sei.recoveryPoint.present) {
    info.flags |= kPicRecoveryPoint;
    info.hasRecoveryPointSei = true;
    if (allI && !pic.slices.empty()) info.isKeyFrame = true;
  }
  if (!pic.idr && allI && !pic.slices.empty()) info.flags |= kPicOpenGopStart;
  info.isIrap = info.isKeyFrame;
  if (p->qpCount > 0) {
    info.qpMin = p->qpMin;
    info.qpMax = p->qpMax;
    info.qpAvg = p->qpSum / p->qpCount;
  }
  info.hasSei = !pic.sei.messages.empty();
  info.hasPicTiming = pic.sei.picTiming.present;
  info.hasCcData = pic.sei.hasCcData();
  info.ccPairCount = pic.sei.ccPairCount();
  bool hdrT35 = false;
  for (const auto& t : pic.sei.t35) hdrT35 |= t.hdr10Plus || t.dolbyVisionRpu;
  info.hasHdrMetadata = pic.sei.hasHdr() || hdrT35;
  if (pic.sei.picTiming.present && pic.sei.picTiming.hasPicStruct) {
    int ps = pic.sei.picTiming.picStruct;
    if (ps == 3 || ps == 5) info.flags |= kPicTopFieldFirst;
    if (ps == 5 || ps == 6 || ps == 7 || ps == 8) info.flags |= kPicRepeatFirstField;
  }
  std::string tn = pic.idr ? "IDR" : (pic.slices.empty() ? "no slices" : std::string(pic.slices.front().sliceTypeName()));
  if (!pic.idr && !pic.slices.empty()) {
    tn = allI ? "I" : (anyB ? "B" : "P");
    tn += info.isReference ? " (ref)" : " (non-ref)";
  }
  if (info.fieldStructure == FieldStructure::TopField) tn += " top field";
  if (info.fieldStructure == FieldStructure::BottomField) tn += " bottom field";
  info.codecTypeName = tn;
  if (pic.sei.encoder.present && (!encoderInfo_.present || !pic.sei.encoder.options.empty())) encoderInfo_ = pic.sei.encoder;
  if (info.hasSei) lastSei_ = pic.sei;

  // ---- field pairing
  bool isField = info.fieldStructure == FieldStructure::TopField || info.fieldStructure == FieldStructure::BottomField;
  if (lastFieldPending_ && lastField_) {
    H264Picture& first = *lastField_;
    bool complementary = isField && first.frameNum == pic.frameNum &&
                         first.info.fieldStructure != info.fieldStructure && !pic.idr &&
                         first.spsId == pic.spsId;
    if (complementary) {
      // merge second field into the first
      PictureInfo& fi = first.info;
      fi.fieldStructure = FieldStructure::FieldPair;
      fi.sizeBytes += info.sizeBytes;
      fi.nalCount += info.nalCount;
      fi.sliceCount += info.sliceCount;
      if (info.qpMin >= 0) {
        if (fi.qpMin < 0) { fi.qpMin = info.qpMin; fi.qpMax = info.qpMax; fi.qpAvg = info.qpAvg; }
        else {
          fi.qpMin = std::min(fi.qpMin, info.qpMin);
          fi.qpMax = std::max(fi.qpMax, info.qpMax);
          fi.qpAvg = (fi.qpAvg * first.slices.size() + info.qpAvg * pic.slices.size()) / double(first.slices.size() + pic.slices.size());
        }
      }
      if (first.slices.empty() || !first.slices.front().bottomField) fi.flags |= kPicTopFieldFirst;
      // pair type: I wins, then B, then P
      if (fi.type == mats::PictureType::Unknown) fi.type = info.type;
      else if (fi.type != mats::PictureType::I && info.type == mats::PictureType::B) fi.type = info.type;
      fi.isReference = fi.isReference || info.isReference;
      fi.hasSei |= info.hasSei;
      fi.hasPicTiming |= info.hasPicTiming;
      fi.hasCcData |= info.hasCcData;
      fi.ccPairCount += info.ccPairCount;
      fi.hasHdrMetadata |= info.hasHdrMetadata;
      fi.parseErrors += info.parseErrors;
      fi.flags |= info.flags & kPicParseError;
      if (!info.lastError.empty()) fi.lastError = info.lastError;
      first.bottomFieldOrderCnt = p->firstSlice.bottomField ? pic.bottomFieldOrderCnt : first.bottomFieldOrderCnt;
      first.topFieldOrderCnt = p->firstSlice.bottomField ? first.topFieldOrderCnt : pic.topFieldOrderCnt;
      first.picOrderCnt = std::min(first.topFieldOrderCnt, first.bottomFieldOrderCnt);
      fi.poc = first.picOrderCnt;
      for (auto& s : pic.slices) first.slices.push_back(s);
      for (auto& m : pic.sei.messages) first.sei.messages.push_back(m);
      for (int t : pic.nalTypes) first.nalTypes.push_back(t);
      fi.codecTypeName = std::string(1, char(fi.type)) + " field pair";
      lastFieldPending_ = false;
      lastField_ = nullptr;
      return;
    }
    // not complementary: release the held field
    lastFieldPending_ = false;
    lastField_ = nullptr;
  }
  ready_.push_back(std::move(pic));
  ++pictureCount_;
  if (isField) {
    lastField_ = &ready_.back();
    lastFieldPending_ = true;
  }
}

void H264Parser::feedNal(const NalUnit& nal) {
  ++nalCount_;
  if (nal.type < 0) {
    error("invalid NAL header");
    return;
  }
  if (nal.forbiddenZeroBit) error("forbidden_zero_bit set");
  switch (nal.type) {
    case kH264NalSps: {
      if (pending_ && pending_->hasVcl) finishPicture();
      H264Sps s;
      bool ok = parseSps(nal.rbsp.data(), nal.rbsp.size(), &s);
      addPendingNonVcl(nal);
      if (s.valid) {
        sps_[s.spsId] = s;
        if (!ok) error("SPS VUI truncated or malformed");
      } else {
        error("SPS parse failed");
      }
      break;
    }
    case kH264NalPps: {
      if (pending_ && pending_->hasVcl) finishPicture();
      H264Pps p;
      // the SPS is needed only for the scaling list count; peek sps id
      const H264Sps* s = nullptr;
      {
        BitReader br(nal.rbsp);
        br.ue();
        uint32_t sid = br.ue();
        if (sid <= 31) s = sps(int(sid));
      }
      bool ok = parsePps(nal.rbsp.data(), nal.rbsp.size(), s, &p);
      addPendingNonVcl(nal);
      if (p.valid) {
        pps_[p.ppsId] = p;
        if (!ok) error("PPS extension fields malformed");
      } else {
        error("PPS parse failed");
      }
      break;
    }
    case kH264NalSei: {
      if (pending_ && pending_->hasVcl) finishPicture();
      addPendingNonVcl(nal);
      H264Sei sei;
      const H264Sps* s = activeSps();
      bool ok = parseSei(nal.rbsp.data(), nal.rbsp.size(), s, &sei);
      if (!ok) error("SEI malformed/truncated");
      // merge into prefix
      Pending tmp;
      tmp.pic.sei = sei;
      prefix_->merge(tmp);
      if (sei.encoder.present) encoderInfo_ = sei.encoder;
      break;
    }
    case kH264NalAud: {
      if (pending_ && pending_->hasVcl) finishPicture();
      addPendingNonVcl(nal);
      prefix_->pic.hasAud = true;
      if (!nal.rbsp.empty()) prefix_->pic.audPrimaryPicType = nal.rbsp[0] >> 5;
      break;
    }
    case kH264NalPrefix:
    case kH264NalSubsetSps:
    case kH264NalDps:
    case 17:
    case 18: {
      if (pending_ && pending_->hasVcl) finishPicture();
      addPendingNonVcl(nal);
      break;
    }
    case kH264NalSliceNonIdr:
    case kH264NalSliceIdr:
    case kH264NalSliceDpA: {
      H264SliceHeader sh;
      bool ok = parseSliceHeader(nal, [this](int id) { return sps(id); }, [this](int id) { return pps(id); }, &sh);
      if (!ok && !sh.valid) {
        // cannot parse: attach to the current picture if any, else start an opaque picture
        if (!pending_) {
          std::unique_ptr<Pending> p(new Pending());
          if (prefix_) { p->merge(*prefix_); prefix_.reset(); }
          p->hasVcl = true;
          p->firstSlice = sh;
          p->pic.info.fieldStructure = FieldStructure::Frame;
          pending_ = std::move(p);
        }
        pending_->addNal(nal);
        error(sh.ppsId >= 0 && !pps(sh.ppsId) ? "slice references unknown PPS/SPS" : "slice header parse failed");
        break;
      }
      activePpsId_ = sh.ppsId;
      activeSpsId_ = sh.spsId;
      if (isFirstVclOfNewPicture(sh)) {
        if (pending_ && pending_->hasVcl) finishPicture();
        startNewPicture(nal, sh);
      }
      pending_->addNal(nal);
      pending_->pic.slices.push_back(sh);
      if (sh.redundantPicCnt == 0) {
        pending_->qpMin = std::min(pending_->qpMin, sh.sliceQp);
        pending_->qpMax = std::max(pending_->qpMax, sh.sliceQp);
        pending_->qpSum += sh.sliceQp;
        pending_->qpCount++;
      }
      if (nal.rbsp.size() < 2) error("empty slice data");
      lastSlice_ = sh;
      haveLastSlice_ = true;
      break;
    }
    case kH264NalSliceDpB:
    case kH264NalSliceDpC:
    case kH264NalSliceAux:
    case kH264NalSliceExt:
    case kH264NalSliceExtDepth: {
      if (!pending_) {
        std::unique_ptr<Pending> p(new Pending());
        if (prefix_) { p->merge(*prefix_); prefix_.reset(); }
        p->hasVcl = true;
        pending_ = std::move(p);
      }
      pending_->addNal(nal);
      break;
    }
    case kH264NalEndOfSeq:
    case kH264NalEndOfStream:
    case kH264NalFiller:
    default: {
      // belongs to the current access unit when one is open, otherwise to the next
      if (pending_) pending_->addNal(nal);
      else addPendingNonVcl(nal);
      if (nal.type == kH264NalEndOfSeq || nal.type == kH264NalEndOfStream) {
        if (pending_ && pending_->hasVcl) finishPicture();
      }
      break;
    }
  }
}

void H264Parser::flush() {
  if (pending_ && pending_->hasVcl) finishPicture();
  else if (pending_) {
    // VCL-less pending (opaque): emit as unknown picture
    finishPicture();
  }
  if (prefix_ && prefix_->pic.info.nalCount > 0) {
    // trailing non-VCL NALs without a picture: attach to the last ready picture when possible
    if (!ready_.empty() && readyPos_ < ready_.size()) {
      ready_.back().info.sizeBytes += prefix_->pic.info.sizeBytes;
      ready_.back().info.nalCount += prefix_->pic.info.nalCount;
    }
    prefix_.reset();
  }
  lastFieldPending_ = false;
  lastField_ = nullptr;
}

bool H264Parser::popPicture(H264Picture* out) {
  // keep the held first field until it is paired or released
  size_t avail = ready_.size();
  if (lastFieldPending_ && avail > 0) --avail;
  if (readyPos_ >= avail) {
    if (!lastFieldPending_ && readyPos_ >= ready_.size() && !ready_.empty()) {
      ready_.clear();
      readyPos_ = 0;
    }
    return false;
  }
  if (out) *out = std::move(ready_[readyPos_]);
  ++readyPos_;
  if (readyPos_ >= ready_.size() && !lastFieldPending_) {
    ready_.clear();
    readyPos_ = 0;
  } else if (readyPos_ > 64 && !lastFieldPending_) {
    ready_.erase(ready_.begin(), ready_.begin() + long(readyPos_));
    readyPos_ = 0;
  }
  return true;
}

// ---------------------------------------------------------------- summaries

double H264Parser::frameRate() const {
  const H264Sps* s = activeSps();
  return s ? s->frameRate() : 0.0;
}
int H264Parser::width() const {
  const H264Sps* s = activeSps();
  return s ? s->width() : 0;
}
int H264Parser::height() const {
  const H264Sps* s = activeSps();
  return s ? s->height() : 0;
}

Json H264Parser::headersJson() const {
  Json j = Json::object();
  Json spsArr = Json::array();
  for (const auto& kv : sps_) spsArr.push_back(kv.second.toJson());
  j.set("sps", spsArr);
  Json ppsArr = Json::array();
  for (const auto& kv : pps_) ppsArr.push_back(kv.second.toJson());
  j.set("pps", ppsArr);
  if (!lastSei_.messages.empty()) j.set("sei", lastSei_.toJson());
  if (haveLastSlice_) j.set("last_slice_header", lastSlice_.toJson());
  if (encoderInfo_.present) j.set("encoder", encoderInfo_.toJson());
  return j;
}

void H264Parser::encoderParameters(NameValueList* out) const {
  if (!out) return;
  const H264Sps* s = activeSps();
  const H264Pps* p = activePps();
  if (!s) {
    addParam(*out, "SPS", "not found");
    return;
  }
  std::string cs;
  for (int i = 0; i < 6; ++i) cs += s->constraintSet[i] ? '1' : '0';
  addParam(*out, "Profile", strf("%s (profile_idc %d, constraint_set %s)", s->profileName().c_str(), s->profileIdc, cs.c_str()));
  addParam(*out, "Level", s->levelName());
  addParam(*out, "Resolution", strf("%dx%d (coded %dx%d, %dx%d MBs)", s->width(), s->height(), s->codedWidth(), s->codedHeight(), s->picWidthInMbs, s->frameHeightInMbs()));
  addParam(*out, "Chroma format", chromaFormatName(s->chromaFormatIdc) + std::string(s->separateColourPlane ? " (separate colour planes)" : ""));
  addParam(*out, "Bit depth", strf("%d (luma) / %d (chroma)", s->bitDepthLuma, s->bitDepthChroma));
  double fps = s->frameRate();
  if (fps > 0) addParam(*out, "Frame rate", strf("%s fps (VUI time_scale %u / num_units_in_tick %u%s)", fpsString(fps).c_str(), s->vui.timeScale, s->vui.numUnitsInTick, s->vui.fixedFrameRate ? ", fixed" : ""));
  else addParam(*out, "Frame rate", "not signalled (no VUI timing)");
  if (s->frameMbsOnly) addParam(*out, "Scan", "progressive (frame_mbs_only_flag=1)");
  else addParam(*out, "Scan", s->mbAdaptiveFrameField ? "interlaced capable: MBAFF (field/frame adaptive)" : "interlaced capable: PAFF (field or frame pictures)");
  if (s->vuiPresent) {
    Rational sar = s->vui.sar();
    if (sar.valid()) {
      Rational dar = reduceRational(uint64_t(s->width()) * sar.num, uint64_t(s->height()) * sar.den);
      addParam(*out, "Sample aspect ratio", strf("%u:%u (DAR %u:%u)", sar.num, sar.den, dar.num, dar.den));
    } else if (s->vui.aspectRatioInfoPresent) {
      addParam(*out, "Sample aspect ratio", "unspecified");
    }
    if (s->vui.videoSignalTypePresent) {
      addParam(*out, "Video format", videoFormatName(s->vui.videoFormat));
      addParam(*out, "Colour", s->vui.colour.summary());
    }
    if (s->vui.chromaLocInfoPresent) addParam(*out, "Chroma sample location", chromaSampleLocName(s->vui.chromaSampleLocTypeTopField));
    if (s->vui.bitstreamRestriction) {
      addParam(*out, "Max reorder frames", strf("%d", s->vui.maxNumReorderFrames));
      addParam(*out, "Max DPB frames", strf("%d", s->vui.maxDecFrameBuffering));
    }
    if (s->vui.nalHrdPresent) {
      addParam(*out, "HRD (NAL)", strf("%s, max bitrate %.0f kbit/s, CPB %.0f kbit, cpb_cnt %d", s->vui.nalHrd.isCbr() ? "CBR" : "VBR", double(s->vui.nalHrd.bitRateBps()) / 1000.0, double(s->vui.nalHrd.cpbSizeBits()) / 1000.0, s->vui.nalHrd.cpbCnt));
    }
    if (s->vui.vclHrdPresent) {
      addParam(*out, "HRD (VCL)", strf("%s, max bitrate %.0f kbit/s, CPB %.0f kbit", s->vui.vclHrd.isCbr() ? "CBR" : "VBR", double(s->vui.vclHrd.bitRateBps()) / 1000.0, double(s->vui.vclHrd.cpbSizeBits()) / 1000.0));
    }
    if (s->vui.nalHrdPresent || s->vui.vclHrdPresent) addParam(*out, "Low delay HRD", s->vui.lowDelayHrd ? "yes" : "no");
    addParam(*out, "pic_struct in pic_timing SEI", s->vui.picStructPresent ? "yes" : "no");
  } else {
    addParam(*out, "VUI", "absent");
  }
  addParam(*out, "Reference frames", strf("%d (max_num_ref_frames)", s->maxNumRefFrames));
  addParam(*out, "POC type", strf("%d", s->picOrderCntType));
  addParam(*out, "log2_max_frame_num", strf("%d", s->log2MaxFrameNum));
  addParam(*out, "Direct 8x8 inference", s->direct8x8Inference ? "yes" : "no");
  addParam(*out, "Gaps in frame_num allowed", s->gapsInFrameNumValueAllowed ? "yes" : "no");
  addParam(*out, "Sequence scaling matrix", s->scaling.matrixPresent ? "present" : "flat (default)");
  if (p) {
    addParam(*out, "Entropy coding", p->entropyCodingMode ? "CABAC" : "CAVLC");
    addParam(*out, "8x8 transform", p->transform8x8Mode ? "yes" : "no");
    addParam(*out, "Weighted prediction", strf("P: %s, B: %s", p->weightedPred ? "explicit" : "off", p->weightedBipredIdc == 0 ? "off" : (p->weightedBipredIdc == 1 ? "explicit" : "implicit")));
    addParam(*out, "Default ref idx active", strf("L0 %d / L1 %d", p->numRefIdxL0DefaultActive, p->numRefIdxL1DefaultActive));
    addParam(*out, "pic_init_qp", strf("%d", p->picInitQp));
    addParam(*out, "Chroma QP index offset", strf("%d / %d", p->chromaQpIndexOffset, p->secondChromaQpIndexOffset));
    addParam(*out, "Deblocking filter control", p->deblockingFilterControlPresent ? "present in slice headers" : "default (enabled)");
    addParam(*out, "Constrained intra prediction", p->constrainedIntraPred ? "yes" : "no");
    addParam(*out, "Slice groups (FMO)", strf("%d", p->numSliceGroups));
    addParam(*out, "Redundant pictures", p->redundantPicCntPresent ? "allowed" : "no");
    addParam(*out, "Picture scaling matrix", p->scaling.matrixPresent ? "present" : "no");
  }
  addParam(*out, "Parameter sets", strf("%d SPS, %d PPS", int(sps_.size()), int(pps_.size())));
}

}  // namespace codec
}  // namespace mats
