#pragma once
// H.264 CABAC constant tables (internal).
#include <cstdint>

namespace mats {
namespace codec {
namespace h264 {

// (m, n) pairs per ctxIdx 0..1023 (ITU-T H.264 Tables 9-12 .. 9-33): I slices and P/SP/B slices per cabac_init_idc.
extern const int8_t kCabacInitI[1024 * 2];
extern const int8_t kCabacInitPB[3][1024 * 2];
// rangeTabLPS[pStateIdx][qCodIRangeIdx] (Table 9-44).
extern const uint8_t kRangeTabLps[64][4];
// State transitions (Table 9-45).
extern const uint8_t kTransIdxLps[64];
extern const uint8_t kTransIdxMps[64];
// ctxIdxInc of last_significant_coeff_flag for 8x8 blocks (Table 9-43, frame and field coded identical).
extern const uint8_t kLastCoeffFlagOffset8x8[63];

}  // namespace h264
}  // namespace codec
}  // namespace mats
