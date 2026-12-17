#pragma once
// Internal text helpers shared by the teletext / subtitle / EPG decoders.
#include <cstddef>
#include <cstdint>
#include <string>

namespace mats {
namespace ts {
namespace detail {

inline void appendUtf8Cp(std::string& out, uint32_t cp) {
  if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
  if (cp < 0x80) {
    out.push_back(char(cp));
  } else if (cp < 0x800) {
    out.push_back(char(0xC0 | (cp >> 6)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(char(0xE0 | (cp >> 12)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(char(0xF0 | (cp >> 18)));
    out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  }
}

// Throttles events per code (at most one per `intervalNs` wall time); returns the number of suppressed
// occurrences since the last emitted one, or -1 when this occurrence must be suppressed.
struct EventThrottle {
  static constexpr int kSlots = 8;
  int64_t last[kSlots] = {0, 0, 0, 0, 0, 0, 0, 0};
  uint64_t suppressed[kSlots] = {0, 0, 0, 0, 0, 0, 0, 0};
  int64_t check(int slot, int64_t wallNs, int64_t intervalNs = 1000000000LL) {
    if (slot < 0 || slot >= kSlots) return 0;
    if (last[slot] != 0 && wallNs - last[slot] < intervalNs) {
      ++suppressed[slot];
      return -1;
    }
    last[slot] = wallNs == 0 ? 1 : wallNs;
    int64_t s = int64_t(suppressed[slot]);
    suppressed[slot] = 0;
    return s;
  }
  void reset() {
    for (int i = 0; i < kSlots; ++i) {
      last[i] = 0;
      suppressed[i] = 0;
    }
  }
};

}  // namespace detail
}  // namespace ts
}  // namespace mats
