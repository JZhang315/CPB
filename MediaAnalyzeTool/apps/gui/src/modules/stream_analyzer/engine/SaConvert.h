// Conversion of mats::ts analysis results (TsSnapshot, table Json trees, ETR 290 status) into the plain structs of
// sa::AnalyzerModel. Pure functions, used on the worker thread.
#pragma once
#include <QHash>
#include <QString>
#include <QVector>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"

namespace mats {
namespace ts {
struct TsSnapshot;
struct TableInfo;
struct Etr290Status;
enum class PidKind;
}  // namespace ts
}  // namespace mats

namespace mats::gui::sa {

// Video summary of one video PID (from mats::codec::VideoEsAnalyzer).
struct VideoSummary {
  QString codec;         // "H.264", "HEVC", "MPEG-2"
  QString resolution;    // "1280x720p"
  QString profileLevel;  // "High@4.0"
  QString chroma;        // "4:2:0 8 bit"
  double frameRate = 0;
};

// Raw sections of one sub-table, indexed by section_number (hex pane of the SI/PSI dock).
using SectionKey = uint64_t;  // pid << 32 | table_id << 16 | table_id_extension
inline SectionKey sectionKey(uint16_t pid, uint8_t tid, uint16_t ext) {
  return (uint64_t(pid) << 32) | (uint64_t(tid) << 16) | uint64_t(ext);
}
using RawSectionCache = std::map<SectionKey, std::map<int, std::vector<uint8_t>>>;

PidKind toSaKind(mats::ts::PidKind k);
QString qs(const std::string& s);

QVector<PidInfo> convertPids(const mats::ts::TsSnapshot& snap);
QVector<ServiceInfo> convertServices(const mats::ts::TsSnapshot& snap, const QHash<int, VideoSummary>& videoByPid);
QVector<Descriptor> convertDescriptors(const mats::Json& array);
Etr290State convertEtr290(const mats::ts::Etr290Status& st);

// Label of the table group a table_id belongs to ("PAT", "PMT", "SDT-actual", "EIT-p/f actual", "TVCT", ...).
QString tableGroupLabel(uint8_t tableId, uint16_t pid, const std::string& fallbackName);
// Sort key of a group label (PSI first, then DVB SI, then ATSC PSIP, then the rest).
int tableGroupOrder(uint8_t tableId);
// Converts a decoded table tree (or any Json) into SiNodes. Arrays become "[i] name" children.
SiNode jsonToSiNode(const QString& label, const mats::Json& j, const QByteArray& section, int depth = 0);
// Node of one sub-table (label from the table type, decoded tree as children).
SiNode tableNode(const mats::ts::TableInfo& t, const mats::Json& tree, const QByteArray& section);

// "12:34:56" local time for a wall clock in ns.
QString wallTimeString(int64_t wallNs);

}  // namespace mats::gui::sa
