#include "PsiRepository.h"

#include "mats/core/StringUtil.h"
#include "mats/ts/Tables.h"

namespace mats {
namespace ts {
namespace detail {

uint64_t PsiRepository::keyOf(uint16_t pid, uint8_t tid, uint16_t ext, uint32_t extra) {
  // pid 13 bits | tid 8 bits | ext 16 bits | extra 27 bits (folded)
  uint64_t folded = uint64_t(extra) * 0x9E3779B1u & 0x7FFFFFFull;
  return (uint64_t(pid & 0x1FFF) << 51) | (uint64_t(tid) << 43) | (uint64_t(ext) << 27) | folded;
}

uint64_t PsiRepository::keyOf(const Section& s) {
  uint32_t extra = 0;
  if (s.syntaxIndicator && isEitTableId(s.tableId) && s.raw.size() >= 14) extra = rd32(s.raw.data() + 8);  // tsid, onid
  return keyOf(s.pid, s.tableId, s.syntaxIndicator ? s.tableIdExtension : 0, extra);
}

namespace {
bool isComplete(const std::vector<bool>& got, const std::vector<uint8_t>& segLast, bool eit) {
  if (got.empty()) return false;
  if (!eit) {
    for (bool g : got)
      if (!g) return false;
    return true;
  }
  // EIT: every segment (8 sections) must have its sections up to segment_last_section_number
  const size_t n = got.size();
  for (size_t base = 0; base < n; base += 8) {
    int segEnd = -1;
    for (size_t i = base; i < base + 8 && i < n; ++i)
      if (got[i] && segLast[i] != 0xFF) segEnd = segLast[i];
    if (segEnd < 0) return false;  // no section of this segment received yet
    if (size_t(segEnd) < base) segEnd = int(base);
    for (size_t i = base; i <= size_t(segEnd) && i < n && i < base + 8; ++i)
      if (!got[i]) return false;
  }
  return true;
}
}  // namespace

PsiRepository::Update PsiRepository::add(const Section& s, int64_t now, int64_t wall, bool keep) {
  Update u;
  SubTable& t = tables_[keyOf(s)];
  TableInfo& info = t.info;
  if (info.sectionCount == 0) {
    info.pid = s.pid;
    info.tableId = s.tableId;
    info.tableIdExtension = s.syntaxIndicator ? s.tableIdExtension : 0;
    info.name = tableIdName(s.tableId, s.pid);
    info.firstSeenNs = now;
  }
  ++info.sectionCount;
  info.lastSeenNs = now;
  info.lastSeenWallNs = wall;
  if (t.lastSectionNs != kInvalidTimestamp && now != kInvalidTimestamp) {
    double gap = double(now - t.lastSectionNs) / 1e6;
    if (gap >= 0 && (t.minSpacingMs < 0 || gap < t.minSpacingMs)) t.minSpacingMs = gap;
  }
  t.lastSectionNs = now;
  info.minSectionSpacingMs = t.minSpacingMs < 0 ? 0 : t.minSpacingMs;
  if (s.sectionNumber == 0) {
    if (t.lastSection0Ns != kInvalidTimestamp && now != kInvalidTimestamp) t.repetition.add(double(now - t.lastSection0Ns) / 1e6);
    t.lastSection0Ns = now;
    info.repetition.set(t.repetition);
  }
  u.table = &t;

  if (!s.syntaxIndicator) {
    // short section (TDT, TOT, SCTE-35, ECM/EMM ...): every content change counts as a new "version"
    info.version = -1;
    info.lastSectionNumber = 0;
    info.sectionsReceived = 1;
    info.complete = true;
    info.sizeBytes = s.raw.size();
    const bool changed = !t.hasComplete || t.complete.empty() || t.complete[0].raw != s.raw;
    if (changed) {
      u.completedNow = true;
      ++t.completions;
      t.complete.assign(1, s);
      t.hasComplete = true;
      t.treeValid = false;
    }
    return u;
  }

  const int version = s.version;
  const int last = s.lastSectionNumber;
  if (s.sectionNumber > last) return u;  // malformed
  // repetition of the version that is already complete
  if (t.hasComplete && info.version == version && info.lastSectionNumber == last && t.collectingVersion == version &&
      t.collectingLast == last)
    return u;
  const bool eit = isEitTableId(s.tableId);
  if (t.collectingVersion != version || t.collectingLast != last) {
    t.collectingVersion = version;
    t.collectingLast = last;
    t.collecting.assign(size_t(last) + 1, Section());
    t.segmentLast.assign(size_t(last) + 1, 0xFF);
  }
  // received bitmap = non-empty raw (when not keeping sections a 1 byte marker is stored)
  const size_t idx = s.sectionNumber;
  if (t.collecting[idx].raw.empty()) {
    if (keep) {
      t.collecting[idx] = s;
    } else {
      t.collecting[idx].raw.assign(1, s.tableId);
      t.collecting[idx].sectionLength = s.sectionLength;
    }
    if (eit && s.raw.size() >= 14) t.segmentLast[idx] = s.raw[12];
  }
  std::vector<bool> got(t.collecting.size());
  int received = 0;
  for (size_t i = 0; i < got.size(); ++i) {
    got[i] = !t.collecting[i].raw.empty();
    received += got[i] ? 1 : 0;
  }
  if (!t.hasComplete) {
    info.version = version;
    info.lastSectionNumber = last;
  }
  info.sectionsReceived = received;
  if (!isComplete(got, t.segmentLast, eit)) {
    info.complete = t.hasComplete;
    return u;
  }
  // new version complete
  u.completedNow = true;
  u.previousVersion = t.hasComplete ? info.version : -1;
  u.versionChanged = t.hasComplete && info.version != version;
  if (u.versionChanged) ++info.versionChanges;
  ++t.completions;
  t.complete.clear();
  size_t bytes = 0;
  for (size_t i = 0; i < t.collecting.size(); ++i) {
    if (!got[i]) continue;
    bytes += keep ? t.collecting[i].raw.size() : size_t(t.collecting[i].sectionLength) + 3;
    if (keep) t.complete.push_back(t.collecting[i]);
  }
  t.hasComplete = true;
  t.treeValid = false;
  info.version = version;
  info.lastSectionNumber = last;
  info.complete = true;
  info.sizeBytes = bytes;
  return u;
}

void PsiRepository::countCrcError(const Section& s) {
  auto it = tables_.find(keyOf(s));
  if (it != tables_.end()) ++it->second.info.crcErrors;
}

const PsiRepository::SubTable* PsiRepository::find(uint16_t pid, uint8_t tableId, uint16_t ext) const {
  for (auto& kv : tables_) {
    const TableInfo& i = kv.second.info;
    if (i.pid == pid && i.tableId == tableId && i.tableIdExtension == ext) return &kv.second;
  }
  return nullptr;
}

Json PsiRepository::buildTree(const SubTable& t) {
  if (t.treeValid) return t.treeCache;
  Json tree;
  if (t.hasComplete && !t.complete.empty()) {
    if (t.complete.size() == 1) {
      tree = sectionToJson(t.complete[0]);
    } else {
      tree = Json::object();
      tree["table_id"] = strf("0x%02X", t.info.tableId);
      tree["name"] = t.info.name;
      tree["pid"] = int(t.info.pid);
      tree["table_id_extension"] = int(t.info.tableIdExtension);
      tree["version"] = t.info.version;
      Json arr = Json::array();
      for (auto& s : t.complete) arr.push_back(sectionToJson(s));
      tree["sections"] = arr;
    }
  }
  t.treeCache = tree;
  t.treeValid = true;
  return tree;
}

Json PsiRepository::tree(uint16_t pid, uint8_t tableId, uint16_t ext) const {
  const SubTable* t = find(pid, tableId, ext);
  return t ? buildTree(*t) : Json();
}

std::vector<TableInfo> PsiRepository::list(bool includeTrees) const {
  std::vector<TableInfo> v;
  v.reserve(tables_.size());
  for (auto& kv : tables_) {
    v.push_back(kv.second.info);
    if (includeTrees) v.back().tree = buildTree(kv.second);
  }
  return v;
}

}  // namespace detail
}  // namespace ts
}  // namespace mats
