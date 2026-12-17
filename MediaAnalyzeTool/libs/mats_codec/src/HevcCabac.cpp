// HEVC CABAC tables, context initialisation (9.3.2.2) and terminate decoding (9.3.4.3.5).
#include "HevcCabac.h"

#include <algorithm>
#include <cmath>

namespace mats {
namespace codec {
namespace hevc {

namespace {

// Table 9-5 .. 9-37 initValue per initType, in CtxOffset order.
const uint8_t kInitValues[3][kNumCtx] = {
    {  // initType 0
        153,  // sao_merge_flag
        200,  // sao_type_idx
        139, 141, 157,  // split_cu_flag
        154,  // cu_transquant_bypass_flag
        154, 154, 154,  // cu_skip_flag
        154, 154, 154,  // cu_qp_delta_abs
        154,  // pred_mode_flag
        184, 154, 154, 154,  // part_mode
        184,  // prev_intra_luma_pred_flag
        63, 139,  // intra_chroma_pred_mode
        154,  // merge_flag
        154,  // merge_idx
        154, 154, 154, 154, 154,  // inter_pred_idc
        154, 154,  // ref_idx
        154, 154,  // (unused)
        154, 154,  // abs_mvd_greater0/1_flag
        154, 154,  // (unused)
        154,  // mvp_lx_flag
        154,  // rqt_root_cbf
        153, 138, 138,  // split_transform_flag
        111, 141,  // cbf_luma
        94, 138, 182, 154, 154,  // cbf_cb / cbf_cr
        139, 139,  // transform_skip_flag
        139, 139,  // explicit_rdpcm_flag
        139, 139,  // explicit_rdpcm_dir_flag
        110, 110, 124, 125, 140, 153, 125, 127, 140, 109, 111, 143, 127, 111, 79, 108, 123, 63,  // last_sig_coeff_x_prefix
        110, 110, 124, 125, 140, 153, 125, 127, 140, 109, 111, 143, 127, 111, 79, 108, 123, 63,  // last_sig_coeff_y_prefix
        91, 171, 134, 141,  // coded_sub_block_flag
        111, 111, 125, 110, 110, 94, 124, 108, 124, 107, 125, 141, 179, 153, 125, 107, 125, 141, 179, 153, 125, 107, 125, 141, 179, 153, 125, 140, 139, 182, 182, 152, 136, 152, 136, 153, 136, 139, 111, 136, 139, 111, 141, 111,  // sig_coeff_flag
        140, 92, 137, 138, 140, 152, 138, 139, 153, 74, 149, 92, 139, 107, 122, 152, 140, 179, 166, 182, 140, 227, 122, 197,  // coeff_abs_level_greater1_flag
        138, 153, 136, 167, 152, 152,  // coeff_abs_level_greater2_flag
        154, 154, 154, 154, 154, 154, 154, 154,  // log2_res_scale_abs_plus1
        154, 154,  // res_scale_sign_flag
        154,  // cu_chroma_qp_offset_flag
        154,  // cu_chroma_qp_offset_idx
    },
    {  // initType 1
        153,  // sao_merge_flag
        185,  // sao_type_idx
        107, 139, 126,  // split_cu_flag
        154,  // cu_transquant_bypass_flag
        197, 185, 201,  // cu_skip_flag
        154, 154, 154,  // cu_qp_delta_abs
        149,  // pred_mode_flag
        154, 139, 154, 154,  // part_mode
        154,  // prev_intra_luma_pred_flag
        152, 139,  // intra_chroma_pred_mode
        110,  // merge_flag
        122,  // merge_idx
        95, 79, 63, 31, 31,  // inter_pred_idc
        153, 153,  // ref_idx
        153, 153,  // (unused)
        140, 198,  // abs_mvd_greater0/1_flag
        140, 198,  // (unused)
        168,  // mvp_lx_flag
        79,  // rqt_root_cbf
        124, 138, 94,  // split_transform_flag
        153, 111,  // cbf_luma
        149, 107, 167, 154, 154,  // cbf_cb / cbf_cr
        139, 139,  // transform_skip_flag
        139, 139,  // explicit_rdpcm_flag
        139, 139,  // explicit_rdpcm_dir_flag
        125, 110, 94, 110, 95, 79, 125, 111, 110, 78, 110, 111, 111, 95, 94, 108, 123, 108,  // last_sig_coeff_x_prefix
        125, 110, 94, 110, 95, 79, 125, 111, 110, 78, 110, 111, 111, 95, 94, 108, 123, 108,  // last_sig_coeff_y_prefix
        121, 140, 61, 154,  // coded_sub_block_flag
        155, 154, 139, 153, 139, 123, 123, 63, 153, 166, 183, 140, 136, 153, 154, 166, 183, 140, 136, 153, 154, 166, 183, 140, 136, 153, 154, 170, 153, 123, 123, 107, 121, 107, 121, 167, 151, 183, 140, 151, 183, 140, 140, 140,  // sig_coeff_flag
        154, 196, 196, 167, 154, 152, 167, 182, 182, 134, 149, 136, 153, 121, 136, 137, 169, 194, 166, 167, 154, 167, 137, 182,  // coeff_abs_level_greater1_flag
        107, 167, 91, 122, 107, 167,  // coeff_abs_level_greater2_flag
        154, 154, 154, 154, 154, 154, 154, 154,  // log2_res_scale_abs_plus1
        154, 154,  // res_scale_sign_flag
        154,  // cu_chroma_qp_offset_flag
        154,  // cu_chroma_qp_offset_idx
    },
    {  // initType 2
        153,  // sao_merge_flag
        160,  // sao_type_idx
        107, 139, 126,  // split_cu_flag
        154,  // cu_transquant_bypass_flag
        197, 185, 201,  // cu_skip_flag
        154, 154, 154,  // cu_qp_delta_abs
        134,  // pred_mode_flag
        154, 139, 154, 154,  // part_mode
        183,  // prev_intra_luma_pred_flag
        152, 139,  // intra_chroma_pred_mode
        154,  // merge_flag
        137,  // merge_idx
        95, 79, 63, 31, 31,  // inter_pred_idc
        153, 153,  // ref_idx
        153, 153,  // (unused)
        169, 198,  // abs_mvd_greater0/1_flag
        169, 198,  // (unused)
        168,  // mvp_lx_flag
        79,  // rqt_root_cbf
        224, 167, 122,  // split_transform_flag
        153, 111,  // cbf_luma
        149, 92, 167, 154, 154,  // cbf_cb / cbf_cr
        139, 139,  // transform_skip_flag
        139, 139,  // explicit_rdpcm_flag
        139, 139,  // explicit_rdpcm_dir_flag
        125, 110, 124, 110, 95, 94, 125, 111, 111, 79, 125, 126, 111, 111, 79, 108, 123, 93,  // last_sig_coeff_x_prefix
        125, 110, 124, 110, 95, 94, 125, 111, 111, 79, 125, 126, 111, 111, 79, 108, 123, 93,  // last_sig_coeff_y_prefix
        121, 140, 61, 154,  // coded_sub_block_flag
        170, 154, 139, 153, 139, 123, 123, 63, 124, 166, 183, 140, 136, 153, 154, 166, 183, 140, 136, 153, 154, 166, 183, 140, 136, 153, 154, 170, 153, 138, 138, 122, 121, 122, 121, 167, 151, 183, 140, 151, 183, 140, 140, 140,  // sig_coeff_flag
        154, 196, 167, 167, 154, 152, 167, 182, 182, 134, 149, 136, 153, 121, 136, 122, 169, 208, 166, 167, 154, 152, 167, 182,  // coeff_abs_level_greater1_flag
        107, 167, 91, 107, 107, 167,  // coeff_abs_level_greater2_flag
        154, 154, 154, 154, 154, 154, 154, 154,  // log2_res_scale_abs_plus1
        154, 154,  // res_scale_sign_flag
        154,  // cu_chroma_qp_offset_flag
        154,  // cu_chroma_qp_offset_idx
    },
};

// Table 9-46 rangeTabLps[pStateIdx][qRangeIdx].
const uint8_t kRangeTabLps[64][4] = {
    {128,176,208,240}, {128,167,197,227}, {128,158,187,216}, {123,150,178,205}, {116,142,169,195}, {111,135,160,185}, {105,128,152,175}, {100,122,144,166},
    {95,116,137,158}, {90,110,130,150}, {85,104,123,142}, {81,99,117,135}, {77,94,111,128}, {73,89,105,122}, {69,85,100,116}, {66,80,95,110},
    {62,76,90,104}, {59,72,86,99}, {56,69,81,94}, {53,65,77,89}, {51,62,73,85}, {48,59,69,80}, {46,56,66,76}, {43,53,63,72},
    {41,50,59,69}, {39,48,56,65}, {37,45,54,62}, {35,43,51,59}, {33,41,48,56}, {32,39,46,53}, {30,37,43,50}, {29,35,41,48},
    {27,33,39,45}, {26,31,37,43}, {24,30,35,41}, {23,28,33,39}, {22,27,32,37}, {21,26,30,35}, {20,24,29,33}, {19,23,27,31},
    {18,22,26,30}, {17,21,25,28}, {16,20,23,27}, {15,19,22,25}, {14,18,21,24}, {14,17,20,23}, {13,16,19,22}, {12,15,18,21},
    {12,14,17,20}, {11,14,16,19}, {11,13,15,18}, {10,12,15,17}, {10,12,14,16}, {9,11,13,15}, {9,11,12,14}, {8,10,12,14},
    {8,9,11,13}, {7,9,11,12}, {7,9,10,12}, {7,8,10,11}, {6,8,9,11}, {6,7,9,10}, {6,7,8,9}, {2,2,2,2},
};

// Table 9-47 transIdxLps.
const uint8_t kTransIdxLps[64] = {
    0,  0,  1,  2,  2,  4,  4,  5,  6,  7,  8,  9,  9,  11, 11, 12, 13, 13, 15, 15, 16, 16,
    18, 18, 19, 19, 21, 21, 22, 22, 23, 24, 24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30,
    31, 32, 32, 33, 33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63};

CabacTables buildTables() {
  CabacTables t{};
  std::memcpy(t.rangeLps, kRangeTabLps, sizeof(kRangeTabLps));
  std::memcpy(t.transIdxLps, kTransIdxLps, sizeof(kTransIdxLps));
  // renormalisation shift count for an LPS range value (index lps >> 3)
  // (LPS ranges used by decisions are >= 6, so index 0 needs 6 shifts)
  static const uint8_t kRenorm[32] = {6, 5, 4, 4, 3, 3, 3, 3, 2, 2, 2, 2, 2, 2, 2, 2,
                                      1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
  std::memcpy(t.renorm, kRenorm, sizeof(kRenorm));
  // Probability model of the state machine: pLPS(s) = 0.5 * a^s, a = (0.01875 / 0.5)^(1/63).
  const double a = std::pow(0.01875 / 0.5, 1.0 / 63.0);
  for (int s = 0; s < 64; ++s) {
    double p = 0.5 * std::pow(a, double(s));
    t.costLps[s] = float(-std::log2(p));
    t.costMps[s] = float(-std::log2(1.0 - p));
  }
  return t;
}

}  // namespace

const CabacTables& cabacTables() {
  static const CabacTables tables = buildTables();
  return tables;
}

int cabacInitType(int sliceType, bool cabacInitFlag) {
  if (sliceType == 2) return 0;
  if (sliceType == 1) return cabacInitFlag ? 2 : 1;
  return cabacInitFlag ? 1 : 2;
}

void initContexts(CabacContexts* ctx, int initType, int sliceQpY) {
  int qp = std::min(std::max(sliceQpY, 0), 51);
  if (initType < 0 || initType > 2) initType = 0;
  for (int i = 0; i < kNumCtx; ++i) {
    int initValue = kInitValues[initType][i];
    int m = (initValue >> 4) * 5 - 45;
    int n = ((initValue & 15) << 3) - 16;
    int pre = std::min(std::max(((m * qp) >> 4) + n, 1), 126);
    int valMps = pre <= 63 ? 0 : 1;
    int pState = valMps ? (pre - 64) : (63 - pre);
    ctx->state[i] = uint8_t((pState << 1) | valMps);
  }
  for (int i = 0; i < 4; ++i) ctx->statCoeff[i] = 0;
}

int CabacEngine::decodeTerminate(SE e) {
  range_ -= 2;
  uint32_t scaledRange = range_ << 7;
  if (value_ >= scaledRange) {
    // binVal 1: no renormalisation; the decoding engine has consumed the final bit of the arithmetic
    // codeword (rbsp_stop_one_bit / alignment_bit_equal_to_one / the bit preceding pcm alignment).
    if (stats_) {
      ++stats_->bins[size_t(e)];
      stats_->bits[size_t(e)] += -std::log2(2.0 / double(range_ + 2));
    }
    return 1;
  }
  if (stats_) {
    ++stats_->bins[size_t(e)];
    stats_->bits[size_t(e)] += -std::log2(1.0 - 2.0 / double(range_ + 2));
  }
  if (scaledRange < (256u << 7)) {
    range_ = scaledRange >> 6;
    value_ <<= 1;
    if (++bitsNeeded_ == 0) {
      bitsNeeded_ = -8;
      value_ |= readByte();
    }
  }
  return 0;
}

}  // namespace hevc
}  // namespace codec
}  // namespace mats
