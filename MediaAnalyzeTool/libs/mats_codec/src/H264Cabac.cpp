// H.264 CABAC context initialisation and information cost tables.
#include "H264Cabac.h"

#include <algorithm>
#include <cmath>

namespace mats {
namespace codec {
namespace h264 {

void initCabacContexts(CabacState* states, bool intraSlice, int cabacInitIdc, int sliceQp) {
  const int8_t* tab = intraSlice ? kCabacInitI : kCabacInitPB[std::min(std::max(cabacInitIdc, 0), 2)];
  const int qp = std::min(std::max(sliceQp, 0), 51);
  for (int i = 0; i < 1024; ++i) {
    const int m = tab[2 * i], n = tab[2 * i + 1];
    int pre = ((m * qp) >> 4) + n;
    pre = std::min(std::max(pre, 1), 126);
    if (pre <= 63) states[i] = CabacState(((63 - pre) << 1) | 0);
    else states[i] = CabacState(((pre - 64) << 1) | 1);
  }
}

namespace {
struct CostTables {
  uint32_t mps[64];
  uint32_t lps[64];
  CostTables() {
    // pLPS(s) = 0.5 * alpha^s, alpha = (0.01875 / 0.5)^(1/63) (the probability model behind Table 9-44).
    const double alpha = std::pow(0.01875 / 0.5, 1.0 / 63.0);
    for (int s = 0; s < 64; ++s) {
      double p = 0.5 * std::pow(alpha, double(s));
      if (s == 63) p = 0.01875 * alpha;   // non adaptive state (only used by terminate)
      mps[s] = uint32_t(std::lround(-std::log2(1.0 - p) * kCabacCostScale));
      lps[s] = uint32_t(std::lround(-std::log2(p) * kCabacCostScale));
    }
  }
};
const CostTables& costTables() {
  static const CostTables t;
  return t;
}
}  // namespace

const uint32_t* const kCabacCostMps = costTables().mps;
const uint32_t* const kCabacCostLps = costTables().lps;

uint32_t cabacTerminateCost(uint32_t range, bool one) {
  if (range < 3) return 0;
  const double p1 = 2.0 / double(range);
  const double bits = one ? -std::log2(p1) : -std::log2(1.0 - p1);
  return uint32_t(std::lround(bits * kCabacCostScale));
}

}  // namespace h264
}  // namespace codec
}  // namespace mats
