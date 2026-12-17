// MPEG-2 systems (ISO/IEC 13818-1) descriptors 0x02..0x3F.
#include "DescriptorInternal.h"
#include "mats/core/BitReader.h"

namespace mats {
namespace ts {
namespace detail {

const char* mpegDescriptorName(uint8_t tag) {
  switch (tag) {
    case 0x02: return "video_stream_descriptor";
    case 0x03: return "audio_stream_descriptor";
    case 0x04: return "hierarchy_descriptor";
    case 0x05: return "registration_descriptor";
    case 0x06: return "data_stream_alignment_descriptor";
    case 0x07: return "target_background_grid_descriptor";
    case 0x08: return "video_window_descriptor";
    case 0x09: return "CA_descriptor";
    case 0x0A: return "ISO_639_language_descriptor";
    case 0x0B: return "system_clock_descriptor";
    case 0x0C: return "multiplex_buffer_utilization_descriptor";
    case 0x0D: return "copyright_descriptor";
    case 0x0E: return "maximum_bitrate_descriptor";
    case 0x0F: return "private_data_indicator_descriptor";
    case 0x10: return "smoothing_buffer_descriptor";
    case 0x11: return "STD_descriptor";
    case 0x12: return "IBP_descriptor";
    case 0x13: return "carousel_identifier_descriptor";
    case 0x14: return "association_tag_descriptor";
    case 0x15: return "deferred_association_tags_descriptor";
    case 0x17: return "NPT_reference_descriptor";
    case 0x18: return "NPT_endpoint_descriptor";
    case 0x19: return "stream_mode_descriptor";
    case 0x1A: return "stream_event_descriptor";
    case 0x1B: return "MPEG-4_video_descriptor";
    case 0x1C: return "MPEG-4_audio_descriptor";
    case 0x1D: return "IOD_descriptor";
    case 0x1E: return "SL_descriptor";
    case 0x1F: return "FMC_descriptor";
    case 0x20: return "external_ES_ID_descriptor";
    case 0x21: return "MuxCode_descriptor";
    case 0x22: return "FmxBufferSize_descriptor";
    case 0x23: return "multiplexBuffer_descriptor";
    case 0x24: return "content_labeling_descriptor";
    case 0x25: return "metadata_pointer_descriptor";
    case 0x26: return "metadata_descriptor";
    case 0x27: return "metadata_STD_descriptor";
    case 0x28: return "AVC_video_descriptor";
    case 0x29: return "IPMP_descriptor";
    case 0x2A: return "AVC_timing_and_HRD_descriptor";
    case 0x2B: return "MPEG-2_AAC_audio_descriptor";
    case 0x2C: return "FlexMuxTiming_descriptor";
    case 0x2D: return "MPEG-4_text_descriptor";
    case 0x2E: return "MPEG-4_audio_extension_descriptor";
    case 0x2F: return "auxiliary_video_stream_descriptor";
    case 0x30: return "SVC_extension_descriptor";
    case 0x31: return "MVC_extension_descriptor";
    case 0x32: return "J2K_video_descriptor";
    case 0x33: return "MVC_operation_point_descriptor";
    case 0x34: return "MPEG2_stereoscopic_video_format_descriptor";
    case 0x35: return "stereoscopic_program_info_descriptor";
    case 0x36: return "stereoscopic_video_info_descriptor";
    case 0x37: return "transport_profile_descriptor";
    case 0x38: return "HEVC_video_descriptor";
    case 0x39: return "VVC_video_descriptor";
    case 0x3A: return "EVC_video_descriptor";
    case 0x3F: return "MPEG_extension_descriptor";
    default: return nullptr;
  }
}

const char* mpegExtensionDescriptorName(uint8_t t) {
  switch (t) {
    case 0x02: return "ObjectDescriptorUpdate_descriptor";
    case 0x03: return "HEVC_timing_and_HRD_descriptor";
    case 0x04: return "AF_extensions_descriptor";
    case 0x05: return "HEVC_operation_point_descriptor";
    case 0x06: return "HEVC_hierarchy_extension_descriptor";
    case 0x07: return "green_extension_descriptor";
    case 0x08: return "MPEG-H_3dAudio_descriptor";
    case 0x09: return "MPEG-H_3dAudio_config_descriptor";
    case 0x0A: return "MPEG-H_3dAudio_scene_descriptor";
    case 0x0B: return "MPEG-H_3dAudio_text_label_descriptor";
    case 0x0C: return "MPEG-H_3dAudio_multi-stream_descriptor";
    case 0x0D: return "MPEG-H_3dAudio_drc_loudness_descriptor";
    case 0x0E: return "MPEG-H_3dAudio_command_descriptor";
    case 0x0F: return "quality_extension_descriptor";
    case 0x10: return "virtual_segmentation_descriptor";
    case 0x11: return "timed_metadata_extension_descriptor";
    case 0x12: return "HEVC_tile_substream_descriptor";
    case 0x13: return "HEVC_subregion_descriptor";
    case 0x14: return "JXS_video_descriptor";
    case 0x15: return "VVC_timing_and_HRD_descriptor";
    case 0x16: return "EVC_timing_and_HRD_descriptor";
    case 0x17: return "LCEVC_video_descriptor";
    case 0x18: return "LCEVC_timing_and_HRD_descriptor";
    case 0x19: return "media_service_kind_descriptor";
    default: return nullptr;
  }
}

static const char* avcProfileName(uint8_t p) {
  switch (p) {
    case 66: return "Baseline";
    case 77: return "Main";
    case 88: return "Extended";
    case 100: return "High";
    case 110: return "High 10";
    case 122: return "High 4:2:2";
    case 244: return "High 4:4:4 Predictive";
    case 44: return "CAVLC 4:4:4 Intra";
    case 83: return "Scalable Baseline";
    case 86: return "Scalable High";
    case 118: return "Multiview High";
    case 128: return "Stereo High";
    default: return "unknown";
  }
}

static const char* hevcProfileName(uint8_t p) {
  switch (p) {
    case 1: return "Main";
    case 2: return "Main 10";
    case 3: return "Main Still Picture";
    case 4: return "Format Range Extensions";
    case 5: return "High Throughput";
    case 9: return "Screen Content Coding";
    default: return "unknown";
  }
}

static const char* hdrWcgName(uint8_t v) {
  switch (v) {
    case 0: return "SDR";
    case 1: return "WCG only";
    case 2: return "HDR and WCG";
    default: return "no indication";
  }
}

static const char* aacProfileName(uint8_t p) {
  switch (p) {
    case 0x00: return "Main";
    case 0x01: return "LC";
    case 0x02: return "SSR";
    case 0x03: return "LTP";
    default: return "reserved";
  }
}

static void timingHrd(BitReader& br, Json& f) {
  f["hrd_management_valid"] = br.flag();
  br.skip(6);
  bool pt = br.flag();
  f["picture_and_timing_info_present"] = pt;
  if (pt) {
    bool k90 = br.flag();
    f["90kHz_flag"] = k90;
    br.skip(7);
    if (!k90) {
      f["N"] = double(br.u(32));
      f["K"] = double(br.u(32));
    }
    f["num_units_in_tick"] = double(br.u(32));
  }
}

bool decodeMpegDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info) {
  (void)ctx;
  ByteView p = d.payload();
  const uint8_t* b = p.data;
  const size_t n = p.size;
  Json& f = info.fields;
  auto need = [&](size_t k) {
    if (n < k) {
      info.valid = false;
      return false;
    }
    return true;
  };
  switch (d.tag) {
    case 0x02: {  // video_stream
      if (!need(1)) return true;
      f["multiple_frame_rate"] = (b[0] & 0x80) != 0;
      uint8_t frc = uint8_t((b[0] >> 3) & 0x0F);
      f["frame_rate_code"] = frc;
      f["frame_rate"] = mpegVideoFormatName(frc);
      bool mpeg1Only = (b[0] & 0x04) != 0;
      f["MPEG_1_only"] = mpeg1Only;
      f["constrained_parameter"] = (b[0] & 0x02) != 0;
      f["still_picture"] = (b[0] & 0x01) != 0;
      if (!mpeg1Only && need(3)) {
        f["profile_and_level_indication"] = hex8(b[1]);
        f["chroma_format"] = int(b[2] >> 6);
        f["frame_rate_extension"] = (b[2] & 0x20) != 0;
      }
      return true;
    }
    case 0x03: {  // audio_stream
      if (!need(1)) return true;
      f["free_format"] = (b[0] & 0x80) != 0;
      f["ID"] = int((b[0] >> 6) & 1);
      int layer = (b[0] >> 4) & 3;
      f["layer"] = layer;
      f["variable_rate_audio_indicator"] = (b[0] & 0x08) != 0;
      info.summary = strf("MPEG audio layer %d", layer == 3 ? 1 : (layer == 2 ? 2 : (layer == 1 ? 3 : 0)));
      return true;
    }
    case 0x04: {  // hierarchy
      if (!need(4)) return true;
      f["temporal_scalability"] = (b[0] & 0x40) != 0;
      f["spatial_scalability"] = (b[0] & 0x20) != 0;
      f["quality_scalability"] = (b[0] & 0x10) != 0;
      f["hierarchy_type"] = int(b[0] & 0x0F);
      f["hierarchy_layer_index"] = int(b[1] & 0x3F);
      f["tref_present"] = (b[2] & 0x80) != 0;
      f["hierarchy_embedded_layer_index"] = int(b[2] & 0x3F);
      f["hierarchy_channel"] = int(b[3] & 0x3F);
      return true;
    }
    case 0x05: {  // registration
      if (!need(4)) return true;
      uint32_t id = rd32(b);
      f["format_identifier"] = fourccString(id);
      f["format_identifier_hex"] = hex32(id);
      if (n > 4) f["additional_identification_info"] = toHex(b + 4, n - 4);
      info.summary = fourccString(id);
      return true;
    }
    case 0x06: {  // data_stream_alignment
      if (!need(1)) return true;
      f["alignment_type"] = int(b[0]);
      const char* nm = "reserved";
      switch (b[0]) {
        case 1: nm = "slice or video access unit / audio sync word"; break;
        case 2: nm = "video access unit"; break;
        case 3: nm = "GOP or SEQ"; break;
        case 4: nm = "SEQ"; break;
        default: break;
      }
      f["alignment_name"] = nm;
      return true;
    }
    case 0x07: {  // target_background_grid
      if (!need(4)) return true;
      uint32_t v = rd32(b);
      f["horizontal_size"] = int(v >> 18);
      f["vertical_size"] = int((v >> 4) & 0x3FFF);
      f["aspect_ratio_information"] = int(v & 0xF);
      return true;
    }
    case 0x08: {  // video_window
      if (!need(4)) return true;
      uint32_t v = rd32(b);
      f["horizontal_offset"] = int(v >> 18);
      f["vertical_offset"] = int((v >> 4) & 0x3FFF);
      f["window_priority"] = int(v & 0xF);
      return true;
    }
    case 0x09: {  // CA
      if (!need(4)) return true;
      uint16_t sys = rd16(b);
      uint16_t pid = uint16_t(rd16(b + 2) & 0x1FFF);
      f["CA_system_ID"] = hex16(sys);
      f["CA_system_name"] = caSystemName(sys);
      f["CA_PID"] = hex16(pid);
      if (n > 4) f["private_data"] = toHex(b + 4, n - 4);
      info.summary = strf("%s (0x%04X) PID 0x%04X", caSystemName(sys).c_str(), sys, pid);
      return true;
    }
    case 0x0A: {  // ISO_639_language
      Json arr = Json::array();
      std::string sum;
      for (size_t i = 0; i + 4 <= n; i += 4) {
        Json e = Json::object();
        e["language"] = languageCodeString(b + i);
        e["audio_type"] = int(b[i + 3]);
        e["audio_type_name"] = audioTypeName(b[i + 3]);
        arr.push_back(e);
        if (!sum.empty()) sum += ", ";
        sum += languageCodeString(b + i);
      }
      f["languages"] = arr;
      info.summary = sum;
      return true;
    }
    case 0x0B: {  // system_clock
      if (!need(2)) return true;
      f["external_clock_reference_indicator"] = (b[0] & 0x80) != 0;
      f["clock_accuracy_integer"] = int(b[0] & 0x3F);
      f["clock_accuracy_exponent"] = int(b[1] >> 5);
      return true;
    }
    case 0x0C: {  // multiplex_buffer_utilization
      if (!need(4)) return true;
      f["bound_valid"] = (b[0] & 0x80) != 0;
      f["LTW_offset_lower_bound"] = int(rd16(b) & 0x7FFF);
      f["LTW_offset_upper_bound"] = int(rd16(b + 2) & 0x7FFF);
      return true;
    }
    case 0x0D: {  // copyright
      if (!need(4)) return true;
      f["copyright_identifier"] = fourccString(rd32(b));
      if (n > 4) f["additional_copyright_info"] = toHex(b + 4, n - 4);
      return true;
    }
    case 0x0E: {  // maximum_bitrate
      if (!need(3)) return true;
      uint32_t v = rd24(b) & 0x3FFFFF;
      f["maximum_bitrate_units"] = double(v);
      f["maximum_bitrate_bps"] = double(v) * 400.0;
      info.summary = humanBitrate(double(v) * 400.0);
      return true;
    }
    case 0x0F: {  // private_data_indicator
      if (!need(4)) return true;
      f["private_data_indicator"] = hex32(rd32(b));
      f["private_data_indicator_ascii"] = fourccString(rd32(b));
      return true;
    }
    case 0x10: {  // smoothing_buffer
      if (!need(6)) return true;
      uint32_t leak = rd24(b) & 0x3FFFFF;
      uint32_t size = rd24(b + 3) & 0x3FFFFF;
      f["sb_leak_rate_bps"] = double(leak) * 400.0;
      f["sb_size_bytes"] = double(size);
      return true;
    }
    case 0x11: {  // STD
      if (!need(1)) return true;
      f["leak_valid"] = (b[0] & 1) != 0;
      return true;
    }
    case 0x12: {  // IBP
      if (!need(2)) return true;
      f["closed_gop"] = (b[0] & 0x80) != 0;
      f["identical_gop"] = (b[0] & 0x40) != 0;
      f["max_gop_length"] = int(rd16(b) & 0x3FFF);
      return true;
    }
    case 0x13: {  // carousel_identifier
      if (!need(4)) return true;
      f["carousel_id"] = hex32(rd32(b));
      if (n > 4) f["private_data"] = toHex(b + 4, n - 4);
      return true;
    }
    case 0x14: {  // association_tag
      if (!need(4)) return true;
      f["association_tag"] = hex16(rd16(b));
      f["use"] = hex16(rd16(b + 2));
      if (n > 4) f["selector"] = toHex(b + 4, n - 4);
      return true;
    }
    case 0x1B: {
      if (!need(1)) return true;
      f["MPEG-4_visual_profile_and_level"] = hex8(b[0]);
      return true;
    }
    case 0x1C: {
      if (!need(1)) return true;
      f["MPEG-4_audio_profile_and_level"] = hex8(b[0]);
      return true;
    }
    case 0x1D: {
      if (!need(2)) return true;
      f["Scope_of_IOD_label"] = hex8(b[0]);
      f["IOD_label"] = hex8(b[1]);
      if (n > 2) f["InitialObjectDescriptor"] = toHex(b + 2, n - 2);
      return true;
    }
    case 0x1E: {
      if (!need(2)) return true;
      f["ES_ID"] = hex16(rd16(b));
      return true;
    }
    case 0x1F: {
      Json arr = Json::array();
      for (size_t i = 0; i + 3 <= n; i += 3) {
        Json e = Json::object();
        e["ES_ID"] = hex16(rd16(b + i));
        e["FlexMuxChannel"] = int(b[i + 2]);
        arr.push_back(e);
      }
      f["entries"] = arr;
      return true;
    }
    case 0x20: {
      if (!need(2)) return true;
      f["External_ES_ID"] = hex16(rd16(b));
      return true;
    }
    case 0x23: {
      if (!need(6)) return true;
      f["MB_buffer_size"] = double(rd24(b));
      f["TB_leak_rate"] = double(rd24(b + 3));
      return true;
    }
    case 0x25: {  // metadata_pointer (partial)
      if (!need(5)) return true;
      size_t i = 0;
      uint16_t maf = rd16(b);
      f["metadata_application_format"] = hex16(maf);
      i = 2;
      if (maf == 0xFFFF) {
        if (!need(i + 4)) return true;
        f["metadata_application_format_identifier"] = hex32(rd32(b + i));
        i += 4;
      }
      if (!need(i + 1)) return true;
      uint8_t mf = b[i++];
      f["metadata_format"] = hex8(mf);
      if (mf == 0xFF) {
        if (!need(i + 4)) return true;
        f["metadata_format_identifier"] = hex32(rd32(b + i));
        i += 4;
      }
      if (!need(i + 2)) return true;
      f["metadata_service_id"] = int(b[i]);
      f["metadata_locator_record_flag"] = (b[i + 1] & 0x80) != 0;
      f["MPEG_carriage_flags"] = int((b[i + 1] >> 5) & 3);
      return true;
    }
    case 0x26: {  // metadata
      size_t i = 0;
      if (!need(2)) return true;
      uint16_t maf = rd16(b);
      f["metadata_application_format"] = hex16(maf);
      i = 2;
      if (maf == 0xFFFF) {
        if (!need(i + 4)) return true;
        f["metadata_application_format_identifier"] = hex32(rd32(b + i));
        i += 4;
      }
      if (!need(i + 1)) return true;
      uint8_t mf = b[i++];
      f["metadata_format"] = hex8(mf);
      if (mf == 0xFF) {
        if (!need(i + 4)) return true;
        uint32_t id = rd32(b + i);
        f["metadata_format_identifier"] = hex32(id);
        f["metadata_format_identifier_ascii"] = fourccString(id);
        i += 4;
      }
      if (!need(i + 2)) return true;
      f["metadata_service_id"] = int(b[i]);
      f["decoder_config_flags"] = int(b[i + 1] >> 5);
      f["DSM-CC_flag"] = (b[i + 1] & 0x10) != 0;
      return true;
    }
    case 0x27: {
      if (!need(9)) return true;
      f["metadata_input_leak_rate_bps"] = double(rd24(b) & 0x3FFFFF) * 400.0;
      f["metadata_buffer_size_bytes"] = double(rd24(b + 3) & 0x3FFFFF) * 1024.0;
      f["metadata_output_leak_rate_bps"] = double(rd24(b + 6) & 0x3FFFFF) * 400.0;
      return true;
    }
    case 0x28: {  // AVC_video
      if (!need(4)) return true;
      f["profile_idc"] = int(b[0]);
      f["profile_name"] = avcProfileName(b[0]);
      f["constraint_set0"] = (b[1] & 0x80) != 0;
      f["constraint_set1"] = (b[1] & 0x40) != 0;
      f["constraint_set2"] = (b[1] & 0x20) != 0;
      f["constraint_set3"] = (b[1] & 0x10) != 0;
      f["constraint_set4"] = (b[1] & 0x08) != 0;
      f["constraint_set5"] = (b[1] & 0x04) != 0;
      f["AVC_compatible_flags"] = int(b[1] & 3);
      f["level_idc"] = int(b[2]);
      f["level"] = strf("%d.%d", b[2] / 10, b[2] % 10);
      f["AVC_still_present"] = (b[3] & 0x80) != 0;
      f["AVC_24_hour_picture"] = (b[3] & 0x40) != 0;
      f["frame_packing_SEI_not_present"] = (b[3] & 0x20) != 0;
      info.summary = strf("%s@%d.%d", avcProfileName(b[0]), b[2] / 10, b[2] % 10);
      return true;
    }
    case 0x2A: {  // AVC_timing_and_HRD
      if (!need(2)) return true;
      BitReader br(b, n);
      timingHrd(br, f);
      if (br.bitsLeft() >= 3) {
        f["fixed_frame_rate"] = br.flag();
        f["temporal_poc"] = br.flag();
        f["picture_to_display_conversion"] = br.flag();
      }
      if (br.overrun()) info.valid = false;
      return true;
    }
    case 0x2B: {  // MPEG-2_AAC_audio
      if (!need(3)) return true;
      f["MPEG-2_AAC_profile"] = int(b[0]);
      f["profile_name"] = aacProfileName(b[0]);
      f["MPEG-2_AAC_channel_configuration"] = int(b[1]);
      f["MPEG-2_AAC_additional_information"] = hex8(b[2]);
      return true;
    }
    case 0x2C: {
      if (!need(8)) return true;
      f["FCR_ES_ID"] = hex16(rd16(b));
      f["FCRResolution"] = double(rd32(b + 2));
      f["FCRLength"] = int(b[6]);
      f["FmxRateLength"] = int(b[7]);
      return true;
    }
    case 0x2F: {  // auxiliary_video_stream
      if (!need(1)) return true;
      f["aux_video_codedstreamtype"] = hex8(b[0]);
      if (n > 1) f["si_rbsp"] = toHex(b + 1, n - 1);
      return true;
    }
    case 0x34: {  // MPEG2_stereoscopic_video_format
      if (!need(1)) return true;
      bool sv = (b[0] & 0x80) != 0;
      f["stereo_video_arrangement_type_present"] = sv;
      if (sv) f["arrangement_type"] = int(b[0] & 0x7F);
      return true;
    }
    case 0x35: {
      if (!need(1)) return true;
      f["stereoscopic_service_type"] = int(b[0] & 7);
      return true;
    }
    case 0x36: {
      if (!need(1)) return true;
      bool base = (b[0] & 1) != 0;
      f["base_video_flag"] = base;
      if (need(2)) {
        if (base) f["leftview_flag"] = (b[1] & 1) != 0;
        else f["usable_as_2D"] = (b[1] & 1) != 0;
      }
      return true;
    }
    case 0x37: {
      if (!need(1)) return true;
      f["transport_profile"] = int(b[0]);
      if (n > 1) f["private_data"] = toHex(b + 1, n - 1);
      return true;
    }
    case 0x38: {  // HEVC_video
      if (!need(13)) return true;
      BitReader br(b, n);
      f["profile_space"] = int(br.u(2));
      f["tier_flag"] = br.flag();
      uint8_t prof = uint8_t(br.u(5));
      f["profile_idc"] = int(prof);
      f["profile_name"] = hevcProfileName(prof);
      f["profile_compatibility_indication"] = hex32(br.u(32));
      f["progressive_source"] = br.flag();
      f["interlaced_source"] = br.flag();
      f["non_packed_constraint"] = br.flag();
      f["frame_only_constraint"] = br.flag();
      br.skip(44);
      uint8_t level = uint8_t(br.u(8));
      f["level_idc"] = int(level);
      f["level"] = strf("%.1f", double(level) / 30.0);
      bool tls = br.flag();
      f["temporal_layer_subset"] = tls;
      f["HEVC_still_present"] = br.flag();
      f["HEVC_24hr_picture_present"] = br.flag();
      f["sub_pic_hrd_params_not_present"] = br.flag();
      br.skip(2);
      uint8_t hdr = uint8_t(br.u(2));
      f["HDR_WCG_idc"] = int(hdr);
      f["HDR_WCG"] = hdrWcgName(hdr);
      if (tls && br.bitsLeft() >= 16) {
        br.skip(5);
        f["temporal_id_min"] = int(br.u(3));
        br.skip(5);
        f["temporal_id_max"] = int(br.u(3));
      }
      info.summary = strf("%s%s@L%.1f", hevcProfileName(prof), f["tier_flag"].asBool() ? " High tier" : "", double(level) / 30.0);
      return true;
    }
    case 0x39: {  // VVC_video
      if (!need(6)) return true;
      BitReader br(b, n);
      f["profile_idc"] = int(br.u(7));
      f["tier_flag"] = br.flag();
      int nsp = int(br.u(8));
      f["num_sub_profiles"] = nsp;
      Json sp = Json::array();
      for (int i = 0; i < nsp && br.bitsLeft() >= 32; ++i) sp.push_back(hex32(br.u(32)));
      f["sub_profile_idc"] = sp;
      f["progressive_source"] = br.flag();
      f["interlaced_source"] = br.flag();
      f["non_packed_constraint"] = br.flag();
      f["frame_only_constraint"] = br.flag();
      br.skip(4);
      f["level_idc"] = int(br.u(8));
      bool tls = br.flag();
      f["temporal_layer_subset"] = tls;
      f["VVC_still_present"] = br.flag();
      f["VVC_24hr_picture_present"] = br.flag();
      br.skip(5);
      uint8_t hdr = uint8_t(br.u(2));
      f["HDR_WCG_idc"] = int(hdr);
      f["HDR_WCG"] = hdrWcgName(hdr);
      br.skip(2);
      f["video_properties_tag"] = int(br.u(4));
      if (tls && br.bitsLeft() >= 16) {
        br.skip(5);
        f["temporal_id_min"] = int(br.u(3));
        br.skip(5);
        f["temporal_id_max"] = int(br.u(3));
      }
      if (br.overrun()) info.valid = false;
      return true;
    }
    case 0x3A: {  // EVC_video
      if (!need(12)) return true;
      BitReader br(b, n);
      f["profile_idc"] = int(br.u(8));
      f["level_idc"] = int(br.u(8));
      f["toolset_idc_h"] = hex32(br.u(32));
      f["toolset_idc_l"] = hex32(br.u(32));
      f["progressive_source"] = br.flag();
      f["interlaced_source"] = br.flag();
      f["non_packed_constraint"] = br.flag();
      f["frame_only_constraint"] = br.flag();
      br.skip(4);
      bool tls = br.flag();
      f["temporal_layer_subset"] = tls;
      f["EVC_still_present"] = br.flag();
      f["EVC_24hr_picture_present"] = br.flag();
      f["HDR_WCG_idc"] = int(br.u(2));
      br.skip(3);
      if (tls && br.bitsLeft() >= 16) {
        br.skip(5);
        f["temporal_id_min"] = int(br.u(3));
        br.skip(5);
        f["temporal_id_max"] = int(br.u(3));
      }
      return true;
    }
    case 0x3F: {  // MPEG extension
      if (!need(1)) return true;
      f["extension_tag"] = hex8(b[0]);
      const uint8_t* e = b + 1;
      size_t en = n - 1;
      switch (b[0]) {
        case 0x03: {  // HEVC_timing_and_HRD
          if (en < 1) {
            info.valid = false;
            return true;
          }
          BitReader br(e, en);
          timingHrd(br, f);
          if (br.overrun()) info.valid = false;
          return true;
        }
        case 0x15:    // VVC_timing_and_HRD
        case 0x16: {  // EVC_timing_and_HRD
          if (en < 1) {
            info.valid = false;
            return true;
          }
          BitReader br(e, en);
          timingHrd(br, f);
          if (br.overrun()) info.valid = false;
          return true;
        }
        case 0x05: {  // HEVC_operation_point (partial: raw)
          f["data"] = toHex(e, en);
          return true;
        }
        case 0x06: {  // HEVC_hierarchy_extension
          if (en < 5) {
            info.valid = false;
            return true;
          }
          f["extension_dimension_bits"] = hex16(rd16(e));
          f["hierarchy_layer_index"] = int(e[2] & 0x3F);
          f["temporal_id"] = int(e[3] >> 5);
          f["nuh_layer_id"] = int((e[3] >> 1) & 0x3F);
          f["tref_present"] = (e[3] & 1) != 0;
          int numEmb = e[4] & 0x3F;
          f["num_embedded_layers"] = numEmb;
          Json arr = Json::array();
          for (int i = 0; i < numEmb && 5 + size_t(i) < en; ++i) arr.push_back(int(e[5 + i] & 0x3F));
          f["hierarchy_ext_embedded_layer_index"] = arr;
          return true;
        }
        case 0x08: {  // MPEG-H 3D audio
          if (en < 2) {
            info.valid = false;
            return true;
          }
          f["3dAudioProfileLevelIndication"] = hex8(e[0]);
          f["interactivityEnabled"] = (e[1] & 0x80) != 0;
          f["referenceChannelLayout"] = int(e[1] & 0x3F);
          return true;
        }
        default:
          f["data"] = toHex(e, en);
          return true;
      }
    }
    default:
      return false;
  }
}

}  // namespace detail
}  // namespace ts
}  // namespace mats
