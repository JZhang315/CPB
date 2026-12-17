#pragma once
// Codec agnostic description of one coded picture (access unit / frame / temporal unit) produced by
// every video elementary stream parser and consumed by VideoEsAnalyzer / GUI / CLI.
#include <cstdint>
#include <string>

#include "mats/core/Frame.h"
#include "mats/core/Json.h"

namespace mats {
namespace codec {

enum class FieldStructure { Frame = 0, TopField, BottomField, FieldPair };
const char* fieldStructureName(FieldStructure f);

// Bit flags for PictureInfo::flags.
enum PictureFlag : uint32_t {
  kPicIdr = 1u << 0,             // H.264 IDR, HEVC IDR_W_RADL/IDR_N_LP, VVC IDR
  kPicCra = 1u << 1,             // HEVC/VVC CRA
  kPicBla = 1u << 2,             // HEVC BLA_*
  kPicGdr = 1u << 3,             // VVC GDR picture
  kPicRecoveryPoint = 1u << 4,   // recovery_point SEI attached (H.264/HEVC) / MPEG-2 closed_gop I frame without IDR semantics
  kPicKeyFrame = 1u << 5,        // AV1 KEY_FRAME
  kPicIntraOnly = 1u << 6,       // AV1 INTRA_ONLY_FRAME
  kPicSwitch = 1u << 7,          // AV1 SWITCH_FRAME
  kPicShowExisting = 1u << 8,    // AV1 show_existing_frame = 1 (no new coded data)
  kPicHidden = 1u << 9,          // AV1 show_frame = 0 (not displayed by this frame header)
  kPicRasl = 1u << 10,           // HEVC RASL_N/RASL_R (leading, may be skipped after CRA random access)
  kPicRadl = 1u << 11,           // HEVC RADL_N/RADL_R (decodable leading)
  kPicSubLayerNonRef = 1u << 12, // HEVC sub-layer non-reference (even nal_unit_type < 16) / VVC *_N
  kPicOpenGopStart = 1u << 13,   // I picture that starts an open GOP (CRA with leading pictures, MPEG-2 closed_gop=0, x264 non-IDR I)
  kPicClosedGopStart = 1u << 14, // IDR / MPEG-2 closed_gop=1 I picture
  kPicBrokenLink = 1u << 15,     // MPEG-2 broken_link
  kPicRepeatFirstField = 1u << 16,
  kPicTopFieldFirst = 1u << 17,
  kPicParseError = 1u << 18,     // at least one syntax problem in this picture
  kPicNoOutputOfPriorPics = 1u << 19,
  kPicSceneCut = 1u << 20,       // reserved for future use
  kPicErrorResilient = 1u << 21, // AV1 error_resilient_mode
};

struct PictureInfo {
  // ordering
  int64_t decodeIndex = -1;    // 0-based coded picture index (decode order)
  int64_t displayIndex = -1;   // derived display order index (POC rank within GOP/sequence, AV1 shown frame index, MPEG-2 temporal_reference based); -1 if unknown
  int32_t poc = 0;             // H.264/HEVC/VVC PicOrderCnt, AV1 order_hint, MPEG-2 temporal_reference
  bool pocValid = false;
  // type
  mats::PictureType type = mats::PictureType::Unknown;  // I/P/B (+SI/SP). AV1: KEY/INTRA_ONLY -> I, INTER -> P or B (B when backward references are used), SWITCH -> P
  uint32_t flags = 0;          // PictureFlag bits
  bool isKeyFrame = false;     // random access point (IDR/CRA/BLA/GDR, AV1 KEY_FRAME, MPEG-2 I)
  bool isIrap = false;         // HEVC/VVC IRAP (IDR/CRA/BLA/GDR) - equals isKeyFrame for other codecs
  bool isReference = true;     // picture is used as reference (nal_ref_idc != 0, not sub-layer non-ref, AV1 refresh_frame_flags != 0, MPEG-2 I/P)
  bool isShown = true;         // false for AV1 hidden frames
  int temporalId = 0;
  FieldStructure fieldStructure = FieldStructure::Frame;
  // size / location
  int64_t byteOffset = -1;     // byte offset of the first byte of the access unit in the fed stream (start code / OBU / IVF frame payload)
  int64_t sizeBytes = 0;       // total bytes of the access unit including start codes / OBU headers
  int nalCount = 0;            // NAL units / OBUs / start-code units
  int sliceCount = 0;          // slices (H.264/HEVC/VVC/MPEG-2) or tiles (AV1)
  int tileCount = 0;           // HEVC/VVC tiles, AV1 TileCols*TileRows
  // picture dimensions as coded (after cropping), 0 if unknown
  int width = 0;
  int height = 0;
  // quantiser statistics from slice headers (H.264/HEVC/VVC SliceQpY, MPEG-2 quantiser_scale_code of slices, AV1 base_q_idx)
  int qpMin = -1;
  int qpMax = -1;
  double qpAvg = -1.0;
  // Representative picture quantiser used by the statistics / GUI (-1 when unknown): H.264/HEVC/VVC average
  // SliceQpY over the slices, MPEG-1/2 average quantiser_scale (q_scale_type mapped, Table 7-6), AV1 base_q_idx.
  // Filled by VideoEsAnalyzer. Note: decodeIndex is the stream (decode order) index shown as "Strm".
  double qp = -1.0;
  // timing (INT64_MIN when unknown)
  int64_t pts = INT64_MIN;
  int64_t dts = INT64_MIN;
  // SEI / metadata flags
  bool hasSei = false;
  bool hasPicTiming = false;
  bool hasCcData = false;      // CEA-608/708 closed captions (A/53 T.35 SEI, MPEG-2 user data, AV1 ITU-T T.35)
  int ccPairCount = 0;
  bool hasHdrMetadata = false; // MDCV / CLL / HDR10+ / Dolby Vision RPU detected in this AU
  bool hasRecoveryPointSei = false;
  // parse diagnostics
  int parseErrors = 0;
  std::string lastError;
  // codec specific short description, e.g. "IDR_W_RADL", "TRAIL_N", "KEY_FRAME", "I (closed GOP)"
  std::string codecTypeName;

  char typeChar() const { return static_cast<char>(type); }
  // "I", "P", "B" with decoration: "I (IDR)", "I (CRA)", "B (non-ref)", "KEY", "P (hidden)"...
  std::string typeString() const;
  Json toJson() const;
};

}  // namespace codec
}  // namespace mats
