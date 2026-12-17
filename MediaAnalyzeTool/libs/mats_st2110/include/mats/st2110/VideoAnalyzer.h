// ST 2110-20 (RFC 4175) flow analyser: SRD statistics, packing mode, frame boundaries and integrity, sequence
// analysis, frame reconstruction into mats::VideoFrame, picture checks (frozen / black / no signal) and ST 2110-21
// timing (through TimingAnalyzer).
#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Json.h"
#include "mats/st2110/FlowEvents.h"
#include "mats/st2110/Packet.h"
#include "mats/st2110/Rfc4175.h"
#include "mats/st2110/Rtp.h"
#include "mats/st2110/Timing21.h"
#include "mats/st2110/Types.h"

namespace mats {
namespace st2110 {

enum class EpisodeKind { Frozen = 0, Black, NoSignal };
const char* episodeKindName(EpisodeKind k);

struct Episode {
  EpisodeKind kind = EpisodeKind::Frozen;
  int64_t startNs = 0;
  int64_t endNs = -1;        // -1 while ongoing
  uint64_t frames = 0;       // frames affected (frozen / black)
  bool ongoing() const { return endNs < 0; }
  Json toJson() const;
};

// Bounded history of picture-check episodes (default 24 h).
class EpisodeHistory {
 public:
  explicit EpisodeHistory(int64_t spanNs = 24LL * 3600 * 1000000000LL, size_t maxEpisodes = 2000)
      : span_(spanNs), max_(maxEpisodes) {}
  void start(EpisodeKind k, int64_t t);
  void extend(EpisodeKind k);   // count one more frame in the ongoing episode
  void end(EpisodeKind k, int64_t t);
  bool active(EpisodeKind k) const;
  void prune(int64_t now);
  std::vector<Episode> episodes() const { return std::vector<Episode>(list_.begin(), list_.end()); }
  void clear() { list_.clear(); }

 private:
  Episode* ongoing(EpisodeKind k);
  int64_t span_;
  size_t max_;
  std::deque<Episode> list_;
};

struct PictureCheckConfig {
  bool enabled = true;
  double blackMeanMax8 = 20.0;      // mean luma (8-bit scale) at or below which a frame is black...
  int blackPeakMax8 = 40;           // ...when also no sample exceeds this (8-bit scale)
  double freezeMadMax8 = 0.0;       // mean absolute difference (8-bit scale, sample grid) for "frozen"; 0 = identical
  int freezeMinFrames = 1;          // identical consecutive frames needed before a freeze episode starts
  int64_t noSignalTimeoutNs = 500000000LL;
  int64_t historySpanNs = 24LL * 3600 * 1000000000LL;
};

struct PictureCheckStats {
  bool enabled = false;
  bool supported = false;           // reconstruction available for this format
  uint64_t framesChecked = 0;
  uint64_t frozenFrames = 0;
  uint64_t blackFrames = 0;
  uint64_t frozenEpisodes = 0;
  uint64_t blackEpisodes = 0;
  uint64_t noSignalEpisodes = 0;
  bool frozenActive = false;
  bool blackActive = false;
  bool noSignalActive = false;
  double lastLumaMean8 = 0;
  std::vector<Episode> episodes;    // within the history span
  Json toJson() const;
};

struct FrameIntegrity {
  uint64_t totalFrames = 0;          // frames (fields for interlace) finished
  uint64_t completeFrames = 0;
  uint64_t incompleteFrames = 0;
  uint64_t framesWithMissingLines = 0;
  uint64_t missingLines = 0;         // lines without any sample data
  uint64_t partialLines = 0;         // lines with some but not all pixels
  uint64_t outOfOrderFrames = 0;     // frames with reordered packets or SRD positions going backwards
  uint64_t markerMissing = 0;        // frames ended by an RTP timestamp change instead of the marker bit
  uint64_t missingPackets = 0;       // missing packets inside frames (sequence span)
  uint64_t latePackets = 0;          // packets for an already finished frame
  int lastFrameMissingLines = 0;
  int lastFrameMissingPackets = 0;
  bool lastFrameComplete = false;
  Json toJson() const;
};

struct VideoStats {
  VideoFormat format;
  PgroupInfo pgroup;
  bool formatFromSdp = false;
  bool reconstructionSupported = false;
  uint64_t packets = 0;
  uint64_t parseErrors = 0;
  // frame analysis
  int packetsPerFrameCur = 0;
  int packetsPerFrameMin = 0;
  int packetsPerFrameMax = 0;
  std::array<uint64_t, 5> srdCountHist{{0, 0, 0, 0, 0}};   // index = SRDs per packet (1..3), [4] = more than 3
  int srdLengthMin = 0;
  int srdLengthMax = 0;
  int srdLengthLast = 0;
  int payloadMin = 0;
  int payloadMax = 0;
  Packing packingDetected = Packing::Unknown;
  bool multiLinePackets = false;      // packets spanning lines (2+ SRDs) seen
  bool fieldBitSeen = false;
  double measuredFrameRate = 0;
  uint32_t lastRtpTimestamp = 0;
  // sequence analysis (32-bit extended sequence number from the RFC 4175 header)
  SeqCounters extSeq;
  uint32_t lastExtSeq = 0;
  FrameIntegrity integrity;
  PictureCheckStats picture;
  Json toJson() const;
};

struct VideoAnalyzerConfig {
  bool reconstruct = true;
  PictureCheckConfig picture;
  TimingConfig timing;
};

class VideoAnalyzer {
 public:
  explicit VideoAnalyzer(const VideoAnalyzerConfig& cfg = VideoAnalyzerConfig());

  // Format from SDP (or generator). Without it the raster/sampling is inferred heuristically.
  void setFormat(const VideoFormat& f);
  void setEvents(FlowEventEmitter* ev) { events_ = ev; }
  void setTimingConfig(const TimingConfig& t);

  void onPacket(const PacketView& p, const RtpHeader& h);
  void tick(int64_t nowNs);   // no-signal detection / finalisation of a stalled frame
  void flush();               // finish a pending frame (end of file)
  void resetCounters();

  VideoStats stats() const;
  const TimingStats& timing() const { return timing_.stats(); }
  // Last completely received frame (reconstructed). Returns false if none is available.
  bool lastFrame(VideoFrame* out, int maxWidth = 0) const;
  int64_t framesReconstructed() const { return framesReconstructed_; }

 private:
  struct CurFrame {
    bool active = false;
    uint32_t rtpTs = 0;
    int64_t firstRx = 0;
    int64_t lastRx = 0;
    int packets = 0;
    int duplicates = 0;
    bool marker = false;
    bool outOfOrder = false;
    bool field = false;
    bool startsAtBegin = false;
    int64_t minExt = 0;
    int64_t maxExt = 0;
    int64_t lastPos = -1;
    std::vector<int64_t> arrivals;
  };
  void startFrame(const RtpHeader& h, const PacketView& p, const Rfc4175Packet& r);
  void finishFrame(int64_t now);
  void ensureBuffers();
  void inferFormat();
  void runPictureChecks(int64_t t);
  int linesPerUnit() const;

  VideoAnalyzerConfig cfg_;
  VideoStats st_;
  FlowEventEmitter* events_ = nullptr;
  TimingAnalyzer timing_;
  SequenceTracker extSeq_{32, 1 << 16};
  CurFrame cur_;
  bool haveFormat_ = false;
  bool lastFinishedValid_ = false;
  uint32_t lastFinishedTs_ = 0;
  uint32_t prevFrameTs_ = 0;
  bool havePrevFrameTs_ = false;
  int64_t lastPacketNs_ = INT64_MIN;
  TimestampSource tsSource_ = TimestampSource::Unknown;
  bool firstUnit_ = true;
  std::vector<int> rowBytes_;
  int maxLineBytes_ = 0;
  // heuristics (no SDP)
  int maxRowSeen_ = -1;
  std::array<uint64_t, 8> ratioVotes_{{0, 0, 0, 0, 0, 0, 0, 0}};
  int lastSrdRow_ = -1;
  int lastSrdOffset_ = -1;
  int lastSrdLen_ = 0;
  int framesForInference_ = 0;
  RunningStats frameIntervalTicks_;
  bool bpmCandidate_ = true;
  // reconstruction
  VideoFrame building_;
  VideoFrame complete_;
  bool haveComplete_ = false;
  std::vector<int> rowPixels_;
  int64_t framesReconstructed_ = 0;
  int freezeRun_ = 0;
  EpisodeHistory history_;
};

}  // namespace st2110
}  // namespace mats
