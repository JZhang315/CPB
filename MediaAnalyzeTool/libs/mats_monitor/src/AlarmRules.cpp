#include "mats/monitor/AlarmRules.h"

#include <algorithm>

#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {
namespace monitor {

namespace {
const char* kDefaults = R"JSON({
  "rules": [
    {"id": "etr290_sync", "category": "ETR290.P1", "codes": ["TS_sync_loss", "Sync_byte_error"], "type": "persistent",
     "severity": "critical", "autoClearSec": 5, "description": "Transport stream synchronisation lost"},
    {"id": "etr290_cc", "category": "ETR290.P1", "codes": ["CC_error", "Continuity_count_error", "*CC*"], "type": "rate",
     "rateCount": 5, "rateWindowSec": 1, "severity": "error", "autoClearSec": 10, "perPid": true,
     "message": "{count} continuity errors within 1 s on PID {pid}", "description": "Continuity counter error burst"},
    {"id": "etr290_p1", "category": "ETR290.P1", "type": "persistent", "severity": "error", "autoClearSec": 10,
     "description": "Other ETR 290 priority 1 errors"},
    {"id": "etr290_p2_pcr", "category": "ETR290.P2", "codes": ["PCR_accuracy_error", "PCR_repetition_error", "PCR_discontinuity_indicator_error"],
     "type": "rate", "rateCount": 10, "rateWindowSec": 5, "severity": "warning", "autoClearSec": 10, "perPid": true,
     "message": "{count} PCR errors within 5 s on PID {pid}"},
    {"id": "etr290_p2_errors", "category": "ETR290.P2", "codes": ["Transport_error", "CRC_error", "PTS_error", "PCR_error", "CAT_error"],
     "type": "persistent", "severity": "error", "autoClearSec": 10},
    {"id": "etr290_p2", "category": "ETR290.P2", "type": "persistent", "severity": "warning", "autoClearSec": 10},
    {"id": "etr290_p3", "category": "ETR290.P3", "type": "persistent", "severity": "warning", "autoClearSec": 30},
    {"id": "psi_change", "category": "PSI", "codes": ["*change*", "*version*", "*update*"], "type": "immediate", "severity": "info", "autoClearSec": 5},
    {"id": "si_change", "category": "SI", "codes": ["*change*", "*version*", "*update*"], "type": "immediate", "severity": "info", "autoClearSec": 5},
    {"id": "psi_other", "category": "PSI", "minSeverity": "warning", "type": "persistent", "severity": "warning", "autoClearSec": 10},
    {"id": "si_other", "category": "SI", "minSeverity": "warning", "type": "persistent", "severity": "warning", "autoClearSec": 30},
    {"id": "scte35", "category": "SCTE35", "type": "immediate", "severity": "info", "autoClearSec": 5},
    {"id": "video_black", "category": "Video", "codes": ["black_frame_start"], "clearCodes": ["black_frame_end"], "type": "persistent",
     "alarmCode": "video_black", "severity": "error", "debounceSec": 2, "debounceRequiresRepeat": false, "autoClearSec": 0,
     "description": "Black picture longer than 2 s"},
    {"id": "video_freeze", "category": "Video", "codes": ["freeze_frame_start"], "clearCodes": ["freeze_frame_end"], "type": "persistent",
     "alarmCode": "video_freeze", "severity": "error", "autoClearSec": 0, "description": "Frozen picture (detector minimum 2 s)"},
    {"id": "audio_silence", "category": "Audio", "codes": ["silence_start"], "clearCodes": ["silence_end"], "type": "persistent",
     "alarmCode": "audio_silence", "severity": "error", "debounceSec": 2, "debounceRequiresRepeat": false, "autoClearSec": 0,
     "description": "Silence longer than 2 s"},
    {"id": "loudness", "category": "Loudness", "type": "immediate", "severity": "warning", "autoClearSec": 10},
    {"id": "loudness_audio", "category": "Audio", "codes": ["loudness_*", "true_peak_*"], "type": "immediate", "severity": "warning", "autoClearSec": 10},
    {"id": "audio_errors", "category": "Audio",
     "codes": ["audio_clipping", "audio_dropout", "audio_gap", "audio_overlap", "audio_phase_inverted", "audio_channel_imbalance", "audio_dc_offset"],
     "type": "immediate", "severity": "warning", "autoClearSec": 10},
    {"id": "audio_info", "category": "Audio", "codes": ["audio_mono"], "type": "immediate", "severity": "info", "autoClearSec": 10},
    {"id": "video_decode", "category": "Video", "codes": ["video_decode_error", "video_frame_drop", "video_frame_duplicate", "video_pts_discontinuity"],
     "type": "rate", "rateCount": 3, "rateWindowSec": 5, "severity": "warning", "autoClearSec": 10, "message": "{count} video errors within 5 s ({code})"},
    {"id": "video_quality", "category": "Video", "codes": ["video_illegal_levels", "video_combing", "video_flash_warning", "video_letterbox", "video_pillarbox"],
     "type": "immediate", "severity": "warning", "autoClearSec": 10},
    {"id": "video_format", "category": "Video", "codes": ["video_*_change"], "type": "immediate", "severity": "info", "autoClearSec": 5},
    {"id": "qos_loss", "category": "QoS", "codes": ["input_loss", "service_loss", "pid_loss", "signal_loss", "no_data", "*_loss"], "type": "persistent",
     "severity": "error", "autoClearSec": 5},
    {"id": "qos_degraded", "category": "QoS", "codes": ["rtp_*", "mdi_*", "bitrate_*", "udp_*", "jitter_*", "srt_*", "iat_*"], "type": "immediate",
     "severity": "warning", "autoClearSec": 10},
    {"id": "qos_other", "category": "QoS", "type": "immediate", "severity": "warning", "autoClearSec": 10},
    {"id": "system", "category": "System", "minSeverity": "warning", "type": "immediate", "autoClearSec": 30},
    {"id": "any_critical", "minSeverity": "critical", "type": "persistent", "autoClearSec": 10},
    {"id": "any_error", "minSeverity": "error", "type": "persistent", "autoClearSec": 10}
  ]
})JSON";

bool globImpl(const char* p, const char* t) {
  while (*p) {
    if (*p == '*') {
      while (*p == '*') ++p;
      if (!*p) return true;
      for (const char* s = t; *s; ++s)
        if (globImpl(p, s)) return true;
      return globImpl(p, t);  // empty remainder
    }
    if (!*t) return false;
    if (*p != '?' && *p != *t) return false;
    ++p;
    ++t;
  }
  return !*t;
}
}  // namespace

const char* AlarmRule::typeName(Type t) {
  switch (t) {
    case Type::Immediate: return "immediate";
    case Type::Rate: return "rate";
    case Type::Persistent: return "persistent";
  }
  return "?";
}

bool AlarmRules::globMatch(const std::string& pattern, const std::string& text) {
  if (pattern.empty()) return true;
  return globImpl(pattern.c_str(), text.c_str());
}

bool AlarmRule::matches(const Event& e) const {
  if (!enabled) return false;
  if (!category.empty() && !AlarmRules::globMatch(category, e.category)) return false;
  if (!source.empty() && !AlarmRules::globMatch(source, e.source)) return false;
  if (minSeverity && e.severity < *minSeverity) return false;
  if (!pids.empty() && std::find(pids.begin(), pids.end(), e.pid) == pids.end()) return false;
  if (!services.empty() && std::find(services.begin(), services.end(), e.serviceId) == services.end()) return false;
  if (codes.empty()) return true;
  for (const auto& c : codes)
    if (AlarmRules::globMatch(c, e.code)) return true;
  return false;
}

bool AlarmRule::matchesClear(const Event& e) const {
  if (!enabled || clearCodes.empty()) return false;
  if (!category.empty() && !AlarmRules::globMatch(category, e.category)) return false;
  if (!source.empty() && !AlarmRules::globMatch(source, e.source)) return false;
  if (!pids.empty() && std::find(pids.begin(), pids.end(), e.pid) == pids.end()) return false;
  if (!services.empty() && std::find(services.begin(), services.end(), e.serviceId) == services.end()) return false;
  for (const auto& c : clearCodes)
    if (AlarmRules::globMatch(c, e.code)) return true;
  return false;
}

Json AlarmRule::toJson() const {
  Json j = Json::object();
  j["id"] = id;
  if (!description.empty()) j["description"] = description;
  j["enabled"] = enabled;
  if (!category.empty()) j["category"] = category;
  if (!codes.empty()) {
    Json a = Json::array();
    for (const auto& c : codes) a.push_back(c);
    j["codes"] = a;
  }
  if (!clearCodes.empty()) {
    Json a = Json::array();
    for (const auto& c : clearCodes) a.push_back(c);
    j["clearCodes"] = a;
  }
  if (!pids.empty()) {
    Json a = Json::array();
    for (int p : pids) a.push_back(p);
    j["pids"] = a;
  }
  if (!services.empty()) {
    Json a = Json::array();
    for (int s : services) a.push_back(s);
    j["services"] = a;
  }
  if (!source.empty()) j["source"] = source;
  if (minSeverity) j["minSeverity"] = severityName(*minSeverity);
  j["type"] = typeName(type);
  if (type == Type::Rate) {
    j["rateCount"] = rateCount;
    j["rateWindowSec"] = rateWindowSec;
  }
  j["autoClearSec"] = autoClearSec;
  if (debounceSec > 0) {
    j["debounceSec"] = debounceSec;
    j["debounceRequiresRepeat"] = debounceRequiresRepeat;
  }
  if (hasSeverity) j["severity"] = severityName(severity);
  if (!alarmCode.empty()) j["alarmCode"] = alarmCode;
  if (!messageTemplate.empty()) j["message"] = messageTemplate;
  if (perPid) j["perPid"] = true;
  if (!stop) j["stop"] = false;
  return j;
}

bool AlarmRule::fromJson(const Json& j, AlarmRule* out, std::string* err) {
  if (!j.isObject()) {
    if (err) *err = "rule must be an object";
    return false;
  }
  AlarmRule r;
  r.id = j.get("id", "");
  r.description = j.get("description", "");
  r.enabled = j.get("enabled", true);
  r.category = j.get("category", "");
  auto strList = [&](const char* key, std::vector<std::string>* v) {
    const Json* a = j.find(key);
    if (!a) return true;
    if (a->isString()) {
      v->push_back(a->asString());
      return true;
    }
    if (!a->isArray()) return false;
    for (const auto& e : a->asArray()) {
      if (!e.isString()) return false;
      v->push_back(e.asString());
    }
    return true;
  };
  auto intList = [&](const char* key, std::vector<int>* v) {
    const Json* a = j.find(key);
    if (!a) return true;
    if (a->isNumber()) {
      v->push_back(a->asInt());
      return true;
    }
    if (!a->isArray()) return false;
    for (const auto& e : a->asArray()) {
      if (!e.isNumber()) return false;
      v->push_back(e.asInt());
    }
    return true;
  };
  if (!strList("codes", &r.codes) || !strList("clearCodes", &r.clearCodes)) {
    if (err) *err = "rule '" + r.id + "': codes/clearCodes must be strings";
    return false;
  }
  if (!intList("pids", &r.pids) || !intList("services", &r.services)) {
    if (err) *err = "rule '" + r.id + "': pids/services must be integers";
    return false;
  }
  r.source = j.get("source", "");
  if (const Json* ms = j.find("minSeverity"); ms && ms->isString()) r.minSeverity = severityFromName(ms->asString(), Severity::Info);
  const std::string type = toLower(j.get("type", "immediate"));
  if (type == "immediate") r.type = Type::Immediate;
  else if (type == "rate") r.type = Type::Rate;
  else if (type == "persistent") r.type = Type::Persistent;
  else {
    if (err) *err = "rule '" + r.id + "': unknown type '" + type + "'";
    return false;
  }
  r.rateCount = std::max(1, j.get("rateCount", 5));
  r.rateWindowSec = j.get("rateWindowSec", 1.0);
  r.autoClearSec = j.get("autoClearSec", 10.0);
  r.debounceSec = j.get("debounceSec", 0.0);
  r.debounceRequiresRepeat = j.get("debounceRequiresRepeat", true);
  if (const Json* s = j.find("severity"); s && s->isString()) {
    r.hasSeverity = true;
    r.severity = severityFromName(s->asString(), Severity::Error);
  }
  r.alarmCode = j.get("alarmCode", "");
  r.messageTemplate = j.get("message", "");
  r.perPid = j.get("perPid", false);
  r.stop = j.get("stop", true);
  if (r.id.empty()) r.id = r.category + ":" + (r.codes.empty() ? "*" : r.codes.front());
  *out = r;
  return true;
}

const char* AlarmRules::defaultsJsonText() { return kDefaults; }

Json AlarmRules::defaultsJson() {
  std::string err;
  return Json::parse(kDefaults, &err);
}

Status AlarmRules::loadDefaults() { return fromJson(defaultsJson()); }

Status AlarmRules::fromJson(const Json& j) {
  const Json* arr = j.isArray() ? &j : j.find("rules");
  if (!arr || !arr->isArray()) return Status::Error("rules: expected an array or an object with a 'rules' array");
  std::vector<AlarmRule> rules;
  for (const auto& e : arr->asArray()) {
    AlarmRule r;
    std::string err;
    if (!AlarmRule::fromJson(e, &r, &err)) return Status::Error(err);
    rules.push_back(r);
  }
  std::lock_guard<std::mutex> lock(mutex_);
  rules_ = std::move(rules);
  rate_.clear();
  return Status::Ok();
}

Json AlarmRules::toJson() const {
  Json a = Json::array();
  for (const auto& r : rules_) a.push_back(r.toJson());
  Json j = Json::object();
  j["rules"] = a;
  return j;
}

Status AlarmRules::load(const std::string& path) {
  Json j;
  std::string err;
  if (!Json::parseFile(path, &j, &err)) return Status::Error("cannot parse " + path + ": " + err);
  return fromJson(j);
}

Status AlarmRules::save(const std::string& path) const { return toJson().writeFile(path, 2) ? Status::Ok() : Status::Error("cannot write " + path); }

void AlarmRules::add(const AlarmRule& r) {
  std::lock_guard<std::mutex> lock(mutex_);
  rules_.push_back(r);
}

void AlarmRules::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  rules_.clear();
  rate_.clear();
}

std::string AlarmRules::expandTemplate(const std::string& tpl, const Event& e, int count) {
  std::string s = tpl.empty() ? std::string("{message}") : tpl;
  s = replaceAll(s, "{code}", e.code);
  s = replaceAll(s, "{pid}", e.pid >= 0 ? strf("%d (0x%04X)", e.pid, e.pid) : std::string("-"));
  s = replaceAll(s, "{service}", e.serviceId >= 0 ? std::to_string(e.serviceId) : std::string("-"));
  s = replaceAll(s, "{message}", e.message);
  s = replaceAll(s, "{category}", e.category);
  s = replaceAll(s, "{source}", e.source);
  s = replaceAll(s, "{severity}", severityName(e.severity));
  s = replaceAll(s, "{count}", std::to_string(count));
  return s;
}

void AlarmRules::ensureDefinition(const AlarmRule& r, const std::string& code, AlarmManager& mgr) {
  if (mgr.definition(code, nullptr)) return;
  AlarmDefinition d;
  d.code = code;
  d.name = r.description.empty() ? code : r.description;
  d.severity = r.hasSeverity ? r.severity : Severity::Error;
  d.debounceSec = r.debounceSec;
  d.debounceRequiresRepeat = r.debounceRequiresRepeat;
  d.autoClearSec = r.autoClearSec;
  mgr.setDefinition(d);
}

int AlarmRules::process(const Event& e, AlarmManager& mgr, int64_t nowNs) {
  if (e.category == "Alarm") return 0;  // never feed alarm echoes back into the rules
  const int64_t t = nowNs > 0 ? nowNs : (e.wallTimeNs > 0 ? e.wallTimeNs : nowWallNs());
  std::vector<AlarmRule> rules;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    rules = rules_;
  }
  int matched = 0;
  for (size_t i = 0; i < rules.size(); ++i) {
    const AlarmRule& r = rules[i];
    const bool isClear = r.matchesClear(e);
    if (!isClear && !r.matches(e)) continue;
    ++matched;
    const std::string code = r.alarmCode.empty() ? e.code : r.alarmCode;
    const std::string source = r.perPid && e.pid >= 0 ? e.source + "#" + std::to_string(e.pid) : e.source;
    if (isClear) {
      mgr.clear(code, source, t);
      if (r.type == AlarmRule::Type::Rate) {
        std::lock_guard<std::mutex> lock(mutex_);
        rate_.erase(r.id + "|" + source);
      }
      if (r.stop) break;
      continue;
    }
    ensureDefinition(r, code, mgr);
    AlarmRaise raise;
    raise.code = code;
    raise.source = source;
    raise.pid = e.pid;
    raise.serviceId = e.serviceId;
    raise.nowNs = t;
    raise.hasSeverity = true;
    raise.severity = r.hasSeverity ? r.severity : e.severity;
    Json d = Json::object();
    d["rule"] = r.id;
    d["eventCode"] = e.code;
    d["eventCategory"] = e.category;
    if (e.streamTimeNs != INT64_MIN) d["streamTime"] = double(e.streamTimeNs) / 1e9;
    if (!e.details.isNull()) d["eventDetails"] = e.details;
    if (r.type == AlarmRule::Type::Rate) {
      bool fire = false;
      bool wasRaised = false;
      int count = 0;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        RateState& st = rate_[r.id + "|" + source];
        st.ruleIndex = i;
        st.alarmCode = code;
        st.source = source;
        st.lastEvent = t;
        st.times.push_back(t);
        const int64_t win = int64_t(r.rateWindowSec * 1e9);
        while (!st.times.empty() && t - st.times.front() > win) st.times.pop_front();
        count = int(st.times.size());
        wasRaised = st.raised;
        if (count >= r.rateCount) {
          fire = true;
          st.raised = true;
        }
      }
      if (fire) {
        d["count"] = count;
        d["windowSec"] = r.rateWindowSec;
        raise.message = expandTemplate(r.messageTemplate, e, count);
        raise.details = d;
        mgr.raise(raise);
      } else if (wasRaised) {
        mgr.touch(code, source, t);  // still erroring (below the burst threshold): keep auto-clear at bay
      }
    } else {
      raise.message = expandTemplate(r.messageTemplate, e, 1);
      raise.details = d;
      mgr.raise(raise);
    }
    if (r.stop) break;
  }
  return matched;
}

void AlarmRules::tick(int64_t nowNs, AlarmManager& mgr) {
  const int64_t t = nowNs > 0 ? nowNs : nowWallNs();
  std::vector<std::pair<std::string, std::string>> toClear;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = rate_.begin(); it != rate_.end();) {
      RateState& st = it->second;
      const AlarmRule* r = st.ruleIndex < rules_.size() ? &rules_[st.ruleIndex] : nullptr;
      if (!r) {
        it = rate_.erase(it);
        continue;
      }
      const int64_t win = int64_t(r->rateWindowSec * 1e9);
      while (!st.times.empty() && t - st.times.front() > win) st.times.pop_front();
      const bool below = int(st.times.size()) < r->rateCount;
      const bool idle = r->autoClearSec > 0 && t - st.lastEvent >= int64_t(r->autoClearSec * 1e9);
      if (st.raised && below && idle) {
        toClear.emplace_back(st.alarmCode, st.source);
        st.raised = false;
      }
      if (!st.raised && st.times.empty() && t - st.lastEvent > int64_t(std::max(r->autoClearSec, r->rateWindowSec) * 1e9)) it = rate_.erase(it);
      else ++it;
    }
  }
  for (const auto& c : toClear) mgr.clear(c.first, c.second, t);
}

}  // namespace monitor
}  // namespace mats
