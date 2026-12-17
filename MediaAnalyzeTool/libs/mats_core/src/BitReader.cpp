#include "mats/core/BitReader.h"

namespace mats {

std::vector<uint8_t> removeEmulationPrevention(const uint8_t* data, size_t size) {
  std::vector<uint8_t> out;
  out.reserve(size);
  int zeros = 0;
  for (size_t i = 0; i < size; ++i) {
    uint8_t b = data[i];
    if (zeros >= 2 && b == 0x03) {
      // skip emulation prevention byte if followed by 0x00..0x03 or at end
      if (i + 1 >= size || data[i + 1] <= 0x03) {
        zeros = 0;
        continue;
      }
    }
    out.push_back(b);
    zeros = (b == 0) ? zeros + 1 : 0;
  }
  return out;
}

}  // namespace mats
