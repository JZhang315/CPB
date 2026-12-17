// H.264 CAVLC residual parsing (ITU-T H.264 9.2) - coefficient values are parsed for bitstream sync only.
#include "H264Cavlc.h"

#include <algorithm>
#include <map>

namespace mats {
namespace codec {
namespace h264 {

void VlcTable::build(const std::vector<Code>& codes, int firstBits) {
  firstBits_ = firstBits;
  table_.assign(size_t(1) << firstBits, Entry());
  // group long codes by their first-level prefix
  std::map<uint32_t, int> subBits;
  for (const Code& c : codes) {
    if (c.len <= 0) continue;
    if (c.len <= firstBits) {
      uint32_t base = c.code << (firstBits - c.len);
      uint32_t n = 1u << (firstBits - c.len);
      for (uint32_t i = 0; i < n; ++i) {
        table_[base + i].value = int16_t(c.value);
        table_[base + i].len = int8_t(c.len);
      }
    } else {
      uint32_t prefix = c.code >> (c.len - firstBits);
      int& sb = subBits[prefix];
      sb = std::max(sb, c.len - firstBits);
    }
  }
  for (const auto& kv : subBits) {
    size_t offset = table_.size();
    table_.resize(offset + (size_t(1) << kv.second));
    table_[kv.first].value = int16_t(offset);
    table_[kv.first].len = int8_t(-kv.second);
  }
  for (const Code& c : codes) {
    if (c.len <= firstBits) continue;
    uint32_t prefix = c.code >> (c.len - firstBits);
    const Entry& head = table_[prefix];
    int sb = -head.len;
    size_t offset = size_t(head.value);
    int rem = c.len - firstBits;
    uint32_t low = c.code & ((1u << rem) - 1);
    uint32_t base = low << (sb - rem);
    uint32_t n = 1u << (sb - rem);
    for (uint32_t i = 0; i < n; ++i) {
      table_[offset + base + i].value = int16_t(c.value);
      table_[offset + base + i].len = int8_t(rem);
    }
  }
}

namespace {

// Table 9-5 (coeff_token), indexed [4 * TotalCoeff + TrailingOnes].
const uint8_t kCoeffTokenLen[4][4 * 17] = {
    {1,  0,  0,  0,  6,  2,  0,  0,  8,  6,  3,  0,  9,  8,  7,  5,  10, 9,  8,  6,  11, 10, 9,  7,
     13, 11, 10, 8,  13, 13, 11, 9,  13, 13, 13, 10, 14, 14, 13, 11, 14, 14, 14, 13, 15, 15, 14, 14,
     15, 15, 15, 14, 16, 15, 15, 15, 16, 16, 16, 15, 16, 16, 16, 16, 16, 16, 16, 16},
    {2,  0,  0,  0,  6,  2,  0,  0,  6,  5,  3,  0,  7,  6,  6,  4,  8,  6,  6,  4,  8,  7,  7,  5,
     9,  8,  8,  6,  11, 9,  9,  6,  11, 11, 11, 7,  12, 11, 11, 9,  12, 12, 12, 11, 12, 12, 12, 11,
     13, 13, 13, 12, 13, 13, 13, 13, 13, 14, 13, 13, 14, 14, 14, 13, 14, 14, 14, 14},
    {4,  0,  0,  0,  6,  4,  0,  0,  6,  5,  4,  0,  6,  5,  5,  4,  7,  5,  5,  4,  7,  5,  5,  4,
     7,  6,  6,  4,  7,  6,  6,  4,  8,  7,  7,  5,  8,  8,  7,  6,  9,  8,  8,  7,  9,  9,  8,  8,
     9,  9,  9,  8,  10, 9,  9,  9,  10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10},
    {6, 0, 0, 0, 6, 6, 0, 0, 6, 6, 6, 0, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
     6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6},
};
const uint8_t kCoeffTokenBits[4][4 * 17] = {
    {1,  0, 0,  0,  5,  1,  0,  0,  7,  4,  1,  0,  7,  6,  5,  3,  7,  6,  5,  3,  7,  6,  5,  4,
     15, 6, 5,  4,  11, 14, 5,  4,  8,  10, 13, 4,  15, 14, 9,  4,  11, 10, 13, 12, 15, 14, 9,  12,
     11, 10, 13, 8, 15, 1,  9,  12, 11, 14, 13, 8,  7,  10, 9,  12, 4,  6,  5,  8},
    {3,  0,  0,  0,  11, 2,  0,  0,  7,  7,  3,  0,  7,  10, 9,  5,  7,  6,  5,  4,  4,  6,  5,  6,
     7,  6,  5,  8,  15, 6,  5,  4,  11, 14, 13, 4,  15, 10, 9,  4,  11, 14, 13, 12, 8,  10, 9,  8,
     15, 14, 13, 12, 11, 10, 9,  12, 7,  11, 6,  8,  9,  8,  10, 1,  7,  6,  5,  4},
    {15, 0,  0,  0,  15, 14, 0,  0,  11, 15, 13, 0,  8,  12, 14, 12, 15, 10, 11, 11, 11, 8,  9,  10,
     9,  14, 13, 9,  8,  10, 9,  8,  15, 14, 13, 13, 11, 14, 10, 12, 15, 10, 13, 12, 11, 14, 9,  12,
     8,  10, 13, 8,  13, 7,  9,  12, 9,  12, 11, 10, 5,  8,  7,  6,  1,  4,  3,  2},
    {3,  0,  0,  0,  0,  1,  0,  0,  4,  5,  6,  0,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
     20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43,
     44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63},
};
const uint8_t kChromaDcCoeffTokenLen[4 * 5] = {2, 0, 0, 0, 6, 1, 0, 0, 6, 6, 3, 0, 6, 7, 7, 6, 6, 8, 8, 7};
const uint8_t kChromaDcCoeffTokenBits[4 * 5] = {1, 0, 0, 0, 7, 1, 0, 0, 4, 6, 1, 0, 3, 3, 2, 5, 2, 3, 2, 0};
const uint8_t kChroma422DcCoeffTokenLen[4 * 9] = {1,  0,  0, 0, 7,  2,  0,  0,  7,  7,  3,  0,
                                                   9,  7,  7, 5, 9,  9,  7,  6,  10, 10, 9,  7,
                                                   11, 11, 10, 7, 12, 12, 11, 10, 13, 12, 12, 11};
const uint8_t kChroma422DcCoeffTokenBits[4 * 9] = {1, 0, 0, 0, 15, 1, 0, 0, 14, 13, 1, 0, 7, 12, 11, 1, 6, 5,
                                                    10, 1, 7, 6, 4, 9, 7, 6, 5, 8, 7, 6, 5, 4, 7, 5, 4, 4};
// Tables 9-7 / 9-8 (total_zeros, 4x4 blocks), indexed [TotalCoeff - 1][total_zeros].
const uint8_t kTotalZerosLen[15][16] = {
    {1, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 9}, {3, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 6, 6, 6, 6},
    {4, 3, 3, 3, 4, 4, 3, 3, 4, 5, 5, 6, 5, 6},       {5, 3, 4, 4, 3, 3, 3, 4, 3, 4, 5, 5, 5},
    {4, 4, 4, 3, 3, 3, 3, 3, 4, 5, 4, 5},             {6, 5, 3, 3, 3, 3, 3, 3, 4, 3, 6},
    {6, 5, 3, 3, 3, 2, 3, 4, 3, 6},                   {6, 4, 5, 3, 2, 2, 3, 3, 6},
    {6, 6, 4, 2, 2, 3, 2, 5},                         {5, 5, 3, 2, 2, 2, 4},
    {4, 4, 3, 3, 1, 3},                               {4, 4, 2, 1, 3},
    {3, 3, 1, 2},                                     {2, 2, 1},
    {1, 1},
};
const uint8_t kTotalZerosBits[15][16] = {
    {1, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 1}, {7, 6, 5, 4, 3, 5, 4, 3, 2, 3, 2, 3, 2, 1, 0},
    {5, 7, 6, 5, 4, 3, 4, 3, 2, 3, 2, 1, 1, 0},       {3, 7, 5, 4, 6, 5, 4, 3, 3, 2, 2, 1, 0},
    {5, 4, 3, 7, 6, 5, 4, 3, 2, 1, 1, 0},             {1, 1, 7, 6, 5, 4, 3, 2, 1, 1, 0},
    {1, 1, 5, 4, 3, 3, 2, 1, 1, 0},                   {1, 1, 1, 3, 3, 2, 2, 1, 0},
    {1, 0, 1, 3, 2, 1, 1, 1},                         {1, 0, 1, 3, 2, 1, 1},
    {0, 1, 1, 2, 1, 3},                               {0, 1, 1, 1, 1},
    {0, 1, 1, 1},                                     {0, 1, 1},
    {0, 1},
};
// Table 9-9a (chroma DC 4:2:0) and 9-9b (chroma DC 4:2:2).
const uint8_t kChromaDcTotalZerosLen[3][4] = {{1, 2, 3, 3}, {1, 2, 2, 0}, {1, 1, 0, 0}};
const uint8_t kChromaDcTotalZerosBits[3][4] = {{1, 1, 1, 0}, {1, 1, 0, 0}, {1, 0, 0, 0}};
const uint8_t kChroma422DcTotalZerosLen[7][8] = {{1, 3, 3, 4, 4, 4, 5, 5}, {3, 2, 3, 3, 3, 3, 3}, {3, 3, 2, 2, 3, 3},
                                                  {3, 2, 2, 2, 3},          {2, 2, 2, 2},          {2, 2, 1},
                                                  {1, 1}};
const uint8_t kChroma422DcTotalZerosBits[7][8] = {{1, 2, 3, 2, 3, 1, 1, 0}, {0, 1, 1, 4, 5, 6, 7}, {0, 1, 1, 2, 6, 7},
                                                   {6, 0, 1, 2, 7},          {0, 1, 2, 3},          {0, 1, 1},
                                                   {0, 1}};
// Table 9-10 (run_before), indexed [min(zerosLeft, 7) - 1][run_before].
const uint8_t kRunLen[7][16] = {{1, 1},          {1, 2, 2},          {2, 2, 2, 2},       {2, 2, 2, 3, 3},
                                {2, 2, 3, 3, 3, 3}, {2, 3, 3, 3, 3, 3, 3}, {3, 3, 3, 3, 3, 3, 3, 4, 5, 6, 7, 8, 9, 10, 11}};
const uint8_t kRunBits[7][16] = {{1, 0},          {1, 1, 0},          {3, 2, 1, 0},       {3, 2, 1, 1, 0},
                                 {3, 2, 3, 2, 1, 0}, {3, 0, 1, 3, 2, 5, 4}, {7, 6, 5, 4, 3, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1}};

struct CavlcTables {
  VlcTable coeffToken[4];
  VlcTable chromaDcToken;
  VlcTable chroma422DcToken;
  VlcTable totalZeros[15];
  VlcTable chromaDcTotalZeros[3];
  VlcTable chroma422DcTotalZeros[7];
  VlcTable runBefore[7];

  CavlcTables() {
    for (int t = 0; t < 4; ++t) {
      std::vector<VlcTable::Code> codes;
      for (int i = 0; i < 4 * 17; ++i) {
        int len = kCoeffTokenLen[t][i];
        if (len == 0) continue;
        codes.push_back({kCoeffTokenBits[t][i], len, i});
      }
      coeffToken[t].build(codes, t == 3 ? 6 : 8);
    }
    {
      std::vector<VlcTable::Code> codes;
      for (int i = 0; i < 4 * 5; ++i)
        if (kChromaDcCoeffTokenLen[i]) codes.push_back({kChromaDcCoeffTokenBits[i], kChromaDcCoeffTokenLen[i], i});
      chromaDcToken.build(codes, 8);
    }
    {
      std::vector<VlcTable::Code> codes;
      for (int i = 0; i < 4 * 9; ++i)
        if (kChroma422DcCoeffTokenLen[i])
          codes.push_back({kChroma422DcCoeffTokenBits[i], kChroma422DcCoeffTokenLen[i], i});
      chroma422DcToken.build(codes, 8);
    }
    for (int tc = 0; tc < 15; ++tc) {
      std::vector<VlcTable::Code> codes;
      for (int tz = 0; tz < 16 - tc; ++tz) codes.push_back({kTotalZerosBits[tc][tz], kTotalZerosLen[tc][tz], tz});
      totalZeros[tc].build(codes, 9);
    }
    for (int tc = 0; tc < 3; ++tc) {
      std::vector<VlcTable::Code> codes;
      for (int tz = 0; tz < 4 - tc; ++tz)
        codes.push_back({kChromaDcTotalZerosBits[tc][tz], kChromaDcTotalZerosLen[tc][tz], tz});
      chromaDcTotalZeros[tc].build(codes, 3);
    }
    for (int tc = 0; tc < 7; ++tc) {
      std::vector<VlcTable::Code> codes;
      for (int tz = 0; tz < 8 - tc; ++tz)
        codes.push_back({kChroma422DcTotalZerosBits[tc][tz], kChroma422DcTotalZerosLen[tc][tz], tz});
      chroma422DcTotalZeros[tc].build(codes, 5);
    }
    for (int zl = 0; zl < 7; ++zl) {
      std::vector<VlcTable::Code> codes;
      int n = zl < 6 ? zl + 2 : 15;
      for (int r = 0; r < n; ++r) codes.push_back({kRunBits[zl][r], kRunLen[zl][r], r});
      runBefore[zl].build(codes, zl < 6 ? 3 : 11);
    }
  }
};

const CavlcTables& tables() {
  static const CavlcTables t;   // thread safe initialisation (C++11)
  return t;
}

}  // namespace

int readResidualBlockCavlc(BitStream& bs, int nC, int maxNumCoeff, CavlcResidualBits* bits) {
  const CavlcTables& t = tables();
  uint64_t p0 = bs.pos();
  int token;
  if (nC == -1) token = t.chromaDcToken.decode(bs);
  else if (nC == -2) token = t.chroma422DcToken.decode(bs);
  else if (nC < 2) token = t.coeffToken[0].decode(bs);
  else if (nC < 4) token = t.coeffToken[1].decode(bs);
  else if (nC < 8) token = t.coeffToken[2].decode(bs);
  else token = t.coeffToken[3].decode(bs);
  uint64_t p1 = bs.pos();
  bits->token += p1 - p0;
  bits->tokenCount++;
  if (token < 0) return -1;
  int totalCoeff = token >> 2;
  int trailingOnes = token & 3;
  if (totalCoeff > maxNumCoeff || trailingOnes > totalCoeff) return -1;
  if (totalCoeff == 0) return 0;

  // levels
  int suffixLength = (totalCoeff > 10 && trailingOnes < 3) ? 1 : 0;
  if (trailingOnes > 0) bs.skip(trailingOnes);   // trailing_ones_sign_flag
  for (int i = trailingOnes; i < totalCoeff; ++i) {
    // level_prefix
    uint32_t v = bs.peek(32);
    int levelPrefix = countLeadingZeros32(v);
    if (levelPrefix > 25) return -1;   // max allowed prefix is 15 + (bitDepth - 8) <= 21 (+margin)
    bs.skip(levelPrefix + 1);
    int levelCode = (std::min(15, levelPrefix) << suffixLength);
    int levelSuffixSize = suffixLength;
    if (levelPrefix == 14 && suffixLength == 0) levelSuffixSize = 4;
    if (levelPrefix >= 15) levelSuffixSize = levelPrefix - 3;
    if (levelSuffixSize > 0) levelCode += int(bs.read(levelSuffixSize));
    if (levelPrefix >= 15 && suffixLength == 0) levelCode += 15;
    if (levelPrefix >= 16) levelCode += (1 << (levelPrefix - 3)) - 4096;
    if (i == trailingOnes && trailingOnes < 3) levelCode += 2;
    int absLevel = (levelCode + 2) >> 1;   // |levelVal|
    if (suffixLength == 0) suffixLength = 1;
    if (absLevel > (3 << (suffixLength - 1)) && suffixLength < 6) ++suffixLength;
  }
  uint64_t p2 = bs.pos();
  bits->level += p2 - p1;
  bits->levelCount += uint64_t(totalCoeff);

  // total_zeros / run_before
  int zerosLeft = 0;
  if (totalCoeff < maxNumCoeff) {
    int tz;
    if (nC == -1) tz = t.chromaDcTotalZeros[totalCoeff - 1].decode(bs);
    else if (nC == -2) tz = t.chroma422DcTotalZeros[totalCoeff - 1].decode(bs);
    else tz = t.totalZeros[totalCoeff - 1].decode(bs);
    if (tz < 0) return -1;
    zerosLeft = tz;
    bits->mapCount++;
  }
  if (zerosLeft + totalCoeff > maxNumCoeff) return -1;
  for (int i = 0; i < totalCoeff - 1 && zerosLeft > 0; ++i) {
    int run = t.runBefore[std::min(zerosLeft, 7) - 1].decode(bs);
    if (run < 0 || run > zerosLeft) return -1;
    zerosLeft -= run;
    bits->mapCount++;
  }
  bits->map += bs.pos() - p2;
  return totalCoeff;
}

namespace {
// Table 9-4 columns, indexed by codeNum.
const uint8_t kCbpIntra420[48] = {47, 31, 15, 0,  23, 27, 29, 30, 7,  11, 13, 14, 39, 43, 45, 46,
                                  16, 3,  5,  10, 12, 19, 21, 26, 28, 35, 37, 42, 44, 1,  2,  4,
                                  8,  17, 18, 20, 24, 6,  9,  22, 25, 32, 33, 34, 36, 40, 38, 41};
const uint8_t kCbpInter420[48] = {0,  16, 1,  2,  4,  8,  32, 3,  5,  10, 12, 15, 47, 7,  11, 13,
                                  14, 6,  9,  31, 35, 37, 42, 44, 33, 34, 36, 40, 39, 43, 45, 46,
                                  17, 18, 20, 24, 19, 21, 26, 28, 23, 27, 29, 30, 22, 25, 38, 41};
const uint8_t kCbpIntraMono[16] = {15, 0, 7, 11, 13, 14, 3, 5, 10, 12, 1, 2, 4, 8, 6, 9};
const uint8_t kCbpInterMono[16] = {0, 1, 2, 4, 8, 3, 5, 10, 12, 15, 7, 11, 13, 14, 6, 9};
}  // namespace

int mapCodedBlockPattern(uint32_t codeNum, bool intra, int chromaArrayType) {
  if (chromaArrayType == 1 || chromaArrayType == 2) {
    if (codeNum >= 48) return -1;
    return intra ? kCbpIntra420[codeNum] : kCbpInter420[codeNum];
  }
  if (codeNum >= 16) return -1;
  return intra ? kCbpIntraMono[codeNum] : kCbpInterMono[codeNum];
}

}  // namespace h264
}  // namespace codec
}  // namespace mats
