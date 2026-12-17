#pragma once
#include <string>
#include <vector>

#include "mats/core/Json.h"

namespace mats {
namespace qc {

// Time range detected by a detector (black, freeze, silence, clipping, illegal levels...).
// `measure` is detector specific (e.g. mean dark fraction, mean MAD, mean level in dBFS).
struct Segment {
  double startSec = 0.0;
  double endSec = 0.0;
  double measure = 0.0;
  bool open = false;  // still running (end not yet seen)

  double durationSec() const { return endSec > startSec ? endSec - startSec : 0.0; }
  Json toJson() const {
    Json j = Json::object();
    j["start"] = startSec;
    j["end"] = endSec;
    j["duration"] = durationSec();
    j["measure"] = measure;
    if (open) j["open"] = true;
    return j;
  }
};

inline Json segmentsToJson(const std::vector<Segment>& segs) {
  Json a = Json::array();
  for (const auto& s : segs) a.push_back(s.toJson());
  return a;
}

}  // namespace qc
}  // namespace mats
