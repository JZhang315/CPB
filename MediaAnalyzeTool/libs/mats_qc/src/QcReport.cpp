#include "mats/qc/QcReport.h"

#include <algorithm>
#include <sstream>

#include "mats/core/Csv.h"
#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {
namespace qc {

const char* qcSeverityName(QcSeverity s) {
  switch (s) {
    case QcSeverity::Pass: return "pass";
    case QcSeverity::Info: return "info";
    case QcSeverity::Warning: return "warning";
    case QcSeverity::Fail: return "fail";
  }
  return "?";
}

QcSeverity qcSeverityFromName(const std::string& name) {
  std::string n = toLower(name);
  if (n == "fail" || n == "error") return QcSeverity::Fail;
  if (n == "warning" || n == "warn") return QcSeverity::Warning;
  if (n == "info") return QcSeverity::Info;
  return QcSeverity::Pass;
}

Json QcItem::toJson() const {
  Json j = Json::object();
  j["id"] = id;
  j["category"] = category;
  j["severity"] = qcSeverityName(severity);
  j["message"] = message;
  j["measured"] = measured;
  j["expected"] = expected;
  Json tr = Json::array();
  for (const auto& r : timeRanges) tr.push_back(Json::array({r.startSec, r.endSec}));
  j["timeRanges"] = tr;
  return j;
}

void QcReport::add(QcItem item) {
  items.push_back(std::move(item));
  computeOverall();
}

void QcReport::computeOverall() {
  QcSeverity o = QcSeverity::Pass;
  for (const auto& i : items) {
    if (i.severity == QcSeverity::Fail) o = QcSeverity::Fail;
    else if (i.severity == QcSeverity::Warning && o != QcSeverity::Fail) o = QcSeverity::Warning;
  }
  overall = o;
}

size_t QcReport::count(QcSeverity s) const {
  size_t n = 0;
  for (const auto& i : items) n += (i.severity == s);
  return n;
}

const QcItem* QcReport::find(const std::string& id) const {
  for (const auto& i : items)
    if (i.id == id) return &i;
  return nullptr;
}

Json QcReport::toJson() const {
  Json j = Json::object();
  j["fileName"] = fileName;
  j["profileName"] = profileName;
  if (!profileVersion.empty()) j["profileVersion"] = profileVersion;
  j["startedAt"] = formatIso8601(startedAtNs);
  j["analysisSec"] = analysisSec;
  j["durationSec"] = durationSec;
  if (cancelled) j["cancelled"] = true;
  j["overall"] = qcSeverityName(overall);
  Json summary = Json::object();
  summary["pass"] = static_cast<long long>(count(QcSeverity::Pass));
  summary["info"] = static_cast<long long>(count(QcSeverity::Info));
  summary["warning"] = static_cast<long long>(count(QcSeverity::Warning));
  summary["fail"] = static_cast<long long>(count(QcSeverity::Fail));
  j["summary"] = summary;
  Json arr = Json::array();
  for (const auto& i : items) arr.push_back(i.toJson());
  j["items"] = arr;
  j["measurements"] = measurements;
  if (!descriptor.isNull()) j["descriptor"] = descriptor;
  Json ev = Json::array();
  for (const auto& e : events) ev.push_back(e.toJson());
  j["events"] = ev;
  return j;
}

namespace {
std::string esc(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 8);
  for (char c : s) {
    switch (c) {
      case '&': o += "&amp;"; break;
      case '<': o += "&lt;"; break;
      case '>': o += "&gt;"; break;
      case '"': o += "&quot;"; break;
      default: o += c;
    }
  }
  return o;
}
const char* sevColor(QcSeverity s) {
  switch (s) {
    case QcSeverity::Pass: return "#2e7d32";
    case QcSeverity::Info: return "#1565c0";
    case QcSeverity::Warning: return "#ef6c00";
    case QcSeverity::Fail: return "#c62828";
  }
  return "#555";
}
std::string fmtNum(const Json& v, const char* unit) {
  if (!v.isNumber()) return "-";
  return strf("%.1f %s", v.asDouble(), unit);
}
}  // namespace

std::string QcReport::toHtml() const {
  std::ostringstream h;
  h << "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">\n<title>QC report - " << esc(fileName) << "</title>\n";
  h << "<style>\n"
       "body{font-family:Segoe UI,Helvetica,Arial,sans-serif;margin:24px;color:#222;background:#fafafa}\n"
       "h1{font-size:20px;margin:0 0 4px 0}h2{font-size:16px;margin:24px 0 8px 0;border-bottom:1px solid #ddd;padding-bottom:4px}\n"
       "table{border-collapse:collapse;width:100%;background:#fff;font-size:13px}th,td{border:1px solid #ddd;padding:5px 8px;text-align:left;vertical-align:top}\n"
       "th{background:#f0f0f0}.badge{display:inline-block;padding:2px 10px;border-radius:10px;color:#fff;font-weight:600;text-transform:uppercase;font-size:12px}\n"
       ".summary td{border:none;padding:3px 12px 3px 0}.overall{font-size:24px;padding:6px 18px}.mono{font-family:Consolas,monospace}\n"
       ".small{color:#666;font-size:12px}\n"
       "</style></head><body>\n";
  h << "<h1>MediaAnalyzeTool QC report</h1>\n<div class=\"small\">" << esc(formatIso8601(startedAtNs)) << "</div>\n";
  h << "<table class=\"summary\" style=\"width:auto;background:none;margin-top:12px\">\n";
  h << "<tr><td><b>File</b></td><td class=\"mono\">" << esc(fileName) << "</td></tr>\n";
  h << "<tr><td><b>Profile</b></td><td>" << esc(profileName) << (profileVersion.empty() ? "" : " (v" + esc(profileVersion) + ")") << "</td></tr>\n";
  h << "<tr><td><b>Duration</b></td><td>" << esc(formatHms(durationSec)) << "</td></tr>\n";
  h << "<tr><td><b>Analysis time</b></td><td>" << strf("%.1f s", analysisSec) << (cancelled ? " (cancelled)" : "") << "</td></tr>\n";
  h << "<tr><td><b>Result</b></td><td><span class=\"badge overall\" style=\"background:" << sevColor(overall) << "\">" << qcSeverityName(overall)
    << "</span></td></tr>\n";
  h << strf("<tr><td><b>Items</b></td><td>%zu pass, %zu info, %zu warning, %zu fail</td></tr>\n", count(QcSeverity::Pass), count(QcSeverity::Info),
            count(QcSeverity::Warning), count(QcSeverity::Fail));
  h << "</table>\n";

  // loudness summary when present
  const Json& l = measurements["loudness"];
  if (l.isObject()) {
    h << "<h2>Loudness (BS.1770-4 / EBU R128)</h2>\n<table>\n<tr><th>Integrated</th><th>Loudness range</th><th>Max momentary</th><th>Max short-term</th><th>True peak</th><th>Sample peak</th></tr>\n";
    h << "<tr><td>" << fmtNum(l["integratedLufs"], "LUFS") << "</td><td>" << fmtNum(l["loudnessRangeLu"], "LU") << "</td><td>"
      << fmtNum(l["maxMomentaryLufs"], "LUFS") << "</td><td>" << fmtNum(l["maxShortTermLufs"], "LUFS") << "</td><td>"
      << fmtNum(l["truePeakDbtp"], "dBTP") << "</td><td>" << fmtNum(l["samplePeakDbfs"], "dBFS") << "</td></tr>\n</table>\n";
  }

  h << "<h2>Checks</h2>\n<table>\n<tr><th>Result</th><th>Category</th><th>Check</th><th>Message</th><th>Measured</th><th>Expected</th><th>Time ranges</th></tr>\n";
  for (const auto& i : items) {
    h << "<tr><td><span class=\"badge\" style=\"background:" << sevColor(i.severity) << "\">" << qcSeverityName(i.severity) << "</span></td>";
    h << "<td>" << esc(i.category) << "</td><td class=\"mono\">" << esc(i.id) << "</td><td>" << esc(i.message) << "</td><td>" << esc(i.measured)
      << "</td><td>" << esc(i.expected) << "</td><td class=\"mono\">";
    size_t shown = 0;
    for (const auto& r : i.timeRanges) {
      if (shown++ >= 10) {
        h << "...";
        break;
      }
      h << esc(formatHms(r.startSec)) << " - " << esc(formatHms(r.endSec)) << "<br>";
    }
    h << "</td></tr>\n";
  }
  h << "</table>\n";

  if (!events.empty()) {
    h << "<h2>Events</h2>\n<table>\n<tr><th>Time</th><th>Severity</th><th>Category</th><th>Code</th><th>Message</th></tr>\n";
    size_t shown = 0;
    for (const auto& e : events) {
      if (shown++ >= 500) {
        h << "<tr><td colspan=\"5\">... (" << events.size() << " events total)</td></tr>\n";
        break;
      }
      h << "<tr><td class=\"mono\">" << (e.streamTimeNs != INT64_MIN ? esc(formatHms(double(e.streamTimeNs) / 1e9)) : std::string("-")) << "</td><td>"
        << severityName(e.severity) << "</td><td>" << esc(e.category) << "</td><td class=\"mono\">" << esc(e.code) << "</td><td>" << esc(e.message)
        << "</td></tr>\n";
    }
    h << "</table>\n";
  }
  h << "<p class=\"small\">Generated by MediaAnalyzeTool (mats_qc). Profile values are typical requirements; verify against the actual delivery specification.</p>\n";
  h << "</body></html>\n";
  return h.str();
}

std::string QcReport::toCsv() const {
  std::ostringstream out;
  CsvWriter w(out);
  w.row({"file", "profile", "id", "category", "severity", "message", "measured", "expected", "timeRanges"});
  for (const auto& i : items) {
    std::string tr;
    for (const auto& r : i.timeRanges) {
      if (!tr.empty()) tr += ";";
      tr += strf("%.3f-%.3f", r.startSec, r.endSec);
    }
    w.row({fileName, profileName, i.id, i.category, qcSeverityName(i.severity), i.message, i.measured, i.expected, tr});
  }
  return out.str();
}

Status QcReport::writeJson(const std::string& path) const { return writeTextFile(path, toJson().dump(2)); }
Status QcReport::writeHtml(const std::string& path) const { return writeTextFile(path, toHtml()); }
Status QcReport::writeCsv(const std::string& path) const { return writeTextFile(path, toCsv()); }

}  // namespace qc
}  // namespace mats
