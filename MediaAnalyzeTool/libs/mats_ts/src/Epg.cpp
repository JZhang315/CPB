#include "mats/ts/Epg.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <utility>

#include "TextInternal.h"
#include "mats/core/Crc32.h"
#include "mats/core/StringUtil.h"
#include "mats/ts/Descriptor.h"
#include "mats/ts/Section.h"
#include "mats/ts/Tables.h"
#include "mats/ts/Teletext.h"

namespace mats {
namespace ts {

// ================================================================================================== text helpers

std::string dvbStringToUtf8(const uint8_t* data, size_t size) {
  std::string out;
  if (!data || size == 0) return out;
  if (data[0] < 0x20) return dvbTextToUtf8(data, size);  // explicit character table: core decoder
  // default table: ISO/IEC 6937 (EN 300 468 figure A.1)
  for (size_t i = 0; i < size; ++i) {
    const uint8_t c = data[i];
    if (c < 0x20) {
      if (c == 0x0A) out.push_back('\n');
      continue;
    }
    if (c >= 0x80 && c <= 0x9F) {
      if (c == 0x8A) out.push_back('\n');  // CR/LF; 0x86/0x87 emphasis on/off are dropped
      continue;
    }
    if (c < 0x80) {
      out.push_back(char(c));
      continue;
    }
    if (c >= 0xC1 && c <= 0xCF) {
      // non-spacing diacritical mark followed by the base character
      if (i + 1 >= size) break;
      const uint8_t base = data[++i];
      const int mark = c - 0xC0;
      const uint32_t pc = teletextPrecompose(base, mark);
      if (pc) {
        detail::appendUtf8Cp(out, pc);
      } else if (base >= 0x20 && base < 0x80) {
        out.push_back(char(base));
        if (uint32_t cm = teletextCombiningMark(mark)) detail::appendUtf8Cp(out, cm);
      } else {
        out += dvbTextToUtf8(&base, 1);
      }
      continue;
    }
    out += dvbTextToUtf8(&c, 1);  // remaining 6937 single byte characters
  }
  return out;
}

std::string epgUtcString(int64_t t) {
  if (t < 0) return std::string();
  int64_t days = t / 86400;
  const int64_t rem = t % 86400;
  // civil from days (H. Hinnant)
  days += 719468;
  const int64_t era = days / 146097;
  const int64_t doe = days - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t y = yoe + era * 400;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  const int64_t d = doy - (153 * mp + 2) / 5 + 1;
  const int64_t m = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) ++y;
  return strf("%04d-%02d-%02d %02d:%02d:%02d", int(y), int(m), int(d), int(rem / 3600), int((rem / 60) % 60), int(rem % 60));
}

std::string EpgServiceKey::toString() const { return strf("%u.%u.%u", unsigned(onid), unsigned(tsid), unsigned(sid)); }

std::string EpgContent::name() const { return contentNibbleName(nibble1, nibble2); }

std::string EpgEvent::runningStatusName() const { return ts::runningStatusName(runningStatus); }

Json EpgEvent::toJson() const {
  Json j = Json::object();
  j["event_id"] = int(eventId);
  j["start"] = startUnix >= 0 ? Json(epgUtcString(startUnix)) : Json("undefined");
  j["start_unix"] = startUnix;
  j["duration_seconds"] = durationSec;
  if (durationSec >= 0) j["duration"] = formatHms(double(durationSec), false);
  j["running_status"] = int(runningStatus);
  j["running_status_name"] = runningStatusName();
  j["free_CA_mode"] = freeCaMode;
  j["language"] = language;
  j["name"] = name;
  j["short_text"] = shortText;
  if (!extendedText.empty()) j["extended_text"] = extendedText;
  if (!items.empty()) {
    Json a = Json::array();
    for (auto& it : items) {
      Json e = Json::object();
      e["description"] = it.description;
      e["item"] = it.item;
      a.push_back(e);
    }
    j["items"] = a;
  }
  if (!content.empty()) {
    Json a = Json::array();
    for (auto& c : content) {
      Json e = Json::object();
      e["nibble1"] = int(c.nibble1);
      e["nibble2"] = int(c.nibble2);
      e["user"] = int(c.user);
      e["name"] = c.name();
      a.push_back(e);
    }
    j["content"] = a;
  }
  if (!parentalRatings.empty()) {
    Json a = Json::array();
    for (auto& p : parentalRatings) {
      Json e = Json::object();
      e["country"] = p.country;
      e["rating"] = int(p.rating);
      if (p.minimumAge() >= 0) e["minimum_age"] = p.minimumAge();
      a.push_back(e);
    }
    j["parental_ratings"] = a;
  }
  j["table_id"] = strf("0x%02X", tableId);
  j["version"] = int(version);
  return j;
}

Json EpgNowNext::toJson() const {
  Json j = Json::object();
  j["service"] = key.toString();
  j["original_network_id"] = int(key.onid);
  j["transport_stream_id"] = int(key.tsid);
  j["service_id"] = int(key.sid);
  j["actual"] = actual;
  if (!serviceName.empty()) j["service_name"] = serviceName;
  j["version"] = version;
  if (hasPresent) j["present"] = present.toJson();
  if (hasFollowing) j["following"] = following.toJson();
  return j;
}

const char* epgChangeKindName(EpgChangeKind k) {
  switch (k) {
    case EpgChangeKind::NewService: return "new_service";
    case EpgChangeKind::PresentFollowing: return "present_following";
    case EpgChangeKind::Schedule: return "schedule";
    case EpgChangeKind::ServiceInfo: return "service_info";
  }
  return "unknown";
}

Json EpgStats::toJson() const {
  Json j = Json::object();
  j["sections"] = sections;
  j["eit_pf_actual"] = eitPfActual;
  j["eit_pf_other"] = eitPfOther;
  j["eit_schedule_actual"] = eitScheduleActual;
  j["eit_schedule_other"] = eitScheduleOther;
  j["sdt_sections"] = sdtSections;
  j["time_sections"] = timeSections;
  j["crc_errors"] = crcErrors;
  j["malformed"] = malformed;
  j["ignored"] = ignored;
  j["unchanged"] = unchanged;
  j["updates"] = updates;
  j["version_changes"] = versionChanges;
  return j;
}

// ========================================================================================================= model

namespace {

struct SectionRec {
  uint8_t version = 0;
  std::vector<EpgEvent> events;
  int64_t wallNs = 0;
};

struct ServiceData {
  EpgServiceKey key;
  bool actual = false;
  std::string name, provider;
  uint8_t serviceType = 0;
  bool havePf[2] = {false, false};
  SectionRec pf[2];
  std::map<uint16_t, SectionRec> sched;  // (table_id << 8) | section_number
  int64_t lastUpdate = 0;
  size_t scheduleEventCount() const {
    size_t n = 0;
    for (auto& kv : sched) n += kv.second.events.size();
    return n;
  }
};

}  // namespace

struct EpgModel::Impl {
  mutable std::mutex mtx;
  Options opt;
  ChangeCallback cb;
  EventEmitter em;
  EpgStats st;
  std::map<EpgServiceKey, ServiceData> services;
  int64_t utc = -1;
  std::vector<EpgChange> pending;

  ServiceData& service(const EpgServiceKey& key, bool actual, int64_t wall) {
    auto it = services.find(key);
    if (it == services.end()) {
      it = services.emplace(key, ServiceData()).first;
      it->second.key = key;
      EpgChange c;
      c.key = key;
      c.kind = EpgChangeKind::NewService;
      pending.push_back(c);
    }
    if (actual) it->second.actual = true;
    it->second.lastUpdate = wall;
    return it->second;
  }

  EpgEvent convert(const EitEvent& in, uint8_t tid, uint8_t version, uint8_t sec) const {
    EpgEvent e;
    e.eventId = in.eventId;
    e.startUnix = in.startUnix;
    e.durationSec = in.durationSeconds;
    e.runningStatus = in.runningStatus;
    e.freeCaMode = in.freeCaMode;
    e.tableId = tid;
    e.version = version;
    e.sectionNumber = sec;
    auto descs = parseDescriptors(in.descriptorsRaw.data(), in.descriptorsRaw.size());
    // short event: preferred language, else the first one
    const Descriptor* shortEv = nullptr;
    for (auto& d : descs) {
      if (d.tag != 0x4D || d.payload().size < 5) continue;
      const std::string lang = languageCodeString(d.payload().data);
      if (!shortEv) shortEv = &d;
      if (!opt.preferredLanguage.empty() && iequals(lang, opt.preferredLanguage)) {
        shortEv = &d;
        break;
      }
    }
    if (shortEv) {
      ByteView p = shortEv->payload();
      e.language = languageCodeString(p.data);
      const size_t nl = p[3];
      if (4 + nl <= p.size) {
        e.name = dvbStringToUtf8(p.data + 4, nl);
        if (5 + nl <= p.size) {
          const size_t tl = p[4 + nl];
          if (5 + nl + tl <= p.size) e.shortText = dvbStringToUtf8(p.data + 5 + nl, tl);
        }
      }
    }
    // extended events of the selected language (all when no short event), in descriptor_number order
    std::string extLang = e.language;
    bool anyExtMatches = false;
    for (auto& d : descs)
      if (d.tag == 0x4E && d.payload().size >= 5 && iequals(languageCodeString(d.payload().data + 1), extLang)) anyExtMatches = true;
    for (auto& d : descs) {
      if (d.tag == 0x4E) {
        ByteView p = d.payload();
        if (p.size < 5) continue;
        if (anyExtMatches && !iequals(languageCodeString(p.data + 1), extLang)) continue;
        size_t il = p[4];
        size_t i = 5;
        const size_t itemsEnd = std::min(p.size, 5 + il);
        while (i + 1 <= itemsEnd) {
          const size_t dl = p[i];
          if (i + 1 + dl + 1 > itemsEnd) break;
          EpgExtendedItem it;
          it.description = dvbStringToUtf8(p.data + i + 1, dl);
          const size_t tl = p[i + 1 + dl];
          if (i + 2 + dl + tl > itemsEnd) break;
          it.item = dvbStringToUtf8(p.data + i + 2 + dl, tl);
          e.items.push_back(std::move(it));
          i += 2 + dl + tl;
        }
        const size_t ti = 5 + il;
        if (ti < p.size) {
          const size_t tl = p[ti];
          if (ti + 1 + tl <= p.size) e.extendedText += dvbStringToUtf8(p.data + ti + 1, tl);
        }
      } else if (d.tag == 0x54) {
        ByteView p = d.payload();
        for (size_t i = 0; i + 2 <= p.size; i += 2) {
          EpgContent c;
          c.nibble1 = uint8_t(p[i] >> 4);
          c.nibble2 = uint8_t(p[i] & 0x0F);
          c.user = p[i + 1];
          e.content.push_back(c);
        }
      } else if (d.tag == 0x55) {
        ByteView p = d.payload();
        for (size_t i = 0; i + 4 <= p.size; i += 4) {
          EpgParentalRating r;
          r.country = countryCodeString(p.data + i);
          r.rating = p[i + 3];
          e.parentalRatings.push_back(r);
        }
      }
    }
    return e;
  }

  bool add(const Section& s) {
    ++st.sections;
    const uint8_t tid = s.tableId;
    const bool eit = tid >= kTidEitPfActual && tid <= kTidEitSchedOtherLast;
    const bool sdt = tid == kTidSdtActual || tid == kTidSdtOther;
    const bool tdt = tid == kTidTdt || tid == kTidTot;
    if (!eit && !sdt && !tdt) {
      ++st.ignored;
      return false;
    }
    if (opt.checkCrc && !s.crcValid) {
      ++st.crcErrors;
      return false;
    }
    if (s.syntaxIndicator && !s.currentNext) {
      ++st.ignored;
      return false;
    }
    const int64_t wall = s.arrivalWallNs ? s.arrivalWallNs : nowWallNs();
    if (tdt) return addTime(s);
    if (sdt) return addSdt(s, wall);
    return addEit(s, wall);
  }

  bool addTime(const Section& s) {
    ++st.timeSections;
    if (s.tableId == kTidTdt) {
      TdtTable t;
      if (!parseTdt(s, &t)) {
        ++st.malformed;
        return false;
      }
      utc = t.unixTime;
    } else {
      if (opt.checkCrc && s.raw.size() >= 7 && crc32Mpeg2(s.raw.data(), s.raw.size()) != 0) {
        ++st.crcErrors;
        return false;
      }
      TotTable t;
      if (!parseTot(s, &t)) {
        ++st.malformed;
        return false;
      }
      utc = t.unixTime;
    }
    return false;  // time does not change the model content
  }

  bool addSdt(const Section& s, int64_t wall) {
    ++st.sdtSections;
    const bool actual = s.tableId == kTidSdtActual;
    if (!actual && !opt.includeOther) {
      ++st.ignored;
      return false;
    }
    SdtTable t;
    std::vector<const Section*> v{&s};
    if (!parseSdt(v, &t)) {
      ++st.malformed;
      return false;
    }
    bool changed = false;
    for (auto& sv : t.services) {
      EpgServiceKey key(t.originalNetworkId, t.transportStreamId, sv.serviceId);
      ServiceData& sd = service(key, actual, wall);
      if (sd.name != sv.name || sd.provider != sv.provider || sd.serviceType != sv.serviceType) {
        sd.name = sv.name;
        sd.provider = sv.provider;
        sd.serviceType = sv.serviceType;
        EpgChange c;
        c.key = key;
        c.kind = EpgChangeKind::ServiceInfo;
        c.tableId = s.tableId;
        c.version = s.version;
        pending.push_back(c);
        changed = true;
      }
    }
    if (changed) ++st.updates;
    else ++st.unchanged;
    return changed;
  }

  bool addEit(const Section& s, int64_t wall) {
    const uint8_t tid = s.tableId;
    const bool pf = tid == kTidEitPfActual || tid == kTidEitPfOther;
    const bool actual = tid == kTidEitPfActual || (tid >= kTidEitSchedActualFirst && tid <= kTidEitSchedActualLast);
    if (pf) (actual ? st.eitPfActual : st.eitPfOther)++;
    else (actual ? st.eitScheduleActual : st.eitScheduleOther)++;
    if ((!actual && !opt.includeOther) || (!pf && !opt.includeSchedule)) {
      ++st.ignored;
      return false;
    }
    EitTable t;
    if (!parseEit(s, &t)) {
      ++st.malformed;
      return false;
    }
    if (pf && t.sectionNumber > 1) {
      ++st.malformed;
      return false;
    }
    EpgServiceKey key(t.originalNetworkId, t.transportStreamId, t.serviceId);
    ServiceData& sd = service(key, actual, wall);
    SectionRec* rec = nullptr;
    bool existed = false;
    if (pf) {
      existed = sd.havePf[t.sectionNumber];
      rec = &sd.pf[t.sectionNumber];
      sd.havePf[t.sectionNumber] = true;
    } else {
      const uint16_t k = uint16_t((tid << 8) | t.sectionNumber);
      auto it = sd.sched.find(k);
      existed = it != sd.sched.end();
      rec = &sd.sched[k];
    }
    if (existed && rec->version == t.version) {
      ++st.unchanged;
      rec->wallNs = wall;
      return false;
    }
    if (existed) ++st.versionChanges;
    ++st.updates;
    const uint16_t oldPresentId = (pf && t.sectionNumber == 0 && existed && !rec->events.empty()) ? rec->events[0].eventId : 0xFFFF;
    const bool hadPresent = pf && t.sectionNumber == 0 && existed && !rec->events.empty();
    rec->version = t.version;
    rec->wallNs = wall;
    rec->events.clear();
    for (auto& ev : t.events) rec->events.push_back(convert(ev, tid, t.version, t.sectionNumber));
    EpgChange c;
    c.key = key;
    c.kind = pf ? EpgChangeKind::PresentFollowing : EpgChangeKind::Schedule;
    c.tableId = tid;
    c.version = t.version;
    c.sectionNumber = t.sectionNumber;
    pending.push_back(c);
    if (pf && actual && t.sectionNumber == 0 && opt.emitNowEvents && em.sink() && !rec->events.empty() &&
        (!hadPresent || rec->events[0].eventId != oldPresentId)) {
      const EpgEvent& now = rec->events[0];
      Json d = Json::object();
      d["service"] = key.toString();
      d["event_id"] = int(now.eventId);
      d["name"] = now.name;
      d["start"] = now.startUtc();
      d["duration_seconds"] = now.durationSec;
      const std::string svc = sd.name.empty() ? strf("service %u", unsigned(key.sid)) : sd.name;
      em.emit(Severity::Info, "epg_now_changed", strf("%s: now \"%s\" (%s UTC)", svc.c_str(), now.name.c_str(), now.startUtc().c_str()), -1,
              kInvalidTimestamp, d, int(key.sid));
    }
    return true;
  }

  EpgNowNext nowNextOf(const ServiceData& sd) const {
    EpgNowNext n;
    n.key = sd.key;
    n.actual = sd.actual;
    n.serviceName = sd.name;
    if (sd.havePf[0] && !sd.pf[0].events.empty()) {
      n.hasPresent = true;
      n.present = sd.pf[0].events[0];
      n.version = sd.pf[0].version;
      n.updatedWallNs = sd.pf[0].wallNs;
    }
    if (sd.havePf[1] && !sd.pf[1].events.empty()) {
      n.hasFollowing = true;
      n.following = sd.pf[1].events[0];
      if (!n.hasPresent) n.version = sd.pf[1].version;
      n.updatedWallNs = std::max(n.updatedWallNs, sd.pf[1].wallNs);
    }
    return n;
  }

  std::vector<EpgEvent> eventsOf(const ServiceData& sd, int64_t from, int64_t to) const {
    std::map<uint16_t, EpgEvent> byId;
    for (auto& kv : sd.sched)
      for (auto& e : kv.second.events) byId[e.eventId] = e;
    for (int i = 0; i < 2; ++i)
      if (sd.havePf[i])
        for (auto& e : sd.pf[i].events) byId[e.eventId] = e;
    std::vector<EpgEvent> out;
    for (auto& kv : byId) {
      const EpgEvent& e = kv.second;
      if (e.startUnix < 0) continue;
      const int64_t end = e.endUnix() >= 0 ? e.endUnix() : e.startUnix;
      if (e.startUnix < to && (end > from || e.startUnix >= from)) out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const EpgEvent& a, const EpgEvent& b) {
      return a.startUnix != b.startUnix ? a.startUnix < b.startUnix : a.eventId < b.eventId;
    });
    return out;
  }
};

EpgModel::EpgModel(const Options& options) : impl_(new Impl()) { impl_->opt = options; }
EpgModel::~EpgModel() = default;

void EpgModel::setOptions(const Options& options) {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->opt = options;
}

EpgModel::Options EpgModel::options() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->opt;
}

void EpgModel::setChangeCallback(ChangeCallback cb) {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->cb = std::move(cb);
}

void EpgModel::setEventSink(EventSink* sink, const std::string& source) {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->em = EventEmitter(sink, source, "EPG");
}

bool EpgModel::addSection(const Section& s) {
  std::vector<EpgChange> changes;
  ChangeCallback cb;
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(impl_->mtx);
    changed = impl_->add(s);
    changes.swap(impl_->pending);
    cb = impl_->cb;
  }
  if (cb)
    for (const auto& c : changes) cb(c);
  return changed;
}

bool EpgModel::addSection(const uint8_t* raw, size_t size, int64_t wallNs) {
  if (!raw || size < 3) return false;
  Section s;
  s.raw.assign(raw, raw + size);
  if (!s.parseHeader()) return false;
  if (size_t(s.sectionLength) + 3 != size) {
    std::lock_guard<std::mutex> lock(impl_->mtx);
    ++impl_->st.sections;
    ++impl_->st.malformed;
    return false;
  }
  s.crcValid = !s.syntaxIndicator || crc32Mpeg2(raw, size) == 0;
  s.arrivalWallNs = wallNs;
  return addSection(s);
}

void EpgModel::clear() {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->services.clear();
  impl_->st = EpgStats();
  impl_->utc = -1;
  impl_->pending.clear();
}

bool EpgModel::nowNext(const EpgServiceKey& key, EpgNowNext* out) const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  auto it = impl_->services.find(key);
  if (it == impl_->services.end()) return false;
  EpgNowNext n = impl_->nowNextOf(it->second);
  if (out) *out = n;
  return n.hasPresent || n.hasFollowing;
}

std::vector<EpgNowNext> EpgModel::nowNextAll(bool actualOnly) const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  std::vector<EpgNowNext> out;
  for (auto& kv : impl_->services) {
    if (actualOnly && !kv.second.actual) continue;
    EpgNowNext n = impl_->nowNextOf(kv.second);
    if (n.hasPresent || n.hasFollowing) out.push_back(std::move(n));
  }
  return out;
}

std::vector<EpgEvent> EpgModel::events(const EpgServiceKey& key, int64_t fromUnix, int64_t toUnix) const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  auto it = impl_->services.find(key);
  if (it == impl_->services.end()) return {};
  return impl_->eventsOf(it->second, fromUnix, toUnix);
}

std::vector<EpgServiceKey> EpgModel::services() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  std::vector<EpgServiceKey> out;
  for (auto& kv : impl_->services) out.push_back(kv.first);
  return out;
}

std::vector<EpgServiceInfo> EpgModel::serviceInfos() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  std::vector<EpgServiceInfo> out;
  for (auto& kv : impl_->services) {
    const ServiceData& sd = kv.second;
    EpgServiceInfo i;
    i.key = sd.key;
    i.actual = sd.actual;
    i.name = sd.name;
    i.provider = sd.provider;
    i.serviceType = sd.serviceType;
    i.hasPresentFollowing = sd.havePf[0] || sd.havePf[1];
    i.pfVersion = sd.havePf[0] ? int(sd.pf[0].version) : sd.havePf[1] ? int(sd.pf[1].version) : -1;
    i.scheduleEvents = sd.scheduleEventCount();
    i.lastUpdateWallNs = sd.lastUpdate;
    out.push_back(std::move(i));
  }
  return out;
}

std::vector<EpgServiceKey> EpgModel::servicesWithId(uint16_t serviceId) const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  std::vector<EpgServiceKey> out;
  for (auto& kv : impl_->services)
    if (kv.first.sid == serviceId) out.push_back(kv.first);
  // actual services first
  std::stable_sort(out.begin(), out.end(), [this](const EpgServiceKey& a, const EpgServiceKey& b) {
    return impl_->services.at(a).actual && !impl_->services.at(b).actual;
  });
  return out;
}

int64_t EpgModel::currentUtc() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->utc;
}

EpgStats EpgModel::stats() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->st;
}

Json EpgModel::toJson(bool includeSchedule) const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  Json j = Json::object();
  j["current_utc"] = impl_->utc >= 0 ? Json(epgUtcString(impl_->utc)) : Json();
  j["stats"] = impl_->st.toJson();
  Json arr = Json::array();
  for (auto& kv : impl_->services) {
    const ServiceData& sd = kv.second;
    Json s = impl_->nowNextOf(sd).toJson();
    if (!sd.provider.empty()) s["provider"] = sd.provider;
    s["schedule_events"] = int64_t(sd.scheduleEventCount());
    if (includeSchedule) {
      Json ev = Json::array();
      for (auto& e : impl_->eventsOf(sd, INT64_MIN, INT64_MAX)) ev.push_back(e.toJson());
      s["events"] = ev;
    }
    arr.push_back(s);
  }
  j["services"] = arr;
  return j;
}

}  // namespace ts
}  // namespace mats
