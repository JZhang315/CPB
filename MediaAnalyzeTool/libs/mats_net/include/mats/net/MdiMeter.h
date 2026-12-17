// RFC 4445 Media Delivery Index (Delay Factor / Media Loss Rate) and a minimal TS continuity tracker.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Stats.h"
#include "mats/net/QosStats.h"

namespace mats {
namespace net {

// Tracks continuity_counter over all PIDs (ISO 13818-1 2.4.3.3) to estimate lost TS packets without mats_ts.
class TsCcTracker {
 public:
  struct Result {
    int packets = 0;      // TS packets parsed in this call
    int ccErrors = 0;     // continuity errors detected
    int lostEstimate = 0; // estimated lost packets ((cc - expected) mod 16 summed over errors)
  };
  // data must be a whole number of TS packets (188/192/204 detected from size; 192 = timestamped, 204 = RS).
  Result feed(const uint8_t* data, size_t size);
  uint64_t packets() const { return packets_; }
  uint64_t ccErrors() const { return ccErrors_; }
  uint64_t lostPackets() const { return lost_; }
  int packetSize() const { return packetSize_; }
  void reset();
  // 188 when size % 188 == 0, else 204, else 192, else 0.
  static int tsPacketSizeFor(size_t size);

 private:
  int packetSize_ = 0;
  std::vector<int8_t> lastCc_;  // per PID, -1 unknown
  uint64_t packets_ = 0, ccErrors_ = 0, lost_ = 0;
};

// Media Delivery Index meter. Feed every network packet carrying TS payload with its arrival time.
// Intervals (default 1 s) close when an arrival crosses the boundary; DF is computed per RFC 4445 4.1 from the
// virtual buffer drained at the nominal rate (or the measured rate of the interval when no nominal rate is set):
// DF[ms] = (max VB(post) - min VB(pre)) / MR. MLR = TS packets lost in the interval, normalised to intervalSec.
// Not thread-safe: feed and read from one thread (sources publish copies of stats() in their QosStats).
class MdiMeter {
 public:
  struct Config {
    double nominalBitrate = 0;    // bits/s; 0 = use measured rate of each interval
    double intervalSec = 1.0;
    double dfWarningMs = 50.0;    // Event mdi_df_high when DF exceeds this (0 disables)
    size_t historySamples = 3600; // TimeSeries depth
  };
  MdiMeter();
  explicit MdiMeter(const Config& config);

  void setEventEmitter(const EventEmitter* emitter) { emitter_ = emitter; }
  void setNominalBitrate(double bps) { config_.nominalBitrate = bps; }
  const Config& config() const { return config_; }

  // arrivalNs: monotonic ns; bytes: TS payload bytes; lostPackets: TS packets lost before this one (RTP/CC).
  // Returns true when a measurement interval was closed by this call.
  bool addPacket(int64_t arrivalNs, size_t bytes, int lostPackets = 0);
  // Closes the running interval (end of stream / input loss). Returns true when an interval was closed.
  bool flush(int64_t nowNs);
  // Adds losses detected without an accompanying packet (e.g. from an input-loss episode).
  void addLoss(int lostPackets);

  const MdiStats& stats() const { return stats_; }
  const TimeSeries& dfSeries() const { return dfSeries_; }    // t = seconds since first packet
  const TimeSeries& mlrSeries() const { return mlrSeries_; }
  void reset();

 private:
  struct Arrival {
    int64_t t;
    size_t bytes;
  };
  void closeInterval(int64_t endNs);

  Config config_;
  const EventEmitter* emitter_ = nullptr;
  MdiStats stats_;
  TimeSeries dfSeries_;
  TimeSeries mlrSeries_;
  std::vector<Arrival> arrivals_;
  int64_t firstNs_ = -1;
  int64_t intervalStartNs_ = -1;
  uint64_t intervalBytes_ = 0;
  uint64_t intervalLost_ = 0;
  uint64_t pendingLost_ = 0;
  double dfSum_ = 0, mlrSum_ = 0;
  bool dfHighActive_ = false;
};

}  // namespace net
}  // namespace mats
