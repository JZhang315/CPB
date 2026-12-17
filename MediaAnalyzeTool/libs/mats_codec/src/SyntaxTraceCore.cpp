// Syntax tracing core: trace reader, element tree, unit naming, unit scanner and tracer dispatch.
#include <algorithm>
#include <cstring>

#include "SyntaxTraceContext.h"
#include "mats/codec/Nal.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

namespace trace {

void unescape(const uint8_t* raw, size_t size, uint32_t rawBase, Rbsp* out) {
  out->data.clear();
  out->rawIndex.clear();
  out->data.reserve(size);
  out->rawIndex.reserve(size + 1);
  int zeros = 0;
  for (size_t i = 0; i < size; ++i) {
    uint8_t b = raw[i];
    if (zeros >= 2 && b == 0x03) {
      zeros = 0;
      continue;  // emulation_prevention_three_byte
    }
    out->data.push_back(b);
    out->rawIndex.push_back(rawBase + uint32_t(i));
    zeros = b == 0 ? zeros + 1 : 0;
  }
  out->rawIndex.push_back(rawBase + uint32_t(size));
}

void identity(const uint8_t* raw, size_t size, uint32_t rawBase, Rbsp* out) {
  out->data.assign(raw, raw + size);
  out->rawIndex.resize(size + 1);
  for (size_t i = 0; i <= size; ++i) out->rawIndex[i] = rawBase + uint32_t(i);
}

std::string idx(const char* name, int64_t i) { return strf("%s[%lld]", name, static_cast<long long>(i)); }
std::string idx2(const char* name, int64_t i, int64_t j) {
  return strf("%s[%lld][%lld]", name, static_cast<long long>(i), static_cast<long long>(j));
}
std::string idx3(const char* name, int64_t i, int64_t j, int64_t k) {
  return strf("%s[%lld][%lld][%lld]", name, static_cast<long long>(i), static_cast<long long>(j), static_cast<long long>(k));
}
int ceilLog2(uint64_t v) {
  int n = 0;
  while ((uint64_t(1) << n) < v && n < 63) ++n;
  return n;
}

TraceReader::TraceReader(const Rbsp& rbsp, SyntaxElement* root) : rbsp_(rbsp), br_(rbsp.data), root_(root) {}

int64_t TraceReader::rawBit(size_t rbspBit) const {
  size_t byte = rbspBit / 8;
  if (byte >= rbsp_.rawIndex.size()) byte = rbsp_.rawIndex.size() - 1;
  return int64_t(rbsp_.rawIndex[byte]) * 8 + int64_t(rbspBit % 8);
}

SyntaxElement& TraceReader::add(const std::string& name, const std::string& desc, size_t startBit, int64_t value,
                                std::string text) {
  std::vector<SyntaxElement>& list = stackChildren_.empty() ? root_->children : *stackChildren_.back();
  static SyntaxElement sink;
  if (nodes_ >= kMaxNodes) {
    sink = SyntaxElement();
    return sink;
  }
  ++nodes_;
  list.emplace_back();
  SyntaxElement& e = list.back();
  e.name = name;
  e.descriptor = desc;
  e.numeric = value;
  e.value = std::move(text);
  size_t end = br_.bitPos();
  e.bitOffset = rawBit(startBit);
  e.bitLength = end > startBit ? rawBit(end - 1) + 1 - e.bitOffset : 0;
  return e;
}

SyntaxElement* TraceReader::last() {
  std::vector<SyntaxElement>& list = stackChildren_.empty() ? root_->children : *stackChildren_.back();
  return list.empty() ? nullptr : &list.back();
}

uint32_t TraceReader::u(int n, const std::string& name) {
  size_t s = br_.bitPos();
  uint32_t v = br_.u(n);
  add(name, strf("u(%d)", n), s, int64_t(v), std::to_string(v));
  return v;
}

uint64_t TraceReader::u64(int n, const std::string& name) {
  size_t s = br_.bitPos();
  uint64_t v = br_.u64(n);
  add(name, strf("u(%d)", n), s, int64_t(v), std::to_string(v));
  return v;
}

uint32_t TraceReader::fixed(int n, const std::string& name) {
  size_t s = br_.bitPos();
  uint32_t v = br_.u(n);
  add(name, strf("f(%d)", n), s, int64_t(v), n > 8 ? strf("0x%X", v) : std::to_string(v));
  return v;
}

int32_t TraceReader::i(int n, const std::string& name) {
  size_t s = br_.bitPos();
  int32_t v = br_.i(n);
  add(name, strf("i(%d)", n), s, v, std::to_string(v));
  return v;
}

uint32_t TraceReader::ue(const std::string& name) {
  size_t s = br_.bitPos();
  uint32_t v = br_.ue();
  if (v == UINT32_MAX) {
    add(name, "ue(v)", s, -1, "invalid");
    failed_ = true;
    return 0;
  }
  add(name, "ue(v)", s, int64_t(v), std::to_string(v));
  return v;
}

int32_t TraceReader::se(const std::string& name) {
  size_t s = br_.bitPos();
  int32_t v = br_.se();
  add(name, "se(v)", s, v, std::to_string(v));
  return v;
}

uint64_t TraceReader::leb128(const std::string& name) {
  size_t s = br_.bitPos();
  uint64_t value = 0;
  for (int i = 0; i < 8; ++i) {
    uint32_t b = br_.u(8);
    value |= uint64_t(b & 0x7F) << (i * 7);
    if (!(b & 0x80)) break;
  }
  add(name, "leb128()", s, int64_t(value), std::to_string(value));
  return value;
}

uint32_t TraceReader::su(int n, const std::string& name) {
  size_t s = br_.bitPos();
  uint32_t v = br_.u(n);
  int64_t sv = v;
  if (n > 0 && n < 32 && (v & (1u << (n - 1)))) sv = int64_t(v) - (int64_t(1) << n);
  add(name, strf("su(%d)", n), s, sv, std::to_string(sv));
  return uint32_t(sv);
}

uint32_t TraceReader::ns(uint32_t n, const std::string& name) {
  size_t s = br_.bitPos();
  uint32_t v = 0;
  if (n > 1) {
    int w = 0;
    uint32_t x = n;
    while (x != 0) {
      x >>= 1;
      ++w;
    }
    uint32_t m = (1u << w) - n;
    v = br_.u(w - 1);
    if (v >= m) {
      uint32_t extra = br_.u(1);
      v = (v << 1) - m + extra;
    }
  }
  add(name, strf("ns(%u)", n), s, int64_t(v), std::to_string(v));
  return v;
}

uint32_t TraceReader::le(int n, const std::string& name) {
  size_t s = br_.bitPos();
  uint32_t t = 0;
  for (int i = 0; i < n; ++i) t += br_.u(8) << (i * 8);
  add(name, strf("le(%d)", n), s, int64_t(t), std::to_string(t));
  return t;
}

void TraceReader::bytes(size_t n, const std::string& name, bool text) {
  size_t s = br_.bitPos();
  size_t avail = br_.bitsLeft() / 8;
  if (n > avail) n = avail;
  std::string v;
  if (br_.isByteAligned()) {
    const uint8_t* p = rbsp_.data.data() + br_.bytePos();
    if (text) {
      v = printableText(p, n, 256);
    } else {
      for (size_t i = 0; i < n && i < 64; ++i) v += strf("%02X", p[i]);
      if (n > 64) v += "...";
    }
    br_.skipBytes(n);
  } else {
    for (size_t i = 0; i < n; ++i) {
      uint32_t b = br_.u(8);
      if (i < 64) v += strf("%02X", b);
    }
    if (n > 64) v += "...";
  }
  add(name, strf("b(%zu)", n * 8), s, int64_t(n), v);
}

void TraceReader::skipBits(size_t n, const std::string& name) {
  size_t s = br_.bitPos();
  if (n > br_.bitsLeft()) n = br_.bitsLeft();
  br_.skip(n);
  add(name, strf("b(%zu)", n), s, int64_t(n), strf("%zu bits", n));
}

void TraceReader::byteAlignment(const std::string& name) {
  if (br_.isByteAligned()) return;
  size_t s = br_.bitPos();
  size_t n = 8 - (s & 7);
  uint32_t v = br_.u(int(n));
  add(name, strf("f(%zu)", n), s, int64_t(v), std::to_string(v));
}

void TraceReader::rbspTrailingBits() {
  if (br_.bitsLeft() == 0) return;
  Scope sc(*this, "rbsp_trailing_bits()");
  fixed(1, "rbsp_stop_one_bit");
  if (!br_.isByteAligned()) {
    size_t s = br_.bitPos();
    size_t n = 8 - (s & 7);
    uint32_t v = br_.u(int(n));
    add("rbsp_alignment_zero_bit", strf("f(%zu)", n), s, int64_t(v), std::to_string(v));
  }
}

void TraceReader::push(const std::string& name) {
  std::vector<SyntaxElement>& list = stackChildren_.empty() ? root_->children : *stackChildren_.back();
  list.emplace_back();
  ++nodes_;
  SyntaxElement& e = list.back();
  e.name = name;
  e.isStructure = true;
  e.bitOffset = rawBit(br_.bitPos());
  stackIndex_.push_back(list.size() - 1);
  stackStart_.push_back(br_.bitPos());
  stackChildren_.push_back(&e.children);
}

void TraceReader::pop() {
  if (stackChildren_.empty()) return;
  stackChildren_.pop_back();
  size_t index = stackIndex_.back();
  size_t start = stackStart_.back();
  stackIndex_.pop_back();
  stackStart_.pop_back();
  std::vector<SyntaxElement>& list = stackChildren_.empty() ? root_->children : *stackChildren_.back();
  if (index < list.size()) {
    SyntaxElement& e = list[index];
    size_t end = br_.bitPos();
    e.bitOffset = rawBit(start);
    e.bitLength = end > start ? rawBit(end - 1) + 1 - e.bitOffset : 0;
  }
}

void TraceReader::info(const std::string& name, const std::string& value) {
  SyntaxElement& e = add(name, "", br_.bitPos(), 0, value);
  e.derived = true;
  e.bitLength = 0;
}

void TraceReader::info(const std::string& name, int64_t value) {
  SyntaxElement& e = add(name, "", br_.bitPos(), value, std::to_string(value));
  e.derived = true;
  e.bitLength = 0;
}

void TraceReader::annotate(const std::string& text) {
  SyntaxElement* e = last();
  if (e) e->value += " (" + text + ")";
}

void TraceReader::error(const std::string& message) {
  failed_ = true;
  SyntaxElement& e = add("error", "", br_.bitPos(), 0, message);
  e.derived = true;
}

void traceStartCode(TraceReader& r, size_t headerOffset) {
  if (headerOffset == 4) {
    r.fixed(8, "zero_byte");
    r.fixed(24, "start_code_prefix_one_3bytes");
  } else if (headerOffset == 3) {
    r.fixed(24, "start_code_prefix_one_3bytes");
  } else if (headerOffset > 0) {
    r.skipBits(headerOffset * 8, "leading_bytes");
  }
}

}  // namespace trace

// ------------------------------------------------------------------------------------------ SyntaxElement

const SyntaxElement* SyntaxElement::find(const std::string& elementName) const {
  if (name == elementName) return this;
  for (const auto& c : children) {
    const SyntaxElement* f = c.find(elementName);
    if (f) return f;
  }
  return nullptr;
}

size_t SyntaxElement::nodeCount() const {
  size_t n = 1;
  for (const auto& c : children) n += c.nodeCount();
  return n;
}

Json SyntaxElement::toJson() const {
  Json j = Json::object();
  j.set("name", name);
  if (!isStructure) j.set("value", value);
  j.set("bit_offset", Json(static_cast<long long>(bitOffset)));
  j.set("bit_length", Json(static_cast<long long>(bitLength)));
  if (!descriptor.empty()) j.set("descriptor", descriptor);
  if (derived) j.set("derived", true);
  if (!children.empty()) {
    Json c = Json::array();
    for (const auto& x : children) c.push_back(x.toJson());
    j.set("children", c);
  }
  return j;
}

// ------------------------------------------------------------------------------------------ unit names

namespace {

bool isNalCodec(CodecId c) { return c == CodecId::H264 || c == CodecId::HEVC || c == CodecId::VVC; }
NalCodec nalCodecOf(CodecId c) {
  return c == CodecId::HEVC ? NalCodec::HEVC : (c == CodecId::VVC ? NalCodec::VVC : NalCodec::AVC);
}
bool isMpegVideo(CodecId c) { return c == CodecId::MPEG2Video || c == CodecId::MPEG1Video; }

const char* h264SyntaxName(int t) {
  switch (t) {
    case 1: case 5: case 19: return "slice_layer_without_partitioning_rbsp()";
    case 2: return "slice_data_partition_a_layer_rbsp()";
    case 3: return "slice_data_partition_b_layer_rbsp()";
    case 4: return "slice_data_partition_c_layer_rbsp()";
    case 6: return "sei_rbsp()";
    case 7: return "seq_parameter_set_rbsp()";
    case 8: return "pic_parameter_set_rbsp()";
    case 9: return "access_unit_delimiter_rbsp()";
    case 10: return "end_of_seq_rbsp()";
    case 11: return "end_of_stream_rbsp()";
    case 12: return "filler_data_rbsp()";
    case 13: return "seq_parameter_set_extension_rbsp()";
    case 14: return "prefix_nal_unit_rbsp()";
    case 15: return "subset_seq_parameter_set_rbsp()";
    case 16: return "depth_parameter_set_rbsp()";
    case 20: case 21: return "slice_layer_extension_rbsp()";
    default: return "nal_unit()";
  }
}

const char* hevcSyntaxName(int t) {
  if (t >= 0 && t <= 31) return "slice_segment_layer_rbsp()";
  switch (t) {
    case 32: return "video_parameter_set_rbsp()";
    case 33: return "seq_parameter_set_rbsp()";
    case 34: return "pic_parameter_set_rbsp()";
    case 35: return "access_unit_delimiter_rbsp()";
    case 36: return "end_of_seq_rbsp()";
    case 37: return "end_of_bitstream_rbsp()";
    case 38: return "filler_data_rbsp()";
    case 39: case 40: return "sei_rbsp()";
    default: return "nal_unit()";
  }
}

const char* vvcSyntaxName(int t) {
  if (t >= 0 && t <= 11) return "slice_layer_rbsp()";
  switch (t) {
    case 12: return "operating_point_information_rbsp()";
    case 13: return "decoding_capability_information_rbsp()";
    case 14: return "video_parameter_set_rbsp()";
    case 15: return "seq_parameter_set_rbsp()";
    case 16: return "pic_parameter_set_rbsp()";
    case 17: case 18: return "adaptation_parameter_set_rbsp()";
    case 19: return "picture_header_rbsp()";
    case 20: return "access_unit_delimiter_rbsp()";
    case 21: return "end_of_seq_rbsp()";
    case 22: return "end_of_bitstream_rbsp()";
    case 23: case 24: return "sei_rbsp()";
    case 25: return "filler_data_rbsp()";
    default: return "nal_unit()";
  }
}

const char* mpegSyntaxName(int code, int ext) {
  if (code == 0x00) return "picture_header()";
  if (code >= 0x01 && code <= 0xAF) return "slice()";
  switch (code) {
    case 0xB2: return "user_data()";
    case 0xB3: return "sequence_header()";
    case 0xB4: return "sequence_error_code";
    case 0xB7: return "sequence_end_code";
    case 0xB8: return "group_of_pictures_header()";
    case 0xB5:
      switch (ext) {
        case 1: return "sequence_extension()";
        case 2: return "sequence_display_extension()";
        case 3: return "quant_matrix_extension()";
        case 4: return "copyright_extension()";
        case 5: return "sequence_scalable_extension()";
        case 7: return "picture_display_extension()";
        case 8: return "picture_coding_extension()";
        case 9: return "picture_spatial_scalable_extension()";
        case 10: return "picture_temporal_scalable_extension()";
        case 11: return "camera_parameters_extension()";
        case 12: return "itu_t_extension()";
        default: return "extension_data()";
      }
    default:
      if (code >= 0xB9) return "system_start_code";
      return "reserved_start_code";
  }
}

const char* av1SyntaxName(int t) {
  switch (t) {
    case kAv1ObuSequenceHeader: return "sequence_header_obu()";
    case kAv1ObuTemporalDelimiter: return "temporal_delimiter_obu()";
    case kAv1ObuFrameHeader: return "frame_header_obu()";
    case kAv1ObuRedundantFrameHeader: return "redundant_frame_header_obu()";
    case kAv1ObuTileGroup: return "tile_group_obu()";
    case kAv1ObuMetadata: return "metadata_obu()";
    case kAv1ObuFrame: return "frame_obu()";
    case kAv1ObuTileList: return "tile_list_obu()";
    case kAv1ObuPadding: return "padding_obu()";
    default: return "reserved_obu()";
  }
}

}  // namespace

std::string syntaxUnitTypeName(CodecId codec, const SyntaxUnit& u) {
  switch (u.kind) {
    case SyntaxUnitKind::IvfFileHeader: return "IVF file header";
    case SyntaxUnitKind::IvfFrameHeader: return "IVF frame header";
    case SyntaxUnitKind::Av1TemporalUnitSize: return "temporal_unit_size";
    case SyntaxUnitKind::Av1FrameUnitSize: return "frame_unit_size";
    case SyntaxUnitKind::Av1Obu: return av1ObuTypeName(u.type);
    case SyntaxUnitKind::MpegStartCode:
      if (u.type == 0xB5) return mpeg2ExtensionName(u.subType);
      return mpeg2StartCodeName(u.type);
    case SyntaxUnitKind::NalUnit:
      if (!isNalCodec(codec)) return "NAL";
      if (codec == CodecId::H264) {
        switch (u.type) {
          case 1: return u.subType == 0 ? "non-IDR (non-ref)" : "non-IDR";
          case 5: return "IDR";
          default: return nalTypeName(NalCodec::AVC, u.type);
        }
      }
      return nalTypeName(nalCodecOf(codec), u.type);
  }
  return "unknown";
}

std::string syntaxUnitSyntaxName(CodecId codec, const SyntaxUnit& u) {
  switch (u.kind) {
    case SyntaxUnitKind::IvfFileHeader: return "ivf_file_header()";
    case SyntaxUnitKind::IvfFrameHeader: return "ivf_frame_header()";
    case SyntaxUnitKind::Av1TemporalUnitSize: return "temporal_unit()";
    case SyntaxUnitKind::Av1FrameUnitSize: return "frame_unit()";
    case SyntaxUnitKind::Av1Obu: return av1SyntaxName(u.type);
    case SyntaxUnitKind::MpegStartCode: {
      std::string n = mpegSyntaxName(u.type, u.subType);
      if (u.type >= 0x01 && u.type <= 0xAF) n += strf(" { %d }", u.type);
      return n;
    }
    case SyntaxUnitKind::NalUnit: {
      std::string type = syntaxUnitTypeName(codec, u);
      if (codec == CodecId::HEVC) {
        std::string n = hevcSyntaxName(u.type);
        if ((u.type >= 0 && u.type <= 31) || u.type == 39 || u.type == 40) n += " { " + type + " }";
        return n;
      }
      if (codec == CodecId::VVC) {
        std::string n = vvcSyntaxName(u.type);
        if ((u.type >= 0 && u.type <= 11) || (u.type >= 17 && u.type <= 18) || u.type == 23 || u.type == 24)
          n += " { " + type + " }";
        return n;
      }
      std::string n = h264SyntaxName(u.type);
      if (u.type >= 1 && u.type <= 5) n += " { " + type + " }";
      return n;
    }
  }
  return "unit()";
}

bool isSyntaxContextUnit(CodecId codec, const SyntaxUnit& u) {
  switch (u.kind) {
    case SyntaxUnitKind::NalUnit:
      if (codec == CodecId::H264) return u.type == kH264NalSps || u.type == kH264NalPps;
      if (codec == CodecId::HEVC) return u.type == kHevcNalVps || u.type == kHevcNalSps || u.type == kHevcNalPps;
      if (codec == CodecId::VVC)
        return u.type == kVvcNalVps || u.type == kVvcNalSps || u.type == kVvcNalPps || u.type == kVvcNalPh ||
               u.type == kVvcNalPrefixSei;
      return false;
    case SyntaxUnitKind::MpegStartCode: return u.type == 0xB3 || u.type == 0xB5;
    case SyntaxUnitKind::Av1Obu: return u.type == kAv1ObuSequenceHeader;
    default: return false;
  }
}

Json SyntaxUnit::toJson(CodecId codec) const {
  Json j = Json::object();
  j.set("index", Json(static_cast<long long>(index)));
  j.set("offset", Json(static_cast<long long>(offset)));
  j.set("size", Json(static_cast<unsigned long long>(size)));
  j.set("header_offset", int(headerOffset));
  j.set("type", int(type));
  if (subType >= 0) j.set("sub_type", int(subType));
  j.set("type_name", syntaxUnitTypeName(codec, *this));
  j.set("syntax", syntaxUnitSyntaxName(codec, *this));
  j.set("temporal_id", int(temporalId));
  j.set("layer_id", int(layerId));
  j.set("vcl", isVcl);
  return j;
}

// ------------------------------------------------------------------------------------------ scanner

struct SyntaxUnitScanner::Impl {
  CodecId codec;
  StreamFormat format;
  bool captureAll = false;
  int64_t fed = 0;
  int64_t unitCounter = 0;
  // --- start code scanning (NAL / MPEG)
  int zeroRun = 0;
  bool inUnit = false;
  int64_t unitOffset = 0;
  int startCodeLen = 0;
  uint8_t hdr[3] = {0, 0, 0};
  int hdrCount = 0;
  bool capturing = false;
  bool decided = false;
  std::vector<uint8_t> capture;
  // --- AV1
  std::vector<uint8_t> buf;
  int64_t bufOffset = 0;
  int64_t skip = 0;
  bool ivfHeaderDone = false;
  int64_t ivfFrameRemaining = 0;
  int64_t tuRemaining = 0;
  int64_t fuRemaining = 0;

  SyntaxUnit makeStartCodeUnit(int64_t endOffset) const {
    SyntaxUnit u;
    u.offset = unitOffset;
    u.size = uint32_t(std::max<int64_t>(0, endOffset - unitOffset));
    u.headerOffset = uint8_t(startCodeLen);
    if (isMpegVideo(codec)) {
      u.kind = SyntaxUnitKind::MpegStartCode;
      u.type = hdrCount > 0 ? int16_t(hdr[0]) : int16_t(-1);
      if (u.type == 0xB5 && hdrCount > 1) u.subType = int16_t(hdr[1] >> 4);
      u.isVcl = u.type >= 0x01 && u.type <= 0xAF;
      u.isHeader = !u.isVcl;
      return u;
    }
    u.kind = SyntaxUnitKind::NalUnit;
    if (hdrCount < 1) return u;
    if (codec == CodecId::H264) {
      u.type = int16_t(hdr[0] & 0x1F);
      u.subType = int16_t((hdr[0] >> 5) & 3);
      u.isVcl = (u.type >= 1 && u.type <= 5) || u.type == 19 || u.type == 20 || u.type == 21;
      u.isHeader = u.type == 6 || u.type == 7 || u.type == 8 || u.type == 9 || u.type == 13 || u.type == 15;
    } else if (codec == CodecId::HEVC && hdrCount >= 2) {
      u.type = int16_t((hdr[0] >> 1) & 0x3F);
      u.layerId = int8_t(((hdr[0] & 1) << 5) | (hdr[1] >> 3));
      u.temporalId = int8_t((hdr[1] & 7) - 1);
      u.isVcl = u.type <= 31;
      u.isHeader = u.type >= 32 && u.type <= 40 && u.type != 38;
    } else if (codec == CodecId::VVC && hdrCount >= 2) {
      u.type = int16_t(hdr[1] >> 3);
      u.layerId = int8_t(hdr[0] & 0x3F);
      u.temporalId = int8_t((hdr[1] & 7) - 1);
      u.isVcl = u.type <= 11;
      u.isHeader = u.type >= 12 && u.type <= 24 && u.type != 21 && u.type != 22;
    }
    return u;
  }

  void emitStartCodeUnit(int64_t endOffset, std::vector<Output>* out) {
    Output o;
    o.unit = makeStartCodeUnit(endOffset);
    o.unit.index = unitCounter++;
    if (capturing && (captureAll || isSyntaxContextUnit(codec, o.unit))) {
      o.bytes = std::move(capture);
      if (o.bytes.size() > o.unit.size) o.bytes.resize(o.unit.size);
    }
    capture.clear();
    out->push_back(std::move(o));
  }

  void feedStartCodes(const uint8_t* d, size_t n, std::vector<Output>* out) {
    for (size_t i = 0; i < n; ++i) {
      uint8_t b = d[i];
      int64_t p = fed + int64_t(i);
      if (b == 1 && zeroRun >= 2) {
        int scZeros = std::min(zeroRun, 3);
        if (inUnit) emitStartCodeUnit(p - zeroRun, out);
        inUnit = true;
        unitOffset = p - scZeros;
        startCodeLen = scZeros + 1;
        hdrCount = 0;
        decided = false;
        capturing = true;
        capture.assign(size_t(scZeros), 0);
        capture.push_back(1);
        zeroRun = 0;
        continue;
      }
      if (inUnit) {
        if (hdrCount < 3) hdr[hdrCount++] = b;
        if (capturing) capture.push_back(b);
        if (!decided && hdrCount >= 2) {
          decided = true;
          if (!captureAll) {
            SyntaxUnit probe = makeStartCodeUnit(p + 1);
            if (!isSyntaxContextUnit(codec, probe)) {
              capturing = false;
              capture.clear();
            }
          }
        }
      }
      zeroRun = b == 0 ? zeroRun + 1 : 0;
    }
  }

  // ---- AV1
  void emitAv1(SyntaxUnitKind kind, int64_t offset, int64_t size, int headerOffset, int type, int subType, int tid,
               int sid, std::vector<Output>* out, const uint8_t* bytes) {
    Output o;
    o.unit.index = unitCounter++;
    o.unit.kind = kind;
    o.unit.offset = offset;
    o.unit.size = uint32_t(size);
    o.unit.headerOffset = uint8_t(headerOffset);
    o.unit.type = int16_t(type);
    o.unit.subType = int16_t(subType);
    o.unit.temporalId = int8_t(tid);
    o.unit.layerId = int8_t(sid);
    if (kind == SyntaxUnitKind::Av1Obu) {
      o.unit.isVcl = type == kAv1ObuFrame || type == kAv1ObuTileGroup;
      o.unit.isHeader = type == kAv1ObuSequenceHeader || type == kAv1ObuFrameHeader || type == kAv1ObuMetadata ||
                        type == kAv1ObuFrame || type == kAv1ObuRedundantFrameHeader;
    } else {
      o.unit.isHeader = true;
    }
    if (bytes && (captureAll || isSyntaxContextUnit(CodecId::AV1, o.unit))) o.bytes.assign(bytes, bytes + size);
    out->push_back(std::move(o));
  }

  static bool readLeb(const uint8_t* d, size_t n, size_t* pos, uint64_t* v, bool* incomplete) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
      if (*pos >= n) {
        *incomplete = true;
        return false;
      }
      uint8_t b = d[(*pos)++];
      value |= uint64_t(b & 0x7F) << (i * 7);
      if (!(b & 0x80)) {
        *v = value;
        return true;
      }
    }
    *incomplete = false;
    return false;
  }

  // Parses one OBU at buf[pos]. limit = bytes available for this OBU's container (-1 = unbounded).
  // Returns: 1 consumed (pos advanced / skip set), 0 need more data, -1 error (one byte dropped).
  int parseObu(size_t* pos, int64_t limit, bool annexB, bool flushing, std::vector<Output>* out, int64_t* consumed) {
    const uint8_t* d = buf.data();
    size_t n = buf.size();
    size_t p = *pos;
    size_t start = p;
    uint64_t obuLength = 0;
    bool incomplete = false;
    if (annexB) {
      if (!readLeb(d, n, &p, &obuLength, &incomplete)) return incomplete && !flushing ? 0 : -1;
    }
    size_t hdrPos = p;
    if (p >= n) return flushing ? -1 : 0;
    uint8_t h = d[p++];
    int type = (h >> 3) & 0xF;
    bool ext = (h >> 2) & 1;
    bool hasSize = (h >> 1) & 1;
    int tid = 0, sid = 0;
    if (ext) {
      if (p >= n) return flushing ? -1 : 0;
      tid = d[p] >> 5;
      sid = (d[p] >> 3) & 3;
      ++p;
    }
    int64_t total = 0;
    if (annexB) {
      total = int64_t(hdrPos - start) + int64_t(obuLength);
    } else if (hasSize) {
      uint64_t sz = 0;
      if (!readLeb(d, n, &p, &sz, &incomplete)) return incomplete && !flushing ? 0 : -1;
      total = int64_t(p - start) + int64_t(sz);
    } else {
      if (limit < 0) return -1;  // low overhead format requires size fields
      total = limit;
    }
    if (limit >= 0 && total > limit) total = limit;
    if (total <= 0) return -1;
    SyntaxUnit probe;
    probe.kind = SyntaxUnitKind::Av1Obu;
    probe.type = int16_t(type);
    bool needBytes = captureAll || isSyntaxContextUnit(CodecId::AV1, probe);
    if (needBytes && int64_t(n - start) < total) {
      if (!flushing) return 0;
      total = int64_t(n - start);
    }
    emitAv1(SyntaxUnitKind::Av1Obu, bufOffset + int64_t(start), total, int(hdrPos - start), type, hasSize ? 1 : 0,
            tid, sid, out, needBytes ? d + start : nullptr);
    int64_t avail = int64_t(n - start);
    if (avail >= total) {
      *pos = start + size_t(total);
    } else {
      *pos = n;
      skip = total - avail;
    }
    *consumed = total;
    return 1;
  }

  void processAv1(std::vector<Output>* out, bool flushing) {
    size_t pos = 0;
    while (pos < buf.size() && skip == 0) {
      const uint8_t* d = buf.data();
      size_t n = buf.size();
      if (format == StreamFormat::Ivf) {
        if (!ivfHeaderDone) {
          if (n - pos < 32) break;
          size_t hs = size_t(d[pos + 6] | (d[pos + 7] << 8));
          if (hs < 32) hs = 32;
          if (n - pos < hs) break;
          emitAv1(SyntaxUnitKind::IvfFileHeader, bufOffset + int64_t(pos), int64_t(hs), 0, -1, -1, 0, 0, out,
                  d + pos);
          pos += hs;
          ivfHeaderDone = true;
          continue;
        }
        if (ivfFrameRemaining == 0) {
          if (n - pos < 12) break;
          uint32_t fs = uint32_t(d[pos]) | (uint32_t(d[pos + 1]) << 8) | (uint32_t(d[pos + 2]) << 16) |
                        (uint32_t(d[pos + 3]) << 24);
          emitAv1(SyntaxUnitKind::IvfFrameHeader, bufOffset + int64_t(pos), 12, 0, -1, -1, 0, 0, out, d + pos);
          pos += 12;
          ivfFrameRemaining = fs;
          continue;
        }
        int64_t consumed = 0;
        int r = parseObu(&pos, ivfFrameRemaining, false, flushing, out, &consumed);
        if (r == 0) break;
        if (r < 0) {
          ++pos;
          --ivfFrameRemaining;
          continue;
        }
        ivfFrameRemaining -= consumed;
      } else if (format == StreamFormat::Av1AnnexB) {
        if (tuRemaining == 0) {
          size_t p = pos;
          uint64_t v = 0;
          bool inc = false;
          if (!readLeb(d, n, &p, &v, &inc)) {
            if (inc && !flushing) break;
            ++pos;
            continue;
          }
          emitAv1(SyntaxUnitKind::Av1TemporalUnitSize, bufOffset + int64_t(pos), int64_t(p - pos), 0, -1, -1, 0, 0,
                  out, d + pos);
          pos = p;
          tuRemaining = int64_t(v);
          continue;
        }
        if (fuRemaining == 0) {
          size_t p = pos;
          uint64_t v = 0;
          bool inc = false;
          if (!readLeb(d, n, &p, &v, &inc)) {
            if (inc && !flushing) break;
            ++pos;
            --tuRemaining;
            continue;
          }
          emitAv1(SyntaxUnitKind::Av1FrameUnitSize, bufOffset + int64_t(pos), int64_t(p - pos), 0, -1, -1, 0, 0,
                  out, d + pos);
          tuRemaining -= int64_t(p - pos);
          pos = p;
          fuRemaining = std::min<int64_t>(int64_t(v), tuRemaining);
          if (fuRemaining <= 0) tuRemaining = std::max<int64_t>(0, tuRemaining);
          continue;
        }
        int64_t consumed = 0;
        int r = parseObu(&pos, fuRemaining, true, flushing, out, &consumed);
        if (r == 0) break;
        if (r < 0) {
          ++pos;
          --fuRemaining;
          --tuRemaining;
          continue;
        }
        fuRemaining -= consumed;
        tuRemaining -= consumed;
        if (tuRemaining < 0) tuRemaining = 0;
        if (fuRemaining < 0) fuRemaining = 0;
      } else {
        int64_t consumed = 0;
        int r = parseObu(&pos, -1, false, flushing, out, &consumed);
        if (r == 0) break;
        if (r < 0) ++pos;
      }
    }
    if (pos >= buf.size()) {
      bufOffset += int64_t(buf.size());
      buf.clear();
    } else if (pos > 0) {
      buf.erase(buf.begin(), buf.begin() + std::ptrdiff_t(pos));
      bufOffset += int64_t(pos);
    }
  }

  void feedAv1(const uint8_t* d, size_t n, std::vector<Output>* out) {
    while (n > 0) {
      if (skip > 0) {
        size_t s = size_t(std::min<int64_t>(skip, int64_t(n)));
        skip -= int64_t(s);
        d += s;
        n -= s;
        bufOffset += int64_t(s);
        continue;
      }
      // keep only up to 64 KiB of new data in the buffer per round so that skips can bypass large payloads
      size_t take = std::min<size_t>(n, 65536);
      buf.insert(buf.end(), d, d + take);
      d += take;
      n -= take;
      processAv1(out, false);
    }
  }
};

SyntaxUnitScanner::SyntaxUnitScanner(CodecId codec, StreamFormat format) : impl_(new Impl()) {
  impl_->codec = codec;
  impl_->format = format;
}
SyntaxUnitScanner::~SyntaxUnitScanner() = default;
void SyntaxUnitScanner::setFormat(StreamFormat format) { impl_->format = format; }
void SyntaxUnitScanner::setCaptureAll(bool on) { impl_->captureAll = on; }
int64_t SyntaxUnitScanner::bytesFed() const { return impl_->fed; }

void SyntaxUnitScanner::feed(const uint8_t* data, size_t size, std::vector<Output>* out) {
  if (!data || size == 0) return;
  if (impl_->codec == CodecId::AV1) {
    impl_->feedAv1(data, size, out);
  } else {
    impl_->feedStartCodes(data, size, out);
  }
  impl_->fed += int64_t(size);
}

void SyntaxUnitScanner::flush(std::vector<Output>* out) {
  if (impl_->codec == CodecId::AV1) {
    impl_->processAv1(out, true);
    impl_->buf.clear();
    return;
  }
  if (impl_->inUnit) {
    impl_->emitStartCodeUnit(impl_->fed - impl_->zeroRun, out);
    impl_->inUnit = false;
  }
}

std::vector<SyntaxUnit> scanSyntaxUnits(CodecId codec, StreamFormat format, const uint8_t* data, size_t size) {
  SyntaxUnitScanner s(codec, format);
  std::vector<SyntaxUnitScanner::Output> out;
  s.feed(data, size, &out);
  s.flush(&out);
  std::vector<SyntaxUnit> units;
  units.reserve(out.size());
  for (auto& o : out) units.push_back(o.unit);
  return units;
}

// ------------------------------------------------------------------------------------------ tracer

SyntaxTracer::SyntaxTracer(CodecId codec) : codec_(codec), ctx_(new Context()) {}
SyntaxTracer::~SyntaxTracer() = default;
void SyntaxTracer::reset() { ctx_.reset(new Context()); }

void SyntaxTracer::observe(const SyntaxUnit& unit, const uint8_t* bytes, size_t size) {
  if (!bytes || size == 0) return;
  switch (codec_) {
    case CodecId::H264: trace::traceH264(*ctx_, unit, bytes, size, nullptr, true); break;
    case CodecId::HEVC: trace::traceHevc(*ctx_, unit, bytes, size, nullptr, true); break;
    case CodecId::VVC: trace::traceVvc(*ctx_, unit, bytes, size, nullptr, true); break;
    case CodecId::MPEG2Video:
    case CodecId::MPEG1Video: trace::traceMpeg2(*ctx_, unit, bytes, size, nullptr, true); break;
    case CodecId::AV1: trace::traceAv1(*ctx_, unit, bytes, size, nullptr, true, nullptr); break;
    default: break;
  }
}

mats::Status SyntaxTracer::trace(const SyntaxUnit& unit, const uint8_t* bytes, size_t size, SyntaxElement* root,
                                 const Av1FrameHeader* av1FrameHeader) {
  if (!root) return mats::Status::Error("null output");
  *root = SyntaxElement();
  root->name = syntaxUnitSyntaxName(codec_, unit);
  root->isStructure = true;
  root->bitOffset = 0;
  root->bitLength = int64_t(size) * 8;
  if (!bytes || size == 0) return mats::Status::Error("empty unit");
  if (size_t(unit.headerOffset) >= size && unit.kind != SyntaxUnitKind::IvfFileHeader &&
      unit.kind != SyntaxUnitKind::IvfFrameHeader && unit.kind != SyntaxUnitKind::Av1TemporalUnitSize &&
      unit.kind != SyntaxUnitKind::Av1FrameUnitSize)
    return mats::Status::Error("unit too short");
  switch (codec_) {
    case CodecId::H264: trace::traceH264(*ctx_, unit, bytes, size, root, false); break;
    case CodecId::HEVC: trace::traceHevc(*ctx_, unit, bytes, size, root, false); break;
    case CodecId::VVC: trace::traceVvc(*ctx_, unit, bytes, size, root, false); break;
    case CodecId::MPEG2Video:
    case CodecId::MPEG1Video: trace::traceMpeg2(*ctx_, unit, bytes, size, root, false); break;
    case CodecId::AV1: trace::traceAv1(*ctx_, unit, bytes, size, root, false, av1FrameHeader); break;
    default: return mats::Status::Error(strf("syntax tracing not supported for %s", codecIdName(codec_)));
  }
  return mats::Status::Ok();
}

}  // namespace codec
}  // namespace mats
