#include "H266Parser.h"

#include <algorithm>
#include <cmath>

namespace cpb {

static int layerId(const NalView& n) { return n.size >= 2 ? (n.data[0] & 0x3F) : 0; }
static int temporalId(const NalView& n) { return n.size >= 2 ? (n.data[1] & 7) - 1 : 0; }
static int ceilLog2(uint32_t v) {
    int r = 0;
    while ((1u << r) < v) ++r;
    return r;
}

std::string H266Parser::nalTypeName(int t) const {
    static const char* names[] = {
        "TRAIL_NUT", "STSA_NUT", "RADL_NUT", "RASL_NUT", "RSV_VCL_4", "RSV_VCL_5", "RSV_VCL_6",
        "IDR_W_RADL", "IDR_N_LP", "CRA_NUT", "GDR_NUT", "RSV_IRAP_11", "OPI_NUT", "DCI_NUT",
        "VPS_NUT", "SPS_NUT", "PPS_NUT", "PREFIX_APS_NUT", "SUFFIX_APS_NUT", "PH_NUT", "AUD_NUT",
        "EOS_NUT", "EOB_NUT", "PREFIX_SEI_NUT", "SUFFIX_SEI_NUT", "FD_NUT", "RSV_NVCL_26",
        "RSV_NVCL_27", "UNSPEC_28", "UNSPEC_29", "UNSPEC_30", "UNSPEC_31"};
    if (t >= 0 && t < 32) return names[t];
    return "?";
}

bool H266Parser::startsNewAu(const NalView& n, bool auHasVcl) {
    if (!auHasVcl || n.size < 3) return false;
    if (layerId(n) != 0) return false;
    int t = nalType(n);
    if (t <= 11) return (n.data[2] & 0x80) != 0; // sh_picture_header_in_slice_header_flag
    switch (t) {
    case 12: case 13: case 14: case 15: case 16: case 17: case 19: case 20: case 23: case 26: case 28: case 29:
        return true;
    }
    return false;
}

void H266Parser::parseNal(const NalView& n, AccessUnit& au, StreamModel& m) {
    int t = nalType(n);
    m.nalTypeCounts[t]++;
    if (t == 25) {
        au.fillerBytes += n.size + n.startCodeLen;
        return;
    }
    bool interesting = t <= 11 || t == 14 || t == 15 || t == 16 || t == 19 || t == 23 || t == 24;
    if (!interesting) return;
    std::vector<uint8_t> rbsp = ebspToRbsp(n.data, n.size);
    try {
        if (t <= 11) {
            au.numVcl++;
            if (au.firstVclNalType < 0) {
                au.firstVclNalType = t;
                au.irap = t >= 7 && t <= 10;
                au.idr = t == 7 || t == 8;
                au.temporalId = temporalId(n);
            }
            BitReader r(rbsp);
            r.skip(16);
            if (r.bits(1)) parsePictureHeader(r, au); // PH in slice header
        } else if (t == 19) {
            BitReader r(rbsp);
            r.skip(16);
            parsePictureHeader(r, au);
        } else if (t == 14) {
            au.paramSetBytes += n.size + n.startCodeLen;
            parseVps(rbsp, n, au, m);
        } else if (t == 15) {
            au.paramSetBytes += n.size + n.startCodeLen;
            parseSps(rbsp, n, au, m);
        } else if (t == 16) {
            au.paramSetBytes += n.size + n.startCodeLen;
            parsePps(rbsp, n, au, m);
        } else {
            au.seiBytes += n.size + n.startCodeLen;
            parseSei(rbsp, n, au, m);
        }
    } catch (const BitstreamError&) {
    }
}

void H266Parser::parsePictureHeader(BitReader& r, AccessUnit& au) {
    bool gdrOrIrap = r.bits(1) != 0;
    r.bits(1); // ph_non_ref_pic_flag
    if (gdrOrIrap) r.bits(1); // ph_gdr_pic_flag
    bool interAllowed = r.bits(1) != 0;
    if (!interAllowed) {
        au.picType = 'I';
    } else {
        bool intraAllowed = r.bits(1) != 0;
        (void)intraAllowed;
        au.picType = 'B'; // inter picture (P/B not distinguishable from the picture header)
    }
    uint32_t ppsId = r.ueRaw();
    auto it = m_ppsToSps.find(int(ppsId));
    if (it != m_ppsToSps.end()) au.spsId = it->second;
}

void H266Parser::parsePtl(BitReader& r, bool ptPresent, int maxSub, SpsInfo* s) {
    SyntaxScope sc(r, "profile_tier_level()");
    if (ptPresent) {
        int prof = int(r.u(7, "general_profile_idc"));
        bool tier = r.flag("general_tier_flag");
        if (s) {
            s->profileIdc = prof;
            s->tierHigh = tier;
        }
    }
    int level = int(r.u(8, "general_level_idc"));
    if (s) s->levelIdc = level;
    r.flag("ptl_frame_only_constraint_flag");
    r.flag("ptl_multilayer_enabled_flag");
    if (ptPresent) {
        SyntaxScope g(r, "general_constraints_info()");
        if (r.flag("gci_present_flag")) {
            r.skip(71);
            int extra = int(r.u(8, "gci_num_additional_bits"));
            r.skip(size_t(extra));
        }
        while (!r.byteAligned()) r.bits(1);
    }
    std::vector<int> present(std::max(maxSub, 0));
    for (int i = maxSub - 1; i >= 0; --i) present[i] = int(r.bits(1));
    while (!r.byteAligned()) r.bits(1);
    for (int i = maxSub - 1; i >= 0; --i)
        if (present[i]) r.note("sublayer_level_idc[" + std::to_string(i) + "]", std::to_string(r.bits(8)));
    if (ptPresent) {
        int numSub = int(r.u(8, "ptl_num_sub_profiles"));
        for (int i = 0; i < numSub; ++i) r.u(32, "general_sub_profile_idc");
    }
}

void H266Parser::parseGeneralHrd(BitReader& r, HrdParams& h, int& cpbCnt, bool& du) {
    SyntaxScope sc(r, "general_timing_hrd_parameters()");
    // num_units_in_tick/time_scale are stored by caller via SpsInfo; read here into notes
    h.nalPresent = r.flag("general_nal_hrd_params_present_flag");
    h.vclPresent = r.flag("general_vcl_hrd_params_present_flag");
    h.present = h.nalPresent || h.vclPresent;
    cpbCnt = 1;
    du = false;
    if (h.present) {
        r.flag("general_same_pic_timing_in_all_ols_flag");
        du = r.flag("general_du_hrd_params_present_flag");
        h.subPicParamsPresent = du;
        if (du) r.u(8, "tick_divisor_minus2");
        h.bitRateScale = int(r.u(4, "bit_rate_scale"));
        h.cpbSizeScale = int(r.u(4, "cpb_size_scale"));
        if (du) r.u(4, "cpb_size_du_scale");
        cpbCnt = int(r.ue("hrd_cpb_cnt_minus1")) + 1;
        if (cpbCnt > 32) throw BitstreamError("hrd_cpb_cnt_minus1 out of range");
    }
}

void H266Parser::parseOlsHrd(BitReader& r, HrdParams& h, int first, int maxSub, int cpbCnt, bool du) {
    SyntaxScope sc(r, "ols_timing_hrd_parameters()");
    for (int i = first; i <= maxSub; ++i) {
        SyntaxScope s2(r, "sublayer[" + std::to_string(i) + "]");
        bool general = r.flag("fixed_pic_rate_general_flag");
        bool within = true;
        if (!general) within = r.flag("fixed_pic_rate_within_cvs_flag");
        bool lowDelay = false;
        h.elementalDurationInTcMinus1 = 0;
        if (within) h.elementalDurationInTcMinus1 = r.ue("elemental_duration_in_tc_minus1");
        else if (h.present && cpbCnt == 1) lowDelay = r.flag("low_delay_hrd_flag");
        h.fixedPicRate = within;
        h.lowDelay = lowDelay;
        for (int k = 0; k < 2; ++k) {
            bool on = k == 0 ? h.nalPresent : h.vclPresent;
            if (!on) continue;
            std::vector<SchedParams>& out = k == 0 ? h.nal : h.vcl;
            SyntaxScope s3(r, k == 0 ? "nal sublayer_hrd_parameters()" : "vcl sublayer_hrd_parameters()");
            out.clear();
            for (int j = 0; j < cpbCnt; ++j) {
                SyntaxScope s4(r, "SchedSelIdx[" + std::to_string(j) + "]");
                SchedParams sp;
                sp.bitRateValueMinus1 = r.ue("bit_rate_value_minus1");
                sp.cpbSizeValueMinus1 = r.ue("cpb_size_value_minus1");
                if (du) {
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
    }
}

void H266Parser::parseVps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    SyntaxNode tree("video_parameter_set_rbsp()");
    BitReader r(rbsp);
    r.skip(16);
    r.setRecorder(&tree);
    int id = 0;
    try {
        id = int(r.u(4, "vps_video_parameter_set_id"));
        r.u(6, "vps_max_layers_minus1");
        r.u(3, "vps_max_sublayers_minus1");
        tree.add("note", "remaining VPS syntax (multi-layer OLS/PTL/DPB/HRD) not expanded");
    } catch (const BitstreamError& e) {
        tree.add("parse error", e.what());
    }
    recordParamSet(m, "VPS", id, au.index, n.data, n.size, std::move(tree));
}

void H266Parser::parsePps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    SyntaxNode tree("pic_parameter_set_rbsp()");
    BitReader r(rbsp);
    r.skip(16);
    r.setRecorder(&tree);
    int id = int(r.u(6, "pps_pic_parameter_set_id"));
    int spsId = int(r.u(4, "pps_seq_parameter_set_id"));
    r.flag("pps_mixed_nalu_types_in_pic_flag");
    r.ue("pps_pic_width_in_luma_samples");
    r.ue("pps_pic_height_in_luma_samples");
    m_ppsToSps[id] = spsId;
    recordParamSet(m, "PPS", id, au.index, n.data, n.size, std::move(tree));
}

void H266Parser::parseSps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    SpsInfo s;
    s.tree = SyntaxNode("seq_parameter_set_rbsp()");
    BitReader r(rbsp);
    r.skip(16);
    r.setRecorder(&s.tree);
    try {
        s.id = int(r.u(4, "sps_seq_parameter_set_id"));
        s.vpsId = int(r.u(4, "sps_video_parameter_set_id"));
        s.maxSubLayersMinus1 = int(r.u(3, "sps_max_sublayers_minus1"));
        s.chromaFormatIdc = int(r.u(2, "sps_chroma_format_idc"));
        int log2Ctu = int(r.u(2, "sps_log2_ctu_size_minus5")) + 5;
        uint32_t ctb = 1u << log2Ctu;
        bool ptlDpbHrd = r.flag("sps_ptl_dpb_hrd_params_present_flag");
        if (ptlDpbHrd) parsePtl(r, true, s.maxSubLayersMinus1, &s);
        r.flag("sps_gdr_enabled_flag");
        if (r.flag("sps_ref_pic_resampling_enabled_flag")) r.flag("sps_res_change_in_clvs_allowed_flag");
        s.width = int(r.ue("sps_pic_width_max_in_luma_samples"));
        s.height = int(r.ue("sps_pic_height_max_in_luma_samples"));
        if (r.flag("sps_conformance_window_flag")) {
            r.ue("sps_conf_win_left_offset");
            r.ue("sps_conf_win_right_offset");
            r.ue("sps_conf_win_top_offset");
            r.ue("sps_conf_win_bottom_offset");
        }
        if (r.flag("sps_subpic_info_present_flag")) {
            SyntaxScope sp(r, "subpic_info");
            uint32_t numSubpics = r.ue("sps_num_subpics_minus1");
            bool independent = true, sameSize = false;
            if (numSubpics > 0) {
                independent = r.flag("sps_independent_subpics_flag");
                sameSize = r.flag("sps_subpic_same_size_flag");
            }
            int bitsX = ceilLog2((uint32_t(s.width) + ctb - 1) / ctb);
            int bitsY = ceilLog2((uint32_t(s.height) + ctb - 1) / ctb);
            for (uint32_t i = 0; numSubpics > 0 && i <= numSubpics; ++i) {
                if (!sameSize || i == 0) {
                    if (i > 0 && uint32_t(s.width) > ctb) r.bits(bitsX);
                    if (i > 0 && uint32_t(s.height) > ctb) r.bits(bitsY);
                    if (i < numSubpics && uint32_t(s.width) > ctb) r.bits(bitsX);
                    if (i < numSubpics && uint32_t(s.height) > ctb) r.bits(bitsY);
                }
                if (!independent) {
                    r.bits(1);
                    r.bits(1);
                }
            }
            int idLen = int(r.ue("sps_subpic_id_len_minus1")) + 1;
            if (r.flag("sps_subpic_id_mapping_explicitly_signalled_flag")) {
                if (r.flag("sps_subpic_id_mapping_present_flag"))
                    for (uint32_t i = 0; i <= numSubpics; ++i) r.bits(idLen);
            }
        }
        s.bitDepthLuma = s.bitDepthChroma = 8 + int(r.ue("sps_bitdepth_minus8"));
        r.flag("sps_entropy_coding_sync_enabled_flag");
        r.flag("sps_entry_point_offsets_present_flag");
        int log2MaxPocLsb = int(r.u(4, "sps_log2_max_pic_order_cnt_lsb_minus4")) + 4;
        if (r.flag("sps_poc_msb_cycle_flag")) r.ue("sps_poc_msb_cycle_len_minus1");
        int extraPh = int(r.u(2, "sps_num_extra_ph_bytes"));
        r.skip(size_t(extraPh) * 8);
        int extraSh = int(r.u(2, "sps_num_extra_sh_bytes"));
        r.skip(size_t(extraSh) * 8);
        if (ptlDpbHrd) {
            bool subDpb = false;
            if (s.maxSubLayersMinus1 > 0) subDpb = r.flag("sps_sublayer_dpb_params_flag");
            SyntaxScope d(r, "dpb_parameters()");
            for (int i = subDpb ? 0 : s.maxSubLayersMinus1; i <= s.maxSubLayersMinus1; ++i) {
                r.ue("dpb_max_dec_pic_buffering_minus1");
                r.ue("dpb_max_num_reorder_pics");
                r.ue("dpb_max_latency_increase_plus1");
            }
        }
        {
            SyntaxScope tools(r, "coding_tools");
            r.ue("sps_log2_min_luma_coding_block_size_minus2");
            r.flag("sps_partition_constraints_override_enabled_flag");
            r.ue("sps_log2_diff_min_qt_min_cb_intra_slice_luma");
            if (r.ue("sps_max_mtt_hierarchy_depth_intra_slice_luma") != 0) {
                r.ue("sps_log2_diff_max_bt_min_qt_intra_slice_luma");
                r.ue("sps_log2_diff_max_tt_min_qt_intra_slice_luma");
            }
            bool dualTree = false;
            if (s.chromaFormatIdc != 0) dualTree = r.flag("sps_qtbtt_dual_tree_intra_flag");
            if (dualTree) {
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
            bool maxTs64 = false;
            if (ctb > 32) maxTs64 = r.flag("sps_max_luma_transform_size_64_flag");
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
            if (s.chromaFormatIdc != 0) {
                bool joint = r.flag("sps_joint_cbcr_enabled_flag");
                bool same = r.flag("sps_same_qp_table_for_chroma_flag");
                int numTables = same ? 1 : (joint ? 3 : 2);
                for (int i = 0; i < numTables; ++i) {
                    r.seRaw();
                    uint32_t pts = r.ueRaw();
                    if (pts > 63) throw BitstreamError("invalid chroma qp table");
                    for (uint32_t j = 0; j <= pts; ++j) {
                        r.ueRaw();
                        r.ueRaw();
                    }
                }
            }
            r.flag("sps_sao_enabled_flag");
            bool alf = r.flag("sps_alf_enabled_flag");
            if (alf && s.chromaFormatIdc != 0) r.flag("sps_ccalf_enabled_flag");
            r.flag("sps_lmcs_enabled_flag");
            bool wp = r.flag("sps_weighted_pred_flag");
            bool wbp = r.flag("sps_weighted_bipred_flag");
            bool ltrp = r.flag("sps_long_term_ref_pics_flag");
            bool ilp = false;
            if (s.vpsId > 0) ilp = r.flag("sps_inter_layer_prediction_enabled_flag");
            r.flag("sps_idr_rpl_present_flag");
            bool rpl1Same = r.flag("sps_rpl1_same_as_rpl0_flag");
            for (int li = 0; li < (rpl1Same ? 1 : 2); ++li) {
                uint32_t num = r.ue(li == 0 ? "sps_num_ref_pic_lists[0]" : "sps_num_ref_pic_lists[1]");
                if (num > 64) throw BitstreamError("sps_num_ref_pic_lists out of range");
                for (uint32_t j = 0; j < num; ++j) {
                    uint32_t entries = r.ueRaw();
                    if (entries > 32) throw BitstreamError("num_ref_entries out of range");
                    bool ltrpInHeader = false;
                    if (ltrp && entries > 0) ltrpInHeader = r.bits(1) != 0;
                    for (uint32_t k = 0; k < entries; ++k) {
                        bool interLayer = false;
                        if (ilp) interLayer = r.bits(1) != 0;
                        if (!interLayer) {
                            bool st = true;
                            if (ltrp) st = r.bits(1) != 0;
                            if (st) {
                                uint32_t absDelta = r.ueRaw();
                                uint32_t absDeltaPocSt = ((wp || wbp) && k != 0) ? absDelta : absDelta + 1;
                                if (absDeltaPocSt > 0) r.bits(1);
                            } else if (!ltrpInHeader) {
                                r.bits(log2MaxPocLsb);
                            }
                        } else {
                            r.ueRaw();
                        }
                    }
                }
            }
            r.flag("sps_ref_wraparound_enabled_flag");
            if (r.flag("sps_temporal_mvp_enabled_flag")) r.flag("sps_sbtmvp_enabled_flag");
            bool amvr = r.flag("sps_amvr_enabled_flag");
            if (r.flag("sps_bdof_enabled_flag")) r.flag("sps_bdof_control_present_in_ph_flag");
            r.flag("sps_smvd_enabled_flag");
            if (r.flag("sps_dmvr_enabled_flag")) r.flag("sps_dmvr_control_present_in_ph_flag");
            if (r.flag("sps_mmvd_enabled_flag")) r.flag("sps_mmvd_fullpel_only_enabled_flag");
            int maxMerge = 6 - int(r.ue("sps_six_minus_max_num_merge_cand"));
            r.flag("sps_sbt_enabled_flag");
            if (r.flag("sps_affine_enabled_flag")) {
                r.ue("sps_five_minus_max_num_subblock_merge_cand");
                r.flag("sps_6param_affine_enabled_flag");
                if (amvr) r.flag("sps_affine_amvr_enabled_flag");
                if (r.flag("sps_affine_prof_enabled_flag")) r.flag("sps_prof_control_present_in_ph_flag");
            }
            r.flag("sps_bcw_enabled_flag");
            r.flag("sps_ciip_enabled_flag");
            if (maxMerge >= 2) {
                bool gpm = r.flag("sps_gpm_enabled_flag");
                if (gpm && maxMerge >= 3) r.ue("sps_max_num_merge_cand_minus_max_num_gpm_cand");
            }
            r.ue("sps_log2_parallel_merge_level_minus2");
            r.flag("sps_isp_enabled_flag");
            r.flag("sps_mrl_enabled_flag");
            r.flag("sps_mip_enabled_flag");
            if (s.chromaFormatIdc != 0) r.flag("sps_cclm_enabled_flag");
            if (s.chromaFormatIdc == 1) {
                r.flag("sps_chroma_horizontal_collocated_flag");
                r.flag("sps_chroma_vertical_collocated_flag");
            }
            bool palette = r.flag("sps_palette_enabled_flag");
            bool act = false;
            if (s.chromaFormatIdc == 3 && !maxTs64) act = r.flag("sps_act_enabled_flag");
            if (ts || palette) r.ue("sps_min_qp_prime_ts");
            if (r.flag("sps_ibc_enabled_flag")) r.ue("sps_six_minus_max_num_ibc_merge_cand");
            if (r.flag("sps_ladf_enabled_flag")) {
                int num = int(r.u(2, "sps_num_ladf_intervals_minus2"));
                r.se("sps_ladf_lowest_interval_qp_offset");
                for (int i = 0; i < num + 1; ++i) {
                    r.seRaw();
                    r.ueRaw();
                }
            }
            bool explicitSl = r.flag("sps_explicit_scaling_list_enabled_flag");
            if (lfnst && explicitSl) r.flag("sps_scaling_matrix_for_lfnst_disabled_flag");
            bool altCs = false;
            if (act && explicitSl) altCs = r.flag("sps_scaling_matrix_for_alternative_colour_space_disabled_flag");
            if (altCs) r.flag("sps_scaling_matrix_designated_colour_space_flag");
            r.flag("sps_dep_quant_enabled_flag");
            r.flag("sps_sign_data_hiding_enabled_flag");
            if (r.flag("sps_virtual_boundaries_enabled_flag")) {
                if (r.flag("sps_virtual_boundaries_present_flag")) {
                    uint32_t nv = r.ue("sps_num_ver_virtual_boundaries");
                    for (uint32_t i = 0; i < nv && i < 8; ++i) r.ueRaw();
                    uint32_t nh = r.ue("sps_num_hor_virtual_boundaries");
                    for (uint32_t i = 0; i < nh && i < 8; ++i) r.ueRaw();
                }
            }
        }
        if (ptlDpbHrd) {
            if (r.flag("sps_timing_hrd_params_present_flag")) {
                s.timingInfoPresent = true;
                {
                    // num_units_in_tick / time_scale precede the HRD flags
                    SyntaxScope t(r, "timing");
                    s.numUnitsInTick = r.u(32, "num_units_in_tick");
                    s.timeScale = r.u(32, "time_scale");
                }
                int cpbCnt = 1;
                bool du = false;
                parseGeneralHrd(r, s.hrd, cpbCnt, du);
                bool subCpb = false;
                if (s.maxSubLayersMinus1 > 0) subCpb = r.flag("sps_sublayer_cpb_params_present_flag");
                int first = subCpb ? 0 : s.maxSubLayersMinus1;
                parseOlsHrd(r, s.hrd, first, s.maxSubLayersMinus1, cpbCnt, du);
                if (s.numUnitsInTick)
                    r.note("=> picture rate",
                           std::to_string(double(s.timeScale) /
                                          (double(s.numUnitsInTick) * (s.hrd.elementalDurationInTcMinus1 + 1))) +
                               " fps");
            }
        }
        s.fieldSeq = r.flag("sps_field_seq_flag");
        if (r.flag("sps_vui_parameters_present_flag")) {
            r.ue("sps_vui_payload_size_minus1");
            while (!r.byteAligned()) r.bits(1);
            SyntaxScope v(r, "vui_parameters()");
            bool progressive = r.flag("vui_progressive_source_flag");
            bool interlaced = r.flag("vui_interlaced_source_flag");
            r.flag("vui_non_packed_constraint_flag");
            r.flag("vui_non_projected_constraint_flag");
            if (r.flag("vui_aspect_ratio_info_present_flag")) {
                r.flag("vui_aspect_ratio_constant_flag");
                if (r.u(8, "vui_aspect_ratio_idc") == 255) {
                    r.u(16, "vui_sar_width");
                    r.u(16, "vui_sar_height");
                }
            }
            if (r.flag("vui_overscan_info_present_flag")) r.flag("vui_overscan_appropriate_flag");
            if (r.flag("vui_colour_description_present_flag")) {
                r.u(8, "vui_colour_primaries");
                r.u(8, "vui_transfer_characteristics");
                r.u(8, "vui_matrix_coeffs");
                r.flag("vui_full_range_flag");
            }
            if (r.flag("vui_chroma_loc_info_present_flag")) {
                if (progressive && !interlaced) r.ue("vui_chroma_sample_loc_type_frame");
                else {
                    r.ue("vui_chroma_sample_loc_type_top_field");
                    r.ue("vui_chroma_sample_loc_type_bottom_field");
                }
            }
        }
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

void H266Parser::parseSei(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    int t = nalType(n);
    int tid = temporalId(n);
    forEachSeiMessage(rbsp, 2, [&](int type, const uint8_t* p, size_t size) {
        SeiRecord rec;
        rec.auIndex = au.index;
        rec.payloadType = type;
        rec.payloadSize = int(size);
        rec.nalType = t;
        rec.name = seiPayloadName(Codec::H266, type);
        if (type == 3) au.fillerBytes += size;
        if (t == 23 && (type == 0 || type == 1)) {
            auto tree = std::make_shared<SyntaxNode>(rec.name + "()");
            BitReader r(p, size);
            r.setRecorder(tree.get());
            try {
                if (type == 0) {
                    BufferingPeriod bp;
                    bp.nalPresent = r.flag("bp_nal_hrd_params_present_flag");
                    bp.vclPresent = r.flag("bp_vcl_hrd_params_present_flag");
                    bp.initialCpbRemovalDelayLength = int(r.u(5, "bp_cpb_initial_removal_delay_length_minus1")) + 1;
                    bp.cpbRemovalDelayLength = int(r.u(5, "bp_cpb_removal_delay_length_minus1")) + 1;
                    bp.dpbOutputDelayLength = int(r.u(5, "bp_dpb_output_delay_length_minus1")) + 1;
                    bp.duHrdParamsPresent = r.flag("bp_du_hrd_params_present_flag");
                    if (bp.duHrdParamsPresent) {
                        r.u(5, "bp_du_cpb_removal_delay_increment_length_minus1");
                        r.u(5, "bp_dpb_output_delay_du_length_minus1");
                        r.flag("bp_du_cpb_params_in_pic_timing_sei_flag");
                        r.flag("bp_du_dpb_params_in_pic_timing_sei_flag");
                    }
                    bp.concatenation = r.flag("bp_concatenation_flag");
                    if (r.flag("bp_additional_concatenation_info_present_flag"))
                        r.u(bp.initialCpbRemovalDelayLength, "bp_max_initial_removal_delay_for_concatenation");
                    bp.cpbRemovalDelayDeltaMinus1 = r.u(bp.cpbRemovalDelayLength, "bp_cpb_removal_delay_delta_minus1");
                    bp.maxSubLayersMinus1 = int(r.u(3, "bp_max_sublayers_minus1"));
                    if (bp.maxSubLayersMinus1 > 0)
                        bp.cpbRemovalDelayDeltasPresent = r.flag("bp_cpb_removal_delay_deltas_present_flag");
                    if (bp.cpbRemovalDelayDeltasPresent) {
                        uint32_t num = r.ue("bp_num_cpb_removal_delay_deltas_minus1");
                        if (num > 15) throw BitstreamError("bp_num_cpb_removal_delay_deltas_minus1 out of range");
                        for (uint32_t i = 0; i <= num; ++i)
                            bp.cpbRemovalDelayDeltaVal.push_back(r.u(bp.cpbRemovalDelayLength, "bp_cpb_removal_delay_delta_val"));
                    }
                    int cpbCnt = int(r.ue("bp_cpb_cnt_minus1")) + 1;
                    if (cpbCnt > 32) throw BitstreamError("bp_cpb_cnt_minus1 out of range");
                    bool subInit = false;
                    if (bp.maxSubLayersMinus1 > 0) subInit = r.flag("bp_sublayer_initial_cpb_removal_delay_present_flag");
                    int len = bp.initialCpbRemovalDelayLength;
                    for (int i = subInit ? 0 : bp.maxSubLayersMinus1; i <= bp.maxSubLayersMinus1; ++i) {
                        for (int k = 0; k < 2; ++k) {
                            bool on = k == 0 ? bp.nalPresent : bp.vclPresent;
                            if (!on) continue;
                            auto& d = k == 0 ? bp.nalInitialDelay : bp.vclInitialDelay;
                            auto& o = k == 0 ? bp.nalInitialOffset : bp.vclInitialOffset;
                            d.clear();
                            o.clear();
                            SyntaxScope s(r, std::string(k == 0 ? "nal" : "vcl") + " sublayer[" + std::to_string(i) + "]");
                            for (int j = 0; j < cpbCnt; ++j) {
                                d.push_back(r.u(len, "initial_cpb_removal_delay"));
                                o.push_back(r.u(len, "initial_cpb_removal_offset"));
                                if (bp.duHrdParamsPresent) {
                                    r.u(len, "initial_alt_cpb_removal_delay");
                                    r.u(len, "initial_alt_cpb_removal_offset");
                                }
                            }
                        }
                    }
                    bp.valid = true;
                    au.hasBP = true;
                    au.bp = bp;
                    m_lastBp = bp;
                    m_haveBp = true;
                    m.bpCount++;
                    uint32_t d = !bp.nalInitialDelay.empty() ? bp.nalInitialDelay[0]
                                 : (!bp.vclInitialDelay.empty() ? bp.vclInitialDelay[0] : 0);
                    rec.summary = "init_delay=" + std::to_string(d) + " (" + std::to_string(d / 90.0) + " ms)" +
                                  (bp.concatenation ? " concat" : "");
                } else {
                    if (!m_haveBp) throw BitstreamError("PT before any buffering period SEI");
                    const BufferingPeriod& bp = m_lastBp;
                    PicTiming pt;
                    pt.delaysPresent = true;
                    pt.cpbRemovalDelay = r.u(bp.cpbRemovalDelayLength, "pt_cpb_removal_delay_minus1[max]") + 1;
                    for (int i = tid; i < bp.maxSubLayersMinus1; ++i) {
                        SyntaxScope s(r, "sublayer[" + std::to_string(i) + "]");
                        if (r.flag("pt_sublayer_delays_present_flag")) {
                            bool enabled = false;
                            if (bp.cpbRemovalDelayDeltasPresent) enabled = r.flag("pt_cpb_removal_delay_delta_enabled_flag");
                            if (enabled) {
                                if (bp.cpbRemovalDelayDeltaVal.size() > 1)
                                    r.u(ceilLog2(uint32_t(bp.cpbRemovalDelayDeltaVal.size())), "pt_cpb_removal_delay_delta_idx");
                            } else {
                                r.u(bp.cpbRemovalDelayLength, "pt_cpb_removal_delay_minus1");
                            }
                        }
                    }
                    pt.dpbOutputDelay = r.u(bp.dpbOutputDelayLength, "pt_dpb_output_delay");
                    pt.valid = true;
                    au.hasPT = true;
                    au.pt = pt;
                    m.ptCount++;
                    rec.summary = "cpb_removal_delay=" + std::to_string(pt.cpbRemovalDelay) +
                                  " dpb_output_delay=" + std::to_string(pt.dpbOutputDelay);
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

} // namespace cpb
