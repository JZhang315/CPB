#include "mats/codec/Vp9Parser.h"

#include <algorithm>
#include <cstring>

#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

namespace {

constexpr uint32_t kMaxChunkBytes = 64u << 20;   // sanity limit for one IVF frame / packet
constexpr size_t kIvfFrameHeaderBytes = 12;
constexpr int kSegmentationFeatureBits[kVp9SegLvlMax] = {8, 6, 2, 0};
constexpr bool kSegmentationFeatureSigned[kVp9SegLvlMax] = {true, true, false, false};

// su(n): n bit magnitude followed by a sign bit (Section 4.10.6).
int readSu(BitReader& br, int n) {
  int v = int(br.u(n));
  return br.u(1) ? -v : v;
}
int readDeltaQ(BitReader& br) { return br.u(1) ? readSu(br, 4) : 0; }
uint8_t readProb(BitReader& br) { return br.u(1) ? uint8_t(br.u(8)) : uint8_t(255); }

uint32_t rd32be(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

Json intArray(const int* v, int n) {
  Json a = Json::array();
  for (int i = 0; i < n; ++i) a.push_back(Json(v[i]));
  return a;
}

void minMax(int v, int* mn, int* mx) {
  if (*mn < 0 || v < *mn) *mn = v;
  if (*mx < 0 || v > *mx) *mx = v;
}

}  // namespace

// ---------------------------------------------------------------- names

const char* vp9FrameTypeName(int frameType) { return frameType == kVp9KeyFrame ? "KEY_FRAME" : "NON_KEY_FRAME"; }

const char* vp9ColorSpaceName(int cs) {
  switch (cs) {
    case kVp9CsUnknown: return "CS_UNKNOWN";
    case kVp9CsBt601: return "CS_BT_601";
    case kVp9CsBt709: return "CS_BT_709";
    case kVp9CsSmpte170: return "CS_SMPTE_170";
    case kVp9CsSmpte240: return "CS_SMPTE_240";
    case kVp9CsBt2020: return "CS_BT_2020";
    case kVp9CsReserved: return "CS_RESERVED";
    case kVp9CsRgb: return "CS_RGB";
    default: return "invalid";
  }
}

const char* vp9InterpFilterName(int f) {
  switch (f) {
    case kVp9EightTapSmooth: return "EIGHTTAP_SMOOTH";
    case kVp9EightTap: return "EIGHTTAP";
    case kVp9EightTapSharp: return "EIGHTTAP_SHARP";
    case kVp9Bilinear: return "BILINEAR";
    case kVp9Switchable: return "SWITCHABLE";
    default: return "invalid";
  }
}

const char* vp9RefFrameName(int ref) {
  switch (ref) {
    case kVp9IntraFrame: return "INTRA_FRAME";
    case kVp9LastFrame: return "LAST_FRAME";
    case kVp9GoldenFrame: return "GOLDEN_FRAME";
    case kVp9AltrefFrame: return "ALTREF_FRAME";
    default: return "invalid";
  }
}

std::string vp9ProfileName(int profile) {
  switch (profile) {
    case 0: return "Profile 0 (8 bit 4:2:0)";
    case 1: return "Profile 1 (8 bit 4:2:2/4:4:0/4:4:4)";
    case 2: return "Profile 2 (10/12 bit 4:2:0)";
    case 3: return "Profile 3 (10/12 bit 4:2:2/4:4:0/4:4:4)";
    default: return strf("Profile %d (invalid)", profile);
  }
}

// ---------------------------------------------------------------- Json helpers of the header parts

const char* Vp9ColorConfig::chromaFormatName() const {
  if (subsamplingX && subsamplingY) return "4:2:0";
  if (subsamplingX && !subsamplingY) return "4:2:2";
  if (!subsamplingX && subsamplingY) return "4:4:0";
  return "4:4:4";
}

Json Vp9ColorConfig::toJson() const {
  Json j = Json::object();
  j.set("coded", coded);
  j.set("bit_depth", bitDepth);
  j.set("ten_or_twelve_bit", tenOrTwelveBit);
  j.set("color_space", colorSpace);
  j.set("color_space_name", vp9ColorSpaceName(colorSpace));
  j.set("color_range", colorRange);
  j.set("subsampling_x", subsamplingX);
  j.set("subsampling_y", subsamplingY);
  j.set("chroma_format", chromaFormatName());
  return j;
}

Json Vp9LoopFilterParams::toJson() const {
  Json j = Json::object();
  j.set("loop_filter_level", level);
  j.set("loop_filter_sharpness", sharpness);
  j.set("loop_filter_delta_enabled", deltaEnabled);
  j.set("loop_filter_delta_update", deltaUpdate);
  j.set("loop_filter_ref_deltas", intArray(refDeltas, 4));
  j.set("loop_filter_mode_deltas", intArray(modeDeltas, 2));
  return j;
}

Json Vp9QuantizationParams::toJson() const {
  Json j = Json::object();
  j.set("base_q_idx", baseQIdx);
  j.set("delta_q_y_dc", deltaQYDc);
  j.set("delta_q_uv_dc", deltaQUvDc);
  j.set("delta_q_uv_ac", deltaQUvAc);
  j.set("lossless", lossless);
  return j;
}

Json Vp9SegmentationParams::toJson() const {
  Json j = Json::object();
  j.set("segmentation_enabled", enabled);
  if (!enabled) return j;
  j.set("segmentation_update_map", updateMap);
  if (updateMap) {
    Json t = Json::array();
    for (uint8_t p : treeProbs) t.push_back(Json(int(p)));
    j.set("segmentation_tree_probs", t);
    j.set("segmentation_temporal_update", temporalUpdate);
    Json pp = Json::array();
    for (uint8_t p : predProbs) pp.push_back(Json(int(p)));
    j.set("segmentation_pred_prob", pp);
  }
  j.set("segmentation_update_data", updateData);
  j.set("segmentation_abs_or_delta_update", absOrDeltaUpdate);
  static const char* const kFeatureNames[kVp9SegLvlMax] = {"alt_q", "alt_lf", "ref_frame", "skip"};
  Json segs = Json::array();
  for (int i = 0; i < kVp9MaxSegments; ++i) {
    Json s = Json::object();
    for (int f = 0; f < kVp9SegLvlMax; ++f) {
      if (featureEnabled[i][f]) s.set(kFeatureNames[f], featureData[i][f]);
    }
    segs.push_back(s);
  }
  j.set("segments", segs);
  return j;
}

Json Vp9TileInfo::toJson() const {
  Json j = Json::object();
  j.set("mi_cols", miCols);
  j.set("mi_rows", miRows);
  j.set("sb64_cols", sb64Cols);
  j.set("sb64_rows", sb64Rows);
  j.set("min_log2_tile_cols", minLog2TileCols);
  j.set("max_log2_tile_cols", maxLog2TileCols);
  j.set("tile_cols_log2", tileColsLog2);
  j.set("tile_rows_log2", tileRowsLog2);
  j.set("tile_cols", tileCols());
  j.set("tile_rows", tileRows());
  return j;
}

const char* Vp9FrameHeader::typeName() const {
  if (showExistingFrame) return "SHOW_EXISTING";
  if (frameType == kVp9KeyFrame) return "KEY_FRAME";
  if (intraOnly) return "INTRA_ONLY";
  return "INTER";
}

Json Vp9FrameHeader::toJson() const {
  Json j = Json::object();
  j.set("valid", valid);
  if (!error.empty()) j.set("error", error);
  if (!warnings.empty()) {
    Json w = Json::array();
    for (const auto& s : warnings) w.push_back(Json(s));
    j.set("warnings", w);
  }
  j.set("frame_marker", frameMarker);
  j.set("profile", profile);
  j.set("show_existing_frame", showExistingFrame);
  if (showExistingFrame) {
    j.set("frame_to_show_map_idx", frameToShowMapIdx);
    j.set("frame_size_bytes", Json(double(frameSizeBytes)));
    return j;
  }
  j.set("frame_type", frameType);
  j.set("frame_type_name", typeName());
  j.set("show_frame", showFrame);
  j.set("error_resilient_mode", errorResilientMode);
  if (frameType != kVp9KeyFrame) {
    j.set("intra_only", intraOnly);
    j.set("reset_frame_context", resetFrameContext);
  }
  j.set("refresh_frame_flags", refreshFrameFlags);
  if (!frameIsIntra()) {
    Json refs = Json::array();
    for (int i = 0; i < kVp9RefsPerFrame; ++i) {
      Json r = Json::object();
      r.set("ref_frame", vp9RefFrameName(kVp9LastFrame + i));
      r.set("ref_frame_idx", refFrameIdx[i]);
      r.set("ref_frame_sign_bias", refFrameSignBias[kVp9LastFrame + i]);
      refs.push_back(r);
    }
    j.set("refs", refs);
    j.set("size_from_ref", sizeFromRef);
    j.set("allow_high_precision_mv", allowHighPrecisionMv);
    j.set("interp_filter", interpFilter);
    j.set("interp_filter_name", vp9InterpFilterName(interpFilter));
  }
  j.set("frame_width", frameWidth);
  j.set("frame_height", frameHeight);
  j.set("render_and_frame_size_different", renderAndFrameSizeDifferent);
  j.set("render_width", renderWidth);
  j.set("render_height", renderHeight);
  j.set("color_config", color.toJson());
  j.set("refresh_frame_context", refreshFrameContext);
  j.set("frame_parallel_decoding_mode", frameParallelDecodingMode);
  j.set("frame_context_idx", frameContextIdx);
  j.set("loop_filter_params", loopFilter.toJson());
  j.set("quantization_params", quant.toJson());
  j.set("segmentation_params", segmentation.toJson());
  j.set("tile_info", tileInfo.toJson());
  j.set("header_size_in_bytes", headerSizeInBytes);
  j.set("uncompressed_header_bytes", uncompressedHeaderBytes);
  j.set("frame_size_bytes", Json(double(frameSizeBytes)));
  j.set("tile_data_bytes", Json(double(tileDataBytes)));
  Json ts = Json::array();
  for (uint32_t s : tileSizes) ts.push_back(Json(s));
  j.set("tile_sizes", ts);
  return j;
}

Json Vp9RefSlot::toJson() const {
  Json j = Json::object();
  j.set("valid", valid);
  if (!valid) return j;
  j.set("decode_index", Json(double(decodeIndex)));
  j.set("frame_type", frameType == kVp9KeyFrame ? "KEY_FRAME" : (intraOnly ? "INTRA_ONLY" : "INTER"));
  j.set("width", width);
  j.set("height", height);
  j.set("bit_depth", bitDepth);
  j.set("subsampling_x", subsamplingX);
  j.set("subsampling_y", subsamplingY);
  j.set("base_q_idx", baseQIdx);
  j.set("shown", shown);
  return j;
}

Json Vp9SuperframeIndex::toJson() const {
  Json j = Json::object();
  j.set("present", present);
  j.set("valid", valid);
  j.set("frames_in_superframe", framesInSuperframe);
  j.set("bytes_per_framesize", bytesPerFrameSize);
  j.set("index_bytes", Json(double(indexBytes)));
  Json s = Json::array();
  for (uint32_t v : frameSizes) s.push_back(Json(v));
  j.set("frame_sizes", s);
  if (!error.empty()) j.set("error", error);
  return j;
}

// ---------------------------------------------------------------- superframe index / probing

bool parseVp9SuperframeIndex(const uint8_t* data, size_t size, Vp9SuperframeIndex* out) {
  Vp9SuperframeIndex tmp;
  Vp9SuperframeIndex& sfi = out ? *out : tmp;
  sfi = Vp9SuperframeIndex();
  if (!data || size < 2) return false;
  uint8_t marker = data[size - 1];
  if ((marker & 0xE0) != 0xC0) return false;            // superframe_marker '110'
  int frames = (marker & 0x07) + 1;
  int mag = ((marker >> 3) & 0x03) + 1;
  size_t indexBytes = 2 + size_t(mag) * size_t(frames);
  if (size < indexBytes) return false;
  if (data[size - indexBytes] != marker) return false;  // both ends of the index must carry the marker
  sfi.present = true;
  sfi.framesInSuperframe = frames;
  sfi.bytesPerFrameSize = mag;
  sfi.indexBytes = indexBytes;
  const uint8_t* p = data + size - indexBytes + 1;
  uint64_t total = 0;
  for (int i = 0; i < frames; ++i) {
    uint32_t v = 0;
    for (int b = 0; b < mag; ++b) v |= uint32_t(p[b]) << (8 * b);  // little endian
    p += mag;
    sfi.frameSizes.push_back(v);
    total += v;
  }
  uint64_t payload = uint64_t(size - indexBytes);
  if (total > payload) {
    sfi.error = strf("superframe frame sizes (%llu bytes) exceed the chunk payload (%llu bytes)",
                     static_cast<unsigned long long>(total), static_cast<unsigned long long>(payload));
  } else if (total < payload) {
    sfi.error = strf("%llu bytes between the last frame and the superframe index",
                     static_cast<unsigned long long>(payload - total));
  } else {
    sfi.valid = true;
  }
  return true;
}

namespace {
// 2 = key frame / intra-only frame with valid sync code, 1 = plausible frame marker only, 0 = not VP9.
int probeSingleFrame(const uint8_t* d, size_t n) {
  if (n < 1) return 0;
  BitReader br(d, n);
  if (br.u(2) != 2) return 0;
  int low = int(br.u(1));
  int high = int(br.u(1));
  int profile = (high << 1) | low;
  if (profile == 3 && br.u(1) != 0) return 0;
  if (br.u(1)) {  // show_existing_frame
    br.u(3);
    return n <= 2 ? 1 : 0;   // show-existing frames are one byte
  }
  int frameType = int(br.u(1));
  int showFrame = int(br.u(1));
  int errorRes = int(br.u(1));
  bool sync = false;
  if (frameType == kVp9KeyFrame) {
    sync = true;
  } else {
    int intraOnly = showFrame ? 0 : int(br.u(1));
    if (!errorRes) br.u(2);
    sync = intraOnly != 0;
  }
  if (sync) {
    if (br.u(8) != 0x49 || br.u(8) != 0x83 || br.u(8) != 0x42) return 0;
    return br.overrun() ? 0 : 2;
  }
  return 1;
}
}  // namespace

int vp9ProbeFrame(const uint8_t* data, size_t size) {
  if (!data || size < 4) return 0;
  Vp9SuperframeIndex sfi;
  if (parseVp9SuperframeIndex(data, size, &sfi)) {
    if (!sfi.valid) return 0;
    size_t pos = 0;
    int best = 0;
    for (uint32_t s : sfi.frameSizes) {
      if (s == 0) return 0;
      int r = probeSingleFrame(data + pos, s);
      if (r == 0) return 0;
      best = std::max(best, r);
      pos += s;
    }
    return 2 + best;  // consistent superframe index: strong evidence
  }
  return probeSingleFrame(data, size) == 2 ? 2 : 0;
}

// ---------------------------------------------------------------- parser

Vp9Parser::Vp9Parser() = default;

void Vp9Parser::reset() {
  StreamFormat fixed = fixedFormat_;
  *this = Vp9Parser();
  fixedFormat_ = fixed;
  format_ = fixed;
}

void Vp9Parser::setFormat(StreamFormat f) {
  if (f != StreamFormat::Ivf && f != StreamFormat::Vp9Raw) f = StreamFormat::Unknown;
  fixedFormat_ = f;
  format_ = f;
}

void Vp9Parser::error(const std::string& msg) {
  ++errors_;
  lastError_ = msg;
}

void Vp9Parser::detectFormat() {
  static const char kSig[4] = {'D', 'K', 'I', 'F'};
  size_t n = std::min<size_t>(buf_.size(), 4);
  if (std::memcmp(buf_.data(), kSig, n) == 0) {
    if (n == 4) format_ = StreamFormat::Ivf;  // else: wait for more bytes
    return;
  }
  format_ = StreamFormat::Vp9Raw;
}

void Vp9Parser::feed(const uint8_t* data, size_t size) { feedChunk(data, size, INT64_MIN); }

void Vp9Parser::feedChunk(const uint8_t* data, size_t size, int64_t pts) {
  if (!data || size == 0) return;
  if (format_ == StreamFormat::Unknown) {
    buf_.insert(buf_.end(), data, data + size);
    fed_ += int64_t(size);
    detectFormat();
    if (format_ == StreamFormat::Unknown) return;
    if (format_ == StreamFormat::Vp9Raw) {
      std::vector<uint8_t> chunk;
      chunk.swap(buf_);
      int64_t off = bufOffset_;
      bufOffset_ += int64_t(chunk.size());
      processChunk(chunk.data(), chunk.size(), off, -1, 0, pts);
      return;
    }
    processIvf(false);
    return;
  }
  fed_ += int64_t(size);
  if (format_ == StreamFormat::Vp9Raw) {
    int64_t off = bufOffset_;
    bufOffset_ += int64_t(size);
    processChunk(data, size, off, -1, 0, pts);
    return;
  }
  buf_.insert(buf_.end(), data, data + size);
  processIvf(false);
}

void Vp9Parser::flush() {
  if (format_ == StreamFormat::Unknown && !buf_.empty()) {
    // fewer than 4 bytes that look like the start of "DKIF": treat as a raw chunk
    format_ = StreamFormat::Vp9Raw;
    std::vector<uint8_t> chunk;
    chunk.swap(buf_);
    int64_t off = bufOffset_;
    bufOffset_ += int64_t(chunk.size());
    processChunk(chunk.data(), chunk.size(), off, -1, 0, INT64_MIN);
    return;
  }
  if (format_ == StreamFormat::Ivf) processIvf(true);
}

void Vp9Parser::processIvf(bool flushing) {
  size_t pos = 0;
  const uint8_t* d = buf_.data();
  size_t n = buf_.size();
  if (!ivfHeaderDone_) {
    if (n < 32) {
      if (!flushing) return;
      error("truncated IVF file header");
      bufOffset_ += int64_t(n);
      buf_.clear();
      return;
    }
    IvfFileHeader h;
    if (!parseIvfFileHeader(d, n, &h)) {
      error("invalid IVF file header");
      h.headerSize = 32;
    }
    if (h.codecFourcc != "VP90") error("IVF codec fourcc is '" + printableText(d + 8, 4) + "', expected 'VP90'");
    size_t hs = size_t(h.headerSize >= 32 ? h.headerSize : 32);
    if (hs > n) {
      if (!flushing) return;
      hs = n;
    }
    ivf_ = h;
    ivfHeaderDone_ = true;
    pendingOverheadOffset_ = bufOffset_;
    pendingOverheadBytes_ = int64_t(hs);
    pos = hs;
  }
  while (pos + kIvfFrameHeaderBytes <= n) {
    uint32_t frameSize = rd32le(d + pos);
    int64_t pts = int64_t(rd64le(d + pos + 4));
    if (frameSize > kMaxChunkBytes) {
      error(strf("IVF frame size %u too large - stream truncated or corrupt", unsigned(frameSize)));
      pos = n;
      break;
    }
    if (pos + kIvfFrameHeaderBytes + frameSize > n) {
      if (!flushing) break;
      error("truncated IVF frame at end of stream");
      pos = n;
      break;
    }
    int64_t hdrOff = bufOffset_ + int64_t(pos);
    if (lastPts_ != INT64_MIN && pts > lastPts_) {
      // unsigned difference: corrupt timestamps must not overflow; implausible gaps are ignored
      uint64_t delta = uint64_t(pts) - uint64_t(lastPts_);
      if (delta <= (uint64_t(1) << 32) && (minPtsDelta_ == 0 || int64_t(delta) < minPtsDelta_)) minPtsDelta_ = int64_t(delta);
    }
    lastPts_ = pts;
    processChunk(d + pos + kIvfFrameHeaderBytes, frameSize, hdrOff + int64_t(kIvfFrameHeaderBytes), hdrOff,
                 int64_t(kIvfFrameHeaderBytes), pts);
    pos += kIvfFrameHeaderBytes + frameSize;
  }
  if (flushing && pos < n) {
    error(strf("%zu trailing bytes after the last IVF frame", n - pos));
    pos = n;
  }
  if (pos > 0) {
    buf_.erase(buf_.begin(), buf_.begin() + std::ptrdiff_t(pos));
    bufOffset_ += int64_t(pos);
  }
}

void Vp9Parser::setupPastIndependence() {
  for (int i = 0; i < kVp9MaxSegments; ++i) {
    for (int j = 0; j < kVp9SegLvlMax; ++j) {
      segmentation_.featureEnabled[i][j] = false;
      segmentation_.featureData[i][j] = 0;
    }
  }
  segmentation_.absOrDeltaUpdate = false;
  loopFilter_.deltaEnabled = true;
  loopFilter_.refDeltas[kVp9IntraFrame] = 1;
  loopFilter_.refDeltas[kVp9LastFrame] = 0;
  loopFilter_.refDeltas[kVp9GoldenFrame] = -1;
  loopFilter_.refDeltas[kVp9AltrefFrame] = -1;
  loopFilter_.modeDeltas[0] = 0;
  loopFilter_.modeDeltas[1] = 0;
}

// uncompressed_header() + trailing_bits() (Section 6.2).
bool Vp9Parser::parseUncompressedHeader(const uint8_t* d, size_t n, Vp9FrameHeader* fh) {
  BitReader br(d, n);
  fh->frameMarker = int(br.u(2));
  if (fh->frameMarker != 2) {
    fh->error = strf("invalid frame_marker %d (expected 2)", fh->frameMarker);
    return false;
  }
  int low = int(br.u(1));
  int high = int(br.u(1));
  fh->profile = (high << 1) | low;
  if (fh->profile == 3 && br.u(1) != 0) fh->warnings.push_back("reserved_zero bit after profile is 1");
  fh->showExistingFrame = br.u(1) != 0;
  if (fh->showExistingFrame) {
    fh->frameToShowMapIdx = int(br.u(3));
    fh->refreshFrameFlags = 0;
    fh->headerSizeInBytes = 0;
    fh->showFrame = true;
    fh->loopFilter.level = 0;
    if (br.overrun()) {
      fh->error = "truncated show_existing_frame header";
      return false;
    }
    fh->uncompressedHeaderBits = int(br.bitPos());
    fh->uncompressedHeaderBytes = int((br.bitPos() + 7) / 8);
    const Vp9RefSlot& slot = refs_[fh->frameToShowMapIdx];
    fh->frameWidth = slot.width;
    fh->frameHeight = slot.height;
    fh->renderWidth = slot.width;
    fh->renderHeight = slot.height;
    if (!slot.valid) fh->warnings.push_back(strf("show_existing_frame of empty reference slot %d", fh->frameToShowMapIdx));
    return true;
  }
  fh->frameType = int(br.u(1));
  fh->showFrame = br.u(1) != 0;
  fh->errorResilientMode = br.u(1) != 0;
  fh->color = color_;
  fh->color.coded = false;

  auto readSyncCode = [&](void) -> bool {
    uint32_t b0 = br.u(8), b1 = br.u(8), b2 = br.u(8);
    if (b0 != 0x49 || b1 != 0x83 || b2 != 0x42) {
      fh->error = strf("invalid frame_sync_code %02X %02X %02X (expected 49 83 42)", unsigned(b0), unsigned(b1), unsigned(b2));
      return false;
    }
    return true;
  };
  auto readColorConfig = [&](void) {
    Vp9ColorConfig& c = fh->color;
    c.coded = true;
    if (fh->profile >= 2) {
      c.tenOrTwelveBit = br.u(1) != 0;
      c.bitDepth = c.tenOrTwelveBit ? 12 : 10;
    } else {
      c.tenOrTwelveBit = false;
      c.bitDepth = 8;
    }
    c.colorSpace = int(br.u(3));
    c.reservedZero = false;
    if (c.colorSpace != kVp9CsRgb) {
      c.colorRange = int(br.u(1));
      if (fh->profile == 1 || fh->profile == 3) {
        c.subsamplingX = int(br.u(1));
        c.subsamplingY = int(br.u(1));
        c.reservedZero = br.u(1) != 0;
        if (c.subsamplingX == 1 && c.subsamplingY == 1)
          fh->warnings.push_back("4:2:0 subsampling signalled in profile 1/3 (requires profile 0/2)");
      } else {
        c.subsamplingX = 1;
        c.subsamplingY = 1;
      }
    } else {
      c.colorRange = 1;
      if (fh->profile == 1 || fh->profile == 3) {
        c.subsamplingX = 0;
        c.subsamplingY = 0;
        c.reservedZero = br.u(1) != 0;
      } else {
        fh->warnings.push_back("CS_RGB requires profile 1 or 3");
      }
    }
    if (c.reservedZero) fh->warnings.push_back("reserved_zero bit in color_config is 1");
  };
  auto readFrameSize = [&](void) {
    fh->frameWidth = int(br.u(16)) + 1;
    fh->frameHeight = int(br.u(16)) + 1;
  };
  auto readRenderSize = [&](void) {
    fh->renderAndFrameSizeDifferent = br.u(1) != 0;
    if (fh->renderAndFrameSizeDifferent) {
      fh->renderWidth = int(br.u(16)) + 1;
      fh->renderHeight = int(br.u(16)) + 1;
    } else {
      fh->renderWidth = fh->frameWidth;
      fh->renderHeight = fh->frameHeight;
    }
  };

  if (fh->frameType == kVp9KeyFrame) {
    if (!readSyncCode()) return false;
    readColorConfig();
    readFrameSize();
    readRenderSize();
    fh->refreshFrameFlags = 0xFF;
  } else {
    fh->intraOnly = fh->showFrame ? false : (br.u(1) != 0);
    fh->resetFrameContext = fh->errorResilientMode ? 0 : int(br.u(2));
    if (fh->intraOnly) {
      if (!readSyncCode()) return false;
      if (fh->profile > 0) {
        readColorConfig();
      } else {
        fh->color.coded = false;
        fh->color.tenOrTwelveBit = false;
        fh->color.bitDepth = 8;
        fh->color.colorSpace = kVp9CsBt601;
        fh->color.subsamplingX = 1;
        fh->color.subsamplingY = 1;
      }
      fh->refreshFrameFlags = int(br.u(8));
      readFrameSize();
      readRenderSize();
    } else {
      fh->refreshFrameFlags = int(br.u(8));
      for (int i = 0; i < kVp9RefsPerFrame; ++i) {
        fh->refFrameIdx[i] = int(br.u(3));
        fh->refFrameSignBias[kVp9LastFrame + i] = br.u(1) != 0;
      }
      // frame_size_with_refs()
      for (int i = 0; i < kVp9RefsPerFrame; ++i) {
        if (br.u(1)) {
          fh->sizeFromRef = i;
          const Vp9RefSlot& slot = refs_[fh->refFrameIdx[i]];
          fh->frameWidth = slot.width;
          fh->frameHeight = slot.height;
          if (!slot.valid) {
            fh->error = strf("frame size taken from empty reference slot %d (%s)", fh->refFrameIdx[i], vp9RefFrameName(kVp9LastFrame + i));
            return false;
          }
          break;
        }
      }
      if (fh->sizeFromRef < 0) readFrameSize();
      readRenderSize();
      fh->allowHighPrecisionMv = br.u(1) != 0;
      // read_interpolation_filter(): literal_to_type = {EIGHTTAP_SMOOTH, EIGHTTAP, EIGHTTAP_SHARP, BILINEAR}
      if (br.u(1)) {
        fh->interpFilter = kVp9Switchable;
      } else {
        static const int kLiteralToType[4] = {kVp9EightTapSmooth, kVp9EightTap, kVp9EightTapSharp, kVp9Bilinear};
        fh->interpFilter = kLiteralToType[br.u(2) & 3];
      }
      // reference conformance (Section 7.2): valid slots, matching bit depth / subsampling, scaling limits
      for (int i = 0; i < kVp9RefsPerFrame; ++i) {
        const Vp9RefSlot& slot = refs_[fh->refFrameIdx[i]];
        const char* name = vp9RefFrameName(kVp9LastFrame + i);
        if (!slot.valid) {
          fh->warnings.push_back(strf("%s refers to empty reference slot %d", name, fh->refFrameIdx[i]));
          continue;
        }
        if (slot.bitDepth != fh->color.bitDepth || slot.subsamplingX != fh->color.subsamplingX || slot.subsamplingY != fh->color.subsamplingY)
          fh->warnings.push_back(strf("%s (slot %d) has a different bit depth / subsampling", name, fh->refFrameIdx[i]));
        if (2 * fh->frameWidth < slot.width || 2 * fh->frameHeight < slot.height || fh->frameWidth > 16 * slot.width ||
            fh->frameHeight > 16 * slot.height)
          fh->warnings.push_back(strf("%s (slot %d, %dx%d) violates the reference scaling limits", name, fh->refFrameIdx[i], slot.width, slot.height));
      }
    }
  }
  if (!fh->errorResilientMode) {
    fh->refreshFrameContext = br.u(1) != 0;
    fh->frameParallelDecodingMode = br.u(1) != 0;
  } else {
    fh->refreshFrameContext = false;
    fh->frameParallelDecodingMode = true;
  }
  fh->frameContextIdx = int(br.u(2));
  if (fh->frameIsIntra() || fh->errorResilientMode) setupPastIndependence();

  // loop_filter_params()
  {
    Vp9LoopFilterParams& lf = loopFilter_;
    lf.level = int(br.u(6));
    lf.sharpness = int(br.u(3));
    lf.deltaEnabled = br.u(1) != 0;
    lf.deltaUpdate = false;
    for (bool& b : lf.updateRefDelta) b = false;
    for (bool& b : lf.updateModeDelta) b = false;
    if (lf.deltaEnabled) {
      lf.deltaUpdate = br.u(1) != 0;
      if (lf.deltaUpdate) {
        for (int i = 0; i < 4; ++i) {
          lf.updateRefDelta[i] = br.u(1) != 0;
          if (lf.updateRefDelta[i]) lf.refDeltas[i] = readSu(br, 6);
        }
        for (int i = 0; i < 2; ++i) {
          lf.updateModeDelta[i] = br.u(1) != 0;
          if (lf.updateModeDelta[i]) lf.modeDeltas[i] = readSu(br, 6);
        }
      }
    }
    fh->loopFilter = lf;
  }
  // quantization_params()
  {
    Vp9QuantizationParams& q = fh->quant;
    q.baseQIdx = int(br.u(8));
    q.deltaQYDc = readDeltaQ(br);
    q.deltaQUvDc = readDeltaQ(br);
    q.deltaQUvAc = readDeltaQ(br);
    q.lossless = q.baseQIdx == 0 && q.deltaQYDc == 0 && q.deltaQUvDc == 0 && q.deltaQUvAc == 0;
  }
  // segmentation_params()
  {
    Vp9SegmentationParams& s = segmentation_;
    s.enabled = br.u(1) != 0;
    s.updateMap = false;
    s.temporalUpdate = false;
    s.updateData = false;
    if (s.enabled) {
      s.updateMap = br.u(1) != 0;
      if (s.updateMap) {
        for (uint8_t& p : s.treeProbs) p = readProb(br);
        s.temporalUpdate = br.u(1) != 0;
        for (uint8_t& p : s.predProbs) p = s.temporalUpdate ? readProb(br) : uint8_t(255);
      }
      s.updateData = br.u(1) != 0;
      if (s.updateData) {
        s.absOrDeltaUpdate = br.u(1) != 0;
        for (int i = 0; i < kVp9MaxSegments; ++i) {
          for (int j = 0; j < kVp9SegLvlMax; ++j) {
            int value = 0;
            bool enabled = br.u(1) != 0;
            s.featureEnabled[i][j] = enabled;
            if (enabled) {
              value = int(br.u(kSegmentationFeatureBits[j]));
              if (kSegmentationFeatureSigned[j] && br.u(1)) value = -value;
            }
            s.featureData[i][j] = value;
          }
        }
      }
    }
    fh->segmentation = s;
  }
  // tile_info()
  {
    Vp9TileInfo& t = fh->tileInfo;
    t.miCols = (fh->frameWidth + 7) >> 3;
    t.miRows = (fh->frameHeight + 7) >> 3;
    t.sb64Cols = (t.miCols + 7) >> 3;
    t.sb64Rows = (t.miRows + 7) >> 3;
    int minLog2 = 0;
    while ((kVp9MaxTileWidthB64 << minLog2) < t.sb64Cols) ++minLog2;
    int maxLog2 = 1;
    while ((t.sb64Cols >> maxLog2) >= kVp9MinTileWidthB64) ++maxLog2;
    --maxLog2;
    t.minLog2TileCols = minLog2;
    t.maxLog2TileCols = maxLog2;
    t.tileColsLog2 = minLog2;
    while (t.tileColsLog2 < maxLog2) {
      if (br.u(1)) ++t.tileColsLog2;
      else break;
    }
    t.tileRowsLog2 = int(br.u(1));
    if (t.tileRowsLog2) t.tileRowsLog2 += int(br.u(1));
  }
  fh->headerSizeInBytes = int(br.u(16));
  if (br.overrun()) {
    fh->error = "truncated uncompressed header";
    return false;
  }
  fh->uncompressedHeaderBits = int(br.bitPos());
  // trailing_bits(): zero bits up to the byte boundary
  if (br.bitPos() & 7) {
    int pad = 8 - int(br.bitPos() & 7);
    if (br.u(pad) != 0) fh->warnings.push_back("non-zero trailing_bits after the uncompressed header");
  }
  fh->uncompressedHeaderBytes = int(br.bytePos());
  if (fh->headerSizeInBytes == 0) {
    fh->error = "header_size_in_bytes is 0 (compressed header missing)";
    return false;
  }
  return true;
}

// frame(sz): uncompressed header, compressed header (skipped), tile sizes.
void Vp9Parser::parseFrame(const uint8_t* d, size_t n, Vp9FrameHeader* fh) {
  fh->frameSizeBytes = int64_t(n);
  if (!parseUncompressedHeader(d, n, fh)) return;
  if (fh->showExistingFrame) {
    fh->valid = true;
    return;
  }
  size_t pos = size_t(fh->uncompressedHeaderBytes);
  if (pos + size_t(fh->headerSizeInBytes) > n) {
    fh->error = strf("compressed header (%d bytes) exceeds the frame size (%zu bytes)", fh->headerSizeInBytes, n);
    return;
  }
  fh->valid = true;   // all header syntax is available; tile size problems are reported as warnings
  pos += size_t(fh->headerSizeInBytes);
  fh->tileDataBytes = int64_t(n - pos);
  const int cols = fh->tileInfo.tileCols();
  const int rows = fh->tileInfo.tileRows();
  for (int r = 0; r < rows; ++r) {
    for (int c = 0; c < cols; ++c) {
      bool lastTile = (r == rows - 1) && (c == cols - 1);
      uint32_t tileSize = 0;
      if (lastTile) {
        tileSize = uint32_t(n - pos);
      } else {
        if (pos + 4 > n) {
          fh->warnings.push_back(strf("tile size marker of tile %d/%d beyond the end of the frame", r, c));
          return;
        }
        tileSize = rd32be(d + pos);
        pos += 4;
        if (tileSize > n - pos) {
          fh->warnings.push_back(strf("tile %d/%d size %u exceeds the frame", r, c, unsigned(tileSize)));
          return;
        }
      }
      if (tileSize == 0) fh->warnings.push_back(strf("tile %d/%d is empty", r, c));
      fh->tileSizes.push_back(tileSize);
      pos += tileSize;
    }
  }
}

void Vp9Parser::processChunk(const uint8_t* d, size_t n, int64_t streamOffset, int64_t overheadOffset, int64_t overheadBytes, int64_t pts) {
  const int64_t chunkIndex = chunkCount_++;
  // bytes that precede this chunk and are attributed to its first frame (IVF file header, IVF frame header)
  int64_t preOffset = streamOffset;
  int64_t preBytes = 0;
  if (pendingOverheadBytes_ > 0) {
    preOffset = pendingOverheadOffset_;
    preBytes += pendingOverheadBytes_;
  }
  if (overheadBytes > 0) {
    if (preBytes == 0) preOffset = overheadOffset;
    preBytes += overheadBytes;
  }
  pendingOverheadBytes_ = 0;
  pendingOverheadOffset_ = -1;

  struct Part {
    size_t offset;
    size_t size;
  };
  std::vector<Part> parts;
  Vp9SuperframeIndex sfi;
  std::string chunkError;
  size_t trailerBytes = 0;   // superframe index + unused bytes attributed to the last frame
  if (n == 0) {
    error(strf("empty VP9 frame (chunk %lld)", static_cast<long long>(chunkIndex)));
    pendingOverheadOffset_ = preOffset;
    pendingOverheadBytes_ = preBytes;
    return;
  }
  if (parseVp9SuperframeIndex(d, n, &sfi)) {
    ++superframeCount_;
    if (!sfi.valid) chunkError = sfi.error;
    size_t pos = 0;
    size_t payload = n - sfi.indexBytes;
    for (uint32_t s : sfi.frameSizes) {
      if (s == 0) {
        if (chunkError.empty()) chunkError = "zero sized frame in superframe index";
        continue;
      }
      if (pos + s > payload) break;
      parts.push_back(Part{pos, s});
      pos += s;
    }
    trailerBytes = n - pos;
    if (parts.empty()) {
      // unusable index: parse the chunk as one frame
      parts.push_back(Part{0, payload});
      trailerBytes = sfi.indexBytes;
    }
  } else {
    parts.push_back(Part{0, n});
  }
  if (!chunkError.empty()) error(strf("chunk %lld: %s", static_cast<long long>(chunkIndex), chunkError.c_str()));

  // the container timestamp belongs to the shown frame of the chunk (last shown frame of a superframe)
  for (size_t k = 0; k < parts.size(); ++k) {
    const Part& part = parts[k];
    Vp9Picture pic;
    Vp9FrameHeader& fh = pic.header;
    parseFrame(d + part.offset, part.size, &fh);
    const int64_t decodeIndex = frameCount_++;
    pic.chunkIndex = chunkIndex;
    pic.frameInChunk = int(k);
    pic.framesInChunk = int(parts.size());
    pic.inSuperframe = sfi.present;
    PictureInfo& info = pic.info;
    info.byteOffset = streamOffset + int64_t(part.offset);
    info.sizeBytes = int64_t(part.size);
    if (k == 0 && preBytes > 0) {
      info.byteOffset = preOffset;
      info.sizeBytes += preBytes;
    }
    if (k + 1 == parts.size()) info.sizeBytes += int64_t(trailerBytes);
    info.nalCount = 1;
    if (k == 0 && !chunkError.empty()) {
      ++info.parseErrors;
      info.lastError = chunkError;
    }
    if (!fh.error.empty()) {
      ++info.parseErrors;
      info.lastError = fh.error;
      error(strf("frame %lld: %s", static_cast<long long>(decodeIndex), fh.error.c_str()));
    }
    for (const auto& w : fh.warnings) {
      ++info.parseErrors;
      info.lastError = w;
      error(strf("frame %lld: %s", static_cast<long long>(decodeIndex), w.c_str()));
    }
    if (info.parseErrors > 0) info.flags |= kPicParseError;
    profilesSeen_ |= (fh.frameMarker == 2) ? (1 << (fh.profile & 3)) : 0;

    if (fh.showExistingFrame && fh.error.empty()) {
      const Vp9RefSlot& slot = refs_[fh.frameToShowMapIdx];
      ++showExistingCount_;
      info.flags |= kPicShowExisting;
      info.type = slot.valid ? ((slot.frameType == kVp9KeyFrame || slot.intraOnly) ? mats::PictureType::I : mats::PictureType::P)
                             : mats::PictureType::Unknown;
      info.isReference = false;
      info.isShown = true;
      info.width = slot.width;
      info.height = slot.height;
      info.codecTypeName = strf("SHOW_EXISTING (slot %d)", fh.frameToShowMapIdx);
    } else if (fh.valid) {
      if (fh.frameType == kVp9KeyFrame) {
        info.type = mats::PictureType::I;
        info.flags |= kPicKeyFrame | kPicClosedGopStart;
        info.isKeyFrame = true;
        info.isIrap = true;
        ++keyCount_;
      } else if (fh.intraOnly) {
        info.type = mats::PictureType::I;
        info.flags |= kPicIntraOnly;
        ++intraOnlyCount_;
      } else {
        info.type = mats::PictureType::P;
      }
      if (fh.errorResilientMode) {
        info.flags |= kPicErrorResilient;
        ++errorResilientCount_;
      }
      info.isShown = fh.showFrame;
      if (!fh.showFrame) info.flags |= kPicHidden;
      info.isReference = fh.refreshFrameFlags != 0;
      info.width = fh.frameWidth;
      info.height = fh.frameHeight;
      info.qpMin = info.qpMax = fh.quant.baseQIdx;
      info.qpAvg = double(fh.quant.baseQIdx);
      info.tileCount = fh.tileInfo.tileCols() * fh.tileInfo.tileRows();
      info.sliceCount = info.tileCount;
      info.codecTypeName = fh.typeName();
      // statistics
      minMax(fh.quant.baseQIdx, &qMin_, &qMax_);
      minMax(fh.loopFilter.level, &lfMin_, &lfMax_);
      maxTileCols_ = std::max(maxTileCols_, fh.tileInfo.tileCols());
      maxTileRows_ = std::max(maxTileRows_, fh.tileInfo.tileRows());
      if (fh.segmentation.enabled) usedSegmentation_ = true;
      if (fh.quant.lossless) usedLossless_ = true;
      if (!fh.frameIsIntra() && fh.interpFilter == kVp9Switchable) usedSwitchableFilter_ = true;
      if (fh.frameParallelDecodingMode) usedFrameParallel_ = true;
      // persistent colour state + reference update process (Section 8.10)
      color_ = fh.color;
      lastWidth_ = fh.frameWidth;
      lastHeight_ = fh.frameHeight;
      for (int i = 0; i < kVp9NumRefFrames; ++i) {
        if (!((fh.refreshFrameFlags >> i) & 1)) continue;
        Vp9RefSlot& slot = refs_[i];
        slot.valid = true;
        slot.decodeIndex = decodeIndex;
        slot.frameType = fh.frameType;
        slot.intraOnly = fh.intraOnly;
        slot.width = fh.frameWidth;
        slot.height = fh.frameHeight;
        slot.bitDepth = fh.color.bitDepth;
        slot.subsamplingX = fh.color.subsamplingX;
        slot.subsamplingY = fh.color.subsamplingY;
        slot.baseQIdx = fh.quant.baseQIdx;
        slot.shown = fh.showFrame;
      }
      if (fh.frameType == kVp9KeyFrame) {
        lastKey_ = fh;
        haveKey_ = true;
      }
    } else {
      info.type = mats::PictureType::Unknown;
      info.isReference = false;
      info.codecTypeName = "INVALID";
    }
    if (info.isShown) {
      info.displayIndex = shownCount_++;
      // container timestamp: attached to the shown frame (a superframe carries one shown frame)
      if (pts != INT64_MIN) {
        info.pts = pts;
        pic.containerPts = pts;
      }
    } else {
      ++hiddenCount_;
      info.displayIndex = -1;
    }
    for (int i = 0; i < kVp9NumRefFrames; ++i) pic.refSlots[i] = refs_[i];
    last_ = fh;
    out_.push_back(std::move(pic));
  }
}

bool Vp9Parser::popPicture(Vp9Picture* out) {
  if (out_.empty()) return false;
  if (out) *out = std::move(out_.front());
  out_.pop_front();
  return true;
}

// ---------------------------------------------------------------- results

double Vp9Parser::frameRate() const {
  if (!ivf_.valid || ivf_.timebaseDen == 0 || ivf_.timebaseNum == 0) return 0.0;
  if (minPtsDelta_ > 0) return double(ivf_.timebaseDen) / (double(ivf_.timebaseNum) * double(minPtsDelta_));
  double fps = ivf_.frameRate();
  return (fps > 0.0 && fps <= 1000.0) ? fps : 0.0;
}

int Vp9Parser::width() const {
  if (lastWidth_ > 0) return lastWidth_;
  return ivf_.valid ? ivf_.width : 0;
}

int Vp9Parser::height() const {
  if (lastHeight_ > 0) return lastHeight_;
  return ivf_.valid ? ivf_.height : 0;
}

Json Vp9Parser::headersJson() const {
  Json j = Json::object();
  j.set("format", streamFormatName(format_));
  if (ivf_.valid) j.set("ivf_header", ivf_.toJson());
  if (haveKey_) j.set("last_key_frame_header", lastKey_.toJson());
  if (last_.valid || !last_.error.empty()) j.set("last_frame_header", last_.toJson());
  Json slots = Json::array();
  for (int i = 0; i < kVp9NumRefFrames; ++i) {
    Json s = refs_[i].toJson();
    s.set("slot", i);
    slots.push_back(s);
  }
  j.set("reference_slots", slots);
  Json stats = Json::object();
  stats.set("chunks", Json(double(chunkCount_)));
  stats.set("frames", Json(double(frameCount_)));
  stats.set("superframes", Json(double(superframeCount_)));
  stats.set("key_frames", Json(double(keyCount_)));
  stats.set("intra_only_frames", Json(double(intraOnlyCount_)));
  stats.set("hidden_frames", Json(double(hiddenCount_)));
  stats.set("shown_frames", Json(double(shownCount_)));
  stats.set("show_existing_frames", Json(double(showExistingCount_)));
  stats.set("error_resilient_frames", Json(double(errorResilientCount_)));
  stats.set("base_q_idx_min", qMin_);
  stats.set("base_q_idx_max", qMax_);
  stats.set("parse_errors", Json(double(errors_)));
  j.set("stats", stats);
  return j;
}

void Vp9Parser::encoderParameters(NameValueList* out) const {
  if (!out) return;
  if (ivf_.valid) addParam(*out, "Container", strf("IVF (%s)", ivf_.codecFourcc.c_str()));
  if (!haveKey_) {
    if (ivf_.valid) addParam(*out, "Resolution (IVF header)", strf("%dx%d", ivf_.width, ivf_.height));
    double fps0 = frameRate();
    if (fps0 > 0) addParam(*out, "Frame rate", fpsString(fps0) + " (IVF)");
    return;
  }
  const Vp9FrameHeader& k = lastKey_;
  addParam(*out, "Profile", vp9ProfileName(k.profile));
  if (profilesSeen_ & ~(1 << k.profile)) addParam(*out, "Profiles used", strf("mask 0x%X", unsigned(profilesSeen_)));
  addParam(*out, "Resolution", strf("%dx%d", k.frameWidth, k.frameHeight));
  if (last_.valid && !last_.showExistingFrame && (last_.frameWidth != k.frameWidth || last_.frameHeight != k.frameHeight))
    addParam(*out, "Resolution (last frame)", strf("%dx%d", last_.frameWidth, last_.frameHeight));
  if (k.renderAndFrameSizeDifferent) addParam(*out, "Render size", strf("%dx%d", k.renderWidth, k.renderHeight));
  addParam(*out, "Bit depth", strf("%d", k.color.bitDepth));
  addParam(*out, "Chroma format", k.color.chromaFormatName());
  addParam(*out, "Color space", vp9ColorSpaceName(k.color.colorSpace));
  addParam(*out, "Color range", k.color.colorRange ? "Full (full swing)" : "Limited (studio swing)");
  double fps = frameRate();
  addParam(*out, "Frame rate", fps > 0 ? fpsString(fps) + " (IVF)" : "unknown (not coded in VP9)");
  addParam(*out, "Tiles", strf("max %dx%d (cols x rows)", maxTileCols_, maxTileRows_));
  if (qMin_ >= 0) addParam(*out, "base_q_idx", strf("min %d, max %d", qMin_, qMax_));
  if (lfMin_ >= 0) addParam(*out, "Loop filter level", strf("min %d, max %d, sharpness %d", lfMin_, lfMax_, last_.loopFilter.sharpness));
  addParam(*out, "Superframes", strf("%lld (hidden frames: %lld)", static_cast<long long>(superframeCount_), static_cast<long long>(hiddenCount_)));
  if (showExistingCount_) addParam(*out, "show_existing_frame", strf("%lld", static_cast<long long>(showExistingCount_)));
  if (intraOnlyCount_) addParam(*out, "Intra-only frames", strf("%lld", static_cast<long long>(intraOnlyCount_)));
  addParam(*out, "Error resilient", errorResilientCount_ ? strf("yes (%lld frames)", static_cast<long long>(errorResilientCount_)) : "no");
  addParam(*out, "Frame parallel decoding", usedFrameParallel_ ? "yes" : "no");
  addParam(*out, "Interpolation filter", usedSwitchableFilter_ ? "switchable" : (last_.valid && !last_.frameIsIntra() ? vp9InterpFilterName(last_.interpFilter) : "n/a"));
  addParam(*out, "Segmentation", usedSegmentation_ ? "used" : "not used");
  if (usedLossless_) addParam(*out, "Lossless", "yes (some frames)");
}

}  // namespace codec
}  // namespace mats
