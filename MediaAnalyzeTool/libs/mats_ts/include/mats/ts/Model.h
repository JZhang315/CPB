#pragma once
// Analysis model: PIDs, services, tables, timing, ETR 290 status, SCTE-35 events, T2-MI info and the TsSnapshot.
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Stats.h"
#include "mats/core/Time.h"
#include "mats/ts/StreamTypes.h"
#include "mats/ts/Tables.h"

namespace mats {
namespace ts {

struct IntervalStats {
  uint64_t count = 0;
  double minMs = 0, maxMs = 0, avgMs = 0, lastMs = 0;
  void set(const RunningStats& rs) {
    count = rs.count();
    minMs = rs.min();
    maxMs = rs.max();
    avgMs = rs.mean();
    lastMs = rs.last();
  }
  Json toJson() const;
};

struct BitrateStats {
  double currentBps = 0;  // last completed 1 s bucket
  double minBps = 0;
  double maxBps = 0;
  double avgBps = 0;      // bytes * 8 / stream duration
  uint64_t bytes = 0;
  double sharePercent = 0;
  Json toJson() const;
};

struct PcrStats {
  uint16_t pid = 0;
  uint64_t count = 0;
  int64_t firstPcr = kInvalidTimestamp;
  int64_t lastPcr = kInvalidTimestamp;
  IntervalStats interval;        // PCR to PCR interval (ms, stream clock / PCR values)
  double accuracyLastNs = 0;     // last PCR accuracy error estimate (ns)
  double accuracyMinNs = 0, accuracyMaxNs = 0, accuracyAvgNs = 0;  // signed statistics
  uint64_t accuracyErrors = 0;   // |error| > threshold
  // Live only (TR 101 290 annex I, arrival time as reference clock, per-packet arrival interpolated inside a chunk
  // with the mux rate; valid once 5 s of PCRs are available, PCR_DR after 30 s):
  double jitterLastNs = 0;       // PCR_OJ: PCR vs arrival after removing offset and frequency offset (linear fit, 10 s)
  double jitterMaxNs = 0;        // max |PCR_OJ|
  double frequencyOffsetPpm = 0; // PCR_FO: PCR clock frequency vs arrival clock (ppm, 10 s fit)
  double driftRatePpmPerHour = 0;// PCR_DR: change of PCR_FO (ppm per hour)
  bool clockMeasurementsValid = false;
  uint64_t discontinuities = 0;          // without discontinuity_indicator
  uint64_t signalledDiscontinuities = 0; // with discontinuity_indicator
  uint64_t repetitionErrors = 0;         // interval > threshold
  double muxRateBps = 0;                 // from this PID's PCRs and byte distance
  Json toJson() const;
};

struct PtsStats {
  uint64_t ptsCount = 0;
  uint64_t dtsCount = 0;
  int64_t firstPts = kInvalidTimestamp;
  int64_t lastPts = kInvalidTimestamp;
  int64_t firstDts = kInvalidTimestamp;
  int64_t lastDts = kInvalidTimestamp;
  IntervalStats ptsInterval;        // consecutive PTS (decode order, absolute difference) in ms
  double ptsPcrDeltaMs = 0;         // last PTS - PCR (decoder buffer lead)
  double ptsPcrDeltaMinMs = 0, ptsPcrDeltaMaxMs = 0;
  double dtsPtsDeltaMs = 0;         // last PTS - DTS
  uint64_t reorderCount = 0;        // PTS lower than previous (normal with B frames)
  uint64_t discontinuities = 0;     // |jump| > 1 s
  uint64_t repetitionErrors = 0;    // interval > 700 ms (PTS_error)
  uint64_t dtsPtsErrors = 0;        // DTS > PTS
  Json toJson() const;
};

struct PidInfo {
  uint16_t pid = 0;
  PidKind kind = PidKind::Unknown;
  uint8_t streamType = 0;
  std::string codec;
  std::string description;
  std::string language;
  std::vector<uint16_t> serviceIds;
  uint64_t packets = 0;
  BitrateStats bitrate;
  uint64_t ccErrors = 0;
  uint64_t teiPackets = 0;
  bool scrambled = false;        // last packet scrambled
  uint64_t scrambledPackets = 0;
  bool hasPcr = false;
  bool hasPts = false;
  bool hasDts = false;
  PcrStats pcr;
  PtsStats pts;
  uint64_t pesCount = 0;
  uint64_t pesErrors = 0;
  uint64_t sectionCount = 0;
  uint64_t crcErrors = 0;
  int64_t firstSeenNs = kInvalidTimestamp;  // stream time
  int64_t lastSeenNs = kInvalidTimestamp;
  int64_t lastSeenWallNs = 0;
  bool referenced = false;  // referenced by PAT/PMT/CAT or a standard PID
  Json toJson() const;
};

struct ServiceComponent {
  uint16_t pid = 0;
  uint8_t streamType = 0;
  PidKind kind = PidKind::Unknown;
  std::string codec;
  std::string description;
  std::string language;
  Json descriptors;  // decoded ES descriptor loop
  Json toJson() const;
};

struct ServiceInfo {
  uint16_t programNumber = 0;
  uint16_t pmtPid = 0;
  uint16_t pcrPid = 0x1FFF;
  bool pmtReceived = false;
  int pmtVersion = -1;
  std::string name;
  std::string provider;
  uint8_t serviceType = 0;
  std::string serviceTypeName;
  uint8_t runningStatus = 0;
  bool freeCaMode = false;  // SDT free_CA_mode (true = one or more components may be scrambled)
  bool scrambled = false;   // observed scrambling on any component
  bool eitSchedule = false;
  bool eitPresentFollowing = false;
  std::vector<ServiceComponent> components;
  std::string presentEventName;
  std::string presentEventStart;
  int presentEventDuration = -1;
  std::string followingEventName;
  std::string followingEventStart;
  int followingEventDuration = -1;
  double bitrateBps = 0;  // sum of component PIDs (+ PMT, PCR PID)
  std::vector<CaEntry> ecmPids;
  uint32_t registration = 0;
  Json programDescriptors;
  Json toJson() const;
};

struct TableInfo {
  uint16_t pid = 0;
  uint8_t tableId = 0;
  uint16_t tableIdExtension = 0;
  std::string name;
  int version = -1;
  int lastSectionNumber = 0;
  int sectionsReceived = 0;
  bool complete = false;
  uint64_t sectionCount = 0;       // sections received (all versions)
  uint64_t versionChanges = 0;
  uint64_t crcErrors = 0;
  IntervalStats repetition;        // sub-table repetition (section 0 to section 0), ms
  double minSectionSpacingMs = 0;  // smallest gap between two sections of this sub-table
  int64_t firstSeenNs = kInvalidTimestamp;
  int64_t lastSeenNs = kInvalidTimestamp;
  int64_t lastSeenWallNs = 0;
  size_t sizeBytes = 0;            // total bytes of the current version's sections
  Json tree;                       // decoded tree (may be empty when not requested)
  Json toJson(bool includeTree = true) const;
};

struct Etr290Status {
  std::string id;           // event code, e.g. "PAT_error"
  std::string name;         // same as id with spaces
  int priority = 1;         // 1..3
  bool enabled = true;
  bool implemented = true;
  uint64_t count = 0;
  int64_t firstStreamTimeNs = kInvalidTimestamp;
  int64_t lastStreamTimeNs = kInvalidTimestamp;
  int64_t lastWallNs = 0;
  bool active = false;
  std::string description;
  std::string lastMessage;
  Json toJson() const;
};

struct TimingInfo {
  int referencePcrPid = -1;
  std::string clockSource = "none";  // "pcr", "arrival", "bitrate", "none"
  double muxRateBps = 0;             // current exact PCR based (window) mux rate
  double muxRateAvgBps = 0;          // whole-stream average (bytes*8/duration)
  int64_t streamTimeNs = 0;          // current stream clock
  int64_t durationNs = 0;
  int64_t firstPcr = kInvalidTimestamp;
  int64_t lastPcr = kInvalidTimestamp;
  int64_t currentPcr = kInvalidTimestamp;  // interpolated reference PCR at the last packet
  std::vector<PcrStats> pcrPids;
  Json toJson() const;
};

struct Scte35Event {
  int64_t streamTimeNs = kInvalidTimestamp;
  int64_t wallNs = 0;
  int64_t byteOffset = -1;
  uint16_t pid = 0;
  uint16_t serviceId = 0;
  uint8_t commandType = 0;
  std::string command;
  uint32_t eventId = 0;
  bool cancel = false;
  bool outOfNetwork = false;
  bool immediate = false;
  int64_t splicePts = kInvalidTimestamp;   // effective (adjusted) splice PTS
  int64_t pcrAtArrival = kInvalidTimestamp;
  double preRollMs = 0;                    // splice PTS - current PCR (ms); 0 when unknown
  bool preRollValid = false;
  int64_t duration90k = -1;
  bool autoReturn = false;
  uint16_t uniqueProgramId = 0;
  uint8_t availNum = 0, availsExpected = 0;
  std::vector<std::string> segmentationTypes;  // names from segmentation descriptors
  std::vector<std::string> upids;
  bool crcValid = true;
  Json details;  // full splice_info_section tree
  Json toJson() const;
};

struct T2miPlpInfo {
  uint8_t plpId = 0;
  uint64_t bbFrames = 0;
  uint64_t bytes = 0;          // data field bytes
  double bitrateBps = 0;
  uint64_t crc8Errors = 0;     // BBHEADER CRC-8
  uint64_t tsPacketsOut = 0;   // extracted TS packets
  uint64_t syncErrors = 0;     // UP boundary / SYNCD problems
  bool highEfficiencyMode = false;
  Json toJson() const;
};

struct T2miInfo {
  int pid = -1;
  bool detected = false;
  uint8_t t2miStreamId = 0;
  uint64_t packets = 0;
  uint64_t bytes = 0;
  uint64_t crcErrors = 0;
  uint64_t packetCountErrors = 0;
  uint64_t superframeErrors = 0;
  uint64_t frameIndexErrors = 0;
  uint64_t discarded = 0;
  uint64_t l1Changes = 0;      // L1_CHANGE_COUNTER changes
  uint64_t timestampCount = 0;
  std::string lastTimestamp;   // human readable
  std::map<uint8_t, uint64_t> packetTypeCounts;
  std::vector<T2miPlpInfo> plps;
  int extractedPlp = -1;
  Json l1Current;              // last decoded L1-current (pre/post)
  Json lastTimestampJson;
  Json toJson() const;
};

struct TsSeries {
  TimeSeries pcrInterval;   // ms, reference PCR PID
  TimeSeries pcrAccuracy;   // ns
  TimeSeries pcrJitter;     // ns (live)
  TimeSeries totalBitrate;  // bit/s per 1 s bucket
  TimeSeries nullBitrate;
  std::map<uint16_t, TimeSeries> pidBitrate;
  std::map<uint16_t, TimeSeries> ptsPcrDelta;  // ms
  Json toJson() const;
};

struct TsSnapshot {
  std::string source;
  int64_t wallNs = 0;
  int packetSize = 0;
  bool synced = false;
  uint64_t packets = 0;
  uint64_t bytes = 0;
  uint64_t nullPackets = 0;
  uint64_t syncLosses = 0;
  uint64_t syncByteErrors = 0;
  uint64_t ccErrors = 0;
  uint64_t teiPackets = 0;
  uint64_t crcErrors = 0;
  uint64_t scrambledPackets = 0;
  int64_t streamTimeNs = 0;
  int64_t durationNs = 0;
  double muxRateBps = 0;
  double nullRateBps = 0;
  double nullSharePercent = 0;
  int transportStreamId = -1;
  int originalNetworkId = -1;
  int networkId = -1;
  std::string networkName;
  std::string utcTime;      // last TDT/TOT
  std::string localTimeOffset;
  std::vector<PidInfo> pids;
  std::vector<ServiceInfo> services;
  std::vector<TableInfo> tables;
  std::vector<Etr290Status> etr290;
  TimingInfo timing;
  std::vector<Scte35Event> scte35;
  T2miInfo t2mi;
  std::shared_ptr<const TsSnapshot> t2miInner;  // nested analysis of the extracted inner TS
  bool hasSeries = false;
  TsSeries series;

  const PidInfo* findPid(uint16_t pid) const;
  const ServiceInfo* findService(uint16_t programNumber) const;
  Json toJson(bool includeSeries = false, bool includeTableTrees = true) const;
};

}  // namespace ts
}  // namespace mats
