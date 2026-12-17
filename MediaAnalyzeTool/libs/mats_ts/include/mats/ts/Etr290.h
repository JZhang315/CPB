#pragma once
// ETSI TR 101 290 measurement definitions: check identifiers, thresholds and the checker.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/ts/Model.h"
#include "mats/ts/Section.h"
#include "mats/ts/Tables.h"

namespace mats {
namespace ts {

enum class Etr290Check {
  // priority 1
  TS_sync_loss = 0,
  Sync_byte_error,
  PAT_error,
  PAT_error_2,
  Continuity_count_error,
  PMT_error,
  PMT_error_2,
  PID_error,
  // priority 2
  Transport_error,
  CRC_error,
  PCR_error,
  PCR_repetition_error,
  PCR_discontinuity_indicator_error,
  PCR_accuracy_error,
  PTS_error,
  CAT_error,
  // priority 3
  NIT_error,
  NIT_actual_error,
  NIT_other_error,
  SI_repetition_error,
  Buffer_error,
  Unreferenced_PID,
  SDT_error,
  SDT_actual_error,
  SDT_other_error,
  EIT_error,
  EIT_actual_error,
  EIT_other_error,
  EIT_PF_error,
  RST_error,
  TDT_error,
  Empty_buffer_error,
  Data_delay_error,
  Count
};
constexpr int kEtr290CheckCount = int(Etr290Check::Count);

const char* etr290CheckCode(Etr290Check c);         // exact event code, e.g. "PAT_error_2"
int etr290CheckPriority(Etr290Check c);             // 1..3
const char* etr290CheckDescription(Etr290Check c);  // TR 101 290 wording (short)
bool etr290CheckImplemented(Etr290Check c);         // Buffer_error / Empty_buffer_error are not
const char* etr290CategoryForPriority(int prio);    // "ETR290.P1" ...

struct Etr290Thresholds {
  double patMaxIntervalMs = 500;       // PAT_error / PAT_error_2
  double pmtMaxIntervalMs = 500;       // PMT_error / PMT_error_2
  double pidTimeoutMs = 5000;          // PID_error (user defined period)
  double pcrMaxIntervalMs = 40;        // PCR_repetition_error / PCR_error (DVB: 40 ms; MPEG allows 100 ms)
  double pcrDiscontinuityMs = 100;     // PCR_discontinuity_indicator_error / PCR_error jump limit
  double pcrAccuracyNs = 500;          // PCR_accuracy_error
  double ptsMaxIntervalMs = 700;       // PTS_error
  double nitActualMaxIntervalMs = 10000;
  double nitOtherMaxIntervalMs = 10000;
  double sdtActualMaxIntervalMs = 2000;
  double sdtOtherMaxIntervalMs = 10000;
  double eitPfActualMaxIntervalMs = 2000;
  double eitPfOtherMaxIntervalMs = 10000;
  double eitScheduleActualMaxIntervalMs = 10000;
  double eitScheduleOtherMaxIntervalMs = 30000;
  double batMaxIntervalMs = 10000;
  double tdtMaxIntervalMs = 30000;
  double totMaxIntervalMs = 30000;
  double siMinIntervalMs = 25;         // minimum spacing between sections of the same sub-table (SI)
  double unreferencedPidGraceMs = 500; // Unreferenced_PID
  double dataDelayMaxMs = 1000;        // Data_delay_error (PTS/DTS - PCR)
  bool requireDvbSiTables = false;     // when true NIT/SDT/EIT/TDT timeouts fire even if the table never appeared
  bool checkSiMinSpacing = true;
  bool checkEitScheduleSpacing = false;
  bool enabled[kEtr290CheckCount];
  bool emitClearEvents = false;        // emit an Info event when an active condition clears

  Etr290Thresholds();
  Json toJson() const;
  static Etr290Thresholds fromJson(const Json& j);
};

// One reported error occurrence (the "TR 101 290" list of an analyzer GUI).
struct Etr290Occurrence {
  Etr290Check check = Etr290Check::TS_sync_loss;
  int priority = 1;
  int64_t byteOffset = -1;       // offset of the packet that triggered it (timer based checks: the current packet)
  int64_t packetIndex = -1;      // index of that packet in the input (0 based, counting all delivered packets)
  int64_t streamTimeNs = kInvalidTimestamp;
  int pid = -1;
  bool hasValue = false;
  double value = 0;              // measured value, e.g. PCR inaccuracy (ns), interval (ms)
  std::string unit;              // "ns", "ms", ...
  std::string message;           // e.g. "PCR accuracy error. Accuracy more than 500 ns (value = 668370.4 ns)"
  const char* code() const { return etr290CheckCode(check); }
  Json toJson() const;
};

// Occurrence counts per priority (index 0..2 = P1..P3) from a status list.
struct Etr290PriorityTotals {
  uint64_t count[3] = {0, 0, 0};
  uint64_t total() const { return count[0] + count[1] + count[2]; }
};
Etr290PriorityTotals etr290PriorityTotals(const std::vector<Etr290Status>& status);

// Stateful TR 101 290 checker. Driven by TsAnalyzer (all times are stream-clock nanoseconds: PCR based for files,
// arrival based for live). Can be used standalone by feeding the hooks below.
class Etr290Checker {
 public:
  Etr290Checker();
  void setThresholds(const Etr290Thresholds& t);
  const Etr290Thresholds& thresholds() const { return thr_; }
  void setEventSink(EventSink* sink);
  void setSource(const std::string& source);
  void reset();
  // Enables/disables one check at runtime (also reflected in thresholds() and status()).
  void setCheckEnabled(Etr290Check c, bool enabled);
  // Position of the packet currently processed; used for occurrences raised by timers (no own byte offset).
  void setPosition(int64_t byteOffset, int64_t packetIndex) {
    curOffset_ = byteOffset;
    curPacket_ = packetIndex;
  }
  // Occurrence list (bounded: the oldest are kept, later ones are only counted once maxOccurrences is reached).
  void setMaxOccurrences(size_t n) { maxOccurrences_ = n; }
  const std::vector<Etr290Occurrence>& occurrences() const { return occ_; }
  uint64_t droppedOccurrences() const { return occDropped_; }
  void setOccurrenceCallback(std::function<void(const Etr290Occurrence&)> cb) { occCb_ = std::move(cb); }

  // ---- hooks
  void onSyncLost(int64_t now, int64_t byteOffset);
  void onSyncAcquired(int64_t now, int64_t byteOffset);
  void onSyncByteError(int64_t now, int64_t byteOffset);
  void onTransportError(int64_t now, uint16_t pid, int64_t byteOffset);
  void onCcError(int64_t now, uint16_t pid, int expected, int got, int64_t byteOffset);
  // called for every (non-null) packet (cheap)
  void onPidPacket(int64_t now, uint16_t pid, PidKind kind, uint8_t scrambling, bool knownUnreferenced);
  void onSection(int64_t now, const Section& s, PidKind kind);
  void onPatTable(int64_t now, const PatTable& pat);
  void onPmtTable(int64_t now, uint16_t pid, const PmtTable& pmt);
  void onCatTable(int64_t now);
  void onPcr(int64_t now, uint16_t pid, double intervalMs, double pcrJumpMs, bool discontinuityIndicator, double accuracyErrNs, bool accuracyValid);
  void onPts(int64_t now, uint16_t pid, double intervalMs, bool hasPrevious, double decodeDelayMs, bool delayValid);
  void onPidReferenced(int64_t now, uint16_t pid);  // ES/PCR PIDs referenced by PMTs
  // Periodic timer evaluation (call at least every ~10 ms of stream time).
  void tick(int64_t now);
  void setStartTime(int64_t now);

  std::vector<Etr290Status> status() const;
  const Etr290Status& status(Etr290Check c) const { return st_[int(c)]; }
  uint64_t count(Etr290Check c) const { return st_[int(c)].count; }

 private:
  struct PidTimer {
    int64_t lastSeen = kInvalidTimestamp;
    int64_t referencedAt = kInvalidTimestamp;
    int64_t firstSeen = kInvalidTimestamp;
    bool referenced = false;
    bool pidErrorActive = false;
    bool unreferencedReported = false;
    PidKind kind = PidKind::Unknown;
    bool everSeen = false;
  };
  struct TableTimer {
    int64_t last = kInvalidTimestamp;
    int64_t lastAny = kInvalidTimestamp;  // any section
    bool active = false;
    bool seen = false;
    int64_t prevEnd = kInvalidTimestamp;  // for min spacing
  };
  void raise(Etr290Check c, int64_t now, int pid, const std::string& msg, Json details = Json(), int64_t byteOffset = -1, bool setActive = false);
  void clear(Etr290Check c, int64_t now, int pid, const std::string& msg);
  void checkTableTimeout(Etr290Check c, TableTimer& t, int64_t now, double limitMs, int pid, const char* what, bool requireSeen);
  TableTimer& tableTimer(uint16_t pid, uint8_t tid, uint16_t ext);

  Etr290Thresholds thr_;
  EventEmitter em_[3];
  int64_t curOffset_ = -1;
  int64_t curPacket_ = -1;
  size_t maxOccurrences_ = 1000000;
  uint64_t occDropped_ = 0;
  std::vector<Etr290Occurrence> occ_;
  std::function<void(const Etr290Occurrence&)> occCb_;
  Etr290Status st_[kEtr290CheckCount];
  int64_t startTime_ = kInvalidTimestamp;
  int64_t lastTick_ = kInvalidTimestamp;
  int64_t lastPidScan_ = kInvalidTimestamp;
  bool synced_ = true;
  // PID 0 / PAT
  int64_t lastPatPacket_ = kInvalidTimestamp;
  int64_t lastPatSection_ = kInvalidTimestamp;
  bool patSeen_ = false;
  bool patErrorActive_ = false;
  bool patError2Active_ = false;
  // CAT
  bool catSeen_ = false;
  bool catErrorActive_ = false;
  // PMT per program: pid -> timer (packet level) ; program -> section level
  std::map<uint16_t, int64_t> pmtPidLastPacket_;
  std::map<uint16_t, int64_t> pmtProgramLastSection_;  // key program_number
  std::map<uint16_t, uint16_t> pmtPidOfProgram_;
  std::map<uint16_t, bool> pmtErrorActive_;
  std::map<uint16_t, bool> pmtError2Active_;
  // PIDs
  std::vector<PidTimer> pids_;  // indexed by PID
  // SI tables keyed by pid<<24 | tid<<16 | ext
  std::map<uint32_t, TableTimer> tables_;
  // per-table-id level timers (any sub-table) for NIT/SDT/EIT/TDT/TOT/BAT/RST
  TableTimer nitActual_, nitOther_, nitAny_, sdtActual_, sdtOther_, sdtAny_, eitPfActual_, eitPfOther_, eitAny_, eitSchedActual_, eitSchedOther_, bat_, tdt_, tot_, rst_;
  // EIT p/f pairing: key (pid, tid, service) -> bitmask of section numbers seen in the current version
  std::map<uint32_t, uint8_t> eitPfSections_;
  // PCR per pid
  std::map<uint16_t, bool> pcrRepActive_;
  // PTS per pid
  std::map<uint16_t, int64_t> lastPts_;
  std::map<uint16_t, bool> ptsErrorActive_;
  std::map<uint16_t, bool> dataDelayActive_;
  std::vector<uint16_t> seenPids_;
  int64_t patFirstSeen_ = kInvalidTimestamp;
  struct EitPfState {
    int64_t last0 = kInvalidTimestamp;
    int64_t last1 = kInvalidTimestamp;
  };
  std::map<uint32_t, EitPfState> eitPf_;
};

}  // namespace ts
}  // namespace mats
