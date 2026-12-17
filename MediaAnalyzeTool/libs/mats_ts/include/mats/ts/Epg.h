#pragma once
// EPG model built from DVB EIT (EN 300 468): present/following (0x4E/0x4F) and schedule (0x50..0x6F) per service,
// service names from SDT (0x42/0x46) and the current time from TDT/TOT. Feed it with TsAnalyzer::setSectionCallback,
// TsAnalyzerOptions::buildEpg or with raw section bytes.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/core/Time.h"

namespace mats {
namespace ts {

struct Section;

// DVB text (EN 300 468 annex A) to UTF-8. Strings in the default table (ISO/IEC 6937) are decoded here with full
// non-spacing diacritical mark composition (0xC1..0xCF + base letter, falling back to base + combining mark);
// strings with a character table selector (ISO 8859-x, UCS-2, UTF-8, ...) are delegated to mats::dvbTextToUtf8.
std::string dvbStringToUtf8(const uint8_t* data, size_t size);
// "YYYY-MM-DD HH:MM:SS" (UTC) of a unix time; "" for negative values.
std::string epgUtcString(int64_t unixSeconds);

struct EpgServiceKey {
  uint16_t onid = 0;  // original_network_id
  uint16_t tsid = 0;  // transport_stream_id
  uint16_t sid = 0;   // service_id
  EpgServiceKey() = default;
  EpgServiceKey(uint16_t originalNetworkId, uint16_t transportStreamId, uint16_t serviceId)
      : onid(originalNetworkId), tsid(transportStreamId), sid(serviceId) {}
  bool operator<(const EpgServiceKey& o) const {
    if (onid != o.onid) return onid < o.onid;
    if (tsid != o.tsid) return tsid < o.tsid;
    return sid < o.sid;
  }
  bool operator==(const EpgServiceKey& o) const { return onid == o.onid && tsid == o.tsid && sid == o.sid; }
  bool operator!=(const EpgServiceKey& o) const { return !(*this == o); }
  std::string toString() const;  // "onid.tsid.sid" (decimal)
};

struct EpgContent {
  uint8_t nibble1 = 0, nibble2 = 0, user = 0;
  std::string name() const;  // EN 300 468 table 29
};

struct EpgParentalRating {
  std::string country;
  uint8_t rating = 0;
  int minimumAge() const { return (rating >= 0x01 && rating <= 0x0F) ? rating + 3 : -1; }
};

struct EpgExtendedItem {
  std::string description;
  std::string item;
};

struct EpgEvent {
  uint16_t eventId = 0;
  int64_t startUnix = -1;    // UTC (MJD/BCD), -1 when undefined
  int durationSec = -1;
  uint8_t runningStatus = 0; // 0 undefined, 1 not running, 2 starts in a few seconds, 3 pausing, 4 running, 5 off-air
  bool freeCaMode = false;
  std::string language;      // of the selected short_event_descriptor
  std::string name;
  std::string shortText;
  std::string extendedText;
  std::vector<EpgExtendedItem> items;
  std::vector<EpgContent> content;
  std::vector<EpgParentalRating> parentalRatings;
  uint8_t tableId = 0;       // table it came from
  uint8_t version = 0;
  uint8_t sectionNumber = 0;

  int64_t endUnix() const { return (startUnix >= 0 && durationSec >= 0) ? startUnix + durationSec : -1; }
  bool containsTime(int64_t unixTime) const { return startUnix >= 0 && unixTime >= startUnix && unixTime < endUnix(); }
  std::string startUtc() const { return epgUtcString(startUnix); }
  std::string runningStatusName() const;
  Json toJson() const;
};

struct EpgNowNext {
  EpgServiceKey key;
  bool actual = false;
  std::string serviceName;   // from SDT when known
  bool hasPresent = false;
  bool hasFollowing = false;
  EpgEvent present;
  EpgEvent following;
  int version = -1;          // EIT p/f version
  int64_t updatedWallNs = 0;
  Json toJson() const;
};

struct EpgServiceInfo {
  EpgServiceKey key;
  bool actual = false;       // seen in an "actual" table (EIT 0x4E/0x50..0x5F or SDT actual)
  std::string name;
  std::string provider;
  uint8_t serviceType = 0;
  bool hasPresentFollowing = false;
  size_t scheduleEvents = 0;
  int pfVersion = -1;
  int64_t lastUpdateWallNs = 0;
};

enum class EpgChangeKind { NewService, PresentFollowing, Schedule, ServiceInfo };
const char* epgChangeKindName(EpgChangeKind k);

struct EpgChange {
  EpgServiceKey key;
  EpgChangeKind kind = EpgChangeKind::PresentFollowing;
  uint8_t tableId = 0;
  int version = -1;
  int sectionNumber = -1;
};

struct EpgStats {
  uint64_t sections = 0;          // sections offered
  uint64_t eitPfActual = 0, eitPfOther = 0, eitScheduleActual = 0, eitScheduleOther = 0;
  uint64_t sdtSections = 0, timeSections = 0;
  uint64_t crcErrors = 0, malformed = 0, ignored = 0;
  uint64_t unchanged = 0;         // repeated sections with an already known version
  uint64_t updates = 0;           // sections that changed the model
  uint64_t versionChanges = 0;    // new version of an already known section
  Json toJson() const;
};

struct EpgModelOptions {
  std::string preferredLanguage;  // ISO 639-2 ("deu"); empty = first short_event_descriptor
  bool includeOther = true;       // EIT/SDT "other"
  bool includeSchedule = true;    // EIT schedule 0x50..0x6F
  bool checkCrc = true;           // drop sections with CRC errors
  bool emitNowEvents = true;      // mats::Event "epg_now_changed" when the present event of an actual service changes
};

// Thread-safe: may be fed from the analyzer thread and queried from the GUI. Callbacks run on the feeding thread
// without the internal lock held.
class EpgModel {
 public:
  using Options = EpgModelOptions;
  using ChangeCallback = std::function<void(const EpgChange&)>;

  explicit EpgModel(const Options& options = Options());
  ~EpgModel();
  EpgModel(const EpgModel&) = delete;
  EpgModel& operator=(const EpgModel&) = delete;

  void setOptions(const Options& options);
  Options options() const;
  void setChangeCallback(ChangeCallback cb);
  void setEventSink(EventSink* sink, const std::string& source = std::string());

  // Accepts any section; EIT / SDT / TDT / TOT are used, everything else is ignored. Returns true when the model
  // changed. Sections with CRC errors (Section::crcValid == false) and "next" sections are dropped.
  bool addSection(const Section& s);
  // Raw section bytes (table_id .. CRC_32); the CRC is verified for long sections.
  bool addSection(const uint8_t* raw, size_t size, int64_t wallNs = nowWallNs());
  void clear();

  bool nowNext(const EpgServiceKey& key, EpgNowNext* out) const;
  std::vector<EpgNowNext> nowNextAll(bool actualOnly = false) const;
  // Events overlapping [fromUnix, toUnix) from p/f and schedule (deduplicated by event_id, p/f wins), by start.
  std::vector<EpgEvent> events(const EpgServiceKey& key, int64_t fromUnix, int64_t toUnix) const;
  std::vector<EpgServiceKey> services() const;
  std::vector<EpgServiceInfo> serviceInfos() const;
  // Services with the given service_id (program number) - several when "other" tables are present.
  std::vector<EpgServiceKey> servicesWithId(uint16_t serviceId) const;
  int64_t currentUtc() const;  // last TDT/TOT UTC time, -1 when unknown
  EpgStats stats() const;
  // {current_utc, stats, services:[{key, name, actual, now, next, schedule?}]}
  Json toJson(bool includeSchedule = false) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ts
}  // namespace mats
