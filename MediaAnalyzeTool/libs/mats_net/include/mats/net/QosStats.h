// QoS statistics exposed by network input sources (UDP/RTP/SRT/DVB). All structs are plain copies
// (no deques) so InputSource::qosSnapshot() can hand them to GUI threads cheaply.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Json.h"

namespace mats {
namespace net {

// Inter-arrival time statistics of datagrams (milliseconds).
struct IatStats {
  uint64_t count = 0;
  double minMs = 0;
  double maxMs = 0;
  double meanMs = 0;
  double stddevMs = 0;
  double lastMs = 0;
  double jitterMs = 0;          // RFC 3550 style smoothed |IAT - meanIAT| estimator (J += (|D|-J)/16)
  double histogramBinMs = 1.0;  // width of one histogram bin
  std::vector<uint64_t> histogram;  // IAT distribution (last bin = overflow)
  Json toJson() const;
};

// RFC 3550 receiver statistics (A.1 / A.8) + MATS extras.
struct RtpStats {
  bool active = false;          // RTP header parsing active (detected or forced)
  uint32_t ssrc = 0;
  int payloadType = -1;
  uint32_t clockRate = 90000;   // RTP clock used for jitter (90 kHz for PT 33 MP2T)
  uint64_t packets = 0;         // received (including duplicates)
  uint64_t expected = 0;        // from extended sequence numbers
  uint64_t lost = 0;            // expected - unique received (never negative)
  uint64_t duplicates = 0;
  uint64_t reordered = 0;       // arrived out of order but still delivered/accounted
  uint64_t late = 0;            // arrived after the reordering window had been flushed (dropped)
  uint64_t sequenceDiscontinuities = 0;  // large jumps (> 3000) -> resync
  uint64_t lossEvents = 0;      // number of gaps
  uint64_t maxBurstLoss = 0;    // largest single gap in packets
  uint64_t ssrcChanges = 0;
  double jitterMs = 0;          // current interarrival jitter (RFC 3550 A.8), ms
  double jitterMaxMs = 0;
  int lastSeq = -1;
  uint32_t lastTimestamp = 0;
  int64_t lastLossWallNs = 0;
  // SMPTE 2022-1 FEC detection only (ports +2 / +4), packets are counted but NOT used for recovery.
  bool fecDetected = false;
  uint64_t fecRowPackets = 0;   // port + 4 (row FEC stream per SMPTE 2022-1 default: column on +2, row on +4)
  uint64_t fecColPackets = 0;   // port + 2
  Json toJson() const;
};

// RFC 4445 Media Delivery Index.
struct MdiStats {
  bool active = false;
  double dfMs = 0;              // Delay Factor of the last closed interval (ms)
  double dfMaxMs = 0;
  double dfAvgMs = 0;
  double mlr = 0;               // Media Loss Rate: lost TS packets in the last interval (per second interval)
  double mlrMax = 0;
  double mlrAvg = 0;
  uint64_t lostPacketsTotal = 0;
  double mediaRateBps = 0;      // nominal rate when configured, else measured rate of the last interval
  uint64_t intervals = 0;       // number of closed measurement intervals
  Json toJson() const;
};

// libsrt receiver side statistics (srt_bistats, instantaneous values).
struct SrtStats {
  bool connected = false;
  int latencyMs = 0;            // negotiated receive latency
  double rttMs = 0;
  double bandwidthMbps = 0;     // estimated link bandwidth
  double recvRateMbps = 0;
  double sendRateMbps = 0;
  int64_t pktReceived = 0;      // total
  int64_t pktLost = 0;          // total receiver side detected losses
  int64_t pktRetransmitted = 0; // total retransmitted packets received
  int64_t pktDropped = 0;       // total too-late dropped
  int64_t pktBelated = 0;       // total belated
  int64_t pktFlightSize = 0;
  int64_t bytesReceived = 0;
  int64_t rcvBufferBytes = 0;   // currently buffered (undelivered) bytes
  double rcvBufferMs = 0;       // currently buffered time
  int reconnects = 0;
  Json toJson() const;
};

// Linux DVB frontend signal statistics.
struct DvbSignalStats {
  bool lock = false;
  bool hasSignal = false, hasCarrier = false, hasViterbi = false, hasSync = false;
  uint32_t statusFlags = 0;     // raw fe_status bit mask
  double strengthDbm = 0;       // NaN when unknown
  double strengthPercent = -1;  // 0..100, -1 unknown
  double snrDb = 0;             // NaN when unknown
  double ber = 0;               // bit error rate (pre-FEC when available)
  int64_t uncorrectedBlocks = 0;
  std::string deliverySystem;
  Json toJson() const;
};

struct QosStats {
  RtpStats rtp;
  MdiStats mdi;
  IatStats iat;
  SrtStats srt;
  DvbSignalStats dvb;
  double bitrateBps = 0;        // current (1 s window) payload bitrate
  double bitrateAvgBps = 0;     // since open
  uint64_t datagrams = 0;       // datagrams / messages received
  uint64_t tsPackets = 0;       // TS packets seen by the CC tracker
  uint64_t ccErrors = 0;        // TS continuity counter errors (all PIDs, excluding null PID)
  uint64_t inputLossCount = 0;  // number of "input_loss" episodes
  bool inputLost = false;       // currently in an input loss episode
  int64_t lastLossWallNs = 0;   // wall time of the last input loss / RTP loss
  Json toJson() const;
};

}  // namespace net
}  // namespace mats
