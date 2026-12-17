#include "H265Parser.h"

#include <algorithm>

namespace cpb {

static int layerId(const NalView& n) { return n.size >= 2 ? (((n.data[0] & 1) << 5) | (n.data[1] >> 3)) : 0; }
static int temporalId(const NalView& n) { return n.size >= 2 ? (n.data[1] & 7) - 1 : 0; }

bool H265Parser::isVcl(const NalView& n) const { return nalType(n) >= 0 && nalType(n) < 32; }

std::string H265Parser::nalTypeName(int t) const {
    static const char* names[] = {
        "TRAIL_N", "TRAIL_R", "TSA_N", "TSA_R", "STSA_N", "STSA_R", "RADL_N", "RADL_R",
        "RASL_N", "RASL_R", "RSV_VCL_N10", "RSV_VCL_R11", "RSV_VCL_N12", "RSV_VCL_R13", "RSV_VCL_N14", "RSV_VCL_R15",
        "BLA_W_LP", "BLA_W_RADL", "BLA_N_LP", "IDR_W_RADL", "IDR_N_LP", "CRA_NUT", "RSV_IRAP_22", "RSV_IRAP_23",
        "RSV_VCL24", "RSV_VCL25", "RSV_VCL26", "RSV_VCL27", "RSV_VCL28", "RSV_VCL29", "RSV_VCL30", "RSV_VCL31",
        "VPS_NUT", "SPS_NUT", "PPS_NUT", "AUD_NUT", "EOS_NUT", "EOB_NUT", "FD_NUT", "PREFIX_SEI_NUT", "SUFFIX_SEI_NUT"};
    if (t >= 0 && t <= 40) return names[t];
    if (t >= 41 && t <= 47) return "RSV_NVCL" + std::to_string(t);
    return "UNSPEC" + std::to_string(t);
}

bool H265Parser::startsNewAu(const NalView& n, bool auHasVcl) {
    if (!auHasVcl || n.size < 3) return false;
    if (layerId(n) != 0) return false;
    int t = nalType(n);
    if (t < 32) return (n.data[2] & 0x80) != 0; // first_slice_segment_in_pic_flag
    return t == 35 || (t >= 32 && t <= 34) || t == 39 || (t >= 41 && t <= 44) || (t >= 48 && t <= 55);
}

void H265Parser::parseNal(const NalView& n, AccessUnit& au, StreamModel& m) {
    int t = nalType(n);
    m.nalTypeCounts[t]++;
    if (t == 38) {
        au.fillerBytes += n.size + n.startCodeLen;
        return;
    }
    if (layerId(n) != 0 && t != 39 && t != 40) return;
    bool interesting = t < 32 || t == 32 || t == 33 || t == 34 || t == 39 || t == 40;
    if (!interesting) return;
    std::vector<uint8_t> rbsp = ebspToRbsp(n.data, n.size);
    try {
        switch (t) {
        case 32: au.paramSetBytes += n.size + n.startCodeLen; parseVps(rbsp, n, au, m); break;
        case 33: au.paramSetBytes += n.size + n.startCodeLen; parseSps(rbsp, n, au, m); break;
        case 34: au.paramSetBytes += n.size + n.startCodeLen; parsePps(rbsp, n, au, m); break;
        case 39:
        case 40: au.seiBytes += n.size + n.startCodeLen; parseSei(rbsp, n, au, m); break;
        default: parseSlice(rbsp, n, au, m); break;
        }
    } catch (const BitstreamError&) {
    }
}

void H265Parser::parsePtl(BitReader& r, bool profilePresent, int maxSub, SpsInfo* s) {
    SyntaxScope sc(r, "profile_tier_level()");
    if (profilePresent) {
        r.u(2, "general_profile_space");
        bool tier = r.flag("general_tier_flag");
        int prof = int(r.u(5, "general_profile_idc"));
        uint32_t compat = r.u(32, "general_profile_compatibility_flags");
        if (prof == 0) {
            for (int j = 1; j < 32; ++j)
                if (compat & (1u << (31 - j))) {
                    prof = j;
                    break;
                }
        }
        r.flag("general_progressive_source_flag");
        r.flag("general_interlaced_source_flag");
        r.flag("general_non_packed_constraint_flag");
        r.flag("general_frame_only_constraint_flag");
        r.skip(43);
        r.flag("general_inbld_flag");
        if (s) {
            s->tierHigh = tier;
            s->profileIdc = prof;
        }
    }
    int level = int(r.u(8, "general_level_idc"));
    if (s) s->levelIdc = level;
    std::vector<int> profPresent(maxSub), levelPresent(maxSub);
    for (int i = 0; i < maxSub; ++i) {
        profPresent[i] = int(r.bits(1));
        levelPresent[i] = int(r.bits(1));
    }
    if (maxSub > 0)
        for (int i = maxSub; i < 8; ++i) r.skip(2);
    for (int i = 0; i < maxSub; ++i) {
        if (profPresent[i]) r.skip(88);
        if (levelPresent[i]) r.note("sub_layer_level_idc[" + std::to_string(i) + "]", std::to_string(r.bits(8)));
    }
}

static void parseSubLayerHrd(BitReader& r, int cpbCnt, bool subPic, HrdParams& h, std::vector<SchedParams>& out,
                             const std::string& name) {
    SyntaxScope sc(r, name);
    out.clear();
    for (int i = 0; i < cpbCnt; ++i) {
        SyntaxScope s2(r, "SchedSelIdx[" + std::to_string(i) + "]");
        SchedParams sp;
        sp.bitRateValueMinus1 = r.ue("bit_rate_value_minus1");
        sp.cpbSizeValueMinus1 = r.ue("cpb_size_value_minus1");
        if (subPic) {
            r.ue("cpb_size_du_value_minus1");
            r.ue("bit_rate_du_value_minus1");
        }
        sp.cbr = r.flag("cbr_flag");
        sp.bitRate = uint64_t(sp.bitRateValueMinus1 + 1) << (6 + h.bitRateScale);
        sp.cpbSize = uint64_t(sp.cpbSizeValueMinus1 + 1) << (4 + h.cpbSizeScale);
        r.note("=> BitRate", formatBitrate(double(sp.bitRate), 3) + " (" + std::to_string(sp.bitRate) + " bps)");
        r.note("=> CpbSize", formatBits(double(sp.cpbSize), 3) + " (" + std::to_string(sp.cpbSize) + " bits)");
        out.push_back(sp);
    }
}

void H265Parser::parseHrd(BitReader& r, bool commonInf, int maxSub, HrdParams& h) {
    SyntaxScope sc(r, "hrd_parameters()");
    if (commonInf) {
        h.nalPresent = r.flag("nal_hrd_parameters_present_flag");
        h.vclPresent = r.flag("vcl_hrd_parameters_present_flag");
        if (h.nalPresent || h.vclPresent) {
            h.subPicParamsPresent = r.flag("sub_pic_hrd_params_present_flag");
            if (h.subPicParamsPresent) {
                r.u(8, "tick_divisor_minus2");
                r.u(5, "du_cpb_removal_delay_increment_length_minus1");
                r.flag("sub_pic_cpb_params_in_pic_timing_sei_flag");
                r.u(5, "dpb_output_delay_du_length_minus1");
            }
            h.bitRateScale = int(r.u(4, "bit_rate_scale"));
            h.cpbSizeScale = int(r.u(4, "cpb_size_scale"));
            if (h.subPicParamsPresent) r.u(4, "cpb_size_du_scale");
            h.initialCpbRemovalDelayLength = int(r.u(5, "initial_cpb_removal_delay_length_minus1")) + 1;
            h.cpbRemovalDelayLength = int(r.u(5, "au_cpb_removal_delay_length_minus1")) + 1;
            h.dpbOutputDelayLength = int(r.u(5, "dpb_output_delay_length_minus1")) + 1;
        }
    }
    h.present = h.nalPresent || h.vclPresent;
    for (int i = 0; i <= maxSub; ++i) {
        SyntaxScope s2(r, "sub_layer[" + std::to_string(i) + "]");
        bool fixedGeneral = r.flag("fixed_pic_rate_general_flag");
        bool fixedWithin = true;
        if (!fixedGeneral) fixedWithin = r.flag("fixed_pic_rate_within_cvs_flag");
        bool lowDelay = false;
        if (fixedWithin) h.elementalDurationInTcMinus1 = r.ue("elemental_duration_in_tc_minus1");
        else lowDelay = r.flag("low_delay_hrd_flag");
        int cpbCnt = 1;
        if (!lowDelay) cpbCnt = int(r.ue("cpb_cnt_minus1")) + 1;
        if (cpbCnt > 32) throw BitstreamError("cpb_cnt_minus1 out of range");
        h.fixedPicRate = fixedWithin;
        h.lowDelay = lowDelay;
        if (h.nalPresent) parseSubLayerHrd(r, cpbCnt, h.subPicParamsPresent, h, h.nal, "nal sub_layer_hrd_parameters()");
        if (h.vclPresent) parseSubLayerHrd(r, cpbCnt, h.subPicParamsPresent, h, h.vcl, "vcl sub_layer_hrd_parameters()");
    }
}

void H265Parser::parseVui(BitReader& r, SpsInfo& s) {
    SyntaxScope sc(r, "vui_parameters()");
    if (r.flag("aspect_ratio_info_present_flag")) {
        if (r.u(8, "aspect_ratio_idc") == 255) {
            r.u(16, "sar_width");
            r.u(16, "sar_height");
        }
    }
    if (r.flag("overscan_info_present_flag")) r.flag("overscan_appropriate_flag");
    if (r.flag("video_signal_type_present_flag")) {
        r.u(3, "video_format");
        r.flag("video_full_range_flag");
        if (r.flag("colour_description_present_flag")) {
            r.u(8, "colour_primaries");
            r.u(8, "transfer_characteristics");
            r.u(8, "matrix_coeffs");
        }
    }
    if (r.flag("chroma_loc_info_present_flag")) {
        r.ue("chroma_sample_loc_type_top_field");
        r.ue("chroma_sample_loc_type_bottom_field");
    }
    r.flag("neutral_chroma_indication_flag");
    s.fieldSeq = r.flag("field_seq_flag");
    s.frameFieldInfoPresent = r.flag("frame_field_info_present_flag");
    if (r.flag("default_display_window_flag")) {
        r.ue("def_disp_win_left_offset");
        r.ue("def_disp_win_right_offset");
        r.ue("def_disp_win_top_offset");
        r.ue("def_disp_win_bottom_offset");
    }
    s.timingInfoPresent = r.flag("vui_timing_info_present_flag");
    if (s.timingInfoPresent) {
        s.numUnitsInTick = r.u(32, "vui_num_units_in_tick");
        s.timeScale = r.u(32, "vui_time_scale");
        if (s.numUnitsInTick)
            r.note("=> frame rate", std::to_string(double(s.timeScale) / s.numUnitsInTick) + " fps");
        if (r.flag("vui_poc_proportional_to_timing_flag")) r.ue("vui_num_ticks_poc_diff_one_minus1");
        if (r.flag("vui_hrd_parameters_present_flag")) parseHrd(r, true, s.maxSubLayersMinus1, s.hrd);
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

void H265Parser::parseVps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    SyntaxNode tree("video_parameter_set_rbsp()");
    BitReader r(rbsp);
    r.skip(16);
    r.setRecorder(&tree);
    int id = 0;
    try {
        id = int(r.u(4, "vps_video_parameter_set_id"));
        r.flag("vps_base_layer_internal_flag");
        r.flag("vps_base_layer_available_flag");
        r.u(6, "vps_max_layers_minus1");
        int maxSub = int(r.u(3, "vps_max_sub_layers_minus1"));
        r.flag("vps_temporal_id_nesting_flag");
        r.u(16, "vps_reserved_0xffff_16bits");
        parsePtl(r, true, maxSub, nullptr);
        bool ordering = r.flag("vps_sub_layer_ordering_info_present_flag");
        for (int i = ordering ? 0 : maxSub; i <= maxSub; ++i) {
            r.ue("vps_max_dec_pic_buffering_minus1");
            r.ue("vps_max_num_reorder_pics");
            r.ue("vps_max_latency_increase_plus1");
        }
        int maxLayerId = int(r.u(6, "vps_max_layer_id"));
        uint32_t numSets = r.ue("vps_num_layer_sets_minus1");
        for (uint32_t i = 1; i <= numSets; ++i)
            for (int j = 0; j <= maxLayerId; ++j) r.bits(1);
        if (r.flag("vps_timing_info_present_flag")) {
            r.u(32, "vps_num_units_in_tick");
            r.u(32, "vps_time_scale");
            if (r.flag("vps_poc_proportional_to_timing_flag")) r.ue("vps_num_ticks_poc_diff_one_minus1");
            uint32_t numHrd = r.ue("vps_num_hrd_parameters");
            for (uint32_t i = 0; i < numHrd && i < 16; ++i) {
                r.ue("hrd_layer_set_idx");
                bool cprms = i == 0 ? true : r.flag("cprms_present_flag");
                HrdParams h;
                parseHrd(r, cprms, maxSub, h);
            }
        }
    } catch (const BitstreamError& e) {
        tree.add("parse error", e.what());
    }
    recordParamSet(m, "VPS", id, au.index, n.data, n.size, std::move(tree));
}

static void skipScalingListData(BitReader& r) {
    for (int sizeId = 0; sizeId < 4; ++sizeId) {
        for (int matrixId = 0; matrixId < 6; matrixId += (sizeId == 3) ? 3 : 1) {
            if (!r.bits(1)) {
                r.ueRaw();
            } else {
                int coefNum = std::min(64, 1 << (4 + (sizeId << 1)));
                if (sizeId > 1) r.seRaw();
                for (int i = 0; i < coefNum; ++i) r.seRaw();
            }
        }
    }
}

void H265Parser::parseSps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    SpsInfo s;
    s.tree = SyntaxNode("seq_parameter_set_rbsp()");
    BitReader r(rbsp);
    r.skip(16);
    r.setRecorder(&s.tree);
    try {
        s.vpsId = int(r.u(4, "sps_video_parameter_set_id"));
        s.maxSubLayersMinus1 = int(r.u(3, "sps_max_sub_layers_minus1"));
        r.flag("sps_temporal_id_nesting_flag");
        parsePtl(r, true, s.maxSubLayersMinus1, &s);
        s.id = int(r.ue("sps_seq_parameter_set_id"));
        s.chromaFormatIdc = int(r.ue("chroma_format_idc"));
        if (s.chromaFormatIdc == 3) r.flag("separate_colour_plane_flag");
        s.width = int(r.ue("pic_width_in_luma_samples"));
        s.height = int(r.ue("pic_height_in_luma_samples"));
        if (r.flag("conformance_window_flag")) {
            uint32_t l = r.ue("conf_win_left_offset");
            uint32_t rr = r.ue("conf_win_right_offset");
            uint32_t t = r.ue("conf_win_top_offset");
            uint32_t b = r.ue("conf_win_bottom_offset");
            int sx = (s.chromaFormatIdc == 1 || s.chromaFormatIdc == 2) ? 2 : 1;
            int sy = s.chromaFormatIdc == 1 ? 2 : 1;
            r.note("=> cropped size", std::to_string(s.width - int((l + rr) * sx)) + "x" +
                                          std::to_string(s.height - int((t + b) * sy)));
        }
        s.bitDepthLuma = 8 + int(r.ue("bit_depth_luma_minus8"));
        s.bitDepthChroma = 8 + int(r.ue("bit_depth_chroma_minus8"));
        int log2MaxPocLsb = int(r.ue("log2_max_pic_order_cnt_lsb_minus4")) + 4;
        bool ordering = r.flag("sps_sub_layer_ordering_info_present_flag");
        for (int i = ordering ? 0 : s.maxSubLayersMinus1; i <= s.maxSubLayersMinus1; ++i) {
            SyntaxScope so(r, "sub_layer_ordering[" + std::to_string(i) + "]");
            r.ue("sps_max_dec_pic_buffering_minus1");
            r.ue("sps_max_num_reorder_pics");
            r.ue("sps_max_latency_increase_plus1");
        }
        r.ue("log2_min_luma_coding_block_size_minus3");
        r.ue("log2_diff_max_min_luma_coding_block_size");
        r.ue("log2_min_luma_transform_block_size_minus2");
        r.ue("log2_diff_max_min_luma_transform_block_size");
        r.ue("max_transform_hierarchy_depth_inter");
        r.ue("max_transform_hierarchy_depth_intra");
        if (r.flag("scaling_list_enabled_flag")) {
            if (r.flag("sps_scaling_list_data_present_flag")) skipScalingListData(r);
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
        if (numSets > 64) throw BitstreamError("num_short_term_ref_pic_sets out of range");
        std::vector<int> numDeltaPocs(numSets, 0);
        {
            SyntaxScope ss(r, "st_ref_pic_sets (" + std::to_string(numSets) + ")");
            for (uint32_t idx = 0; idx < numSets; ++idx) {
                bool interPred = idx != 0 ? r.bits(1) != 0 : false;
                if (interPred) {
                    r.bits(1);   // delta_rps_sign
                    r.ueRaw();   // abs_delta_rps_minus1
                    int ref = int(idx) - 1;
                    int cnt = 0;
                    for (int j = 0; j <= numDeltaPocs[ref]; ++j) {
                        bool used = r.bits(1) != 0;
                        bool useDelta = true;
                        if (!used) useDelta = r.bits(1) != 0;
                        if (used || useDelta) ++cnt;
                    }
                    numDeltaPocs[idx] = cnt;
                } else {
                    uint32_t neg = r.ueRaw();
                    uint32_t pos = r.ueRaw();
                    if (neg > 16 || pos > 16) throw BitstreamError("invalid st_ref_pic_set");
                    for (uint32_t i = 0; i < neg + pos; ++i) {
                        r.ueRaw();
                        r.bits(1);
                    }
                    numDeltaPocs[idx] = int(neg + pos);
                }
            }
        }
        if (r.flag("long_term_ref_pics_present_flag")) {
            uint32_t num = r.ue("num_long_term_ref_pics_sps");
            for (uint32_t i = 0; i < num; ++i) {
                r.bits(log2MaxPocLsb);
                r.bits(1);
            }
        }
        r.flag("sps_temporal_mvp_enabled_flag");
        r.flag("strong_intra_smoothing_enabled_flag");
        if (r.flag("vui_parameters_present_flag")) parseVui(r, s);
        s.parsedFully = true;
    } catch (const BitstreamError& e) {
        s.parseError = e.what();
        s.tree.add("parse error", e.what());
    }
    if (s.id < 0) return;
    m.sps[s.id] = s;
    if (m.activeSpsId < 0) m.activeSpsId = s.id;
    SyntaxNode t = s.tree;
    recordParamSet(m, "SPS", s.id, au.index, n.data, n.size, std::move(t));
}

void H265Parser::parsePps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    SyntaxNode tree("pic_parameter_set_rbsp()");
    BitReader r(rbsp);
    r.skip(16);
    r.setRecorder(&tree);
    PpsLite p;
    int id = int(r.ue("pps_pic_parameter_set_id"));
    p.spsId = int(r.ue("pps_seq_parameter_set_id"));
    p.dependentSliceSegmentsEnabled = r.flag("dependent_slice_segments_enabled_flag");
    r.flag("output_flag_present_flag");
    p.numExtraSliceHeaderBits = int(r.u(3, "num_extra_slice_header_bits"));
    m_pps[id] = p;
    recordParamSet(m, "PPS", id, au.index, n.data, n.size, std::move(tree));
}

void H265Parser::parseSei(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    int t = nalType(n);
    forEachSeiMessage(rbsp, 2, [&](int type, const uint8_t* p, size_t size) {
        SeiRecord rec;
        rec.auIndex = au.index;
        rec.payloadType = type;
        rec.payloadSize = int(size);
        rec.nalType = t;
        rec.name = seiPayloadName(Codec::H265, type);
        if (type == 3) au.fillerBytes += size;
        if (t == 39 && (type == 0 || type == 1)) {
            auto tree = std::make_shared<SyntaxNode>(rec.name + "()");
            BitReader r(p, size);
            r.setRecorder(tree.get());
            try {
                if (type == 0) {
                    BufferingPeriod bp;
                    bp.spsId = int(r.ue("bp_seq_parameter_set_id"));
                    auto it = m.sps.find(bp.spsId);
                    if (it == m.sps.end()) throw BitstreamError("BP references unknown SPS");
                    m.activeSpsId = bp.spsId;
                    const HrdParams& h = it->second.hrd;
                    if (!h.subPicParamsPresent) bp.irapCpbParamsPresent = r.flag("irap_cpb_params_present_flag");
                    if (bp.irapCpbParamsPresent) {
                        bp.cpbDelayOffset = r.u(h.cpbRemovalDelayLength, "cpb_delay_offset");
                        bp.dpbDelayOffset = r.u(h.dpbOutputDelayLength, "dpb_delay_offset");
                    }
                    bp.concatenation = r.flag("concatenation_flag");
                    bp.cpbRemovalDelayDeltaMinus1 = r.u(h.cpbRemovalDelayLength, "au_cpb_removal_delay_delta_minus1");
                    int len = h.initialCpbRemovalDelayLength;
                    bp.initialCpbRemovalDelayLength = len;
                    bool alt = h.subPicParamsPresent || bp.irapCpbParamsPresent;
                    if (h.nalPresent) {
                        bp.nalPresent = true;
                        for (size_t i = 0; i < h.nal.size(); ++i) {
                            SyntaxScope s(r, "nal SchedSelIdx[" + std::to_string(i) + "]");
                            bp.nalInitialDelay.push_back(r.u(len, "nal_initial_cpb_removal_delay"));
                            bp.nalInitialOffset.push_back(r.u(len, "nal_initial_cpb_removal_offset"));
                            if (alt) {
                                r.u(len, "nal_initial_alt_cpb_removal_delay");
                                r.u(len, "nal_initial_alt_cpb_removal_offset");
                            }
                        }
                    }
                    if (h.vclPresent) {
                        bp.vclPresent = true;
                        for (size_t i = 0; i < h.vcl.size(); ++i) {
                            SyntaxScope s(r, "vcl SchedSelIdx[" + std::to_string(i) + "]");
                            bp.vclInitialDelay.push_back(r.u(len, "vcl_initial_cpb_removal_delay"));
                            bp.vclInitialOffset.push_back(r.u(len, "vcl_initial_cpb_removal_offset"));
                            if (alt) {
                                r.u(len, "vcl_initial_alt_cpb_removal_delay");
                                r.u(len, "vcl_initial_alt_cpb_removal_offset");
                            }
                        }
                    }
                    bp.valid = true;
                    au.hasBP = true;
                    au.bp = bp;
                    m.bpCount++;
                    uint32_t d = !bp.nalInitialDelay.empty() ? bp.nalInitialDelay[0]
                                 : (!bp.vclInitialDelay.empty() ? bp.vclInitialDelay[0] : 0);
                    rec.summary = "sps=" + std::to_string(bp.spsId) + " init_delay=" + std::to_string(d) + " (" +
                                  std::to_string(d / 90.0) + " ms)" + (bp.concatenation ? " concat" : "");
                } else {
                    const SpsInfo* s = m.activeSps();
                    if (!s) throw BitstreamError("PT without active SPS");
                    const HrdParams& h = s->hrd;
                    PicTiming pt;
                    if (s->frameFieldInfoPresent) {
                        pt.picStruct = int(r.u(4, "pic_struct"));
                        r.u(2, "source_scan_type");
                        r.flag("duplicate_flag");
                    }
                    if (h.present) {
                        pt.delaysPresent = true;
                        pt.cpbRemovalDelay = r.u(h.cpbRemovalDelayLength, "au_cpb_removal_delay_minus1") + 1;
                        pt.dpbOutputDelay = r.u(h.dpbOutputDelayLength, "pic_dpb_output_delay");
                    }
                    pt.valid = true;
                    au.hasPT = true;
                    au.pt = pt;
                    m.ptCount++;
                    rec.summary = "au_cpb_removal_delay=" + std::to_string(pt.cpbRemovalDelay) +
                                  " dpb_output_delay=" + std::to_string(pt.dpbOutputDelay) +
                                  (pt.picStruct >= 0 ? " pic_struct=" + std::to_string(pt.picStruct) : "");
                }
            } catch (const BitstreamError& e) {
                tree->add("parse error", e.what());
                rec.summary = std::string("parse error: ") + e.what();
            }
            if (m.seis.size() < 20000) rec.tree = tree;
        }
        if (m.seis.size() < 500000) {
            m.seis.push_back(std::move(rec));
        }
    });
}

void H265Parser::parseSlice(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    int t = nalType(n);
    au.numVcl++;
    BitReader r(rbsp);
    r.skip(16);
    bool first = r.bits(1) != 0;
    if (au.firstVclNalType < 0) {
        au.firstVclNalType = t;
        au.irap = t >= 16 && t <= 23;
        au.idr = t == 19 || t == 20;
        au.temporalId = temporalId(n);
    }
    if (!first) return;
    if (t >= 16 && t <= 23) r.bits(1); // no_output_of_prior_pics_flag
    int ppsId = int(r.ueRaw());
    auto it = m_pps.find(ppsId);
    if (it == m_pps.end()) return;
    au.spsId = it->second.spsId;
    if (m.activeSpsId < 0 || au.irap) m.activeSpsId = au.spsId;
    for (int i = 0; i < it->second.numExtraSliceHeaderBits; ++i) r.bits(1);
    uint32_t st = r.ueRaw();
    au.picType = st == 2 ? 'I' : (st == 1 ? 'P' : 'B');
}

} // namespace cpb
