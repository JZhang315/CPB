#include "H264Parser.h"

namespace cpb {

static bool isHighProfile(int p) {
    switch (p) {
    case 100: case 110: case 122: case 244: case 44: case 83: case 86:
    case 118: case 128: case 138: case 139: case 134: case 135:
        return true;
    }
    return false;
}

bool H264Parser::isVcl(const NalView& n) const {
    int t = nalType(n);
    return t >= 1 && t <= 5;
}

std::string H264Parser::nalTypeName(int t) const {
    static const char* names[] = {
        "Unspecified", "Slice (non-IDR)", "Slice data A", "Slice data B", "Slice data C",
        "Slice (IDR)", "SEI", "SPS", "PPS", "AUD", "End of sequence", "End of stream",
        "Filler data", "SPS extension", "Prefix NAL", "Subset SPS", "DPS", "Reserved",
        "Reserved", "Aux slice", "Slice extension", "Slice ext (depth)", "Reserved", "Reserved"};
    if (t >= 0 && t < 24) return names[t];
    return "Unspecified (" + std::to_string(t) + ")";
}

bool H264Parser::startsNewAu(const NalView& n, bool auHasVcl) {
    if (!auHasVcl || n.size < 2) return false;
    int t = nalType(n);
    switch (t) {
    case 6: case 7: case 8: case 9: case 13: case 14: case 15: case 16: case 17: case 18:
        return true;
    case 1: case 5: {
        // first_mb_in_slice == 0 -> new primary coded picture
        // (ue(v) == 0 is encoded as a single '1' bit)
        return (n.data[1] & 0x80) != 0;
    }
    default:
        return false;
    }
}

void H264Parser::parseNal(const NalView& n, AccessUnit& au, StreamModel& m) {
    int t = nalType(n);
    m.nalTypeCounts[t]++;
    if (t == 12) {
        au.fillerBytes += n.size + n.startCodeLen;
        return;
    }
    if (t == 7 || t == 8 || t == 6 || t == 1 || t == 5) {
        std::vector<uint8_t> rbsp = ebspToRbsp(n.data, n.size);
        try {
            if (t == 7) {
                au.paramSetBytes += n.size + n.startCodeLen;
                parseSps(rbsp, n, au, m);
            } else if (t == 8) {
                au.paramSetBytes += n.size + n.startCodeLen;
                BitReader r(rbsp);
                r.skip(8);
                SyntaxNode tree("pic_parameter_set_rbsp()");
                r.setRecorder(&tree);
                int ppsId = int(r.ue("pic_parameter_set_id"));
                int spsId = int(r.ue("seq_parameter_set_id"));
                r.flag("entropy_coding_mode_flag");
                r.flag("bottom_field_pic_order_in_frame_present_flag");
                m_ppsToSps[ppsId] = spsId;
                recordParamSet(m, "PPS", ppsId, au.index, n.data, n.size, std::move(tree));
            } else if (t == 6) {
                au.seiBytes += n.size + n.startCodeLen;
                parseSei(rbsp, n, au, m);
            } else {
                parseSlice(rbsp, n, au, m);
            }
        } catch (const BitstreamError&) {
            // tolerate truncated / malformed NAL units
        }
    }
}

void H264Parser::parseHrd(BitReader& r, HrdParams& h, std::vector<SchedParams>& out, const char* name) {
    SyntaxScope sc(r, name);
    uint32_t cpbCnt = r.ue("cpb_cnt_minus1") + 1;
    if (cpbCnt > 32) throw BitstreamError("cpb_cnt_minus1 out of range");
    h.bitRateScale = int(r.u(4, "bit_rate_scale"));
    h.cpbSizeScale = int(r.u(4, "cpb_size_scale"));
    out.clear();
    for (uint32_t i = 0; i < cpbCnt; ++i) {
        SyntaxScope s2(r, "SchedSelIdx[" + std::to_string(i) + "]");
        SchedParams sp;
        sp.bitRateValueMinus1 = r.ue("bit_rate_value_minus1");
        sp.cpbSizeValueMinus1 = r.ue("cpb_size_value_minus1");
        sp.cbr = r.flag("cbr_flag");
        sp.bitRate = uint64_t(sp.bitRateValueMinus1 + 1) << (6 + h.bitRateScale);
        sp.cpbSize = uint64_t(sp.cpbSizeValueMinus1 + 1) << (4 + h.cpbSizeScale);
        r.note("=> BitRate", formatBitrate(double(sp.bitRate), 3) + " (" + std::to_string(sp.bitRate) + " bps)");
        r.note("=> CpbSize", formatBits(double(sp.cpbSize), 3) + " (" + std::to_string(sp.cpbSize) + " bits)");
        out.push_back(sp);
    }
    h.initialCpbRemovalDelayLength = int(r.u(5, "initial_cpb_removal_delay_length_minus1")) + 1;
    h.cpbRemovalDelayLength = int(r.u(5, "cpb_removal_delay_length_minus1")) + 1;
    h.dpbOutputDelayLength = int(r.u(5, "dpb_output_delay_length_minus1")) + 1;
    h.timeOffsetLength = int(r.u(5, "time_offset_length"));
}

void H264Parser::parseVui(BitReader& r, SpsInfo& s) {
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
            r.u(8, "matrix_coefficients");
        }
    }
    if (r.flag("chroma_loc_info_present_flag")) {
        r.ue("chroma_sample_loc_type_top_field");
        r.ue("chroma_sample_loc_type_bottom_field");
    }
    s.timingInfoPresent = r.flag("timing_info_present_flag");
    if (s.timingInfoPresent) {
        s.numUnitsInTick = r.u(32, "num_units_in_tick");
        s.timeScale = r.u(32, "time_scale");
        s.fixedFrameRate = r.flag("fixed_frame_rate_flag");
        if (s.numUnitsInTick)
            r.note("=> frame rate", std::to_string(double(s.timeScale) / (2.0 * s.numUnitsInTick)) + " fps");
    }
    HrdParams& h = s.hrd;
    h.nalPresent = r.flag("nal_hrd_parameters_present_flag");
    if (h.nalPresent) parseHrd(r, h, h.nal, "nal_hrd_parameters()");
    h.vclPresent = r.flag("vcl_hrd_parameters_present_flag");
    if (h.vclPresent) parseHrd(r, h, h.vcl, "vcl_hrd_parameters()");
    h.present = h.nalPresent || h.vclPresent;
    if (h.present) h.lowDelay = r.flag("low_delay_hrd_flag");
    s.picStructPresent = r.flag("pic_struct_present_flag");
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

void H264Parser::parseSps(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    SpsInfo s;
    s.tree = SyntaxNode("seq_parameter_set_rbsp()");
    BitReader r(rbsp);
    r.skip(8);
    r.setRecorder(&s.tree);
    try {
        s.profileIdc = int(r.u(8, "profile_idc"));
        s.constraintFlags = r.u(8, "constraint_set_flags");
        s.levelIdc = int(r.u(8, "level_idc"));
        s.id = int(r.ue("seq_parameter_set_id"));
        if (isHighProfile(s.profileIdc)) {
            s.chromaFormatIdc = int(r.ue("chroma_format_idc"));
            if (s.chromaFormatIdc == 3) r.flag("separate_colour_plane_flag");
            s.bitDepthLuma = 8 + int(r.ue("bit_depth_luma_minus8"));
            s.bitDepthChroma = 8 + int(r.ue("bit_depth_chroma_minus8"));
            r.flag("qpprime_y_zero_transform_bypass_flag");
            if (r.flag("seq_scaling_matrix_present_flag")) {
                int cnt = s.chromaFormatIdc != 3 ? 8 : 12;
                for (int i = 0; i < cnt; ++i) {
                    if (r.bits(1)) {
                        int sz = i < 6 ? 16 : 64;
                        int last = 8, next = 8;
                        for (int j = 0; j < sz; ++j) {
                            if (next != 0) {
                                int delta = r.seRaw();
                                next = (last + delta + 256) % 256;
                            }
                            last = next == 0 ? last : next;
                        }
                    }
                }
                r.note("seq_scaling_list", "(present, skipped)");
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
            uint32_t c = r.ue("num_ref_frames_in_pic_order_cnt_cycle");
            for (uint32_t i = 0; i < c; ++i) r.seRaw();
        }
        r.ue("max_num_ref_frames");
        r.flag("gaps_in_frame_num_value_allowed_flag");
        uint32_t wMbs = r.ue("pic_width_in_mbs_minus1") + 1;
        uint32_t hMap = r.ue("pic_height_in_map_units_minus1") + 1;
        s.frameMbsOnly = r.flag("frame_mbs_only_flag");
        if (!s.frameMbsOnly) r.flag("mb_adaptive_frame_field_flag");
        r.flag("direct_8x8_inference_flag");
        s.width = int(wMbs * 16);
        s.height = int(hMap * 16 * (s.frameMbsOnly ? 1 : 2));
        if (r.flag("frame_cropping_flag")) {
            uint32_t l = r.ue("frame_crop_left_offset");
            uint32_t rr = r.ue("frame_crop_right_offset");
            uint32_t t = r.ue("frame_crop_top_offset");
            uint32_t b = r.ue("frame_crop_bottom_offset");
            int cx = (s.chromaFormatIdc == 1 || s.chromaFormatIdc == 2) ? 2 : 1;
            int cy = (s.chromaFormatIdc == 1 ? 2 : 1) * (s.frameMbsOnly ? 1 : 2);
            s.width -= int((l + rr) * cx);
            s.height -= int((t + b) * cy);
        }
        if (r.flag("vui_parameters_present_flag")) parseVui(r, s);
        s.parsedFully = true;
    } catch (const BitstreamError& e) {
        s.parseError = e.what();
    }
    if (s.id < 0) return;
    m.sps[s.id] = s;
    if (m.activeSpsId < 0) m.activeSpsId = s.id;
    SyntaxNode t = s.tree;
    recordParamSet(m, "SPS", s.id, au.index, n.data, n.size, std::move(t));
}

void H264Parser::parseSei(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    forEachSeiMessage(rbsp, 1, [&](int type, const uint8_t* p, size_t size) {
        SeiRecord rec;
        rec.auIndex = au.index;
        rec.payloadType = type;
        rec.payloadSize = int(size);
        rec.nalType = 6;
        rec.name = seiPayloadName(Codec::H264, type);
        if (type == 3) au.fillerBytes += size;
        if (type == 0 || type == 1) {
            auto tree = std::make_shared<SyntaxNode>(rec.name + "()");
            BitReader r(p, size);
            r.setRecorder(tree.get());
            try {
                if (type == 0) {
                    BufferingPeriod bp;
                    bp.spsId = int(r.ue("seq_parameter_set_id"));
                    auto it = m.sps.find(bp.spsId);
                    if (it == m.sps.end()) throw BitstreamError("BP references unknown SPS");
                    m.activeSpsId = bp.spsId;
                    const HrdParams& h = it->second.hrd;
                    int len = h.initialCpbRemovalDelayLength;
                    bp.initialCpbRemovalDelayLength = len;
                    if (h.nalPresent) {
                        bp.nalPresent = true;
                        for (size_t i = 0; i < h.nal.size(); ++i) {
                            SyntaxScope s(r, "nal SchedSelIdx[" + std::to_string(i) + "]");
                            bp.nalInitialDelay.push_back(r.u(len, "initial_cpb_removal_delay"));
                            bp.nalInitialOffset.push_back(r.u(len, "initial_cpb_removal_delay_offset"));
                        }
                    }
                    if (h.vclPresent) {
                        bp.vclPresent = true;
                        for (size_t i = 0; i < h.vcl.size(); ++i) {
                            SyntaxScope s(r, "vcl SchedSelIdx[" + std::to_string(i) + "]");
                            bp.vclInitialDelay.push_back(r.u(len, "initial_cpb_removal_delay"));
                            bp.vclInitialOffset.push_back(r.u(len, "initial_cpb_removal_delay_offset"));
                        }
                    }
                    bp.valid = true;
                    au.hasBP = true;
                    au.bp = bp;
                    m.bpCount++;
                    uint32_t d = !bp.nalInitialDelay.empty() ? bp.nalInitialDelay[0]
                                 : (!bp.vclInitialDelay.empty() ? bp.vclInitialDelay[0] : 0);
                    rec.summary = "sps=" + std::to_string(bp.spsId) + " init_delay=" + std::to_string(d) +
                                  " (" + std::to_string(d / 90.0) + " ms)";
                } else {
                    const SpsInfo* s = m.activeSps();
                    if (!s) throw BitstreamError("PT without active SPS");
                    const HrdParams& h = s->hrd;
                    PicTiming pt;
                    if (h.present) {
                        pt.delaysPresent = true;
                        pt.cpbRemovalDelay = r.u(h.cpbRemovalDelayLength, "cpb_removal_delay");
                        pt.dpbOutputDelay = r.u(h.dpbOutputDelayLength, "dpb_output_delay");
                    }
                    if (s->picStructPresent) {
                        pt.picStruct = int(r.u(4, "pic_struct"));
                        static const int numTs[] = {1, 1, 1, 2, 2, 3, 3, 2, 3, 0, 0, 0, 0, 0, 0, 0};
                        for (int i = 0; i < numTs[pt.picStruct]; ++i) {
                            SyntaxScope ts(r, "clock_timestamp[" + std::to_string(i) + "]");
                            if (r.flag("clock_timestamp_flag")) {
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
                                if (h.timeOffsetLength > 0) r.u(h.timeOffsetLength, "time_offset");
                            }
                        }
                    }
                    pt.valid = true;
                    au.hasPT = true;
                    au.pt = pt;
                    m.ptCount++;
                    rec.summary = "cpb_removal_delay=" + std::to_string(pt.cpbRemovalDelay) +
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
    (void)n;
}

void H264Parser::parseSlice(const std::vector<uint8_t>& rbsp, const NalView& n, AccessUnit& au, StreamModel& m) {
    BitReader r(rbsp);
    r.skip(8);
    uint32_t firstMb = r.ueRaw();
    uint32_t sliceType = r.ueRaw() % 5;
    uint32_t ppsId = r.ueRaw();
    int t = nalType(n);
    au.numVcl++;
    if (au.firstVclNalType < 0) {
        au.firstVclNalType = t;
        au.idr = (t == 5);
        au.irap = au.idr;
    }
    auto it = m_ppsToSps.find(int(ppsId));
    if (it != m_ppsToSps.end()) {
        au.spsId = it->second;
        if (m.activeSpsId < 0 || au.idr) m.activeSpsId = it->second;
    }
    // Picture type = "highest" slice type seen in the picture (B > P > I)
    char c = sliceType == 2 || sliceType == 4 ? 'I' : (sliceType == 1 ? 'B' : 'P');
    if (au.picType == '?' || (c == 'B') || (c == 'P' && au.picType == 'I')) au.picType = c;
    if (sliceType == 2 && t == 5) au.irap = true;
    (void)firstMb;
}

} // namespace cpb
