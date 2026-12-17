#pragma once
// Internal: SyntaxTracer context and per codec entry points.
#include <map>

#include "SyntaxTraceReader.h"
#include "mats/codec/Av1Parser.h"
#include "mats/codec/H264Parser.h"
#include "mats/codec/HevcParser.h"
#include "mats/codec/Mpeg2VideoParser.h"
#include "mats/codec/SyntaxTrace.h"
#include "mats/codec/VvcParser.h"

namespace mats {
namespace codec {

struct SyntaxTracer::Context {
  // H.264
  std::map<int, H264Sps> h264Sps;
  std::map<int, H264Pps> h264Pps;
  int h264LastSpsId = -1;
  // HEVC
  std::map<int, HevcVps> hevcVps;
  std::map<int, HevcSps> hevcSps;
  std::map<int, HevcPps> hevcPps;
  int hevcLastSpsId = -1;
  // VVC
  std::map<int, int> vvcPpsToSps;
  std::map<int, VvcVps> vvcVps;
  std::map<int, VvcSps> vvcSps;
  std::map<int, VvcPps> vvcPps;          // SPS dependent derivations applied (deriveVvcPpsWithSps)
  VvcPictureHeader vvcLastPh;            // last PH_NUT (for slices without an embedded picture header)
  VvcBufferingPeriod vvcLastBp;          // last buffering period SEI (for pic_timing)
  // MPEG-1/2
  bool mpegSeqValid = false;
  bool mpeg1 = true;                 // until a sequence_extension is seen
  Mpeg2SequenceHeader mpegSeq;
  Mpeg2SequenceExtension mpegSeqExt;
  bool mpegScalableValid = false;
  Mpeg2SequenceScalableExtension mpegScalable;
  Mpeg2PictureCodingExtension mpegPce;
  bool mpegPceValid = false;
  int mpegLastStartCode = -1;        // start code value of the previous unit (extension / user data context)
  // AV1
  bool av1SeqValid = false;
  Av1SequenceHeader av1Seq;
};

namespace trace {

// Each function traces the unit into root (root->name already set) and updates the context.
// `observeOnly` = update the context without building a tree (root may be null).
void traceH264(SyntaxTracer::Context& ctx, const SyntaxUnit& unit, const uint8_t* bytes, size_t size,
               SyntaxElement* root, bool observeOnly);
void traceHevc(SyntaxTracer::Context& ctx, const SyntaxUnit& unit, const uint8_t* bytes, size_t size,
               SyntaxElement* root, bool observeOnly);
void traceVvc(SyntaxTracer::Context& ctx, const SyntaxUnit& unit, const uint8_t* bytes, size_t size,
              SyntaxElement* root, bool observeOnly);
void traceMpeg2(SyntaxTracer::Context& ctx, const SyntaxUnit& unit, const uint8_t* bytes, size_t size,
                SyntaxElement* root, bool observeOnly);
void traceAv1(SyntaxTracer::Context& ctx, const SyntaxUnit& unit, const uint8_t* bytes, size_t size,
              SyntaxElement* root, bool observeOnly, const Av1FrameHeader* oracle);

// Reads the Annex B start code (zero_byte + start_code_prefix_one_3bytes) at the start of the unit.
void traceStartCode(TraceReader& r, size_t headerOffset);

}  // namespace trace
}  // namespace codec
}  // namespace mats
