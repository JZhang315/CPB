// Demo content for the Stream Compare selftest: synthetic streams (picture types / sizes / QP / luminance /
// movement) with "demo" in their names. Nothing here is used by real analysis paths.
#pragma once
#include <vector>

#include "modules/stream_compare/model/ScStream.h"

namespace mats::gui::sc {

class ScDemoData {
 public:
  static std::vector<StreamData> streams();
};

}  // namespace mats::gui::sc
