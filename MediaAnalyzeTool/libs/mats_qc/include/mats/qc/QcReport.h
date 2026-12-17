#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"

namespace mats {
namespace qc {

enum class QcSeverity { Pass = 0, Info, Warning, Fail };
const char* qcSeverityName(QcSeverity s);
QcSeverity qcSeverityFromName(const std::string& name);

struct QcTimeRange {
  double startSec = 0.0;
  double endSec = 0.0;
};

// One checked requirement or measurement.
struct QcItem {
  std::string id;        // "video.codec", "loudness.integrated", "black.max" ... (see docs/QC_PROFILE_SCHEMA.md)
  std::string category;  // Container | Video | Audio | Loudness | Timing | Detector
  QcSeverity severity = QcSeverity::Pass;
  std::string message;
  std::string measured;
  std::string expected;
  std::vector<QcTimeRange> timeRanges;
  Json toJson() const;
};

struct QcReport {
  std::string fileName;
  std::string profileName;
  std::string profileVersion;
  int64_t startedAtNs = 0;   // wall clock (ns since epoch)
  double analysisSec = 0.0;  // wall time spent
  double durationSec = 0.0;  // analysed media duration
  bool cancelled = false;
  QcSeverity overall = QcSeverity::Pass;
  std::vector<QcItem> items;
  Json measurements;         // loudness, video/audio statistics, segments (see QcEngine)
  Json descriptor;           // MediaDescriptor::toJson()
  std::vector<Event> events; // detector events (bounded)

  void add(QcItem item);
  void computeOverall();
  size_t count(QcSeverity s) const;
  const QcItem* find(const std::string& id) const;

  Json toJson() const;
  std::string toHtml() const;  // self-contained HTML page
  std::string toCsv() const;   // one row per item
  Status writeJson(const std::string& path) const;
  Status writeHtml(const std::string& path) const;
  Status writeCsv(const std::string& path) const;
};

}  // namespace qc
}  // namespace mats
