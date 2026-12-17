#pragma once
// MPEG program stream (ISO/IEC 13818-1 clause 2.5 and MPEG-1 system streams) analysis.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/ts/Pes.h"
#include "mats/ts/StreamTypes.h"

namespace mats {
namespace ts {

struct PsPackHeader {
  bool mpeg1 = false;
  int64_t scr = kInvalidTimestamp;  // 27 MHz
  uint32_t muxRateBps = 0;          // program_mux_rate * 50 * 8
  uint8_t stuffingLength = 0;
  Json toJson() const;
};

struct PsSystemHeader {
  uint32_t rateBoundBps = 0;
  uint8_t audioBound = 0;
  bool fixedFlag = false, cspsFlag = false, systemAudioLock = false, systemVideoLock = false;
  uint8_t videoBound = 0;
  bool packetRateRestriction = false;
  struct StreamBound {
    uint8_t streamId = 0;
    bool bufferBoundScale = false;
    uint16_t bufferSizeBound = 0;
    uint32_t bufferSizeBytes() const { return uint32_t(bufferSizeBound) * (bufferBoundScale ? 1024u : 128u); }
  };
  std::vector<StreamBound> streams;
  Json toJson() const;
};

struct PsmEntry {
  uint8_t streamType = 0;
  uint8_t elementaryStreamId = 0;
  std::vector<uint8_t> descriptorsRaw;
  EsClassification classification;
};
struct PsProgramStreamMap {
  uint8_t version = 0;
  bool currentNext = true;
  std::vector<uint8_t> descriptorsRaw;
  std::vector<PsmEntry> streams;
  bool crcValid = false;
  Json toJson() const;
};

struct PsStreamInfo {
  uint8_t streamId = 0;
  uint8_t subStreamId = 0;  // private_stream_1 sub-stream id (first payload byte), 0 if n/a
  uint8_t streamType = 0;   // from PSM when available
  PidKind kind = PidKind::Unknown;
  std::string codec;
  std::string description;
  uint64_t packets = 0;
  uint64_t bytes = 0;
  double bitrateBps = 0;    // bytes*8 / SCR span
  int64_t firstPts = kInvalidTimestamp;
  int64_t lastPts = kInvalidTimestamp;
  uint64_t ptsCount = 0;
  uint64_t dtsCount = 0;
  Json toJson() const;
};

struct PsSnapshot {
  std::string source;
  uint64_t bytes = 0;
  uint64_t packs = 0;
  uint64_t pesPackets = 0;
  bool mpeg1 = false;
  double muxRateBps = 0;       // last pack header value
  double measuredBitrateBps = 0;
  int64_t firstScr = kInvalidTimestamp;
  int64_t lastScr = kInvalidTimestamp;
  int64_t durationNs = 0;
  uint64_t scrDiscontinuities = 0;
  uint64_t skippedBytes = 0;
  uint64_t errors = 0;
  bool hasSystemHeader = false;
  PsSystemHeader systemHeader;
  bool hasPsm = false;
  PsProgramStreamMap psm;
  std::vector<PsStreamInfo> streams;
  bool endCodeSeen = false;
  const PsStreamInfo* findStream(uint8_t streamId, uint8_t subStreamId = 0) const;
  Json toJson() const;
};

// Parses a pack header at `data` (must start with 00 00 01 BA). Returns consumed bytes or 0 when more data is needed / -1 invalid.
int parsePsPackHeader(const uint8_t* data, size_t size, PsPackHeader* out);
int parsePsSystemHeader(const uint8_t* data, size_t size, PsSystemHeader* out);
bool parsePsProgramStreamMap(const uint8_t* data, size_t size, PsProgramStreamMap* out);

struct PsAnalyzerOptions {
  std::string source;
  bool collectPesPayload = true;
  int maxEventsPerSecond = 200;  // per second of SCR time; 0 = unlimited
};

// Events: category "PS", codes "ps_sync_lost", "scr_discontinuity", "psm_crc_error", "pes_header_error".
class PsAnalyzer {
 public:
  using Options = PsAnalyzerOptions;
  explicit PsAnalyzer(const Options& o = Options());
  ~PsAnalyzer();
  void setEventSink(EventSink* sink);
  void setPesCallback(std::function<void(const PesPacket&)> cb);
  void feed(const uint8_t* data, size_t size, int64_t arrivalWallNs = 0);
  void flush();
  void reset();
  PsSnapshot snapshot() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Convenience: analyses a whole file. progress(bytesDone, total) may return false to abort.
Status analyzePsFile(const std::string& path, const PsAnalyzer::Options& options, PsSnapshot* out, EventSink* sink = nullptr,
                     const std::function<bool(uint64_t, uint64_t)>& progress = nullptr);

}  // namespace ts
}  // namespace mats
