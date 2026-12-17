// MPEG-1/2 video syntax tracing (ISO/IEC 13818-2 6.2 / 11172-2 2.4.2): sequence header, extensions, GOP,
// picture header, picture coding extension, quant matrix / display / copyright extensions, user data and
// slice headers (up to the first macroblock).
#include "SyntaxTraceContext.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {
namespace trace {

namespace {

void quantMatrix(TraceReader& r, const char* name) {
  Scope sc(r, name);
  for (int i = 0; i < 64 && !r.overrun(); ++i) r.u(8, idx(name, i));
}

void traceSequenceHeader(TraceReader& r) {
  r.u(12, "horizontal_size_value");
  r.u(12, "vertical_size_value");
  uint32_t ar = r.u(4, "aspect_ratio_information");
  r.annotate(mpeg2AspectRatioName(int(ar)));
  uint32_t fr = r.u(4, "frame_rate_code");
  r.annotate(fpsString(mpeg2FrameRate(int(fr))) + " fps");
  uint32_t br = r.u(18, "bit_rate_value");
  if (br != 0x3FFFF) r.annotate(strf("%u bit/s", br * 400));
  r.fixed(1, "marker_bit");
  uint32_t vbv = r.u(10, "vbv_buffer_size_value");
  r.annotate(strf("%u bits", vbv * 16384));
  r.flag("constrained_parameters_flag");
  if (r.flag("load_intra_quantiser_matrix")) quantMatrix(r, "intra_quantiser_matrix");
  if (r.flag("load_non_intra_quantiser_matrix")) quantMatrix(r, "non_intra_quantiser_matrix");
}

void traceExtension(TraceReader& r, SyntaxTracer::Context& ctx, int id) {
  r.u(4, "extension_start_code_identifier");
  r.annotate(mpeg2ExtensionName(id));
  switch (id) {
    case kMpeg2ExtSequence: {
      uint32_t pl = r.u(8, "profile_and_level_indication");
      r.annotate(mpeg2ProfileLevelString(int(pl)));
      r.flag("progressive_sequence");
      uint32_t cf = r.u(2, "chroma_format");
      r.annotate(mpeg2ChromaFormatName(int(cf)));
      r.u(2, "horizontal_size_extension");
      r.u(2, "vertical_size_extension");
      r.u(12, "bit_rate_extension");
      r.fixed(1, "marker_bit");
      r.u(8, "vbv_buffer_size_extension");
      r.flag("low_delay");
      r.u(2, "frame_rate_extension_n");
      r.u(5, "frame_rate_extension_d");
      break;
    }
    case kMpeg2ExtSequenceDisplay: {
      r.u(3, "video_format");
      if (r.flag("colour_description")) {
        r.annotate(colourPrimariesName(int(r.u(8, "colour_primaries"))));
        r.annotate(transferCharacteristicsName(int(r.u(8, "transfer_characteristics"))));
        r.annotate(matrixCoefficientsName(int(r.u(8, "matrix_coefficients"))));
      }
      r.u(14, "display_horizontal_size");
      r.fixed(1, "marker_bit");
      r.u(14, "display_vertical_size");
      break;
    }
    case kMpeg2ExtQuantMatrix: {
      if (r.flag("load_intra_quantiser_matrix")) quantMatrix(r, "intra_quantiser_matrix");
      if (r.flag("load_non_intra_quantiser_matrix")) quantMatrix(r, "non_intra_quantiser_matrix");
      if (r.flag("load_chroma_intra_quantiser_matrix")) quantMatrix(r, "chroma_intra_quantiser_matrix");
      if (r.flag("load_chroma_non_intra_quantiser_matrix")) quantMatrix(r, "chroma_non_intra_quantiser_matrix");
      break;
    }
    case kMpeg2ExtCopyright: {
      r.flag("copyright_flag");
      r.u(8, "copyright_identifier");
      r.flag("original_or_copy");
      r.u(7, "reserved");
      r.fixed(1, "marker_bit");
      r.u(20, "copyright_number_1");
      r.fixed(1, "marker_bit");
      r.u(22, "copyright_number_2");
      r.fixed(1, "marker_bit");
      r.u(22, "copyright_number_3");
      break;
    }
    case kMpeg2ExtSequenceScalable: {
      uint32_t mode = r.u(2, "scalable_mode");
      r.annotate(mpeg2ScalableModeName(int(mode)));
      r.u(4, "layer_id");
      if (mode == 1) {
        r.u(14, "lower_layer_prediction_horizontal_size");
        r.fixed(1, "marker_bit");
        r.u(14, "lower_layer_prediction_vertical_size");
        r.u(5, "horizontal_subsampling_factor_m");
        r.u(5, "horizontal_subsampling_factor_n");
        r.u(5, "vertical_subsampling_factor_m");
        r.u(5, "vertical_subsampling_factor_n");
      }
      if (mode == 3) {
        if (r.flag("picture_mux_enable")) r.flag("mux_to_progressive_sequence");
        r.u(3, "picture_mux_order");
        r.u(3, "picture_mux_factor");
      }
      break;
    }
    case kMpeg2ExtPictureDisplay: {
      int n = 1;
      const Mpeg2PictureCodingExtension& pce = ctx.mpegPce;
      if (ctx.mpegSeqExt.valid && ctx.mpegSeqExt.progressiveSequence) {
        n = pce.repeatFirstField ? (pce.topFieldFirst ? 3 : 2) : 1;
      } else {
        n = pce.pictureStructure != 3 ? 1 : (pce.repeatFirstField ? 3 : 2);
      }
      for (int i = 0; i < n; ++i) {
        r.i(16, idx("frame_centre_horizontal_offset", i));
        r.fixed(1, "marker_bit");
        r.i(16, idx("frame_centre_vertical_offset", i));
        r.fixed(1, "marker_bit");
      }
      break;
    }
    case kMpeg2ExtPictureCoding: {
      r.u(4, "f_code[0][0]");
      r.u(4, "f_code[0][1]");
      r.u(4, "f_code[1][0]");
      r.u(4, "f_code[1][1]");
      r.u(2, "intra_dc_precision");
      r.annotate(strf("%d bits", int(r.last()->numeric) + 8));
      uint32_t ps = r.u(2, "picture_structure");
      r.annotate(mpeg2PictureStructureName(int(ps)));
      r.flag("top_field_first");
      r.flag("frame_pred_frame_dct");
      r.flag("concealment_motion_vectors");
      r.flag("q_scale_type");
      r.flag("intra_vlc_format");
      r.flag("alternate_scan");
      r.flag("repeat_first_field");
      r.flag("chroma_420_type");
      r.flag("progressive_frame");
      if (r.flag("composite_display_flag")) {
        r.flag("v_axis");
        r.u(3, "field_sequence");
        r.flag("sub_carrier");
        r.u(7, "burst_amplitude");
        r.u(8, "sub_carrier_phase");
      }
      break;
    }
    default: break;
  }
}

void tracePictureHeader(TraceReader& r) {
  r.u(10, "temporal_reference");
  uint32_t t = r.u(3, "picture_coding_type");
  r.annotate(mpeg2PictureCodingTypeName(int(t)));
  uint32_t vbv = r.u(16, "vbv_delay");
  if (vbv == 0xFFFF) r.annotate("variable");
  else r.annotate(strf("%.3f ms", vbv / 90.0));
  if (t == 2 || t == 3) {
    r.flag("full_pel_forward_vector");
    r.u(3, "forward_f_code");
  }
  if (t == 3) {
    r.flag("full_pel_backward_vector");
    r.u(3, "backward_f_code");
  }
  int n = 0;
  while (r.br().peek(1) == 1 && !r.overrun() && n < 256) {
    r.flag("extra_bit_picture");
    r.u(8, idx("extra_information_picture", n++));
  }
  r.flag("extra_bit_picture");
}

void traceSlice(TraceReader& r, const SyntaxTracer::Context& ctx) {
  int vsize = ctx.mpegSeq.verticalSizeValue | ((ctx.mpegSeqExt.valid ? ctx.mpegSeqExt.verticalSizeExtension : 0) << 12);
  if (!ctx.mpeg1 && vsize > 2800) r.u(3, "slice_vertical_position_extension");
  if (!ctx.mpeg1 && ctx.mpegScalableValid && ctx.mpegScalable.scalableMode == 0) r.u(7, "priority_breakpoint");
  uint32_t q = r.u(5, "quantiser_scale_code");
  if (!ctx.mpeg1) r.annotate(strf("quantiser_scale %d", mpeg2QuantiserScale(int(q), ctx.mpegPce.qScaleType)));
  if (!ctx.mpeg1 && r.br().peek(1) == 1) {
    r.flag("slice_extension_flag");
    r.flag("intra_slice");
    r.flag("slice_picture_id_enable");
    r.u(6, "slice_picture_id");
    int n = 0;
    while (r.br().peek(1) == 1 && !r.overrun() && n < 256) {
      r.flag("extra_bit_slice");
      r.u(8, idx("extra_information_slice", n++));
    }
  } else if (ctx.mpeg1) {
    int n = 0;
    while (r.br().peek(1) == 1 && !r.overrun() && n < 256) {
      r.flag("extra_bit_slice");
      r.u(8, idx("extra_information_slice", n++));
    }
  }
  r.flag("extra_bit_slice");
  if (r.bitsLeft() > 0) r.skipBits(r.bitsLeft(), "macroblock() data (not traced)");
}

}  // namespace

void traceMpeg2(SyntaxTracer::Context& ctx, const SyntaxUnit& unit, const uint8_t* bytes, size_t size,
                SyntaxElement* root, bool observeOnly) {
  size_t ho = unit.headerOffset;
  if (size <= ho) return;
  int code = bytes[ho];
  const uint8_t* payload = bytes + ho + 1;
  size_t psize = size - ho - 1;
  int extId = (code == 0xB5 && psize > 0) ? (payload[0] >> 4) : -1;
  // context update happens after tracing for extensions that depend on the previous state
  auto update = [&]() {
    if (code == 0xB3) {
      Mpeg2SequenceHeader s;
      if (parseMpeg2SequenceHeader(payload, psize, &s)) {
        ctx.mpegSeq = s;
        ctx.mpegSeqValid = true;
        ctx.mpeg1 = true;
        ctx.mpegSeqExt = Mpeg2SequenceExtension();
        ctx.mpegScalableValid = false;
      }
    } else if (code == 0xB5) {
      if (extId == kMpeg2ExtSequence) {
        Mpeg2SequenceExtension e;
        if (parseMpeg2SequenceExtension(payload, psize, &e)) {
          ctx.mpegSeqExt = e;
          ctx.mpeg1 = false;
        }
      } else if (extId == kMpeg2ExtSequenceScalable) {
        Mpeg2SequenceScalableExtension e;
        if (parseMpeg2SequenceScalableExtension(payload, psize, &e)) {
          ctx.mpegScalable = e;
          ctx.mpegScalableValid = true;
        }
      } else if (extId == kMpeg2ExtPictureCoding) {
        Mpeg2PictureCodingExtension e;
        if (parseMpeg2PictureCodingExtension(payload, psize, &e)) {
          ctx.mpegPce = e;
          ctx.mpegPceValid = true;
        }
      }
    }
    ctx.mpegLastStartCode = code;
  };
  if (observeOnly || !root) {
    update();
    return;
  }
  Rbsp rbsp;
  identity(bytes, size, 0, &rbsp);
  TraceReader r(rbsp, root);
  if (ho == 4) r.fixed(8, "zero_byte");
  else if (ho > 4) r.skipBits((ho - 3) * 8, "stuffing_zero_bytes");
  std::string scName;
  if (code == 0x00) scName = "picture_start_code";
  else if (code >= 0x01 && code <= 0xAF) scName = "slice_start_code";
  else if (code == 0xB2) scName = "user_data_start_code";
  else if (code == 0xB3) scName = "sequence_header_code";
  else if (code == 0xB4) scName = "sequence_error_code";
  else if (code == 0xB5) scName = "extension_start_code";
  else if (code == 0xB7) scName = "sequence_end_code";
  else if (code == 0xB8) scName = "group_start_code";
  else scName = "start_code";
  r.fixed(24, "start_code_prefix");
  r.u(8, scName);
  r.last()->value = strf("0x%02X", code);
  if (code >= 0x01 && code <= 0xAF) r.annotate(strf("slice_vertical_position %d", code));
  switch (code) {
    case 0xB3: traceSequenceHeader(r); break;
    case 0xB5: traceExtension(r, ctx, extId); break;
    case 0xB8: {
      {
        Scope sc(r, "time_code");
        r.flag("drop_frame_flag");
        r.u(5, "time_code_hours");
        r.u(6, "time_code_minutes");
        r.fixed(1, "marker_bit");
        r.u(6, "time_code_seconds");
        r.u(6, "time_code_pictures");
      }
      r.flag("closed_gop");
      r.flag("broken_link");
      break;
    }
    case 0x00: tracePictureHeader(r); break;
    case 0xB2: {
      size_t n = r.bitsLeft() / 8;
      if (n >= 4 && payload[0] == 'G' && payload[1] == 'A' && payload[2] == '9' && payload[3] == '4') {
        r.bytes(4, "user_identifier", true);
        r.u(8, "user_data_type_code");
        if (n > 5) r.bytes(n - 5, "user_data_type_structure");
      } else if (n > 0) {
        r.bytes(n, "user_data", true);
      }
      break;
    }
    default:
      if (code >= 0x01 && code <= 0xAF) traceSlice(r, ctx);
      break;
  }
  // next_start_code(): zero stuffing up to the end of the unit
  if (!(code >= 0x01 && code <= 0xAF) && r.bitsLeft() > 0) {
    r.byteAlignment("zero_bit");
    if (r.bitsLeft() > 0) r.skipBits(r.bitsLeft(), "trailing_bytes");
  }
  update();
}

}  // namespace trace
}  // namespace codec
}  // namespace mats
