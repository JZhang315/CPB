// ST 2110-30 (L16/L24 PCM) and ST 2110-31 (AM824, partial) audio flow analysis.
#pragma once
#include <cstdint>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Stats.h"
#include "mats/st2110/FlowEvents.h"
#include "mats/st2110/Packet.h"
#include "mats/st2110/Rtp.h"
#include "mats/st2110/Types.h"

namespace mats {
namespace st2110 {

constexpr double kSilenceDbfs = -144.0;

struct AudioChannelLevel {
  double peakDbfs = kSilenceDbfs;      // sample peak of the last complete window (dBFS, full scale = 0 dB)
  double rmsDbfs = kSilenceDbfs;       // RMS of the last complete window (full-scale sine = -3.01 dBFS)
  double peakHoldDbfs = kSilenceDbfs;  // highest sample peak since reset
};

struct AudioStats {
  AudioFormat format;
  bool formatFromSdp = false;
  uint64_t packets = 0;
  uint64_t samplesPerChannel = 0;
  int samplesPerPacket = 0;            // from payload size (or RTP timestamp step)
  double measuredPtimeMs = 0;          // mean arrival interval
  RunningStats packetIntervalNs;
  uint64_t sizeErrors = 0;             // payload not a whole number of sample frames / unexpected size
  uint64_t tsDiscontinuities = 0;      // RTP timestamp step != samples per packet (after accounting for losses)
  std::vector<AudioChannelLevel> levels;
  Json toJson() const;
};

class AudioAnalyzer {
 public:
  explicit AudioAnalyzer(double levelWindowMs = 400.0);
  void setFormat(const AudioFormat& f);
  void setEvents(FlowEventEmitter* ev) { events_ = ev; }
  void onPacket(const PacketView& p, const RtpHeader& h);
  // Publishes the levels of a partially filled measurement window (end of a capture).
  void flush();
  void resetCounters();
  const AudioStats& stats() const { return st_; }

 private:
  void publishWindow();
  AudioStats st_;
  FlowEventEmitter* events_ = nullptr;
  double windowMs_;
  int64_t windowSamples_ = 0;
  int64_t inWindow_ = 0;
  std::vector<double> sumSq_;
  std::vector<double> peak_;
  bool haveLast_ = false;
  uint32_t lastTs_ = 0;
  uint16_t lastSeq_ = 0;
  int64_t lastArrival_ = 0;
};

}  // namespace st2110
}  // namespace mats
