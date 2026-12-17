// AV1 syntax tracing (AV1 bitstream specification 5.3 - 5.11): IVF headers, Annex B size fields, OBU
// header, sequence header, uncompressed frame header, tile group header, metadata.
// Values that depend on reference frame state (frame size with refs, skip mode, lossless, show existing
// frame type) are taken from the Av1Parser frame header ("oracle") when supplied.
#include <algorithm>

#include "SyntaxTraceContext.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {
namespace trace {

namespace {

uint32_t uvlc(TraceReader& r, const char* name) {
  size_t start = r.bitPos();
  int lz = 0;
  while (!r.overrun() && r.br().u(1) == 0 && lz < 32) ++lz;
  uint32_t v = lz >= 32 ? UINT32_MAX : ((1u << lz) - 1 + r.br().u(lz));
  size_t end = r.bitPos();
  r.seekBit(start);
  r.skipBits(end - start, name);
  SyntaxElement* e = r.last();
  if (e) {
    e->descriptor = "uvlc()";
    e->numeric = v;
    e->value = std::to_string(v);
  }
  return v;
}

void obuHeader(TraceReader& r, int* type, bool* hasSize, int* tid, int* sid) {
  Scope sc(r, "obu_header()");
  r.fixed(1, "obu_forbidden_bit");
  *type = int(r.u(4, "obu_type"));
  r.annotate(av1ObuTypeName(*type));
  bool ext = r.flag("obu_extension_flag");
  *hasSize = r.flag("obu_has_size_field");
  r.flag("obu_reserved_1bit");
  if (ext) {
    Scope e(r, "obu_extension_header()");
    *tid = int(r.u(3, "temporal_id"));
    *sid = int(r.u(2, "spatial_id"));
    r.u(3, "extension_header_reserved_3bits");
  }
}

void colorConfig(TraceReader& r, int profile, Av1SequenceHeader* s) {
  Scope sc(r, "color_config()");
  bool high = r.flag("high_bitdepth");
  int bitDepth = 8;
  if (profile == 2 && high) bitDepth = r.flag("twelve_bit") ? 12 : 10;
  else if (profile <= 2) bitDepth = high ? 10 : 8;
  r.info("BitDepth", bitDepth);
  bool mono = false;
  if (profile != 1) mono = r.flag("mono_chrome");
  int cp = 2, tc = 2, mc = 2;
  if (r.flag("color_description_present_flag")) {
    cp = int(r.u(8, "color_primaries"));
    r.annotate(colourPrimariesName(cp));
    tc = int(r.u(8, "transfer_characteristics"));
    r.annotate(transferCharacteristicsName(tc));
    mc = int(r.u(8, "matrix_coefficients"));
    r.annotate(matrixCoefficientsName(mc));
  }
  int ssx = 1, ssy = 1;
  if (mono) {
    r.flag("color_range");
    s->colorConfig.monoChrome = true;
    s->colorConfig.numPlanes = 1;
    return;
  } else if (cp == 1 && tc == 13 && mc == 0) {
    ssx = ssy = 0;
  } else {
    r.flag("color_range");
    if (profile == 0) {
      ssx = ssy = 1;
    } else if (profile == 1) {
      ssx = ssy = 0;
    } else if (bitDepth == 12) {
      ssx = r.flag("subsampling_x") ? 1 : 0;
      ssy = ssx ? (r.flag("subsampling_y") ? 1 : 0) : 0;
    } else {
      ssx = 1;
      ssy = 0;
    }
    if (ssx && ssy) r.u(2, "chroma_sample_position");
  }
  s->colorConfig.separateUvDeltaQ = r.flag("separate_uv_delta_q");
  s->colorConfig.subsamplingX = ssx;
  s->colorConfig.subsamplingY = ssy;
  s->colorConfig.monoChrome = false;
  s->colorConfig.numPlanes = 3;
}

void traceSequenceHeader(TraceReader& r, const SyntaxTracer::Context& ctx) {
  (void)ctx;
  Av1SequenceHeader s;
  int profile = int(r.u(3, "seq_profile"));
  r.annotate(av1ProfileName(profile));
  r.flag("still_picture");
  bool reduced = r.flag("reduced_still_picture_header");
  bool decoderModel = false;
  int bufferDelayLen = 0;
  if (reduced) {
    r.u(5, "seq_level_idx[0]");
    r.annotate(av1LevelString(int(r.last()->numeric)));
  } else {
    if (r.flag("timing_info_present_flag")) {
      {
        Scope t(r, "timing_info()");
        r.u(32, "num_units_in_display_tick");
        r.u(32, "time_scale");
        if (r.flag("equal_picture_interval")) uvlc(r, "num_ticks_per_picture_minus_1");
      }
      decoderModel = r.flag("decoder_model_info_present_flag");
      if (decoderModel) {
        Scope d(r, "decoder_model_info()");
        bufferDelayLen = int(r.u(5, "buffer_delay_length_minus_1")) + 1;
        r.u(32, "num_units_in_decoding_tick");
        r.u(5, "buffer_removal_time_length_minus_1");
        r.u(5, "frame_presentation_time_length_minus_1");
      }
    }
    bool initialDisplay = r.flag("initial_display_delay_present_flag");
    int cnt = int(r.u(5, "operating_points_cnt_minus_1")) + 1;
    for (int i = 0; i < cnt; ++i) {
      r.u(12, idx("operating_point_idc", i));
      uint32_t lvl = r.u(5, idx("seq_level_idx", i));
      r.annotate(av1LevelString(int(lvl)));
      if (lvl > 7) r.flag(idx("seq_tier", i));
      if (decoderModel && r.flag(idx("decoder_model_present_for_this_op", i))) {
        Scope o(r, strf("operating_parameters_info( %d )", i));
        r.u(bufferDelayLen, idx("decoder_buffer_delay", i));
        r.u(bufferDelayLen, idx("encoder_buffer_delay", i));
        r.flag(idx("low_delay_mode_flag", i));
      }
      if (initialDisplay && r.flag(idx("initial_display_delay_present_for_this_op", i)))
        r.u(4, idx("initial_display_delay_minus_1", i));
    }
  }
  int wb = int(r.u(4, "frame_width_bits_minus_1")) + 1;
  int hb = int(r.u(4, "frame_height_bits_minus_1")) + 1;
  r.u(wb, "max_frame_width_minus_1");
  r.u(hb, "max_frame_height_minus_1");
  bool frameIds = false;
  if (!reduced) frameIds = r.flag("frame_id_numbers_present_flag");
  if (frameIds) {
    r.u(4, "delta_frame_id_length_minus_2");
    r.u(3, "additional_frame_id_length_minus_1");
  }
  r.flag("use_128x128_superblock");
  r.flag("enable_filter_intra");
  r.flag("enable_intra_edge_filter");
  if (!reduced) {
    r.flag("enable_interintra_compound");
    r.flag("enable_masked_compound");
    r.flag("enable_warped_motion");
    r.flag("enable_dual_filter");
    bool orderHint = r.flag("enable_order_hint");
    if (orderHint) {
      r.flag("enable_jnt_comp");
      r.flag("enable_ref_frame_mvs");
    }
    int forceSct = 2;
    if (!r.flag("seq_choose_screen_content_tools")) forceSct = int(r.u(1, "seq_force_screen_content_tools"));
    if (forceSct > 0) {
      if (!r.flag("seq_choose_integer_mv")) r.u(1, "seq_force_integer_mv");
    }
    if (orderHint) r.u(3, "order_hint_bits_minus_1");
  }
  r.flag("enable_superres");
  r.flag("enable_cdef");
  r.flag("enable_restoration");
  colorConfig(r, profile, &s);
  r.flag("film_grain_params_present");
}

int tileLog2(int blk, int target) {
  int k = 0;
  while ((blk << k) < target && k < 31) ++k;
  return k;
}

void decodeSubexp(TraceReader& r, int numSyms, const std::string& name) {
  Scope sc(r, name);
  int i = 0, mk = 0, k = 3;
  for (int guard = 0; guard < 32; ++guard) {
    int b2 = i ? k + i - 1 : k;
    int a = 1 << b2;
    if (numSyms <= mk + 3 * a) {
      r.ns(uint32_t(numSyms - mk), "subexp_final_bits");
      return;
    }
    if (r.flag("subexp_more_bits")) {
      ++i;
      mk += a;
    } else {
      r.u(b2, "subexp_bits");
      return;
    }
  }
}

struct FrameState {
  int frameType = 0;
  bool intra = true;
  bool showFrame = true;
  bool showable = false;
  bool errorRes = false;
  bool allowSct = false;
  bool forceIntegerMv = false;
  bool sizeOverride = false;
  int primaryRef = 7;
  int frameWidth = 0, frameHeight = 0, upscaledWidth = 0;
  int miCols = 0, miRows = 0;
  bool allowIntrabc = false;
  bool allowHp = false;
  bool referenceSelect = false;
  bool codedLossless = false, allLossless = false;
  int tileColsLog2 = 0, tileRowsLog2 = 0, tileCols = 1, tileRows = 1;
  int tileSizeBytes = 4;
  bool sizeKnown = true;
};

void superresParams(TraceReader& r, const Av1SequenceHeader& seq, FrameState& f) {
  f.upscaledWidth = f.frameWidth;
  if (!seq.enableSuperres) return;
  Scope sc(r, "superres_params()");
  if (r.flag("use_superres")) {
    int denom = int(r.u(3, "coded_denom")) + 9;
    f.frameWidth = (f.upscaledWidth * 8 + denom / 2) / denom;
  }
}

void computeImageSize(FrameState& f) {
  f.miCols = 2 * ((f.frameWidth + 7) >> 3);
  f.miRows = 2 * ((f.frameHeight + 7) >> 3);
}

void frameSize(TraceReader& r, const Av1SequenceHeader& seq, FrameState& f) {
  Scope sc(r, "frame_size()");
  if (f.sizeOverride) {
    f.frameWidth = int(r.u(seq.frameWidthBits, "frame_width_minus_1")) + 1;
    f.frameHeight = int(r.u(seq.frameHeightBits, "frame_height_minus_1")) + 1;
  } else {
    f.frameWidth = seq.maxFrameWidth;
    f.frameHeight = seq.maxFrameHeight;
  }
  superresParams(r, seq, f);
  computeImageSize(f);
}

void renderSize(TraceReader& r) {
  Scope sc(r, "render_size()");
  if (r.flag("render_and_frame_size_different")) {
    r.u(16, "render_width_minus_1");
    r.u(16, "render_height_minus_1");
  }
}

void tileInfo(TraceReader& r, const Av1SequenceHeader& seq, FrameState& f) {
  Scope sc(r, "tile_info()");
  int sbCols = seq.use128x128Superblock ? (f.miCols + 31) >> 5 : (f.miCols + 15) >> 4;
  int sbRows = seq.use128x128Superblock ? (f.miRows + 31) >> 5 : (f.miRows + 15) >> 4;
  int sbShift = seq.use128x128Superblock ? 5 : 4;
  int sbSize = sbShift + 2;
  int maxTileWidthSb = 4096 >> sbSize;
  int maxTileAreaSb = (4096 * 2304) >> (2 * sbSize);
  int minLog2TileCols = tileLog2(maxTileWidthSb, sbCols);
  int maxLog2TileCols = tileLog2(1, std::min(sbCols, 64));
  int maxLog2TileRows = tileLog2(1, std::min(sbRows, 64));
  int minLog2Tiles = std::max(minLog2TileCols, tileLog2(maxTileAreaSb, sbRows * sbCols));
  if (r.flag("uniform_tile_spacing_flag")) {
    f.tileColsLog2 = minLog2TileCols;
    while (f.tileColsLog2 < maxLog2TileCols && !r.overrun()) {
      if (r.flag("increment_tile_cols_log2")) ++f.tileColsLog2;
      else break;
    }
    int tileWidthSb = (sbCols + (1 << f.tileColsLog2) - 1) >> f.tileColsLog2;
    f.tileCols = tileWidthSb > 0 ? (sbCols + tileWidthSb - 1) / tileWidthSb : 1;
    int minLog2TileRows = std::max(minLog2Tiles - f.tileColsLog2, 0);
    f.tileRowsLog2 = minLog2TileRows;
    while (f.tileRowsLog2 < maxLog2TileRows && !r.overrun()) {
      if (r.flag("increment_tile_rows_log2")) ++f.tileRowsLog2;
      else break;
    }
    int tileHeightSb = (sbRows + (1 << f.tileRowsLog2) - 1) >> f.tileRowsLog2;
    f.tileRows = tileHeightSb > 0 ? (sbRows + tileHeightSb - 1) / tileHeightSb : 1;
  } else {
    int widest = 0, start = 0, i = 0;
    for (; start < sbCols && i < 64 && !r.overrun(); ++i) {
      int maxW = std::min(sbCols - start, maxTileWidthSb);
      int w = int(r.ns(uint32_t(maxW), idx("width_in_sbs_minus_1", i))) + 1;
      widest = std::max(widest, w);
      start += w;
    }
    f.tileCols = i;
    f.tileColsLog2 = tileLog2(1, f.tileCols);
    int area = minLog2Tiles > 0 ? (sbRows * sbCols) >> (minLog2Tiles + 1) : sbRows * sbCols;
    int maxTileHeightSb = std::max(widest > 0 ? area / widest : 1, 1);
    start = 0;
    i = 0;
    for (; start < sbRows && i < 64 && !r.overrun(); ++i) {
      int maxH = std::min(sbRows - start, maxTileHeightSb);
      start += int(r.ns(uint32_t(maxH), idx("height_in_sbs_minus_1", i))) + 1;
    }
    f.tileRows = i;
    f.tileRowsLog2 = tileLog2(1, f.tileRows);
  }
  if (f.tileColsLog2 > 0 || f.tileRowsLog2 > 0) {
    r.u(f.tileRowsLog2 + f.tileColsLog2, "context_update_tile_id");
    f.tileSizeBytes = int(r.u(2, "tile_size_bytes_minus_1")) + 1;
  }
  r.info("TileCols x TileRows", strf("%d x %d", f.tileCols, f.tileRows));
}

int readDeltaQ(TraceReader& r, const char* name) {
  Scope sc(r, strf("read_delta_q( %s )", name));
  if (r.flag("delta_coded")) return int(int32_t(r.su(7, "delta_q")));
  return 0;
}

void quantizationParams(TraceReader& r, const Av1SequenceHeader& seq, int* baseQ, bool* deltaZero) {
  Scope sc(r, "quantization_params()");
  *baseQ = int(r.u(8, "base_q_idx"));
  int dc = readDeltaQ(r, "DeltaQYDc");
  int u1 = 0, u2 = 0, v1 = 0, v2 = 0;
  if (seq.colorConfig.numPlanes > 1) {
    bool diff = false;
    if (seq.colorConfig.separateUvDeltaQ) diff = r.flag("diff_uv_delta");
    u1 = readDeltaQ(r, "DeltaQUDc");
    u2 = readDeltaQ(r, "DeltaQUAc");
    if (diff) {
      v1 = readDeltaQ(r, "DeltaQVDc");
      v2 = readDeltaQ(r, "DeltaQVAc");
    } else {
      v1 = u1;
      v2 = u2;
    }
  }
  *deltaZero = dc == 0 && u1 == 0 && u2 == 0 && v1 == 0 && v2 == 0;
  if (r.flag("using_qmatrix")) {
    r.u(4, "qm_y");
    r.u(4, "qm_u");
    if (seq.colorConfig.separateUvDeltaQ) r.u(4, "qm_v");
  }
}

void segmentationParams(TraceReader& r, int primaryRef, bool* enabled, bool* anyAltQ) {
  Scope sc(r, "segmentation_params()");
  *enabled = r.flag("segmentation_enabled");
  *anyAltQ = false;
  if (!*enabled) return;
  bool updateData = true;
  if (primaryRef != kAv1PrimaryRefNone) {
    if (r.flag("segmentation_update_map")) r.flag("segmentation_temporal_update");
    updateData = r.flag("segmentation_update_data");
  }
  if (updateData) {
    static const int kBits[8] = {8, 6, 6, 6, 6, 3, 0, 0};
    static const bool kSigned[8] = {true, true, true, true, true, false, false, false};
    for (int i = 0; i < 8; ++i) {
      for (int j = 0; j < 8; ++j) {
        if (r.flag(idx2("feature_enabled", i, j))) {
          if (j == 0) *anyAltQ = true;
          if (kSigned[j]) r.su(1 + kBits[j], idx2("feature_value", i, j));
          else if (kBits[j] > 0) r.u(kBits[j], idx2("feature_value", i, j));
        }
      }
    }
  }
}

void loopFilterParams(TraceReader& r, const Av1SequenceHeader& seq, const FrameState& f) {
  if (f.codedLossless || f.allowIntrabc) return;
  Scope sc(r, "loop_filter_params()");
  int l0 = int(r.u(6, "loop_filter_level[0]"));
  int l1 = int(r.u(6, "loop_filter_level[1]"));
  if (seq.colorConfig.numPlanes > 1 && (l0 || l1)) {
    r.u(6, "loop_filter_level[2]");
    r.u(6, "loop_filter_level[3]");
  }
  r.u(3, "loop_filter_sharpness");
  if (r.flag("loop_filter_delta_enabled")) {
    if (r.flag("loop_filter_delta_update")) {
      for (int i = 0; i < 8; ++i)
        if (r.flag(idx("update_ref_delta", i))) r.su(7, idx("loop_filter_ref_deltas", i));
      for (int i = 0; i < 2; ++i)
        if (r.flag(idx("update_mode_delta", i))) r.su(7, idx("loop_filter_mode_deltas", i));
    }
  }
}

void cdefParams(TraceReader& r, const Av1SequenceHeader& seq, const FrameState& f) {
  if (f.codedLossless || f.allowIntrabc || !seq.enableCdef) return;
  Scope sc(r, "cdef_params()");
  r.u(2, "cdef_damping_minus_3");
  int bits = int(r.u(2, "cdef_bits"));
  for (int i = 0; i < (1 << bits); ++i) {
    r.u(4, idx("cdef_y_pri_strength", i));
    r.u(2, idx("cdef_y_sec_strength", i));
    if (seq.colorConfig.numPlanes > 1) {
      r.u(4, idx("cdef_uv_pri_strength", i));
      r.u(2, idx("cdef_uv_sec_strength", i));
    }
  }
}

void lrParams(TraceReader& r, const Av1SequenceHeader& seq, const FrameState& f) {
  if (f.allLossless || f.allowIntrabc || !seq.enableRestoration) return;
  Scope sc(r, "lr_params()");
  bool uses = false, usesChroma = false;
  for (int i = 0; i < seq.colorConfig.numPlanes; ++i) {
    uint32_t t = r.u(2, idx("lr_type", i));
    static const char* kRemap[4] = {"RESTORE_NONE", "RESTORE_SWITCHABLE", "RESTORE_WIENER", "RESTORE_SGRPROJ"};
    r.annotate(kRemap[t & 3]);
    if (t != 0) {
      uses = true;
      if (i > 0) usesChroma = true;
    }
  }
  if (uses) {
    if (seq.use128x128Superblock) {
      r.u(1, "lr_unit_shift");
    } else if (r.flag("lr_unit_shift")) {
      r.u(1, "lr_unit_extra_shift");
    }
    if (seq.colorConfig.subsamplingX && seq.colorConfig.subsamplingY && usesChroma) r.u(1, "lr_uv_shift");
  }
}

void globalMotionParams(TraceReader& r, const FrameState& f) {
  if (f.intra) return;
  Scope sc(r, "global_motion_params()");
  for (int ref = 1; ref <= 7; ++ref) {
    Scope rs(r, strf("global_motion( %s )", av1RefFrameName(ref)));
    int type = 0;
    if (r.flag("is_global")) {
      if (r.flag("is_rot_zoom")) type = 2;
      else type = r.flag("is_translation") ? 1 : 3;
    }
    auto param = [&](int i) {
      int absBits = 12;
      if (i < 2) absBits = type == 1 ? 9 - (f.allowHp ? 0 : 1) : 12;
      int mx = 1 << absBits;
      decodeSubexp(r, 2 * mx + 1, strf("read_global_param( %d )", i));
    };
    if (type >= 2) {
      param(2);
      param(3);
      if (type == 3) {
        param(4);
        param(5);
      }
    }
    if (type >= 1) {
      param(0);
      param(1);
    }
  }
}

void filmGrainParams(TraceReader& r, const Av1SequenceHeader& seq, const FrameState& f) {
  if (!seq.filmGrainParamsPresent || (!f.showFrame && !f.showable)) return;
  Scope sc(r, "film_grain_params()");
  if (!r.flag("apply_grain")) return;
  r.u(16, "grain_seed");
  bool update = true;
  if (f.frameType == kAv1InterFrame) update = r.flag("update_grain");
  if (!update) {
    r.u(3, "film_grain_params_ref_idx");
    return;
  }
  int ny = int(r.u(4, "num_y_points"));
  for (int i = 0; i < ny; ++i) {
    r.u(8, idx("point_y_value", i));
    r.u(8, idx("point_y_scaling", i));
  }
  bool csfl = false;
  if (!seq.colorConfig.monoChrome) csfl = r.flag("chroma_scaling_from_luma");
  int ncb = 0, ncr = 0;
  if (!(seq.colorConfig.monoChrome || csfl ||
        (seq.colorConfig.subsamplingX == 1 && seq.colorConfig.subsamplingY == 1 && ny == 0))) {
    ncb = int(r.u(4, "num_cb_points"));
    for (int i = 0; i < ncb; ++i) {
      r.u(8, idx("point_cb_value", i));
      r.u(8, idx("point_cb_scaling", i));
    }
    ncr = int(r.u(4, "num_cr_points"));
    for (int i = 0; i < ncr; ++i) {
      r.u(8, idx("point_cr_value", i));
      r.u(8, idx("point_cr_scaling", i));
    }
  }
  r.u(2, "grain_scaling_minus_8");
  int lag = int(r.u(2, "ar_coeff_lag"));
  int numPosLuma = 2 * lag * (lag + 1);
  int numPosChroma = numPosLuma;
  if (ny) {
    numPosChroma = numPosLuma + 1;
    for (int i = 0; i < numPosLuma; ++i) r.u(8, idx("ar_coeffs_y_plus_128", i));
  }
  if (csfl || ncb)
    for (int i = 0; i < numPosChroma; ++i) r.u(8, idx("ar_coeffs_cb_plus_128", i));
  if (csfl || ncr)
    for (int i = 0; i < numPosChroma; ++i) r.u(8, idx("ar_coeffs_cr_plus_128", i));
  r.u(2, "ar_coeff_shift_minus_6");
  r.u(2, "grain_scale_shift");
  if (ncb) {
    r.u(8, "cb_mult");
    r.u(8, "cb_luma_mult");
    r.u(9, "cb_offset");
  }
  if (ncr) {
    r.u(8, "cr_mult");
    r.u(8, "cr_luma_mult");
    r.u(9, "cr_offset");
  }
  r.flag("overlap_flag");
  r.flag("clip_to_restricted_range");
}

// Returns false when the header could not be traced (missing context).
bool uncompressedHeader(TraceReader& r, const Av1SequenceHeader& seq, int tid, int sid, const Av1FrameHeader* oracle,
                        FrameState& f, bool* showExisting) {
  Scope sc(r, "uncompressed_header()");
  int idLen = seq.frameIdNumbersPresent ? seq.additionalFrameIdLengthMinus1 + seq.deltaFrameIdLengthMinus2 + 3 : 0;
  const int allFrames = 255;
  int orderHintBits = seq.orderHintBits;
  *showExisting = false;
  if (seq.reducedStillPictureHeader) {
    f.frameType = kAv1KeyFrame;
    f.intra = true;
    f.showFrame = true;
  } else {
    if (r.flag("show_existing_frame")) {
      *showExisting = true;
      r.u(3, "frame_to_show_map_idx");
      if (seq.decoderModelInfoPresent && !seq.timingInfo.equalPictureInterval)
        r.u(seq.decoderModelInfo.framePresentationTimeLengthMinus1 + 1, "frame_presentation_time");
      if (seq.frameIdNumbersPresent) r.u(idLen, "display_frame_id");
      if (oracle) r.info("frame_type (of the shown frame)", av1FrameTypeName(oracle->frameType));
      return true;
    }
    f.frameType = int(r.u(2, "frame_type"));
    r.annotate(av1FrameTypeName(f.frameType));
    f.intra = f.frameType == kAv1KeyFrame || f.frameType == kAv1IntraOnlyFrame;
    f.showFrame = r.flag("show_frame");
    if (f.showFrame && seq.decoderModelInfoPresent && !seq.timingInfo.equalPictureInterval)
      r.u(seq.decoderModelInfo.framePresentationTimeLengthMinus1 + 1, "frame_presentation_time");
    if (f.showFrame) f.showable = f.frameType != kAv1KeyFrame;
    else f.showable = r.flag("showable_frame");
    if (f.frameType == kAv1SwitchFrame || (f.frameType == kAv1KeyFrame && f.showFrame)) f.errorRes = true;
    else f.errorRes = r.flag("error_resilient_mode");
  }
  r.flag("disable_cdf_update");
  bool disableCdf = r.last() && r.last()->numeric != 0;
  if (seq.seqForceScreenContentTools == 2) f.allowSct = r.flag("allow_screen_content_tools");
  else f.allowSct = seq.seqForceScreenContentTools != 0;
  if (f.allowSct) {
    if (seq.seqForceIntegerMv == 2) f.forceIntegerMv = r.flag("force_integer_mv");
    else f.forceIntegerMv = seq.seqForceIntegerMv != 0;
  }
  if (f.intra) f.forceIntegerMv = true;
  if (seq.frameIdNumbersPresent) r.u(idLen, "current_frame_id");
  if (f.frameType == kAv1SwitchFrame) f.sizeOverride = true;
  else if (seq.reducedStillPictureHeader) f.sizeOverride = false;
  else f.sizeOverride = r.flag("frame_size_override_flag");
  if (orderHintBits > 0) r.u(orderHintBits, "order_hint");
  if (f.intra || f.errorRes) f.primaryRef = kAv1PrimaryRefNone;
  else f.primaryRef = int(r.u(3, "primary_ref_frame"));
  if (seq.decoderModelInfoPresent) {
    if (r.flag("buffer_removal_time_present_flag")) {
      for (size_t op = 0; op < seq.operatingPoints.size(); ++op) {
        const Av1OperatingPoint& o = seq.operatingPoints[op];
        if (!o.decoderModelPresent) continue;
        uint32_t idc = o.idc;
        bool inT = (idc >> tid) & 1, inS = (idc >> (sid + 8)) & 1;
        if (idc == 0 || (inT && inS))
          r.u(seq.decoderModelInfo.bufferRemovalTimeLengthMinus1 + 1, idx("buffer_removal_time", int64_t(op)));
      }
    }
  }
  uint32_t refresh = allFrames;
  if (!(f.frameType == kAv1SwitchFrame || (f.frameType == kAv1KeyFrame && f.showFrame))) {
    refresh = r.u(8, "refresh_frame_flags");
    r.last()->value = strf("0x%02X", refresh);
  }
  if (!f.intra || refresh != uint32_t(allFrames)) {
    if (f.errorRes && seq.enableOrderHint)
      for (int i = 0; i < 8; ++i) r.u(orderHintBits, idx("ref_order_hint", i));
  }
  if (f.intra) {
    frameSize(r, seq, f);
    renderSize(r);
    if (f.allowSct && f.upscaledWidth == f.frameWidth) f.allowIntrabc = r.flag("allow_intrabc");
  } else {
    bool shortSig = false;
    if (seq.enableOrderHint) {
      shortSig = r.flag("frame_refs_short_signaling");
      if (shortSig) {
        r.u(3, "last_frame_idx");
        r.u(3, "gold_frame_idx");
      }
    }
    for (int i = 0; i < 7; ++i) {
      if (!shortSig) {
        r.u(3, idx("ref_frame_idx", i));
        r.annotate(av1RefFrameName(i + 1));
      }
      if (seq.frameIdNumbersPresent) r.u(seq.deltaFrameIdLengthMinus2 + 2, idx("delta_frame_id_minus_1", i));
    }
    if (f.sizeOverride && !f.errorRes) {
      Scope fs(r, "frame_size_with_refs()");
      bool found = false;
      for (int i = 0; i < 7; ++i) {
        if (r.flag(idx("found_ref", i))) {
          found = true;
          break;
        }
      }
      if (!found) {
        frameSize(r, seq, f);
        renderSize(r);
      } else {
        if (oracle) {
          f.upscaledWidth = oracle->upscaledWidth;
          f.frameWidth = oracle->upscaledWidth;
          f.frameHeight = oracle->frameHeight;
        } else {
          f.sizeKnown = false;
        }
        superresParams(r, seq, f);
        computeImageSize(f);
      }
    } else {
      frameSize(r, seq, f);
      renderSize(r);
    }
    if (f.forceIntegerMv) f.allowHp = false;
    else f.allowHp = r.flag("allow_high_precision_mv");
    {
      Scope ifs(r, "read_interpolation_filter()");
      if (!r.flag("is_filter_switchable")) r.u(2, "interpolation_filter");
    }
    r.flag("is_motion_mode_switchable");
    if (!(f.errorRes || !seq.enableRefFrameMvs)) r.flag("use_ref_frame_mvs");
  }
  if (oracle) {
    f.frameWidth = oracle->frameWidth;
    f.frameHeight = oracle->frameHeight;
    f.upscaledWidth = oracle->upscaledWidth;
    f.miCols = oracle->miCols;
    f.miRows = oracle->miRows;
    f.sizeKnown = true;
  }
  if (!f.sizeKnown) {
    r.error("frame size comes from a reference frame (pass the Av1Parser frame header to continue)");
    return false;
  }
  r.info("FrameWidth x FrameHeight", strf("%d x %d", f.frameWidth, f.frameHeight));
  if (!(seq.reducedStillPictureHeader || disableCdf)) r.flag("disable_frame_end_update_cdf");
  tileInfo(r, seq, f);
  int baseQ = 0;
  bool deltaZero = true;
  quantizationParams(r, seq, &baseQ, &deltaZero);
  bool segEnabled = false, altQ = false;
  segmentationParams(r, f.primaryRef, &segEnabled, &altQ);
  bool deltaQPresent = false;
  {
    Scope dq(r, "delta_q_params()");
    if (baseQ > 0) {
      deltaQPresent = r.flag("delta_q_present");
      if (deltaQPresent) r.u(2, "delta_q_res");
    }
  }
  if (deltaQPresent) {
    Scope dl(r, "delta_lf_params()");
    if (!f.allowIntrabc && r.flag("delta_lf_present")) {
      r.u(2, "delta_lf_res");
      r.flag("delta_lf_multi");
    }
  }
  if (oracle) {
    f.codedLossless = oracle->codedLossless;
    f.allLossless = oracle->allLossless;
  } else {
    if (segEnabled && altQ) {
      r.info("note", "lossless derivation with segmentation needs the Av1Parser frame header");
    }
    f.codedLossless = baseQ == 0 && deltaZero && !(segEnabled && altQ);
    f.allLossless = f.codedLossless;
  }
  loopFilterParams(r, seq, f);
  cdefParams(r, seq, f);
  lrParams(r, seq, f);
  if (!f.codedLossless) r.flag("tx_mode_select");
  if (!f.intra) f.referenceSelect = r.flag("reference_select");
  bool skipModeAllowed = false;
  if (oracle) {
    skipModeAllowed = oracle->skipModeAllowed;
  } else if (!(f.intra || !f.referenceSelect || !seq.enableOrderHint)) {
    r.error("skip mode derivation needs reference order hints (pass the Av1Parser frame header)");
    return false;
  }
  if (skipModeAllowed) r.flag("skip_mode_present");
  if (!(f.intra || f.errorRes || !seq.enableWarpedMotion)) r.flag("allow_warped_motion");
  r.flag("reduced_tx_set");
  globalMotionParams(r, f);
  filmGrainParams(r, seq, f);
  return true;
}

void tileGroupHeader(TraceReader& r, const FrameState& f, size_t endBit) {
  Scope sc(r, "tile_group_obu()");
  int numTiles = f.tileCols * f.tileRows;
  bool present = false;
  if (numTiles > 1) present = r.flag("tile_start_and_end_present_flag");
  int start = 0, end = numTiles - 1;
  if (numTiles > 1 && present) {
    int bits = f.tileColsLog2 + f.tileRowsLog2;
    start = int(r.u(bits, "tg_start"));
    end = int(r.u(bits, "tg_end"));
  }
  r.byteAlignment("byte_alignment");
  for (int t = start; t <= end && t < 4096 && !r.overrun(); ++t) {
    size_t left = endBit > r.bitPos() ? (endBit - r.bitPos()) / 8 : 0;
    size_t tileSize = left;
    if (t != end) tileSize = size_t(r.le(f.tileSizeBytes, idx("tile_size_minus_1", t))) + 1;
    left = endBit > r.bitPos() ? (endBit - r.bitPos()) / 8 : 0;
    if (tileSize > left) tileSize = left;
    r.skipBits(tileSize * 8, strf("decode_tile( %d ) (not traced)", t));
  }
}

void metadataObu(TraceReader& r, size_t endBit) {
  Scope sc(r, "metadata_obu()");
  uint64_t type = r.leb128("metadata_type");
  r.annotate(av1MetadataTypeName(int(type)));
  if (type == kAv1MetadataHdrCll) {
    r.u(16, "max_cll");
    r.u(16, "max_fall");
  } else if (type == kAv1MetadataHdrMdcv) {
    for (int i = 0; i < 3; ++i) {
      r.u(16, idx("primary_chromaticity_x", i));
      r.u(16, idx("primary_chromaticity_y", i));
    }
    r.u(16, "white_point_chromaticity_x");
    r.u(16, "white_point_chromaticity_y");
    r.u(32, "luminance_max");
    r.u(32, "luminance_min");
  } else if (type == kAv1MetadataItutT35) {
    if (r.u(8, "itu_t_t35_country_code") == 0xFF) r.u(8, "itu_t_t35_country_code_extension_byte");
    if (endBit > r.bitPos()) r.bytes((endBit - r.bitPos()) / 8, "itu_t_t35_payload_bytes");
  } else if (endBit > r.bitPos()) {
    r.bytes((endBit - r.bitPos()) / 8, "metadata payload");
  }
}

}  // namespace

void traceAv1(SyntaxTracer::Context& ctx, const SyntaxUnit& unit, const uint8_t* bytes, size_t size,
              SyntaxElement* root, bool observeOnly, const Av1FrameHeader* oracle) {
  // context: sequence header
  if (unit.kind == SyntaxUnitKind::Av1Obu && unit.type == kAv1ObuSequenceHeader) {
    Av1ObuHeader h;
    size_t hdr = 0;
    size_t ho = unit.headerOffset;
    if (size > ho && parseAv1ObuHeader(bytes + ho, size - ho, &h, &hdr)) {
      size_t payloadSize = h.hasSizeField ? size_t(h.obuSize) : size - ho - hdr;
      if (ho + hdr + payloadSize <= size) {
        Av1SequenceHeader s;
        if (parseAv1SequenceHeaderObu(bytes + ho + hdr, payloadSize, &s)) {
          ctx.av1Seq = s;
          ctx.av1SeqValid = true;
        }
      }
    }
  }
  if (observeOnly || !root) return;
  Rbsp rbsp;
  identity(bytes, size, 0, &rbsp);
  TraceReader r(rbsp, root);
  switch (unit.kind) {
    case SyntaxUnitKind::IvfFileHeader:
      r.bytes(4, "signature", true);
      r.le(2, "version");
      r.le(2, "header_size");
      r.bytes(4, "fourcc", true);
      r.le(2, "width");
      r.le(2, "height");
      r.le(4, "timebase_denominator");
      r.le(4, "timebase_numerator");
      r.le(4, "frame_count");
      if (r.bitsLeft() > 0) r.skipBits(r.bitsLeft(), "unused");
      return;
    case SyntaxUnitKind::IvfFrameHeader:
      r.le(4, "frame_size");
      r.le(4, "timestamp_low");
      r.le(4, "timestamp_high");
      return;
    case SyntaxUnitKind::Av1TemporalUnitSize: r.leb128("temporal_unit_size"); return;
    case SyntaxUnitKind::Av1FrameUnitSize: r.leb128("frame_unit_size"); return;
    default: break;
  }
  if (unit.headerOffset > 0) r.leb128("obu_length");
  int type = 0, tid = 0, sid = 0;
  bool hasSize = false;
  obuHeader(r, &type, &hasSize, &tid, &sid);
  size_t payloadBits = r.bitsLeft();
  if (hasSize) {
    uint64_t sz = r.leb128("obu_size");
    payloadBits = std::min<size_t>(r.bitsLeft(), size_t(sz) * 8);
  }
  size_t payloadStart = r.bitPos();
  size_t endBit = payloadStart + payloadBits;
  bool needTrailing = true;
  switch (type) {
    case kAv1ObuSequenceHeader: {
      Scope sc(r, "sequence_header_obu()");
      traceSequenceHeader(r, ctx);
      break;
    }
    case kAv1ObuTemporalDelimiter: needTrailing = false; break;
    case kAv1ObuFrameHeader:
    case kAv1ObuRedundantFrameHeader:
    case kAv1ObuFrame: {
      if (!ctx.av1SeqValid) {
        r.error("sequence header not available");
        needTrailing = false;
        break;
      }
      FrameState f;
      bool showExisting = false;
      bool ok;
      {
        Scope sc(r, "frame_header_obu()");
        ok = uncompressedHeader(r, ctx.av1Seq, tid, sid, oracle, f, &showExisting);
      }
      if (!ok) {
        needTrailing = false;
        break;
      }
      if (type == kAv1ObuFrame) {
        r.byteAlignment("byte_alignment");
        tileGroupHeader(r, f, endBit);
        needTrailing = false;
      }
      break;
    }
    case kAv1ObuTileGroup: {
      if (!oracle) {
        r.skipBits(payloadBits, "tile_group_obu() (frame header not available)");
        needTrailing = false;
        break;
      }
      FrameState f;
      f.tileCols = oracle->tileInfo.tileCols;
      f.tileRows = oracle->tileInfo.tileRows;
      f.tileColsLog2 = oracle->tileInfo.tileColsLog2;
      f.tileRowsLog2 = oracle->tileInfo.tileRowsLog2;
      f.tileSizeBytes = oracle->tileInfo.tileSizeBytes;
      tileGroupHeader(r, f, endBit);
      needTrailing = false;
      break;
    }
    case kAv1ObuMetadata: metadataObu(r, endBit); break;
    case kAv1ObuPadding:
      if (payloadBits > 0) r.bytes(payloadBits / 8, "obu_padding_byte");
      needTrailing = false;
      break;
    default:
      if (payloadBits > 0) r.skipBits(payloadBits, "obu payload (not traced)");
      needTrailing = false;
      break;
  }
  if (needTrailing && r.bitPos() < endBit && !r.failed()) {
    Scope sc(r, "trailing_bits()");
    r.fixed(1, "trailing_one_bit");
    if (endBit > r.bitPos()) r.skipBits(endBit - r.bitPos(), "trailing_zero_bit");
  }
}

}  // namespace trace
}  // namespace codec
}  // namespace mats
