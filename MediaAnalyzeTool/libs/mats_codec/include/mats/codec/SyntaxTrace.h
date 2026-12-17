#pragma once
// "Stream Viewer" support: list of syntax units (NAL units / OBUs / MPEG-1/2 start code units) with byte
// offsets, and on-demand syntax element trees (name, value, bit offset, bit length) for header units.
//
// Design: tracing is a separate re-parse of one unit (zero cost for the normal parsing path). A
// SyntaxTracer keeps the context needed to interpret later units (parameter sets / sequence headers);
// observe() the context units in stream order, then trace() any unit. Bit offsets of the elements are
// relative to the first byte of the unit as described by SyntaxUnit (start code / IVF header / obu_length
// included), and are expressed in the escaped (raw) byte stream: emulation prevention bytes are skipped
// over, so offsets can be used directly to highlight bits in a hex view of SyntaxUnit bytes.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/codec/CodecId.h"

namespace mats {
namespace codec {

struct Av1FrameHeader;

// One node of a syntax tree. Leaves are syntax elements, inner nodes are syntax structures
// (e.g. "vui_parameters()", "st_ref_pic_set( 0 )", "sei_message() { pic_timing }").
struct SyntaxElement {
  std::string name;
  std::string value;          // formatted value, e.g. "1", "-3", "33 (SPS_NUT)"; empty for structures
  int64_t numeric = 0;        // numeric value of leaves (0 for structures)
  int64_t bitOffset = 0;      // first bit relative to the unit start (raw bytes, EP bytes skipped over)
  int64_t bitLength = 0;      // number of raw bits covered (includes EP bytes inside the element)
  std::string descriptor;     // "u(1)", "ue(v)", "se(v)", "f(24)", "leb128()", "b(8)", "" for structures/derived
  bool isStructure = false;   // true for syntax structures (children hold the elements)
  bool derived = false;       // informational value computed by the analyser (no bits)
  std::vector<SyntaxElement> children;

  // Depth first search by exact name (structures and leaves). nullptr when not found.
  const SyntaxElement* find(const std::string& elementName) const;
  // Number of nodes in the subtree (including this one).
  size_t nodeCount() const;
  Json toJson() const;        // {"name","value","bit_offset","bit_length","descriptor","children":[...]}
};

enum class SyntaxUnitKind : uint8_t {
  NalUnit = 0,      // H.264 / HEVC / VVC NAL unit (Annex B start code included)
  MpegStartCode,    // MPEG-1/2 video start code unit (0x000001xx + payload up to the next start code)
  Av1Obu,           // AV1 OBU (Annex B: obu_length included)
  IvfFileHeader,    // 32 byte IVF file header
  IvfFrameHeader,   // 12 byte IVF frame header
  Av1TemporalUnitSize,  // Annex B temporal_unit_size leb128
  Av1FrameUnitSize,     // Annex B frame_unit_size leb128
};

// Compact description of one unit (kept for every unit of the stream).
struct SyntaxUnit {
  int64_t index = 0;          // 0-based unit index in stream order
  int64_t offset = 0;         // stream offset of the first byte (start code / IVF frame header / obu_length)
  uint32_t size = 0;          // bytes including the start code (trailing zero bytes excluded)
  uint8_t headerOffset = 0;   // offset of the NAL header / start code value / OBU header inside the unit
  SyntaxUnitKind kind = SyntaxUnitKind::NalUnit;
  int16_t type = -1;          // nal_unit_type / MPEG start code value (0x00..0xFF) / obu_type / -1
  int16_t subType = -1;       // MPEG-2 extension_start_code_identifier, H.264 nal_ref_idc, AV1 obu_has_size_field; -1 when n/a
  int8_t temporalId = 0;      // HEVC/VVC TemporalId, AV1 temporal_id
  int8_t layerId = 0;         // HEVC/VVC nuh_layer_id, AV1 spatial_id
  bool isVcl = false;         // slice / picture data unit (MPEG slices, AV1 frame / tile group OBUs)
  bool isHeader = false;      // parameter set / sequence or picture header style unit (tree is most useful)

  int64_t payloadOffset() const { return offset + headerOffset; }
  int64_t endOffset() const { return offset + int64_t(size); }
  Json toJson(CodecId codec) const;
};

// Short type name: "TRAIL_R", "SPS", "picture_start_code", "OBU_FRAME", "IVF frame header"...
std::string syntaxUnitTypeName(CodecId codec, const SyntaxUnit& unit);
// Syntax structure name as shown by a stream viewer: "slice_segment_layer_rbsp() { TRAIL_R }",
// "seq_parameter_set_rbsp()", "picture_coding_extension()", "frame_obu()".
std::string syntaxUnitSyntaxName(CodecId codec, const SyntaxUnit& unit);
// True for units whose content is needed to trace later units (parameter sets, MPEG sequence header and
// extensions, AV1 sequence header).
bool isSyntaxContextUnit(CodecId codec, const SyntaxUnit& unit);

// Incremental unit scanner: feed raw elementary stream bytes in any chunk size, get SyntaxUnit records.
// For AV1 the stream format (low overhead / Annex B / IVF) must be known (setFormat) before data is fed.
// Context units (isSyntaxContextUnit) are delivered together with their bytes.
class SyntaxUnitScanner {
 public:
  struct Output {
    SyntaxUnit unit;
    std::vector<uint8_t> bytes;   // filled only for context units (or for all units when captureAll)
  };
  SyntaxUnitScanner(CodecId codec, StreamFormat format = StreamFormat::Unknown);
  ~SyntaxUnitScanner();
  SyntaxUnitScanner(const SyntaxUnitScanner&) = delete;
  SyntaxUnitScanner& operator=(const SyntaxUnitScanner&) = delete;
  void setFormat(StreamFormat format);
  void setCaptureAll(bool on);    // deliver bytes of every unit (tests / small streams)
  void feed(const uint8_t* data, size_t size, std::vector<Output>* out);
  void flush(std::vector<Output>* out);
  int64_t bytesFed() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Splits a complete in-memory elementary stream into units (convenience wrapper over SyntaxUnitScanner).
std::vector<SyntaxUnit> scanSyntaxUnits(CodecId codec, StreamFormat format, const uint8_t* data, size_t size);

// Re-parses single units with tracing. Feed context units through observe() (or trace()) in stream order.
class SyntaxTracer {
 public:
  explicit SyntaxTracer(CodecId codec);
  ~SyntaxTracer();
  SyntaxTracer(const SyntaxTracer&) = delete;
  SyntaxTracer& operator=(const SyntaxTracer&) = delete;

  CodecId codec() const { return codec_; }
  // Updates the context (parameter sets, sequence header...) from a unit; non context units are ignored.
  void observe(const SyntaxUnit& unit, const uint8_t* bytes, size_t size);
  // Builds the syntax tree of the unit (bytes = SyntaxUnit bytes starting at unit.offset). Also updates the
  // context. av1FrameHeader (optional) is the header produced by Av1Parser for this OBU: it supplies the
  // values that depend on reference frame state (frame size with refs, skip mode, lossless...).
  // Returns an error status when the unit could not be traced at all; trees of truncated / invalid units are
  // still returned with an "error" leaf at the failure position.
  mats::Status trace(const SyntaxUnit& unit, const uint8_t* bytes, size_t size, SyntaxElement* root,
                     const Av1FrameHeader* av1FrameHeader = nullptr);
  void reset();

  struct Context;

 private:
  CodecId codec_;
  std::unique_ptr<Context> ctx_;
};

}  // namespace codec
}  // namespace mats
