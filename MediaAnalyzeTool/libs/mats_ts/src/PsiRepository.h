#pragma once
// Internal (not installed): PSI/SI sub-table bookkeeping used by TsAnalyzer.
//
// A sub-table is identified by (PID, table_id, table_id_extension) plus, for EIT, (transport_stream_id,
// original_network_id). The repository collects the sections of the current version, detects completion and version
// changes, measures repetition and keeps the sections of the last complete version for decoding / display trees.
#include <cstdint>
#include <map>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Stats.h"
#include "mats/ts/Model.h"
#include "mats/ts/Section.h"

namespace mats {
namespace ts {
namespace detail {

class PsiRepository {
 public:
  struct SubTable {
    TableInfo info;                       // `tree` is never filled here (see tree())
    RunningStats repetition;              // section 0 to section 0 (ms)
    int64_t lastSection0Ns = kInvalidTimestamp;
    int64_t lastSectionNs = kInvalidTimestamp;
    double minSpacingMs = -1;
    // collection of the version currently being received (indexed by section_number, empty raw = missing)
    int collectingVersion = -1;
    int collectingLast = -1;
    std::vector<Section> collecting;
    std::vector<uint8_t> segmentLast;     // EIT: segment_last_section_number per section (0xFF = unknown)
    // last complete version
    bool hasComplete = false;
    std::vector<Section> complete;        // in section_number order (missing sections omitted)
    uint64_t completions = 0;             // number of distinct versions completed
    mutable bool treeValid = false;
    mutable Json treeCache;

    std::vector<const Section*> completeSections() const {
      std::vector<const Section*> v;
      v.reserve(complete.size());
      for (auto& s : complete) v.push_back(&s);
      return v;
    }
  };

  struct Update {
    SubTable* table = nullptr;
    bool completedNow = false;   // a new version (or changed short-section content) just became complete
    bool versionChanged = false; // completedNow and a different version had been complete before
    int previousVersion = -1;
  };

  // Adds a section that passed CRC validation. Long sections with current_next_indicator == 0 must be filtered by
  // the caller. `keepSections` = false keeps only bookkeeping (no section copies, no trees).
  Update add(const Section& s, int64_t nowNs, int64_t wallNs, bool keepSections);
  // Counts a CRC error against the sub-table the (possibly corrupt) header points at, if it is already known.
  void countCrcError(const Section& s);

  const SubTable* find(uint16_t pid, uint8_t tableId, uint16_t ext) const;
  std::vector<TableInfo> list(bool includeTrees) const;
  Json tree(uint16_t pid, uint8_t tableId, uint16_t ext) const;
  static Json buildTree(const SubTable& t);
  size_t size() const { return tables_.size(); }
  void reset() { tables_.clear(); }

 private:
  static uint64_t keyOf(const Section& s);
  static uint64_t keyOf(uint16_t pid, uint8_t tid, uint16_t ext, uint32_t extra);
  std::map<uint64_t, SubTable> tables_;
};

}  // namespace detail
}  // namespace ts
}  // namespace mats
