// Top-level ST 2110 / ST 2022 probe: flow discovery and classification, per-flow analysers, ST 2022-7 merging,
// PTP monitoring and the summary model (status buckets, protocol counts, bitrate). Thread-safe: one thread feeds
// packets (onPacket), any thread may query snapshots.
//
// Typical GUI use:
//   St2110Analyzer a; a.setEventSink(&bus); a.addSdp(sdpText);
//   worker thread:  reader.next(&pv) -> a.onPacket(pv)   (or UdpReceiver / GeneratorStreamer)
//   GUI timer:      a.tick(clockNow); a.summary(); a.flows(); a.flow(id, &snap); a.previewFrame(id, &frame, 320)
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Frame.h"
#include "mats/core/Json.h"
#include "mats/core/Stats.h"
#include "mats/core/Status.h"
#include "mats/st2110/Anc40.h"
#include "mats/st2110/Audio30.h"
#include "mats/st2110/Hbrmt.h"
#include "mats/st2110/Jxs22.h"
#include "mats/st2110/Packet.h"
#include "mats/st2110/Ptp.h"
#include "mats/st2110/Rtp.h"
#include "mats/st2110/Sdp.h"
#include "mats/st2110/Seamless7.h"
#include "mats/st2110/Timing21.h"
#include "mats/st2110/Types.h"
#include "mats/st2110/VideoAnalyzer.h"

namespace mats {
namespace st2110 {

struct FlowKey {
  Endpoint dst;
  Endpoint src;
  uint32_t ssrc = 0;
  bool operator<(const FlowKey& o) const {
    if (dst != o.dst) return dst < o.dst;
    if (src != o.src) return src < o.src;
    return ssrc < o.ssrc;
  }
  bool operator==(const FlowKey& o) const { return dst == o.dst && src == o.src && ssrc == o.ssrc; }
  std::string toString() const;
};

struct RecentPacket {
  uint64_t index = 0;        // packet number within the flow (1-based)
  int64_t timestampNs = 0;
  int64_t deltaNs = 0;       // receive-time delta to the previous packet of the flow ("HW delta")
  uint32_t rtpTimestamp = 0;
  int64_t sequence = 0;      // 32-bit extended sequence for -20 / -40, 16-bit RTP sequence otherwise
  bool marker = false;
  uint32_t size = 0;         // UDP payload bytes
};

struct TsFlowInfo {
  uint64_t tsPackets = 0;
  uint64_t syncErrors = 0;
  int programs = -1;          // from the PAT (-1 = not seen yet)
  int transportStreamId = -1;
  bool mpts() const { return programs > 1; }
  Json toJson() const;
};

struct FlowInfo {
  int id = 0;
  FlowKey key;
  FlowProtocol protocol = FlowProtocol::Unknown;
  std::string classification;    // "sdp" or the heuristic reason
  std::string label;             // SDP session/media name or ""
  std::string sdpMid;
  int inputId = 0;
  int vlanId = -1;
  bool isRtp = false;
  int payloadType = -1;
  uint64_t packets = 0;
  uint64_t payloadBytes = 0;
  uint64_t wireBytes = 0;
  int64_t firstSeenNs = 0;
  int64_t lastSeenNs = 0;
  double wireBitrate = 0;        // bit/s over the last second (L2 frame bytes)
  double payloadBitrate = 0;     // bit/s over the last second (UDP payload)
  double packetRate = 0;         // packets/s over the last second
  SeqCounters rtpSeq;            // 16-bit RTP sequence analysis
  uint64_t rtpErrors = 0;        // packets that failed RTP parsing in an RTP flow
  RunningStats pitNs;            // inter-packet time
  FlowStatus status = FlowStatus::Ok;
  FlowStatus worstStatus = FlowStatus::Ok;   // worst of Critical..OK since the last reset
  std::vector<std::string> statusReasons;
  bool monitored = true;
  bool active = false;
  bool timestampsPrecise = false;
  int seamlessGroup = -1;        // index into seamless() or -1
  int seamlessLeg = -1;          // 0 = A, 1 = B
  std::vector<RecentPacket> recent;  // oldest first
  std::string displayName() const;   // label or destination
  Json toJson(bool includeRecent = false) const;
};

struct FlowSnapshot {
  FlowInfo info;
  std::optional<VideoStats> video;
  std::optional<TimingStats> timing;     // -20 and -22 (when the frame rate is known)
  std::optional<AudioStats> audio;
  std::optional<AncStats> anc;
  std::optional<JxsStats> jxs;
  std::optional<HbrmtStats> hbrmt;
  std::optional<RtcpInfo> rtcp;
  std::optional<TsFlowInfo> ts;
  Json toJson(bool includeRecent = true) const;
};

struct Summary {
  int activeFlows = 0;
  int totalFlows = 0;
  double totalBitrate = 0;       // sum of the wire bitrate of active flows (bit/s)
  int networks = 0;              // distinct inputs / capture interfaces
  int alerts = 0;                // flows in Critical + Major + Minor
  std::array<int, kFlowStatusCount> statusCounts{};
  std::array<int, kProtocolCount> protocolCounts{};
  uint64_t packets = 0;
  uint64_t events = 0;
  int64_t nowNs = 0;
  bool timestampsPrecise = false;
  Json toJson() const;
};

struct AnalyzerConfig {
  VideoAnalyzerConfig video;
  ClockMode clockMode = ClockMode::Auto;
  int64_t inactiveTimeoutNs = 2000000000LL;
  int64_t statusWindowNs = 1000000000LL;
  double criticalLossRatio = 0.01;   // loss within the status window at/above this ratio -> Critical
  size_t recentPackets = 100;
  size_t classifyMaxPackets = 32;
  bool autoPairSeamless = true;      // pair flows with equal SSRC/payload type as ST 2022-7 legs
  size_t seamlessWindow = 16384;
  double audioLevelWindowMs = 400.0;
  int64_t tickIntervalNs = 10000000LL;  // internal tick driven by packet time
};

// Counts events and forwards them to the user's sink (events are delivered while the analyser lock is held:
// the sink must not call back into the analyser).
class ForwardingEventSink : public EventSink {
 public:
  void onEvent(const Event& e) override {
    ++count_;
    if (target_) target_->onEvent(e);
  }
  void setTarget(EventSink* t) { target_ = t; }
  uint64_t count() const { return count_; }

 private:
  EventSink* target_ = nullptr;
  uint64_t count_ = 0;
};

class St2110Analyzer : public PacketSink {
 public:
  explicit St2110Analyzer(const AnalyzerConfig& cfg = AnalyzerConfig());
  ~St2110Analyzer() override;
  St2110Analyzer(const St2110Analyzer&) = delete;
  St2110Analyzer& operator=(const St2110Analyzer&) = delete;

  void setEventSink(EventSink* sink);
  // Registers the media of an SDP (classification + formats; a=group:DUP creates an ST 2022-7 pair).
  Status addSdp(const std::string& sdpText);
  Status addSdp(const SdpSession& sdp);
  // Manual ST 2022-7 pairing by destination endpoints.
  void addSeamlessPair(const Endpoint& legA, const Endpoint& legB, const std::string& name = "");

  void onPacket(const PacketView& p) override;
  // Advances time (timeouts, status evaluation). Live input: call periodically with the receive clock.
  void tick(int64_t now);
  // Flushes pending frames and ST 2022-7 windows (end of a capture file).
  void finish();
  void resetErrors();
  void setMonitored(int flowId, bool monitored);

  std::vector<FlowInfo> flows(bool includeRecent = false) const;
  bool flow(int flowId, FlowSnapshot* out) const;
  bool previewFrame(int flowId, VideoFrame* out, int maxWidth = 0) const;
  PtpStats ptp() const;
  std::vector<SeamlessStats> seamless() const;
  Summary summary() const;
  Json toJson(bool includeRecent = false) const;
  uint64_t packetsProcessed() const;
  int64_t nowNs() const;

 private:
  struct FlowState;
  struct SdpBinding;
  struct SeamlessGroup;
  FlowState* findOrCreate(const PacketView& p, uint32_t ssrc, bool* created);
  void applyBinding(FlowState& f, const SdpBinding& b);
  void setProtocol(FlowState& f, FlowProtocol p, const AudioFormat* heuristicAudio = nullptr);
  void classifyPending(FlowState& f, bool final);
  void dispatch(FlowState& f, const PacketView& p);
  void tickLocked(int64_t now);
  void evaluateStatus(FlowState& f, int64_t now);
  void autoPair(FlowState& f);
  FlowSnapshot snapshotLocked(const FlowState& f) const;
  Summary summaryLocked() const;

  AnalyzerConfig cfg_;
  mutable std::mutex mutex_;
  ForwardingEventSink forward_;
  std::vector<std::unique_ptr<FlowState>> flows_;
  std::map<FlowKey, int> index_;
  std::vector<std::unique_ptr<SdpBinding>> bindings_;
  std::vector<std::unique_ptr<SeamlessGroup>> groups_;
  PtpAnalyzer ptp_;
  FlowEventEmitter ptpEvents_;
  FlowEventEmitter systemEvents_;
  std::set<int> networks_;
  uint64_t packets_ = 0;
  int64_t now_ = INT64_MIN;
  int64_t lastTick_ = INT64_MIN;
  int64_t lastStatusEval_ = INT64_MIN;
  bool precise_ = false;
};

}  // namespace st2110
}  // namespace mats
