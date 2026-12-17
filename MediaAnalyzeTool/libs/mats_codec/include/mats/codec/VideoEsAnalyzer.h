#pragma once
// Codec agnostic video elementary stream analyser: picture index, GOP statistics, header tree and
// encoder parameter summary for H.264 / HEVC / VVC / MPEG-1/2 video / AV1 (OBU, Annex B, IVF).
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/codec/CodecCommon.h"
#include "mats/codec/CodecId.h"
#include "mats/codec/PictureInfo.h"
#include "mats/codec/Dpb.h"
#include "mats/codec/HrdBuffer.h"
#include "mats/codec/StreamStats.h"
#include "mats/codec/SyntaxTrace.h"
#include "mats/core/Status.h"

namespace mats {
namespace codec {

class H264Parser;
class HevcParser;
class VvcParser;
class Mpeg2VideoParser;
class Av1Parser;
class Vp9Parser;
class Avs3Parser;
class AnalyzerExtras;

// Per picture type statistics.
struct PictureTypeStats {
  int64_t count = 0;
  int64_t bytes = 0;
  int64_t sizeMin = 0;
  int64_t sizeMax = 0;
  double sizeAvg = 0.0;
  double bitsShare = 0.0;   // 0..1 share of the total bytes
  Json toJson() const;
};

// One GOP (from an I/key picture up to the picture before the next one, decode order).
struct GopInfo {
  int64_t index = 0;
  int64_t startDecodeIndex = 0;
  int64_t pictureCount = 0;
  int64_t bytes = 0;
  int iCount = 0, pCount = 0, bCount = 0;
  bool startsWithIdr = false;    // IDR / AV1 KEY / MPEG-2 closed_gop
  bool closed = true;            // closed GOP (no leading pictures referencing the previous GOP)
  bool hasBrokenLink = false;
  double bitrateBps = 0.0;       // bytes*8*fps/pictureCount (0 when fps unknown)
  double durationSec = 0.0;
  std::string pattern;           // decode order types e.g. "IBBPBBP"
  Json toJson() const;
};

struct GopStats {
  int64_t pictureCount = 0;
  int64_t gopCount = 0;          // number of started GOPs (I to I)
  int gopLengthMin = 0;          // in pictures (complete GOPs only)
  int gopLengthMax = 0;
  double gopLengthAvg = 0.0;
  int64_t idrCount = 0;          // IDR / AV1 KEY / VVC IDR
  int64_t keyFrameCount = 0;     // all random access points (IDR+CRA+BLA+GDR / KEY / MPEG-2 I)
  int idrIntervalMin = 0;        // pictures between IDRs
  int idrIntervalMax = 0;
  double idrIntervalAvg = 0.0;
  int64_t openGopCount = 0;
  int64_t closedGopCount = 0;
  std::string pattern;           // decode order picture types of the first pictures ("IBBPBBP...") up to patternMaxLength
  int maxConsecutiveB = 0;
  bool bPyramid = false;         // some B picture is used as reference
  bool hasBFrames = false;
  PictureTypeStats iStats, pStats, bStats, otherStats;
  int64_t largestPictureIndex = -1;
  int64_t largestPictureSize = 0;
  int64_t smallestPictureIndex = -1;
  int64_t smallestPictureSize = 0;
  int64_t totalBytes = 0;
  double frameRate = 0.0;        // from stream headers or setFrameRate()
  double durationSec = 0.0;      // pictureCount / frameRate (shown pictures)
  double avgBitrateBps = 0.0;
  double gopBitrateMinBps = 0.0;
  double gopBitrateMaxBps = 0.0;
  int64_t referenceCount = 0;
  int64_t nonReferenceCount = 0;
  int64_t hiddenCount = 0;       // AV1 frames with show_frame = 0
  int64_t fieldCount = 0;        // field pictures
  int64_t parseErrorPictures = 0;
  std::vector<GopInfo> gops;
  Json toJson() const;
};

class VideoEsAnalyzer {
 public:
  struct Options {
    size_t maxStoredPictures = 0;   // 0 = unlimited; otherwise only the last N PictureInfo are kept (stats stay complete)
    size_t patternMaxLength = 64;   // GopStats::pattern length
    size_t maxGopInfos = 100000;    // cap on GopStats::gops
    bool keepSeiJson = true;        // keep last SEI of each type in headersJson()
    // Stream viewer / DPB / buffer panels (H.264, HEVC, VVC (units only), MPEG-1/2, AV1)
    bool collectSyntaxUnits = true; // SyntaxUnit list (+ context units needed for syntaxTree())
    size_t maxStoredUnits = 0;      // 0 = unlimited; otherwise only the last N units are kept
    bool retainStreamBytes = false; // keep the fed bytes so that unitBytes() / syntaxTree(index) work without a file
    size_t maxRetainedBytes = size_t(1) << 30;  // retention stops (unitBytes() fails for later units) beyond this
    bool collectDpb = true;         // DpbSnapshot per picture
    size_t maxStoredSnapshots = 0;  // 0 = unlimited
  };

  explicit VideoEsAnalyzer(CodecId codec = CodecId::Unknown);
  VideoEsAnalyzer(CodecId codec, const Options& options);
  ~VideoEsAnalyzer();
  VideoEsAnalyzer(const VideoEsAnalyzer&) = delete;
  VideoEsAnalyzer& operator=(const VideoEsAnalyzer&) = delete;

  // Codec can be set/changed before the first byte is fed; Unknown = auto detect (detectVideoCodec) on first feed.
  void setCodec(CodecId codec);
  CodecId codec() const { return codec_; }
  StreamFormat streamFormat() const { return format_; }
  // External frame rate (e.g. from PES timing or container); used when headers carry no timing info.
  void setFrameRate(double fps) { externalFps_ = fps; }
  void setEventSink(mats::EventSink* sink, const std::string& source = "", int pid = -1);
  // Called for every completed picture (after decodeIndex/pts/dts assignment).
  void setPictureCallback(std::function<void(const PictureInfo&)> cb) { pictureCb_ = std::move(cb); }

  // Raw elementary stream bytes (file blocks). Any chunk size; byte offsets are stream relative.
  void feed(const uint8_t* data, size_t size);
  // PES delivered payload: a chunk with optional timing. The chunk may start/stop anywhere relative to access
  // unit boundaries; pts/dts (INT64_MIN when absent) are attached to the first picture whose first byte lies
  // in this chunk. byteOffset is currently NOT used: PictureInfo::byteOffset and syntax-unit offsets are always
  // running ES byte counts (bytes fed so far). Callers that need transport/file offsets keep their own
  // ES-offset -> source-offset map (as the TS analyzer's StreamIndex and the GUI modules do).
  void feedAccessUnit(const uint8_t* data, size_t size, int64_t pts, int64_t dts, int64_t byteOffset = -1);
  void feedPes(const uint8_t* payload, size_t size, int64_t pts, int64_t dts, int64_t byteOffset = -1) {
    feedAccessUnit(payload, size, pts, dts, byteOffset);
  }
  // End of stream: emits the last picture.
  void flush();
  void reset();

  // Results
  const std::vector<PictureInfo>& pictures() const { return pictures_; }
  int64_t pictureCount() const { return pictureCounter_; }
  GopStats gopStats() const;
  // Nested name/value tree of all parsed parameter sets / sequence headers / last SEI messages.
  Json headersJson() const;
  // Ordered human readable summary (codec, profile, resolution, ..., encoder options).
  NameValueList encoderParameters() const;
  // Compact Json for the CLI: codec, stream info, gop stats, encoder parameters, pictures count.
  Json summary() const;
  // Frame rate from headers (VUI / timing_info / sequence_header) or external, 0 when unknown.
  double frameRate() const;
  // Picture width/height (cropped) from the active sequence parameters, 0 when unknown.
  int width() const;
  int height() const;
  int64_t bytesFed() const { return bytesFed_; }
  int64_t parseErrorCount() const { return parseErrors_; }
  const EncoderInfo& encoderInfo() const;

  // Access to the codec specific parser (nullptr when not that codec).
  const H264Parser* h264() const { return h264_.get(); }
  const HevcParser* hevc() const { return hevc_.get(); }
  const VvcParser* vvc() const { return vvc_.get(); }
  const Mpeg2VideoParser* mpeg2() const { return mpeg2_.get(); }
  const Av1Parser* av1() const { return av1_.get(); }
  const Vp9Parser* vp9() const { return vp9_.get(); }
  const Avs3Parser* avs3() const { return avs3_.get(); }

  // ---- "Stream" panel: picture level statistics (QP, bit allocation, instant bitrate, encode ratio...)
  StreamStats streamStats(bool includeSeries = true) const;

  // ---- "DPB" panel (H.264, HEVC, AV1, MPEG-1/2; VVC: not available)
  bool dpbSupported() const;
  // Called for every picture with the DPB as seen by that picture (entry display indices may still be -1).
  void setDpbCallback(std::function<void(const DpbSnapshot&)> cb);
  // Stored snapshots in decode order (raw, as delivered to the callback).
  const std::vector<DpbSnapshot>& dpbSnapshots() const;
  // Snapshot of one picture with display indices resolved from the stored pictures. False when unknown.
  bool dpbSnapshot(int64_t decodeIndex, DpbSnapshot* out) const;
  // Pictures still waiting for output at the end of the stream (after flush()), in output order.
  const std::vector<int64_t>& dpbFinalOutputs() const;

  // ---- "Buffer" panel: CPB / VBV leaky bucket
  // Configuration derived from the stream (HRD parameters, VBV, or estimation when absent).
  CpbConfig cpbConfig() const;
  const std::vector<CpbPictureInput>& cpbInputs() const;
  // Runs the simulation with the derived (or a user supplied) configuration. emitEvents forwards
  // cpb_underflow / cpb_overflow events to the event sink.
  CpbSimulation simulateCpb(bool emitEvents = false) const;
  CpbSimulation simulateCpb(const CpbConfig& config, bool emitEvents = false) const;

  // ---- "Stream Viewer": syntax units, syntax trees, raw bytes
  const std::vector<SyntaxUnit>& syntaxUnits() const;
  // Unit by its index (SyntaxUnit::index); nullptr when unknown or dropped (maxStoredUnits).
  const SyntaxUnit* syntaxUnit(int64_t unitIndex) const;
  // Raw bytes of a unit (needs Options::retainStreamBytes, or use the file with SyntaxUnit offset/size).
  bool unitBytes(int64_t unitIndex, std::vector<uint8_t>* out) const;
  // Syntax tree of a unit from the retained bytes, or from caller supplied unit bytes (e.g. read from the file).
  mats::Status syntaxTree(int64_t unitIndex, SyntaxElement* root) const;
  mats::Status syntaxTree(int64_t unitIndex, const uint8_t* unitData, size_t unitSize, SyntaxElement* root) const;
  // Decode index of the picture (access unit / temporal unit) containing the unit, -1 when none.
  int64_t pictureIndexOfUnit(int64_t unitIndex) const;

 private:
  struct TimingTag {
    int64_t streamOffset;  // ES offset where the PES chunk starts
    int64_t pts;
    int64_t dts;
  };
  struct Impl;
  void ensureBackend(const uint8_t* data, size_t size);
  void onPicture(PictureInfo pic);
  void updateGopStats(const PictureInfo& pic);

  CodecId codec_ = CodecId::Unknown;
  StreamFormat format_ = StreamFormat::Unknown;
  Options options_;
  double externalFps_ = 0.0;
  mats::EventEmitter events_;
  int pid_ = -1;
  std::function<void(const PictureInfo&)> pictureCb_;
  std::vector<PictureInfo> pictures_;
  int64_t pictureCounter_ = 0;
  int64_t bytesFed_ = 0;
  int64_t parseErrors_ = 0;
  std::vector<TimingTag> timingTags_;
  std::vector<uint8_t> detectBuffer_;
  std::unique_ptr<H264Parser> h264_;
  std::unique_ptr<HevcParser> hevc_;
  std::unique_ptr<VvcParser> vvc_;
  std::unique_ptr<Mpeg2VideoParser> mpeg2_;
  std::unique_ptr<Av1Parser> av1_;
  std::unique_ptr<Vp9Parser> vp9_;
  std::unique_ptr<Avs3Parser> avs3_;
  std::unique_ptr<Impl> impl_;
  std::unique_ptr<AnalyzerExtras> extras_;   // stream viewer / DPB / CPB / statistics (VideoEsAnalyzerExt.cpp)
  std::function<void(const DpbSnapshot&)> dpbCb_;
  void createExtras();
};

}  // namespace codec
}  // namespace mats
