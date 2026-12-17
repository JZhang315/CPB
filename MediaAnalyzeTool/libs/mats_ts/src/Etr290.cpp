#include "mats/ts/Etr290.h"

#include <cmath>

#include "mats/core/Crc32.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace ts {

namespace {
struct CheckDef {
  const char* code;
  int prio;
  const char* desc;
  bool implemented;
};
const CheckDef kDefs[kEtr290CheckCount] = {
    {"TS_sync_loss", 1, "Loss of synchronization with consideration of hysteresis parameters (2 corrupted sync bytes lose, 5 correct acquire)", true},
    {"Sync_byte_error", 1, "Sync_byte not equal 0x47", true},
    {"PAT_error", 1, "PID 0x0000 does not occur at least every 0.5 s / PID 0x0000 does not contain a table_id 0x00 / scrambling_control not 00 on PID 0x0000", true},
    {"PAT_error_2", 1, "Sections with table_id 0x00 do not occur at least every 0.5 s on PID 0x0000 / section with table_id other than 0x00 found on PID 0x0000 / scrambling_control not 00", true},
    {"Continuity_count_error", 1, "Incorrect packet order, a packet occurs more than twice, lost packet", true},
    {"PMT_error", 1, "Sections with table_id 0x02 (PMT) do not occur at least every 0.5 s on the PID referred to in the PAT / scrambling_control not 00 on PMT PIDs", true},
    {"PMT_error_2", 1, "Sections with table_id 0x02 do not occur at least every 0.5 s on each program_map_PID referred to in the PAT / scrambling_control not 00", true},
    {"PID_error", 1, "Referred PID does not occur for a user specified period (default 5 s)", true},
    {"Transport_error", 2, "Transport_error_indicator in the TS header is set to 1", true},
    {"CRC_error", 2, "CRC error occurred in CAT, PAT, PMT, NIT, EIT, BAT, SDT or TOT table", true},
    {"PCR_error", 2, "PCR discontinuity of more than 100 ms without discontinuity_indicator / time interval between two consecutive PCR values more than 40 ms", true},
    {"PCR_repetition_error", 2, "Time interval between two consecutive PCR values more than 40 ms", true},
    {"PCR_discontinuity_indicator_error", 2, "Difference between two consecutive PCR values outside 0..100 ms without discontinuity_indicator", true},
    {"PCR_accuracy_error", 2, "PCR accuracy of selected programme is not within +/- 500 ns", true},
    {"PTS_error", 2, "PTS repetition period more than 700 ms", true},
    {"CAT_error", 2, "Packets with scrambling_control not 00 present but no CAT present / section with table_id other than 0x01 on PID 0x0001", true},
    {"NIT_error", 3, "Section with table_id other than 0x40/0x41/0x72 found on PID 0x0010 / no section with table_id 0x40 or 0x41 for more than 10 s", true},
    {"NIT_actual_error", 3, "Section with table_id other than 0x40/0x41/0x72 on PID 0x0010 / no NIT_actual for more than 10 s / interval between NIT_actual sections less than 25 ms", true},
    {"NIT_other_error", 3, "Interval between sections with the same table_id/network_id of NIT_other more than 10 s", true},
    {"SI_repetition_error", 3, "Repetition rate of SI tables outside of specified limits", true},
    {"Buffer_error", 3, "TB/MB/EB buffer overflow or underflow (T-STD model)", false},
    {"Unreferenced_PID", 3, "PID (other than PAT, CAT, CAT PIDs, PMT PIDs, NIT, SDT, TDT, EIT, RST, reserved, or user private) not referred to by a PMT within 0.5 s", true},
    {"SDT_error", 3, "Sections with table_id 0x42 not occurring at least every 2 s on PID 0x0011 / table_id other than 0x42/0x46/0x4A/0x72 on PID 0x0011", true},
    {"SDT_actual_error", 3, "SDT_actual not every 2 s / table_id other than allowed on PID 0x0011 / interval between SDT_actual sections less than 25 ms", true},
    {"SDT_other_error", 3, "Interval between sections with the same table_id/tsid/onid of SDT_other more than 10 s", true},
    {"EIT_error", 3, "Sections with table_id 0x4E/0x4F not occurring at least every 2 s on PID 0x0012 / table_id other than 0x4E..0x6F/0x72 on PID 0x0012", true},
    {"EIT_actual_error", 3, "EIT p/f actual not every 2 s / table_id other than allowed / interval between EIT_actual sections less than 25 ms", true},
    {"EIT_other_error", 3, "Interval between sections with the same table_id/service of EIT p/f other more than 10 s", true},
    {"EIT_PF_error", 3, "If either section ('0' or '1') of each EIT p/f sub table is present both should exist", true},
    {"RST_error", 3, "Section with table_id other than 0x71/0x72 on PID 0x0013 / interval between RST sections less than 25 ms", true},
    {"TDT_error", 3, "Sections with table_id 0x70 not occurring at least every 30 s on PID 0x0014 / table_id other than 0x70/0x72/0x73 / interval less than 25 ms", true},
    {"Empty_buffer_error", 3, "Transport buffer / multiplexing buffer / elementary buffer not empty at least once per second", false},
    {"Data_delay_error", 3, "Delay of data (except still picture) through the TSTD buffers superior to 1 second", true},
};
}  // namespace

const char* etr290CheckCode(Etr290Check c) { return kDefs[int(c)].code; }
int etr290CheckPriority(Etr290Check c) { return kDefs[int(c)].prio; }
const char* etr290CheckDescription(Etr290Check c) { return kDefs[int(c)].desc; }
bool etr290CheckImplemented(Etr290Check c) { return kDefs[int(c)].implemented; }
const char* etr290CategoryForPriority(int prio) { return prio == 1 ? "ETR290.P1" : (prio == 2 ? "ETR290.P2" : "ETR290.P3"); }

Etr290Thresholds::Etr290Thresholds() {
  for (int i = 0; i < kEtr290CheckCount; ++i) enabled[i] = true;
}

Json Etr290Thresholds::toJson() const {
  Json j = Json::object();
  j["pat_max_interval_ms"] = patMaxIntervalMs;
  j["pmt_max_interval_ms"] = pmtMaxIntervalMs;
  j["pid_timeout_ms"] = pidTimeoutMs;
  j["pcr_max_interval_ms"] = pcrMaxIntervalMs;
  j["pcr_discontinuity_ms"] = pcrDiscontinuityMs;
  j["pcr_accuracy_ns"] = pcrAccuracyNs;
  j["pts_max_interval_ms"] = ptsMaxIntervalMs;
  j["nit_actual_max_interval_ms"] = nitActualMaxIntervalMs;
  j["nit_other_max_interval_ms"] = nitOtherMaxIntervalMs;
  j["sdt_actual_max_interval_ms"] = sdtActualMaxIntervalMs;
  j["sdt_other_max_interval_ms"] = sdtOtherMaxIntervalMs;
  j["eit_pf_actual_max_interval_ms"] = eitPfActualMaxIntervalMs;
  j["eit_pf_other_max_interval_ms"] = eitPfOtherMaxIntervalMs;
  j["eit_schedule_actual_max_interval_ms"] = eitScheduleActualMaxIntervalMs;
  j["eit_schedule_other_max_interval_ms"] = eitScheduleOtherMaxIntervalMs;
  j["bat_max_interval_ms"] = batMaxIntervalMs;
  j["tdt_max_interval_ms"] = tdtMaxIntervalMs;
  j["tot_max_interval_ms"] = totMaxIntervalMs;
  j["si_min_interval_ms"] = siMinIntervalMs;
  j["unreferenced_pid_grace_ms"] = unreferencedPidGraceMs;
  j["data_delay_max_ms"] = dataDelayMaxMs;
  j["require_dvb_si_tables"] = requireDvbSiTables;
  j["check_si_min_spacing"] = checkSiMinSpacing;
  j["check_eit_schedule_spacing"] = checkEitScheduleSpacing;
  j["emit_clear_events"] = emitClearEvents;
  Json dis = Json::array();
  for (int i = 0; i < kEtr290CheckCount; ++i)
    if (!enabled[i]) dis.push_back(kDefs[i].code);
  j["disabled"] = dis;
  return j;
}

Etr290Thresholds Etr290Thresholds::fromJson(const Json& j) {
  Etr290Thresholds t;
  t.patMaxIntervalMs = j.get("pat_max_interval_ms", t.patMaxIntervalMs);
  t.pmtMaxIntervalMs = j.get("pmt_max_interval_ms", t.pmtMaxIntervalMs);
  t.pidTimeoutMs = j.get("pid_timeout_ms", t.pidTimeoutMs);
  t.pcrMaxIntervalMs = j.get("pcr_max_interval_ms", t.pcrMaxIntervalMs);
  t.pcrDiscontinuityMs = j.get("pcr_discontinuity_ms", t.pcrDiscontinuityMs);
  t.pcrAccuracyNs = j.get("pcr_accuracy_ns", t.pcrAccuracyNs);
  t.ptsMaxIntervalMs = j.get("pts_max_interval_ms", t.ptsMaxIntervalMs);
  t.nitActualMaxIntervalMs = j.get("nit_actual_max_interval_ms", t.nitActualMaxIntervalMs);
  t.nitOtherMaxIntervalMs = j.get("nit_other_max_interval_ms", t.nitOtherMaxIntervalMs);
  t.sdtActualMaxIntervalMs = j.get("sdt_actual_max_interval_ms", t.sdtActualMaxIntervalMs);
  t.sdtOtherMaxIntervalMs = j.get("sdt_other_max_interval_ms", t.sdtOtherMaxIntervalMs);
  t.eitPfActualMaxIntervalMs = j.get("eit_pf_actual_max_interval_ms", t.eitPfActualMaxIntervalMs);
  t.eitPfOtherMaxIntervalMs = j.get("eit_pf_other_max_interval_ms", t.eitPfOtherMaxIntervalMs);
  t.eitScheduleActualMaxIntervalMs = j.get("eit_schedule_actual_max_interval_ms", t.eitScheduleActualMaxIntervalMs);
  t.eitScheduleOtherMaxIntervalMs = j.get("eit_schedule_other_max_interval_ms", t.eitScheduleOtherMaxIntervalMs);
  t.batMaxIntervalMs = j.get("bat_max_interval_ms", t.batMaxIntervalMs);
  t.tdtMaxIntervalMs = j.get("tdt_max_interval_ms", t.tdtMaxIntervalMs);
  t.totMaxIntervalMs = j.get("tot_max_interval_ms", t.totMaxIntervalMs);
  t.siMinIntervalMs = j.get("si_min_interval_ms", t.siMinIntervalMs);
  t.unreferencedPidGraceMs = j.get("unreferenced_pid_grace_ms", t.unreferencedPidGraceMs);
  t.dataDelayMaxMs = j.get("data_delay_max_ms", t.dataDelayMaxMs);
  t.requireDvbSiTables = j.get("require_dvb_si_tables", t.requireDvbSiTables);
  t.checkSiMinSpacing = j.get("check_si_min_spacing", t.checkSiMinSpacing);
  t.checkEitScheduleSpacing = j.get("check_eit_schedule_spacing", t.checkEitScheduleSpacing);
  t.emitClearEvents = j.get("emit_clear_events", t.emitClearEvents);
  const Json* dis = j.find("disabled");
  if (dis && dis->isArray()) {
    for (auto& d : dis->asArray())
      for (int i = 0; i < kEtr290CheckCount; ++i)
        if (d.asString() == kDefs[i].code) t.enabled[i] = false;
  }
  return t;
}

// ----------------------------------------------------------------------------------------------- checker

Etr290Checker::Etr290Checker() {
  for (int i = 0; i < 3; ++i) em_[i] = EventEmitter(nullptr, "", etr290CategoryForPriority(i + 1));
  pids_.resize(8192);
  reset();
}

void Etr290Checker::setThresholds(const Etr290Thresholds& t) {
  thr_ = t;
  for (int i = 0; i < kEtr290CheckCount; ++i) st_[i].enabled = t.enabled[i];
}

void Etr290Checker::setEventSink(EventSink* sink) {
  for (auto& e : em_) e.setSink(sink);
}

void Etr290Checker::setSource(const std::string& source) {
  for (auto& e : em_) e.setSource(source);
}

void Etr290Checker::reset() {
  for (int i = 0; i < kEtr290CheckCount; ++i) {
    Etr290Status s;
    s.id = kDefs[i].code;
    s.name = replaceAll(kDefs[i].code, "_", " ");
    s.priority = kDefs[i].prio;
    s.enabled = thr_.enabled[i];
    s.implemented = kDefs[i].implemented;
    s.description = kDefs[i].desc;
    st_[i] = s;
  }
  startTime_ = lastTick_ = lastPidScan_ = kInvalidTimestamp;
  synced_ = true;
  curOffset_ = curPacket_ = -1;
  occ_.clear();
  occDropped_ = 0;
  lastPatPacket_ = lastPatSection_ = kInvalidTimestamp;
  patSeen_ = patErrorActive_ = patError2Active_ = false;
  catSeen_ = catErrorActive_ = false;
  pmtPidLastPacket_.clear();
  pmtProgramLastSection_.clear();
  pmtPidOfProgram_.clear();
  pmtErrorActive_.clear();
  pmtError2Active_.clear();
  for (auto& p : pids_) p = PidTimer();
  seenPids_.clear();
  tables_.clear();
  nitActual_ = nitOther_ = nitAny_ = sdtActual_ = sdtOther_ = sdtAny_ = eitPfActual_ = eitPfOther_ = eitAny_ = eitSchedActual_ = eitSchedOther_ = bat_ = tdt_ = tot_ = rst_ = TableTimer();
  eitPfSections_.clear();
  eitPf_.clear();
  pcrRepActive_.clear();
  lastPts_.clear();
  ptsErrorActive_.clear();
  dataDelayActive_.clear();
  patFirstSeen_ = kInvalidTimestamp;
}

void Etr290Checker::setStartTime(int64_t now) {
  if (startTime_ == kInvalidTimestamp) startTime_ = now;
}

namespace {
// Primary measured value of an occurrence (first known numeric field of the details).
bool measuredValue(const Json& d, double* v, std::string* unit) {
  static const struct {
    const char* key;
    const char* unit;
  } keys[] = {{"error_ns", "ns"}, {"interval_ms", "ms"}, {"pcr_delta_ms", "ms"}, {"delay_ms", "ms"}, {"elapsed_ms", "ms"}, {"got", ""}};
  if (!d.isObject()) return false;
  for (auto& k : keys) {
    const Json* j = d.find(k.key);
    if (j && j->isNumber()) {
      *v = j->asDouble();
      *unit = k.unit;
      return true;
    }
  }
  return false;
}
}  // namespace

Json Etr290Occurrence::toJson() const {
  Json j = Json::object();
  j["code"] = code();
  j["priority"] = priority;
  j["byte_offset"] = double(byteOffset);
  j["packet_index"] = double(packetIndex);
  j["stream_time_s"] = streamTimeNs == kInvalidTimestamp ? Json() : Json(double(streamTimeNs) / 1e9);
  j["pid"] = pid;
  if (hasValue) {
    j["value"] = value;
    j["unit"] = unit;
  }
  j["message"] = message;
  return j;
}

Etr290PriorityTotals etr290PriorityTotals(const std::vector<Etr290Status>& status) {
  Etr290PriorityTotals t;
  for (auto& s : status)
    if (s.priority >= 1 && s.priority <= 3) t.count[s.priority - 1] += s.count;
  return t;
}

void Etr290Checker::setCheckEnabled(Etr290Check c, bool enabled) {
  thr_.enabled[int(c)] = enabled;
  st_[int(c)].enabled = enabled;
  if (!enabled) st_[int(c)].active = false;
}

void Etr290Checker::raise(Etr290Check c, int64_t now, int pid, const std::string& msg, Json details, int64_t byteOffset, bool setActive) {
  Etr290Status& s = st_[int(c)];
  if (!s.enabled) return;
  {
    Etr290Occurrence o;
    o.check = c;
    o.priority = s.priority;
    o.byteOffset = byteOffset >= 0 ? byteOffset : curOffset_;
    o.packetIndex = curPacket_;
    o.streamTimeNs = now;
    o.pid = pid;
    o.hasValue = measuredValue(details, &o.value, &o.unit);
    o.message = msg;
    if (occCb_) occCb_(o);
    if (occ_.size() < maxOccurrences_) occ_.push_back(std::move(o));
    else ++occDropped_;
  }
  ++s.count;
  if (s.firstStreamTimeNs == kInvalidTimestamp) s.firstStreamTimeNs = now;
  s.lastStreamTimeNs = now;
  s.lastWallNs = nowWallNs();
  s.lastMessage = msg;
  if (setActive) s.active = true;
  Severity sev = s.priority == 1 ? Severity::Error : Severity::Warning;
  if (c == Etr290Check::TS_sync_loss) sev = Severity::Critical;
  Event e;
  e.wallTimeNs = s.lastWallNs;
  e.streamTimeNs = now;
  e.byteOffset = byteOffset;
  e.source = em_[0].source();
  e.category = etr290CategoryForPriority(s.priority);
  e.code = s.id;
  e.severity = sev;
  e.pid = pid;
  e.message = msg;
  e.details = std::move(details);
  em_[s.priority - 1].emit(e);
}

void Etr290Checker::clear(Etr290Check c, int64_t now, int pid, const std::string& msg) {
  Etr290Status& s = st_[int(c)];
  if (!s.active) return;
  s.active = false;
  if (!thr_.emitClearEvents) return;
  Json d = Json::object();
  d["state"] = "cleared";
  em_[s.priority - 1].emit(Severity::Info, s.id, msg, pid, now, d);
}

Etr290Checker::TableTimer& Etr290Checker::tableTimer(uint16_t pid, uint8_t tid, uint16_t ext) {
  uint32_t key = (uint32_t(pid) << 24) | (uint32_t(tid) << 16) | ext;
  return tables_[key];
}

void Etr290Checker::onSyncLost(int64_t now, int64_t byteOffset) {
  synced_ = false;
  raise(Etr290Check::TS_sync_loss, now, -1, strf("TS synchronization lost at byte offset %lld", static_cast<long long>(byteOffset)), Json(), byteOffset, true);
}

void Etr290Checker::onSyncAcquired(int64_t now, int64_t byteOffset) {
  if (!synced_) {
    synced_ = true;
    clear(Etr290Check::TS_sync_loss, now, -1, strf("TS synchronization re-acquired at byte offset %lld", static_cast<long long>(byteOffset)));
  }
}

void Etr290Checker::onSyncByteError(int64_t now, int64_t byteOffset) {
  raise(Etr290Check::Sync_byte_error, now, -1, strf("sync byte not 0x47 at byte offset %lld", static_cast<long long>(byteOffset)), Json(), byteOffset);
}

void Etr290Checker::onTransportError(int64_t now, uint16_t pid, int64_t byteOffset) {
  raise(Etr290Check::Transport_error, now, pid, strf("transport_error_indicator set on PID 0x%04X", pid), Json(), byteOffset);
}

void Etr290Checker::onCcError(int64_t now, uint16_t pid, int expected, int got, int64_t byteOffset) {
  Json d = Json::object();
  d["expected"] = expected;
  d["got"] = got;
  raise(Etr290Check::Continuity_count_error, now, pid, strf("continuity counter error on PID 0x%04X (expected %d, got %d)", pid, expected, got), d, byteOffset);
}

void Etr290Checker::onPidPacket(int64_t now, uint16_t pid, PidKind kind, uint8_t scrambling, bool knownUnreferenced) {
  (void)knownUnreferenced;
  PidTimer& t = pids_[pid];
  if (!t.everSeen) {
    t.everSeen = true;
    t.firstSeen = now;
    seenPids_.push_back(pid);
  }
  t.lastSeen = now;
  t.kind = kind;
  if (t.pidErrorActive) {
    t.pidErrorActive = false;
    clear(Etr290Check::PID_error, now, pid, strf("PID 0x%04X present again", pid));
    bool any = false;
    for (auto p : seenPids_) any = any || pids_[p].pidErrorActive;
    if (!any) st_[int(Etr290Check::PID_error)].active = false;
  }
  if (pid == kPidPat) {
    lastPatPacket_ = now;
    if (scrambling) {
      raise(Etr290Check::PAT_error, now, pid, "scrambling_control not 00 on PID 0x0000");
      raise(Etr290Check::PAT_error_2, now, pid, "scrambling_control not 00 on PID 0x0000");
    }
    return;
  }
  if (pid == kPidCat) return;
  if (kind == PidKind::PMT) {
    pmtPidLastPacket_[pid] = now;
    auto it = pmtErrorActive_.find(pid);
    if (it != pmtErrorActive_.end() && it->second) {
      it->second = false;
      clear(Etr290Check::PMT_error, now, pid, strf("PMT PID 0x%04X present again", pid));
    }
    if (scrambling) raise(Etr290Check::PMT_error, now, pid, strf("scrambling_control not 00 on PMT PID 0x%04X", pid));
    return;
  }
  if (scrambling && !catSeen_ && !catErrorActive_) {
    catErrorActive_ = true;
    raise(Etr290Check::CAT_error, now, pid, strf("scrambled packets on PID 0x%04X but no CAT present", pid), Json(), -1, true);
  }
}

void Etr290Checker::onPidReferenced(int64_t now, uint16_t pid) {
  PidTimer& t = pids_[pid];
  if (!t.referenced) {
    t.referenced = true;
    t.referencedAt = now;
  }
  if (t.unreferencedReported) {
    t.unreferencedReported = false;
    clear(Etr290Check::Unreferenced_PID, now, pid, strf("PID 0x%04X is now referenced", pid));
  }
}

void Etr290Checker::onPatTable(int64_t now, const PatTable& pat) {
  if (patFirstSeen_ == kInvalidTimestamp) patFirstSeen_ = now;
  std::map<uint16_t, uint16_t> fresh;
  for (auto& p : pat.programs) {
    if (p.programNumber == 0) {
      onPidReferenced(now, p.pid);
      continue;
    }
    fresh[p.programNumber] = p.pid;
    onPidReferenced(now, p.pid);
    auto it = pmtPidOfProgram_.find(p.programNumber);
    if (it == pmtPidOfProgram_.end()) {
      pmtPidLastPacket_.emplace(p.pid, kInvalidTimestamp);
      pmtProgramLastSection_.emplace(p.programNumber, kInvalidTimestamp);
      pids_[p.pid].referencedAt = now;
    }
  }
  pmtPidOfProgram_ = fresh;
}

void Etr290Checker::onPmtTable(int64_t now, uint16_t pid, const PmtTable& pmt) {
  (void)pid;
  if (pmt.pcrPid != kPidNull) onPidReferenced(now, pmt.pcrPid);
  for (auto& es : pmt.streams) onPidReferenced(now, es.pid);
  for (auto& ca : pmt.ecmPids) onPidReferenced(now, ca.pid);
}

void Etr290Checker::onCatTable(int64_t now) {
  catSeen_ = true;
  if (catErrorActive_) {
    catErrorActive_ = false;
    clear(Etr290Check::CAT_error, now, kPidCat, "CAT present");
  }
}

void Etr290Checker::onSection(int64_t now, const Section& s, PidKind kind) {
  const uint16_t pid = s.pid;
  const uint8_t tid = s.tableId;
  // CRC
  bool crcTable = tid == kTidPat || tid == kTidCat || tid == kTidPmt || tid == kTidNitActual || tid == kTidNitOther ||
                  isEitTableId(tid) || tid == kTidBat || tid == kTidSdtActual || tid == kTidSdtOther;
  if (crcTable && s.syntaxIndicator && !s.crcValid) {
    raise(Etr290Check::CRC_error, now, pid, strf("CRC error in %s section on PID 0x%04X", tableIdName(tid, pid).c_str(), pid), Json(), s.byteOffset);
  } else if (tid == kTidTot && pid == kPidTdt && s.raw.size() >= 4 && crc32Mpeg2(s.raw.data(), s.raw.size()) != 0) {
    raise(Etr290Check::CRC_error, now, pid, "CRC error in TOT section", Json(), s.byteOffset);
  }
  // minimum spacing between sections of the same sub-table (SI only)
  const bool siPid = pid >= kPidNit && pid <= kPidTdt;
  if (siPid && tid != kTidSt) {
    TableTimer& tt = tableTimer(pid, tid, s.tableIdExtension);
    bool sched = tid >= kTidEitSchedActualFirst && tid <= kTidEitSchedOtherLast;
    if (thr_.checkSiMinSpacing && (!sched || thr_.checkEitScheduleSpacing) && tt.lastAny != kInvalidTimestamp && now > 0) {
      double gapMs = double(now - tt.lastAny) / 1e6;
      if (gapMs >= 0 && gapMs < thr_.siMinIntervalMs) {
        std::string msg = strf("%s sections (table_id_ext %d) spaced %.1f ms (< %.0f ms) on PID 0x%04X", tableIdName(tid, pid).c_str(), s.tableIdExtension, gapMs, thr_.siMinIntervalMs, pid);
        raise(Etr290Check::SI_repetition_error, now, pid, msg, Json(), s.byteOffset);
        if (tid == kTidNitActual) raise(Etr290Check::NIT_actual_error, now, pid, msg, Json(), s.byteOffset);
        else if (tid == kTidSdtActual) raise(Etr290Check::SDT_actual_error, now, pid, msg, Json(), s.byteOffset);
        else if (tid == kTidEitPfActual) raise(Etr290Check::EIT_actual_error, now, pid, msg, Json(), s.byteOffset);
        else if (tid == kTidRst) raise(Etr290Check::RST_error, now, pid, msg, Json(), s.byteOffset);
        else if (tid == kTidTdt) raise(Etr290Check::TDT_error, now, pid, msg, Json(), s.byteOffset);
      }
    }
    tt.lastAny = now;
    tt.seen = true;
  }
  auto arrive = [&](TableTimer& t, Etr290Check c, const char* what) {
    t.last = now;
    t.seen = true;
    if (t.active) {
      t.active = false;
      clear(c, now, pid, std::string(what) + " present again");
    }
  };
  switch (pid) {
    case kPidPat:
      if (tid != kTidPat) {
        raise(Etr290Check::PAT_error, now, pid, strf("table_id 0x%02X found on PID 0x0000", tid), Json(), s.byteOffset);
        raise(Etr290Check::PAT_error_2, now, pid, strf("table_id 0x%02X found on PID 0x0000", tid), Json(), s.byteOffset);
      } else {
        lastPatSection_ = now;
        patSeen_ = true;
        if (patErrorActive_) {
          patErrorActive_ = false;
          clear(Etr290Check::PAT_error, now, pid, "PAT present again");
        }
        if (patError2Active_) {
          patError2Active_ = false;
          clear(Etr290Check::PAT_error_2, now, pid, "PAT present again");
        }
      }
      break;
    case kPidCat:
      if (tid != kTidCat) raise(Etr290Check::CAT_error, now, pid, strf("table_id 0x%02X found on PID 0x0001", tid), Json(), s.byteOffset);
      else onCatTable(now);
      break;
    case kPidNit:
      if (tid == kTidNitActual) {
        arrive(nitActual_, Etr290Check::NIT_actual_error, "NIT actual");
        arrive(nitAny_, Etr290Check::NIT_error, "NIT");
      } else if (tid == kTidNitOther) {
        arrive(nitOther_, Etr290Check::NIT_other_error, "NIT other");
        arrive(nitAny_, Etr290Check::NIT_error, "NIT");
      } else if (tid != kTidSt) {
        raise(Etr290Check::NIT_error, now, pid, strf("table_id 0x%02X found on PID 0x0010", tid), Json(), s.byteOffset);
        raise(Etr290Check::NIT_actual_error, now, pid, strf("table_id 0x%02X found on PID 0x0010", tid), Json(), s.byteOffset);
      }
      break;
    case kPidSdt:
      if (tid == kTidSdtActual) {
        arrive(sdtActual_, Etr290Check::SDT_actual_error, "SDT actual");
        arrive(sdtAny_, Etr290Check::SDT_error, "SDT");
      } else if (tid == kTidSdtOther) {
        arrive(sdtOther_, Etr290Check::SDT_other_error, "SDT other");
      } else if (tid == kTidBat) {
        arrive(bat_, Etr290Check::SI_repetition_error, "BAT");
      } else if (tid != kTidSt) {
        raise(Etr290Check::SDT_error, now, pid, strf("table_id 0x%02X found on PID 0x0011", tid), Json(), s.byteOffset);
        raise(Etr290Check::SDT_actual_error, now, pid, strf("table_id 0x%02X found on PID 0x0011", tid), Json(), s.byteOffset);
      }
      break;
    case kPidEit:
      if (tid == kTidEitPfActual || tid == kTidEitPfOther) {
        arrive(tid == kTidEitPfActual ? eitPfActual_ : eitPfOther_, tid == kTidEitPfActual ? Etr290Check::EIT_actual_error : Etr290Check::EIT_other_error, "EIT p/f");
        if (tid == kTidEitPfActual) arrive(eitAny_, Etr290Check::EIT_error, "EIT");
        // p/f pairing
        uint32_t key = (uint32_t(tid) << 16) | s.tableIdExtension;
        EitPfState& st = eitPf_[key];
        if (s.sectionNumber == 0) {
          if (st.last0 != kInvalidTimestamp && (st.last1 == kInvalidTimestamp || st.last1 < st.last0))
            raise(Etr290Check::EIT_PF_error, now, pid, strf("EIT p/f (table 0x%02X service %d): 'following' section missing between two 'present' sections", tid, s.tableIdExtension), Json(), s.byteOffset);
          st.last0 = now;
        } else if (s.sectionNumber == 1) {
          if (st.last1 != kInvalidTimestamp && (st.last0 == kInvalidTimestamp || st.last0 < st.last1))
            raise(Etr290Check::EIT_PF_error, now, pid, strf("EIT p/f (table 0x%02X service %d): 'present' section missing between two 'following' sections", tid, s.tableIdExtension), Json(), s.byteOffset);
          st.last1 = now;
        }
      } else if (tid >= kTidEitSchedActualFirst && tid <= kTidEitSchedActualLast) {
        arrive(eitSchedActual_, Etr290Check::SI_repetition_error, "EIT schedule actual");
      } else if (tid >= kTidEitSchedOtherFirst && tid <= kTidEitSchedOtherLast) {
        arrive(eitSchedOther_, Etr290Check::SI_repetition_error, "EIT schedule other");
      } else if (tid != kTidSt) {
        raise(Etr290Check::EIT_error, now, pid, strf("table_id 0x%02X found on PID 0x0012", tid), Json(), s.byteOffset);
        raise(Etr290Check::EIT_actual_error, now, pid, strf("table_id 0x%02X found on PID 0x0012", tid), Json(), s.byteOffset);
      }
      break;
    case kPidRst:
      if (tid == kTidRst) arrive(rst_, Etr290Check::RST_error, "RST");
      else if (tid != kTidSt) raise(Etr290Check::RST_error, now, pid, strf("table_id 0x%02X found on PID 0x0013", tid), Json(), s.byteOffset);
      break;
    case kPidTdt:
      if (tid == kTidTdt) arrive(tdt_, Etr290Check::TDT_error, "TDT");
      else if (tid == kTidTot) arrive(tot_, Etr290Check::SI_repetition_error, "TOT");
      else if (tid != kTidSt) raise(Etr290Check::TDT_error, now, pid, strf("table_id 0x%02X found on PID 0x0014", tid), Json(), s.byteOffset);
      break;
    default:
      break;
  }
  if (tid == kTidPmt && (kind == PidKind::PMT || pmtPidLastPacket_.count(pid))) {
    pmtProgramLastSection_[s.tableIdExtension] = now;
    auto it = pmtError2Active_.find(s.tableIdExtension);
    if (it != pmtError2Active_.end() && it->second) {
      it->second = false;
      clear(Etr290Check::PMT_error_2, now, pid, strf("PMT for program %d present again", s.tableIdExtension));
    }
  }
}

void Etr290Checker::onPcr(int64_t now, uint16_t pid, double intervalMs, double pcrJumpMs, bool di, double accNs, bool accValid) {
  if (intervalMs > thr_.pcrMaxIntervalMs) {
    Json d = Json::object();
    d["interval_ms"] = intervalMs;
    std::string msg = strf("PCR interval %.1f ms (> %.0f ms) on PID 0x%04X", intervalMs, thr_.pcrMaxIntervalMs, pid);
    raise(Etr290Check::PCR_repetition_error, now, pid, msg, d);
    raise(Etr290Check::PCR_error, now, pid, msg, d);
  }
  if (!di && (pcrJumpMs < 0 || pcrJumpMs > thr_.pcrDiscontinuityMs)) {
    Json d = Json::object();
    d["pcr_delta_ms"] = pcrJumpMs;
    std::string msg = strf("PCR discontinuity of %.1f ms without discontinuity_indicator on PID 0x%04X", pcrJumpMs, pid);
    raise(Etr290Check::PCR_discontinuity_indicator_error, now, pid, msg, d);
    raise(Etr290Check::PCR_error, now, pid, msg, d);
  }
  if (accValid && std::fabs(accNs) > thr_.pcrAccuracyNs) {
    Json d = Json::object();
    d["error_ns"] = accNs;
    raise(Etr290Check::PCR_accuracy_error, now, pid, strf("PCR accuracy error. Accuracy more than %.0f ns (value = %.1f ns) on PID 0x%04X", thr_.pcrAccuracyNs, accNs, pid), d);
  }
}

void Etr290Checker::onPts(int64_t now, uint16_t pid, double intervalMs, bool hasPrevious, double decodeDelayMs, bool delayValid) {
  if (hasPrevious && intervalMs > thr_.ptsMaxIntervalMs) {
    Json d = Json::object();
    d["interval_ms"] = intervalMs;
    raise(Etr290Check::PTS_error, now, pid, strf("PTS repetition period %.1f ms (> %.0f ms) on PID 0x%04X", intervalMs, thr_.ptsMaxIntervalMs, pid), d);
  }
  lastPts_[pid] = now;
  bool& act = ptsErrorActive_[pid];
  if (act) {
    act = false;
    clear(Etr290Check::PTS_error, now, pid, strf("PTS present again on PID 0x%04X", pid));
  }
  if (delayValid) {
    bool& dact = dataDelayActive_[pid];
    if (decodeDelayMs > thr_.dataDelayMaxMs) {
      if (!dact) {
        dact = true;
        Json d = Json::object();
        d["delay_ms"] = decodeDelayMs;
        raise(Etr290Check::Data_delay_error, now, pid, strf("decode delay (PTS/DTS - PCR) %.0f ms (> %.0f ms) on PID 0x%04X", decodeDelayMs, thr_.dataDelayMaxMs, pid), d, -1, true);
      }
    } else if (dact) {
      dact = false;
      clear(Etr290Check::Data_delay_error, now, pid, strf("decode delay back in range on PID 0x%04X", pid));
      bool any = false;
      for (auto& kv : dataDelayActive_) any = any || kv.second;
      if (!any) st_[int(Etr290Check::Data_delay_error)].active = false;
    }
  }
}

void Etr290Checker::checkTableTimeout(Etr290Check c, TableTimer& t, int64_t now, double limitMs, int pid, const char* what, bool requireSeen) {
  if (t.active) return;
  int64_t ref;
  if (t.seen) ref = t.last;
  else {
    if (requireSeen || startTime_ == kInvalidTimestamp) return;
    ref = startTime_;
  }
  if (ref == kInvalidTimestamp) return;
  if (double(now - ref) / 1e6 > limitMs) {
    t.active = true;
    Json d = Json::object();
    d["elapsed_ms"] = double(now - ref) / 1e6;
    d["limit_ms"] = limitMs;
    raise(c, now, pid, strf("%s not received for %.1f s (limit %.1f s)", what, double(now - ref) / 1e9, limitMs / 1000.0), d, -1, true);
  }
}

void Etr290Checker::tick(int64_t now) {
  if (now == kInvalidTimestamp) return;
  if (startTime_ == kInvalidTimestamp) startTime_ = now;
  if (lastTick_ != kInvalidTimestamp && now - lastTick_ < 5000000) return;  // >= 5 ms between evaluations
  lastTick_ = now;
  const double patMs = thr_.patMaxIntervalMs;
  // --- PAT
  {
    int64_t refSec = lastPatSection_ != kInvalidTimestamp ? lastPatSection_ : startTime_;
    int64_t refPkt = lastPatPacket_ != kInvalidTimestamp ? lastPatPacket_ : startTime_;
    if (!patErrorActive_ && double(now - refPkt) / 1e6 > patMs) {
      patErrorActive_ = true;
      Json d = Json::object();
      d["elapsed_ms"] = double(now - refPkt) / 1e6;
      raise(Etr290Check::PAT_error, now, kPidPat, strf("PAT error. PID 0x0000 does not occur > %.0f ms (value = %.0f ms)", patMs, double(now - refPkt) / 1e6), d, -1, true);
    }
    if (!patError2Active_ && double(now - refSec) / 1e6 > patMs) {
      patError2Active_ = true;
      Json d = Json::object();
      d["elapsed_ms"] = double(now - refSec) / 1e6;
      raise(Etr290Check::PAT_error_2, now, kPidPat, strf("PAT error 2. Table does not occur > %.0f ms (value = %.0f ms)", patMs, double(now - refSec) / 1e6), d, -1, true);
    }
  }
  // --- PMT
  for (auto& kv : pmtPidOfProgram_) {
    uint16_t prog = kv.first, pid = kv.second;
    PidTimer& pt = pids_[pid];
    int64_t refAt = pt.referencedAt != kInvalidTimestamp ? pt.referencedAt : startTime_;
    auto itSec = pmtProgramLastSection_.find(prog);
    int64_t lastSec = itSec != pmtProgramLastSection_.end() ? itSec->second : kInvalidTimestamp;
    int64_t refSec = lastSec != kInvalidTimestamp ? lastSec : refAt;
    bool& act2 = pmtError2Active_[prog];
    if (!act2 && double(now - refSec) / 1e6 > thr_.pmtMaxIntervalMs) {
      act2 = true;
      Json d = Json::object();
      d["elapsed_ms"] = double(now - refSec) / 1e6;
      raise(Etr290Check::PMT_error_2, now, pid, strf("PMT error 2. PMT of program %d does not occur > %.0f ms (value = %.0f ms)", prog, thr_.pmtMaxIntervalMs, double(now - refSec) / 1e6), d, -1, true);
    }
    auto itPkt = pmtPidLastPacket_.find(pid);
    int64_t lastPkt = itPkt != pmtPidLastPacket_.end() ? itPkt->second : kInvalidTimestamp;
    int64_t refPkt = lastPkt != kInvalidTimestamp ? lastPkt : refAt;
    bool& act = pmtErrorActive_[pid];
    if (!act && double(now - refPkt) / 1e6 > thr_.pmtMaxIntervalMs) {
      act = true;
      Json d = Json::object();
      d["elapsed_ms"] = double(now - refPkt) / 1e6;
      raise(Etr290Check::PMT_error, now, pid, strf("PMT error. PMT PID 0x%04X (program %d) does not occur > %.0f ms (value = %.0f ms)", pid, prog, thr_.pmtMaxIntervalMs, double(now - refPkt) / 1e6), d, -1, true);
    }
  }
  // --- PID_error / Unreferenced_PID (scan at most every 50 ms)
  if (lastPidScan_ == kInvalidTimestamp || now - lastPidScan_ >= 50000000) {
    lastPidScan_ = now;
    bool pmtsSettled = patSeen_;
    for (auto& kv : pmtPidOfProgram_) {
      auto it = pmtProgramLastSection_.find(kv.first);
      bool got = it != pmtProgramLastSection_.end() && it->second != kInvalidTimestamp;
      if (!got) {
        int64_t refAt = pids_[kv.second].referencedAt;
        if (refAt == kInvalidTimestamp || double(now - refAt) / 1e6 < thr_.unreferencedPidGraceMs) pmtsSettled = false;
      }
    }
    for (uint16_t pid : seenPids_) {
      PidTimer& t = pids_[pid];
      if (t.referenced) {
        int64_t ref = t.lastSeen != kInvalidTimestamp ? t.lastSeen : t.referencedAt;
        if (ref == kInvalidTimestamp) continue;
        if (!t.pidErrorActive && double(now - ref) / 1e6 > thr_.pidTimeoutMs) {
          t.pidErrorActive = true;
          Json d = Json::object();
        d["elapsed_ms"] = double(now - ref) / 1e6;
        raise(Etr290Check::PID_error, now, pid, strf("PID error. Referenced PID 0x%04X does not occur > %.1f s (value = %.1f s)", pid, thr_.pidTimeoutMs / 1000.0, double(now - ref) / 1e9), d, -1, true);
        }
      }
    }
    // referenced but never seen PIDs
    for (auto& kv : pmtPidOfProgram_) (void)kv;
    for (size_t p = 0; p < pids_.size(); ++p) {
      PidTimer& t = pids_[p];
      if (!t.referenced || t.everSeen || t.pidErrorActive || t.referencedAt == kInvalidTimestamp) continue;
      if (double(now - t.referencedAt) / 1e6 > thr_.pidTimeoutMs) {
        t.pidErrorActive = true;
        raise(Etr290Check::PID_error, now, int(p), strf("referenced PID 0x%04X never received within %.1f s", unsigned(p), thr_.pidTimeoutMs / 1000.0), Json(), -1, true);
      }
    }
    if (pmtsSettled) {
      for (uint16_t pid : seenPids_) {
        PidTimer& t = pids_[pid];
        if (t.referenced || t.unreferencedReported) continue;
        if (pid <= 0x001F || pid == kPidNull || pid == kPidAtscBase) continue;
        if (t.kind == PidKind::PSIP || t.kind == PidKind::EMM || t.kind == PidKind::ECM) continue;
        if (t.firstSeen == kInvalidTimestamp || double(now - t.firstSeen) / 1e6 < thr_.unreferencedPidGraceMs) continue;
        if (patFirstSeen_ == kInvalidTimestamp || double(now - patFirstSeen_) / 1e6 < thr_.unreferencedPidGraceMs) continue;
        t.unreferencedReported = true;
        raise(Etr290Check::Unreferenced_PID, now, pid, strf("PID 0x%04X is not referenced by any PMT", pid), Json(), -1, true);
      }
    }
  }
  // --- SI table timeouts
  const bool req = !thr_.requireDvbSiTables;
  checkTableTimeout(Etr290Check::NIT_actual_error, nitActual_, now, thr_.nitActualMaxIntervalMs, kPidNit, "NIT actual", req);
  checkTableTimeout(Etr290Check::NIT_error, nitAny_, now, thr_.nitActualMaxIntervalMs, kPidNit, "NIT", req);
  checkTableTimeout(Etr290Check::NIT_other_error, nitOther_, now, thr_.nitOtherMaxIntervalMs, kPidNit, "NIT other", true);
  checkTableTimeout(Etr290Check::SDT_actual_error, sdtActual_, now, thr_.sdtActualMaxIntervalMs, kPidSdt, "SDT actual", req);
  checkTableTimeout(Etr290Check::SDT_error, sdtAny_, now, thr_.sdtActualMaxIntervalMs, kPidSdt, "SDT", req);
  checkTableTimeout(Etr290Check::SDT_other_error, sdtOther_, now, thr_.sdtOtherMaxIntervalMs, kPidSdt, "SDT other", true);
  checkTableTimeout(Etr290Check::EIT_actual_error, eitPfActual_, now, thr_.eitPfActualMaxIntervalMs, kPidEit, "EIT p/f actual", req);
  checkTableTimeout(Etr290Check::EIT_error, eitAny_, now, thr_.eitPfActualMaxIntervalMs, kPidEit, "EIT p/f", req);
  checkTableTimeout(Etr290Check::EIT_other_error, eitPfOther_, now, thr_.eitPfOtherMaxIntervalMs, kPidEit, "EIT p/f other", true);
  checkTableTimeout(Etr290Check::SI_repetition_error, eitSchedActual_, now, thr_.eitScheduleActualMaxIntervalMs, kPidEit, "EIT schedule actual", true);
  checkTableTimeout(Etr290Check::SI_repetition_error, eitSchedOther_, now, thr_.eitScheduleOtherMaxIntervalMs, kPidEit, "EIT schedule other", true);
  checkTableTimeout(Etr290Check::SI_repetition_error, bat_, now, thr_.batMaxIntervalMs, kPidSdt, "BAT", true);
  checkTableTimeout(Etr290Check::TDT_error, tdt_, now, thr_.tdtMaxIntervalMs, kPidTdt, "TDT", req);
  checkTableTimeout(Etr290Check::SI_repetition_error, tot_, now, thr_.totMaxIntervalMs, kPidTdt, "TOT", true);
  // --- PTS absence on PIDs that had PTS
  for (auto& kv : lastPts_) {
    uint16_t pid = kv.first;
    PidTimer& t = pids_[pid];
    if (t.lastSeen == kInvalidTimestamp || now - t.lastSeen > int64_t(thr_.ptsMaxIntervalMs * 1e6)) continue;  // PID itself absent -> PID_error domain
    bool& act = ptsErrorActive_[pid];
    if (!act && double(now - kv.second) / 1e6 > thr_.ptsMaxIntervalMs) {
      act = true;
      Json d = Json::object();
      d["elapsed_ms"] = double(now - kv.second) / 1e6;
      raise(Etr290Check::PTS_error, now, pid, strf("PTS error. No PTS > %.0f ms on PID 0x%04X (value = %.0f ms)", thr_.ptsMaxIntervalMs, pid, double(now - kv.second) / 1e6), d, -1, true);
    }
  }
}

std::vector<Etr290Status> Etr290Checker::status() const {
  std::vector<Etr290Status> v(st_, st_ + kEtr290CheckCount);
  return v;
}

}  // namespace ts
}  // namespace mats
