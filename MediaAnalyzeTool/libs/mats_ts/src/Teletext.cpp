#include "mats/ts/Teletext.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <utility>

#include "TextInternal.h"
#include "mats/core/StringUtil.h"
#include "mats/ts/Descriptor.h"
#include "mats/ts/Pes.h"

namespace mats {
namespace ts {

using detail::appendUtf8Cp;

// ============================================================================================ coding primitives

uint8_t teletextReverseBits(uint8_t b) {
  b = uint8_t(((b & 0xF0) >> 4) | ((b & 0x0F) << 4));
  b = uint8_t(((b & 0xCC) >> 2) | ((b & 0x33) << 2));
  b = uint8_t(((b & 0xAA) >> 1) | ((b & 0x55) << 1));
  return b;
}

static int popcount32(uint32_t v) {
  int n = 0;
  while (v) {
    v &= v - 1;
    ++n;
  }
  return n;
}

bool teletextParityOk(uint8_t b) { return (popcount32(b) & 1) == 1; }

uint8_t teletextAddParity(uint8_t c7) {
  c7 &= 0x7F;
  return teletextParityOk(c7) ? c7 : uint8_t(c7 | 0x80);
}

uint8_t hamming84Encode(uint8_t nibble) {
  const int d1 = nibble & 1, d2 = (nibble >> 1) & 1, d3 = (nibble >> 2) & 1, d4 = (nibble >> 3) & 1;
  const int p1 = 1 ^ d1 ^ d3 ^ d4;
  const int p2 = 1 ^ d1 ^ d2 ^ d4;
  const int p3 = 1 ^ d1 ^ d2 ^ d3;
  uint8_t b = uint8_t(p1 | (d1 << 1) | (p2 << 2) | (d2 << 3) | (p3 << 4) | (d3 << 5) | (d4 << 7));
  if (!teletextParityOk(b)) b = uint8_t(b | 0x40);  // P4: odd parity over the whole byte
  return b;
}

namespace {

struct Hamming84Table {
  int8_t value[256];
  bool corrected[256];
  Hamming84Table() {
    for (int b = 0; b < 256; ++b) {
      value[b] = -1;
      corrected[b] = false;
      for (int n = 0; n < 16; ++n) {
        const int dist = popcount32(uint32_t(b ^ hamming84Encode(uint8_t(n))));
        if (dist == 0) {
          value[b] = int8_t(n);
          corrected[b] = false;
          break;
        }
        if (dist == 1) {
          value[b] = int8_t(n);
          corrected[b] = true;
        }
      }
    }
  }
};

const Hamming84Table& ham84() {
  static const Hamming84Table t;
  return t;
}

// 1-based bit positions of the 18 data bits in a Hamming 24/18 word.
const int kH24DataPos[18] = {3, 5, 6, 7, 9, 10, 11, 12, 13, 14, 15, 17, 18, 19, 20, 21, 22, 23};

}  // namespace

int hamming84Decode(uint8_t b, bool* corrected) {
  const Hamming84Table& t = ham84();
  if (corrected) *corrected = t.corrected[b];
  return t.value[b];
}

uint32_t hamming2418Encode(uint32_t data18) {
  uint32_t v = 0;
  for (int i = 0; i < 18; ++i)
    if (data18 & (1u << i)) v |= 1u << (kH24DataPos[i] - 1);
  for (int k = 0; k < 5; ++k) {
    const int p = 1 << k;
    int x = 0;
    for (int pos = 1; pos <= 23; ++pos)
      if ((pos & p) && pos != p) x ^= int((v >> (pos - 1)) & 1);
    if ((x ^ 1) != 0) v |= 1u << (p - 1);  // odd parity per test
  }
  if ((popcount32(v & 0x7FFFFF) & 1) == 0) v |= 1u << 23;  // P6: odd parity over all 24 bits
  return v;
}

int32_t hamming2418Decode(uint32_t v, bool* corrected) {
  v &= 0xFFFFFF;
  if (corrected) *corrected = false;
  int test = 0;
  for (int i = 0; i < 23; ++i)
    if ((v >> i) & 1) test ^= (i + 1);
  const bool overallOdd = (popcount32(v) & 1) == 1;
  const int syndrome = test ^ 0x1F;  // 0 when every test A..E has odd parity
  if (syndrome != 0) {
    if (overallOdd) return -1;  // two errors
    if (syndrome > 23) return -1;
    v ^= 1u << (syndrome - 1);
    if (corrected) *corrected = true;
  } else if (!overallOdd) {
    if (corrected) *corrected = true;  // error in P6 only
  }
  uint32_t d = 0;
  for (int i = 0; i < 18; ++i)
    if ((v >> (kH24DataPos[i] - 1)) & 1) d |= 1u << i;
  return int32_t(d);
}

// =============================================================================================== character sets

namespace {

// Positions of the 13 national option characters in the G0 set.
const uint8_t kNosPositions[13] = {0x23, 0x24, 0x40, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F, 0x60, 0x7B, 0x7C, 0x7D, 0x7E};

const uint16_t kNosChars[int(TeletextNationalSubset::Count)][13] = {
    // English
    {0x00A3, 0x0024, 0x0040, 0x2190, 0x00BD, 0x2192, 0x2191, 0x0023, 0x2015, 0x00BC, 0x2016, 0x00BE, 0x00F7},
    // German
    {0x0023, 0x0024, 0x00A7, 0x00C4, 0x00D6, 0x00DC, 0x005E, 0x005F, 0x00B0, 0x00E4, 0x00F6, 0x00FC, 0x00DF},
    // Swedish / Finnish / Hungarian
    {0x0023, 0x00A4, 0x00C9, 0x00C4, 0x00D6, 0x00C5, 0x00DC, 0x005F, 0x00E9, 0x00E4, 0x00F6, 0x00E5, 0x00FC},
    // Italian
    {0x00A3, 0x0024, 0x00E9, 0x00B0, 0x00E7, 0x2192, 0x2191, 0x0023, 0x00F9, 0x00E0, 0x00F2, 0x00E8, 0x00EC},
    // French
    {0x00E9, 0x00EF, 0x00E0, 0x00EB, 0x00EA, 0x00F9, 0x00EE, 0x0023, 0x00E8, 0x00E2, 0x00F4, 0x00FB, 0x00E7},
    // Portuguese / Spanish
    {0x00E7, 0x0024, 0x00A1, 0x00E1, 0x00E9, 0x00ED, 0x00F3, 0x00FA, 0x00BF, 0x00FC, 0x00F1, 0x00E8, 0x00E0},
    // Czech / Slovak
    {0x0023, 0x016F, 0x010D, 0x0165, 0x017E, 0x00FD, 0x00ED, 0x0159, 0x00E9, 0x00E1, 0x011B, 0x00FA, 0x0161},
    // Polish
    {0x0023, 0x0144, 0x0105, 0x01B5, 0x015A, 0x0141, 0x0107, 0x00F3, 0x0119, 0x017C, 0x015B, 0x0142, 0x017A},
    // Turkish
    {0x20BA, 0x011F, 0x0130, 0x015E, 0x00D6, 0x00C7, 0x00DC, 0x011E, 0x0131, 0x015F, 0x00F6, 0x00E7, 0x00FC},
    // Romanian
    {0x0023, 0x00A4, 0x0162, 0x00C2, 0x015E, 0x0102, 0x00CE, 0x0131, 0x0163, 0x00E2, 0x015F, 0x0103, 0x00EE},
    // Serbian / Croatian / Slovenian
    {0x0023, 0x00CB, 0x010C, 0x0106, 0x017D, 0x0110, 0x0160, 0x00EB, 0x010D, 0x0107, 0x017E, 0x0111, 0x0161},
    // Estonian
    {0x0023, 0x00F5, 0x0160, 0x00C4, 0x00D6, 0x017D, 0x00DC, 0x00D5, 0x0161, 0x00E4, 0x00F6, 0x017E, 0x00FC},
    // Lettish / Lithuanian
    {0x0023, 0x0024, 0x0160, 0x0117, 0x0119, 0x017D, 0x010D, 0x016B, 0x0161, 0x0105, 0x0173, 0x017E, 0x012F},
};

const uint16_t kG2Latin[96] = {
    0x0020, 0x00A1, 0x00A2, 0x00A3, 0x0024, 0x00A5, 0x0023, 0x00A7, 0x00A4, 0x2018, 0x201C, 0x00AB, 0x2190, 0x2191, 0x2192, 0x2193,
    0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00D7, 0x00B5, 0x00B6, 0x00B7, 0x00F7, 0x2019, 0x201D, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x00BF,
    0x0020, 0x0060, 0x00B4, 0x02C6, 0x02DC, 0x00AF, 0x02D8, 0x02D9, 0x00A8, 0x002E, 0x02DA, 0x00B8, 0x005F, 0x02DD, 0x02DB, 0x02C7,
    0x2015, 0x00B9, 0x00AE, 0x00A9, 0x2122, 0x266A, 0x20AC, 0x2030, 0x03B1, 0x0020, 0x0020, 0x0020, 0x215B, 0x215C, 0x215D, 0x215E,
    0x03A9, 0x00C6, 0x0110, 0x00AA, 0x0126, 0x0020, 0x0132, 0x013F, 0x0141, 0x00D8, 0x0152, 0x00BA, 0x00DE, 0x0166, 0x014A, 0x0149,
    0x0138, 0x00E6, 0x0111, 0x00F0, 0x0127, 0x0131, 0x0133, 0x0140, 0x0142, 0x00F8, 0x0153, 0x00DF, 0x00FE, 0x0167, 0x014B, 0x25A0,
};

struct Precomposed {
  uint8_t mark;
  char base;
  uint16_t cp;
};

const Precomposed kPrecomposed[] = {
    // 1 grave
    {1, 'A', 0xC0}, {1, 'E', 0xC8}, {1, 'I', 0xCC}, {1, 'O', 0xD2}, {1, 'U', 0xD9},
    {1, 'a', 0xE0}, {1, 'e', 0xE8}, {1, 'i', 0xEC}, {1, 'o', 0xF2}, {1, 'u', 0xF9},
    // 2 acute
    {2, 'A', 0xC1}, {2, 'E', 0xC9}, {2, 'I', 0xCD}, {2, 'O', 0xD3}, {2, 'U', 0xDA}, {2, 'Y', 0xDD},
    {2, 'a', 0xE1}, {2, 'e', 0xE9}, {2, 'i', 0xED}, {2, 'o', 0xF3}, {2, 'u', 0xFA}, {2, 'y', 0xFD},
    {2, 'C', 0x106}, {2, 'c', 0x107}, {2, 'N', 0x143}, {2, 'n', 0x144}, {2, 'S', 0x15A}, {2, 's', 0x15B},
    {2, 'Z', 0x179}, {2, 'z', 0x17A}, {2, 'L', 0x139}, {2, 'l', 0x13A}, {2, 'R', 0x154}, {2, 'r', 0x155},
    {2, 'G', 0x1F4}, {2, 'g', 0x1F5},
    // 3 circumflex
    {3, 'A', 0xC2}, {3, 'E', 0xCA}, {3, 'I', 0xCE}, {3, 'O', 0xD4}, {3, 'U', 0xDB},
    {3, 'a', 0xE2}, {3, 'e', 0xEA}, {3, 'i', 0xEE}, {3, 'o', 0xF4}, {3, 'u', 0xFB},
    {3, 'C', 0x108}, {3, 'c', 0x109}, {3, 'G', 0x11C}, {3, 'g', 0x11D}, {3, 'H', 0x124}, {3, 'h', 0x125},
    {3, 'J', 0x134}, {3, 'j', 0x135}, {3, 'S', 0x15C}, {3, 's', 0x15D}, {3, 'W', 0x174}, {3, 'w', 0x175},
    {3, 'Y', 0x176}, {3, 'y', 0x177},
    // 4 tilde
    {4, 'A', 0xC3}, {4, 'N', 0xD1}, {4, 'O', 0xD5}, {4, 'a', 0xE3}, {4, 'n', 0xF1}, {4, 'o', 0xF5},
    {4, 'I', 0x128}, {4, 'i', 0x129}, {4, 'U', 0x168}, {4, 'u', 0x169},
    // 5 macron
    {5, 'A', 0x100}, {5, 'a', 0x101}, {5, 'E', 0x112}, {5, 'e', 0x113}, {5, 'I', 0x12A}, {5, 'i', 0x12B},
    {5, 'O', 0x14C}, {5, 'o', 0x14D}, {5, 'U', 0x16A}, {5, 'u', 0x16B},
    // 6 breve
    {6, 'A', 0x102}, {6, 'a', 0x103}, {6, 'G', 0x11E}, {6, 'g', 0x11F}, {6, 'U', 0x16C}, {6, 'u', 0x16D},
    {6, 'E', 0x114}, {6, 'e', 0x115}, {6, 'I', 0x12C}, {6, 'i', 0x12D}, {6, 'O', 0x14E}, {6, 'o', 0x14F},
    // 7 dot above
    {7, 'C', 0x10A}, {7, 'c', 0x10B}, {7, 'E', 0x116}, {7, 'e', 0x117}, {7, 'G', 0x120}, {7, 'g', 0x121},
    {7, 'I', 0x130}, {7, 'Z', 0x17B}, {7, 'z', 0x17C},
    // 8 diaeresis
    {8, 'A', 0xC4}, {8, 'E', 0xCB}, {8, 'I', 0xCF}, {8, 'O', 0xD6}, {8, 'U', 0xDC}, {8, 'Y', 0x178},
    {8, 'a', 0xE4}, {8, 'e', 0xEB}, {8, 'i', 0xEF}, {8, 'o', 0xF6}, {8, 'u', 0xFC}, {8, 'y', 0xFF},
    // 10 ring
    {10, 'A', 0xC5}, {10, 'a', 0xE5}, {10, 'U', 0x16E}, {10, 'u', 0x16F},
    // 11 cedilla
    {11, 'C', 0xC7}, {11, 'c', 0xE7}, {11, 'G', 0x122}, {11, 'g', 0x123}, {11, 'K', 0x136}, {11, 'k', 0x137},
    {11, 'L', 0x13B}, {11, 'l', 0x13C}, {11, 'N', 0x145}, {11, 'n', 0x146}, {11, 'R', 0x156}, {11, 'r', 0x157},
    {11, 'S', 0x15E}, {11, 's', 0x15F}, {11, 'T', 0x162}, {11, 't', 0x163},
    // 13 double acute
    {13, 'O', 0x150}, {13, 'o', 0x151}, {13, 'U', 0x170}, {13, 'u', 0x171},
    // 14 ogonek
    {14, 'A', 0x104}, {14, 'a', 0x105}, {14, 'E', 0x118}, {14, 'e', 0x119}, {14, 'I', 0x12E}, {14, 'i', 0x12F},
    {14, 'U', 0x172}, {14, 'u', 0x173},
    // 15 caron
    {15, 'C', 0x10C}, {15, 'c', 0x10D}, {15, 'D', 0x10E}, {15, 'd', 0x10F}, {15, 'E', 0x11A}, {15, 'e', 0x11B},
    {15, 'L', 0x13D}, {15, 'l', 0x13E}, {15, 'N', 0x147}, {15, 'n', 0x148}, {15, 'R', 0x158}, {15, 'r', 0x159},
    {15, 'S', 0x160}, {15, 's', 0x161}, {15, 'T', 0x164}, {15, 't', 0x165}, {15, 'Z', 0x17D}, {15, 'z', 0x17E},
};

const uint16_t kCombining[16] = {0,      0x0300, 0x0301, 0x0302, 0x0303, 0x0304, 0x0306, 0x0307,
                                 0x0308, 0x0323, 0x030A, 0x0327, 0x0332, 0x030B, 0x0328, 0x030C};

}  // namespace

const char* teletextNationalSubsetName(TeletextNationalSubset s) {
  switch (s) {
    case TeletextNationalSubset::English: return "English";
    case TeletextNationalSubset::German: return "German";
    case TeletextNationalSubset::SwedishFinnishHungarian: return "Swedish/Finnish/Hungarian";
    case TeletextNationalSubset::Italian: return "Italian";
    case TeletextNationalSubset::French: return "French";
    case TeletextNationalSubset::PortugueseSpanish: return "Portuguese/Spanish";
    case TeletextNationalSubset::CzechSlovak: return "Czech/Slovak";
    case TeletextNationalSubset::Polish: return "Polish";
    case TeletextNationalSubset::Turkish: return "Turkish";
    case TeletextNationalSubset::Romanian: return "Romanian";
    case TeletextNationalSubset::SerbianCroatianSlovenian: return "Serbian/Croatian/Slovenian";
    case TeletextNationalSubset::Estonian: return "Estonian";
    case TeletextNationalSubset::LettishLithuanian: return "Lettish/Lithuanian";
    default: return "unknown";
  }
}

TeletextNationalSubset teletextSubsetFor(int group, int nos) {
  using S = TeletextNationalSubset;
  nos &= 7;
  // index = C12 | C13 << 1 | C14 << 2 (EN 300 706 table 32 lists the bits as C12 C13 C14)
  static const S g0[8] = {S::English, S::French, S::SwedishFinnishHungarian, S::CzechSlovak,
                          S::German,  S::PortugueseSpanish, S::Italian, S::English};
  switch (group) {
    case 1: {
      static const S g[8] = {S::Polish, S::French, S::SwedishFinnishHungarian, S::CzechSlovak,
                             S::German, S::English, S::Italian, S::English};
      return g[nos];
    }
    case 2: {
      static const S g[8] = {S::English, S::French, S::SwedishFinnishHungarian, S::Turkish,
                             S::German,  S::PortugueseSpanish, S::Italian, S::English};
      return g[nos];
    }
    case 3: {
      static const S g[8] = {S::English, S::English, S::English, S::English,
                             S::English, S::SerbianCroatianSlovenian, S::English, S::Romanian};
      return g[nos];
    }
    case 4: {  // Cyrillic G0 groups: only the Latin entries are supported
      static const S g[8] = {S::English, S::English, S::Estonian, S::CzechSlovak,
                             S::German,  S::English, S::LettishLithuanian, S::English};
      return g[nos];
    }
    case 6: return nos == 3 ? S::Turkish : S::English;
    default: return g0[nos];
  }
}

uint32_t teletextG0ToUnicode(uint8_t c, TeletextNationalSubset subset) {
  c &= 0x7F;
  if (c < 0x20) return 0x20;
  if (c == 0x7F) return 0x25A0;
  const int si = int(subset);
  if (si >= 0 && si < int(TeletextNationalSubset::Count)) {
    for (int i = 0; i < 13; ++i)
      if (kNosPositions[i] == c) return kNosChars[si][i];
  }
  return c;
}

uint32_t teletextG2ToUnicode(uint8_t c) {
  c &= 0x7F;
  if (c < 0x20) return 0x20;
  return kG2Latin[c - 0x20];
}

uint32_t teletextPrecompose(uint32_t base, int mark) {
  if (mark <= 0 || mark > 15) return base;
  if (base >= 0x80) return 0;
  for (const auto& p : kPrecomposed)
    if (p.mark == mark && uint32_t(uint8_t(p.base)) == base) return p.cp;
  return 0;
}

uint32_t teletextCombiningMark(int mark) { return (mark > 0 && mark < 16) ? kCombining[mark] : 0; }

uint32_t teletextMosaicToUnicode(uint8_t p) {
  p &= 0x3F;
  if (p == 0) return 0x20;
  if (p == 0x15) return 0x258C;  // left half block
  if (p == 0x2A) return 0x2590;  // right half block
  if (p == 0x3F) return 0x2588;  // full block
  uint32_t idx = uint32_t(p) - 1;
  if (p > 0x15) --idx;
  if (p > 0x2A) --idx;
  return 0x1FB00 + idx;
}

// =================================================================================================== page model

uint32_t teletextColorRgb(int i) {
  static const uint32_t rgb[8] = {0x000000, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF};
  return rgb[i & 7];
}

const char* teletextColorName(int i) {
  static const char* n[8] = {"black", "red", "green", "yellow", "blue", "magenta", "cyan", "white"};
  return n[i & 7];
}

std::string teletextPageString(uint16_t pageNo) {
  int mag = (pageNo >> 8) & 0xF;
  if (mag == 0) mag = 8;
  return strf("%d%02X", mag, pageNo & 0xFF);
}

uint16_t teletextPageFromDecimal(int page) {
  if (page < 100 || page > 899) return 0;
  const int mag = page / 100, tens = (page / 10) % 10, units = page % 10;
  return uint16_t((mag << 8) | (tens << 4) | units);
}

static std::string cellsRowText(const TeletextPage& p, int row, int firstCol) {
  std::string s;
  if (p.cells.size() != size_t(kTeletextRows * kTeletextCols)) return s;
  for (int c = firstCol; c < kTeletextCols; ++c) {
    const TeletextCell& cell = p.cell(row, c);
    if (cell.mosaic || cell.control || cell.lowerHalf) {
      s.push_back(' ');
      continue;
    }
    appendUtf8Cp(s, cell.ch);
    if (cell.combining) appendUtf8Cp(s, cell.combining);
  }
  return s;
}

std::vector<std::string> teletextPageText(const TeletextPage& page) {
  std::vector<std::string> rows;
  rows.reserve(kTeletextRows);
  for (int r = 0; r < kTeletextRows; ++r) rows.push_back(cellsRowText(page, r, 0));
  return rows;
}

std::string teletextSubtitleText(const TeletextPage& page) {
  std::string out;
  for (int r = 1; r < kTeletextRows; ++r) {
    std::string t = trim(cellsRowText(page, r, 0));
    if (t.empty()) continue;
    if (!out.empty()) out.push_back('\n');
    out += t;
  }
  return out;
}

Json TeletextPage::toJson(bool withCells) const {
  Json j = Json::object();
  j["page"] = teletextPageString(pageNo);
  j["subcode"] = strf("%04X", subcode);
  j["magazine"] = magazine;
  j["data_unit_id"] = strf("0x%02X", dataUnitId);
  j["wall_time"] = formatIso8601(wallNs, true, true);
  if (pts != kInvalidTimestamp) j["pts"] = pts;
  Json f = Json::object();
  f["erase_page"] = erasePage;
  f["newsflash"] = newsflash;
  f["subtitle"] = subtitle;
  f["suppress_header"] = suppressHeader;
  f["update_indicator"] = updateIndicator;
  f["interrupted_sequence"] = interruptedSequence;
  f["inhibit_display"] = inhibitDisplay;
  f["magazine_serial"] = serialMode;
  f["national_option"] = int(nationalOption);
  j["control"] = f;
  j["charset"] = teletextNationalSubsetName(subset);
  j["enhanced"] = enhanced;
  j["receptions"] = int64_t(receptions);
  j["hamming_errors"] = int64_t(hammingErrors);
  j["parity_errors"] = int64_t(parityErrors);
  j["header"] = headerText;
  Json rows = Json::array();
  for (auto& r : teletextPageText(*this)) rows.push_back(r);
  j["rows"] = rows;
  if (withCells) {
    Json grid = Json::array();
    for (int r = 0; r < kTeletextRows; ++r) {
      Json row = Json::array();
      for (int c = 0; c < kTeletextCols; ++c) {
        const TeletextCell& x = cell(r, c);
        Json e = Json::object();
        e["ch"] = int64_t(x.ch);
        e["fg"] = int(x.fg);
        e["bg"] = int(x.bg);
        if (x.combining) e["combining"] = int64_t(x.combining);
        if (x.flash) e["flash"] = true;
        if (x.conceal) e["conceal"] = true;
        if (x.boxed) e["boxed"] = true;
        if (x.doubleHeight) e["double_height"] = true;
        if (x.doubleWidth) e["double_width"] = true;
        if (x.lowerHalf) e["lower_half"] = true;
        if (x.mosaic) {
          e["mosaic"] = int(x.mosaicPattern);
          if (x.separated) e["separated"] = true;
        }
        row.push_back(e);
      }
      grid.push_back(row);
    }
    j["cells"] = grid;
  }
  return j;
}

std::string TeletextDescriptorEntry::typeName() const { return teletextTypeName(type); }

std::vector<TeletextDescriptorEntry> parseTeletextDescriptor(const uint8_t* b, size_t n) {
  std::vector<TeletextDescriptorEntry> out;
  if (!b) return out;
  for (size_t i = 0; i + 5 <= n; i += 5) {
    TeletextDescriptorEntry e;
    e.language = languageCodeString(b + i);
    e.type = uint8_t(b[i + 3] >> 3);
    int mag = b[i + 3] & 7;
    if (mag == 0) mag = 8;
    e.pageNo = uint16_t((mag << 8) | b[i + 4]);
    out.push_back(e);
  }
  return out;
}

Json TeletextStats::toJson() const {
  Json j = Json::object();
  j["pes_packets"] = pesPackets;
  j["invalid_data_identifier"] = invalidDataIdentifier;
  j["truncated_pes"] = truncatedPes;
  j["pes_size_violations"] = pesSizeViolations;
  j["pes_header_length_violations"] = pesHeaderLengthViolations;
  j["data_units"] = dataUnits;
  j["subtitle_data_units"] = subtitleDataUnits;
  j["stuffing_units"] = stuffingUnits;
  j["other_units"] = otherUnits;
  j["framing_errors"] = framingErrors;
  j["packets"] = packets;
  j["address_errors"] = addressErrors;
  j["hamming_errors"] = hammingErrors;
  j["hamming_corrected"] = hammingCorrected;
  j["parity_errors"] = parityErrors;
  j["headers"] = headers;
  j["time_filling_headers"] = timeFillingHeaders;
  j["row_packets"] = rowPackets;
  j["x26_packets"] = x26Packets;
  j["x27_packets_skipped"] = x27Packets;
  j["x28_packets_skipped"] = x28Packets;
  j["m29_packets_skipped"] = m29Packets;
  j["m30_packets_skipped"] = m30Packets;
  j["m31_packets_skipped"] = m31Packets;
  j["orphan_packets"] = orphanPackets;
  j["pages_completed"] = pagesCompleted;
  j["transmission_mode"] = serialMode ? "serial" : "parallel";
  Json mags = Json::array();
  for (int m = 0; m < 8; ++m) {
    Json e = Json::object();
    e["magazine"] = m + 1;
    e["packets"] = packetsPerMagazine[size_t(m)];
    e["pages"] = int64_t(pagesPerMagazine[size_t(m)]);
    mags.push_back(e);
  }
  j["magazines"] = mags;
  return j;
}

// ===================================================================================================== decoder

namespace {

enum ThrottleSlot { kSlotDataId = 0, kSlotFraming = 1, kSlotHamming = 2, kSlotTruncated = 3, kSlotPesSize = 4 };

struct X26Packet {
  int designation = 0;
  std::array<uint8_t, 39> data{};
};

struct Assembly {
  bool active = false;
  TeletextPage page;
  std::vector<X26Packet> x26;
};

struct StoredPage {
  TeletextPage page;  // cells empty: rendered on demand
  std::vector<X26Packet> x26;
};

struct PageSlot {
  std::map<uint16_t, StoredPage> subs;
  uint16_t lastSubcode = 0;
  int64_t lastWallNs = 0;
  bool subtitle = false;
};

}  // namespace

struct TeletextDecoder::Impl {
  mutable std::mutex mtx;
  Options opt;
  PageCallback cb;
  EventEmitter em;
  int pid = -1;
  detail::EventThrottle throttle;
  TeletextStats st;
  std::array<Assembly, 8> mags;
  std::array<TeletextPage, 8> lastHeaders;
  std::map<uint16_t, PageSlot> cache;
  std::vector<TeletextDescriptorEntry> descriptors;
  std::vector<TeletextPage> pending;  // completed pages to report through the callback
  int64_t curPts = kInvalidTimestamp;
  int64_t curWall = 0;

  void resetState() {
    st = TeletextStats();
    for (auto& m : mags) {
      m.active = false;
      m.x26.clear();
    }
    for (auto& h : lastHeaders) h.valid = false;
    cache.clear();
    pending.clear();
    throttle.reset();
  }

  void emit(int slot, Severity sev, const std::string& code, const std::string& msg) {
    if (!em.sink()) return;
    const int64_t sup = throttle.check(slot, curWall);
    if (sup < 0) return;
    Json d = Json::object();
    if (sup > 0) d["suppressed_since_last"] = sup;
    em.emit(sev, code, msg, pid, kInvalidTimestamp, d);
  }

  TeletextNationalSubset subsetOf(uint8_t nos) const {
    if (opt.forcedSubset >= 0 && opt.forcedSubset < int(TeletextNationalSubset::Count))
      return TeletextNationalSubset(opt.forcedSubset);
    return teletextSubsetFor(opt.charsetGroup, nos);
  }

  int ham(uint8_t b, uint32_t* pageErrors) {
    bool corr = false;
    const int v = hamming84Decode(b, &corr);
    if (v < 0) {
      ++st.hammingErrors;
      if (pageErrors) ++*pageErrors;
    } else if (corr) {
      ++st.hammingCorrected;
    }
    return v;
  }

  // Data bytes -> 7-bit codes, parity errors replaced by space.
  void decodeChars(const uint8_t* in, int n, uint8_t* out, uint32_t* pageErrors) {
    for (int i = 0; i < n; ++i) {
      if (teletextParityOk(in[i])) {
        out[i] = uint8_t(in[i] & 0x7F);
      } else {
        out[i] = 0x20;
        ++st.parityErrors;
        if (pageErrors) ++*pageErrors;
      }
    }
  }

  // ------------------------------------------------------------------------------------------- packet entry
  void onPacket(const uint8_t* p, int dataUnitId) {
    bool c0 = false, c1 = false;
    const int a0 = hamming84Decode(p[0], &c0);
    const int a1 = hamming84Decode(p[1], &c1);
    if (a0 < 0 || a1 < 0) {
      ++st.addressErrors;
      emit(kSlotHamming, Severity::Warning, "teletext_address_error", "Teletext packet address (MRAG) with uncorrectable Hamming error");
      return;
    }
    if (c0) ++st.hammingCorrected;
    if (c1) ++st.hammingCorrected;
    ++st.packets;
    int mag = a0 & 7;
    if (mag == 0) mag = 8;
    const int y = (a0 >> 3) | (a1 << 1);
    ++st.packetsPerMagazine[size_t(mag - 1)];
    const uint8_t* d = p + 2;
    if (y == 0) {
      onHeader(mag, d, dataUnitId);
    } else if (y <= 25) {
      onRow(mag, y, d);
    } else if (y == 26) {
      ++st.x26Packets;
      Assembly& a = mags[size_t(mag - 1)];
      if (!a.active) {
        ++st.orphanPackets;
        return;
      }
      X26Packet x;
      x.designation = ham(d[0], &a.page.hammingErrors);
      std::copy(d + 1, d + 40, x.data.begin());
      if (x.designation >= 0) a.x26.push_back(x);
    } else if (y == 27) {
      ++st.x27Packets;
    } else if (y == 28) {
      ++st.x28Packets;
    } else if (y == 29) {
      ++st.m29Packets;
    } else if (y == 30) {
      ++st.m30Packets;
    } else {
      ++st.m31Packets;
    }
  }

  void onHeader(int mag, const uint8_t* d, int dataUnitId) {
    ++st.headers;
    uint32_t hamErr = 0;
    int h[8];
    for (int i = 0; i < 8; ++i) h[i] = ham(d[i], &hamErr);
    if (h[0] < 0 || h[1] < 0) {
      emit(kSlotHamming, Severity::Warning, "teletext_header_error", strf("Teletext header of magazine %d with uncorrectable page number", mag));
      // the page number is unknown: the page of this magazine (or all, the mode is unknown) is terminated
      terminate(mag);
      return;
    }
    const bool serial = h[7] >= 0 && (h[7] & 1) != 0;
    st.serialMode = serial;
    // termination of pages in progress
    if (serial) {
      for (int m = 1; m <= 8; ++m) terminate(m);
    } else {
      terminate(mag);
    }
    const uint8_t pageUnits = uint8_t(h[0]), pageTens = uint8_t(h[1]);
    const uint8_t pg = uint8_t((pageTens << 4) | pageUnits);
    const int s1 = h[2] < 0 ? 0 : h[2];
    const int s2 = h[3] < 0 ? 0 : (h[3] & 7);
    const int s3 = h[4] < 0 ? 0 : h[4];
    const int s4 = h[5] < 0 ? 0 : (h[5] & 3);
    const uint16_t subcode = uint16_t((s4 << 12) | (s3 << 8) | (s2 << 4) | s1);

    TeletextPage hp;
    hp.valid = true;
    hp.pageNo = uint16_t((mag << 8) | pg);
    hp.magazine = mag;
    hp.subcode = subcode;
    hp.erasePage = h[3] >= 0 && (h[3] & 8);
    hp.newsflash = h[5] >= 0 && (h[5] & 4);
    hp.subtitle = h[5] >= 0 && (h[5] & 8);
    hp.suppressHeader = h[6] >= 0 && (h[6] & 1);
    hp.updateIndicator = h[6] >= 0 && (h[6] & 2);
    hp.interruptedSequence = h[6] >= 0 && (h[6] & 4);
    hp.inhibitDisplay = h[6] >= 0 && (h[6] & 8);
    hp.serialMode = serial;
    hp.nationalOption = uint8_t(h[7] >= 0 ? ((h[7] >> 1) & 7) : 0);
    hp.subset = subsetOf(hp.nationalOption);
    hp.dataUnitId = dataUnitId;
    hp.hammingErrors = hamErr;
    for (auto& r : hp.raw) r.fill(0x20);
    decodeChars(d + 8, 32, &hp.raw[0][8], &hp.parityErrors);
    hp.rowPresent[0] = true;
    hp.wallNs = curWall;
    hp.pts = curPts;
    hp.headerText = headerText(hp);

    if (opt.storeTimeFillingHeaders) {
      TeletextPage lh = hp;
      renderPage(lh, std::vector<X26Packet>(), false);
      lastHeaders[size_t(mag - 1)] = std::move(lh);
    }
    if (pg == 0xFF) {
      ++st.timeFillingHeaders;
      return;
    }

    Assembly& a = mags[size_t(mag - 1)];
    a.active = true;
    a.x26.clear();
    TeletextPage& wp = a.page;
    const TeletextPage* prev = nullptr;
    if (!hp.erasePage) {
      auto it = cache.find(hp.pageNo);
      if (it != cache.end()) {
        auto sit = it->second.subs.find(subcode);
        if (sit != it->second.subs.end()) prev = &sit->second.page;
      }
    }
    wp = hp;
    if (prev) {
      // C4 not set: rows that are not retransmitted keep their previous content
      for (int r = 1; r < kTeletextRows; ++r) {
        wp.raw[size_t(r)] = prev->raw[size_t(r)];
        wp.rowPresent[size_t(r)] = prev->rowPresent[size_t(r)];
      }
      wp.hasPacket25 = prev->hasPacket25;
      wp.packet25 = prev->packet25;
    }
  }

  std::string headerText(const TeletextPage& p) const {
    std::string s;
    for (int c = 8; c < kTeletextCols; ++c) {
      const uint8_t code = p.raw[0][size_t(c)];
      appendUtf8Cp(s, code < 0x20 ? 0x20 : teletextG0ToUnicode(code, p.subset));
    }
    return s;
  }

  void onRow(int mag, int y, const uint8_t* d) {
    ++st.rowPackets;
    Assembly& a = mags[size_t(mag - 1)];
    if (!a.active) {
      ++st.orphanPackets;
      return;
    }
    TeletextPage& wp = a.page;
    if (y == 25) {
      decodeChars(d, 40, wp.packet25.data(), &wp.parityErrors);
      wp.hasPacket25 = true;
      return;
    }
    decodeChars(d, 40, wp.raw[size_t(y)].data(), &wp.parityErrors);
    wp.rowPresent[size_t(y)] = true;
  }

  void terminate(int mag) {
    Assembly& a = mags[size_t(mag - 1)];
    if (!a.active) return;
    a.active = false;
    TeletextPage page = a.page;
    page.wallNs = curWall;
    if (curPts != kInvalidTimestamp) page.pts = curPts;
    std::vector<X26Packet> x26;
    x26.swap(a.x26);
    store(std::move(page), std::move(x26));
  }

  void store(TeletextPage page, std::vector<X26Packet> x26) {
    ++st.pagesCompleted;
    PageSlot& slot = cache[page.pageNo];
    auto it = slot.subs.find(page.subcode);
    page.receptions = (it != slot.subs.end() ? it->second.page.receptions : 0) + 1;
    page.cells.clear();
    const bool firstSubtitle = page.subtitle && !slot.subtitle;
    slot.subtitle = slot.subtitle || page.subtitle;
    slot.lastSubcode = page.subcode;
    slot.lastWallNs = page.wallNs;
    StoredPage& sp = slot.subs[page.subcode];
    sp.page = page;
    sp.x26 = x26;
    while (slot.subs.size() > std::max<size_t>(1, opt.maxSubpagesPerPage)) {
      auto oldest = slot.subs.begin();
      for (auto s = slot.subs.begin(); s != slot.subs.end(); ++s)
        if (s->second.page.wallNs < oldest->second.page.wallNs) oldest = s;
      if (oldest->first == page.subcode) break;
      slot.subs.erase(oldest);
    }
    st.pagesPerMagazine.fill(0);
    for (auto& kv : cache) {
      int m = (kv.first >> 8) & 0xF;
      if (m >= 1 && m <= 8) ++st.pagesPerMagazine[size_t(m - 1)];
    }
    if (firstSubtitle && em.sink()) {
      Json d = Json::object();
      d["page"] = teletextPageString(page.pageNo);
      em.emit(Severity::Info, "teletext_subtitle_page", strf("Teletext subtitle page %s received", teletextPageString(page.pageNo).c_str()), pid,
              kInvalidTimestamp, d);
    }
    renderPage(page, x26, true);                   // counts X/26 Hamming errors once
    sp.page.hammingErrors = page.hammingErrors;
    if (cb) pending.push_back(std::move(page));
  }

  // ------------------------------------------------------------------------------------------------ rendering
  void renderRow(TeletextPage& p, int row) const {
    const auto& raw = p.raw[size_t(row)];
    uint8_t fg = 7, bg = 0;
    bool flash = false, conceal = false, boxed = false, dh = false, dw = false;
    bool mosaicMode = false, separated = false, hold = false;
    uint8_t heldPattern = 0;
    bool heldSeparated = false;
    const bool dhAllowed = row >= 1 && row <= 22;
    const int firstCol = row == 0 ? 8 : 0;
    for (int col = 0; col < firstCol; ++col) p.cell(row, col) = TeletextCell();
    for (int col = firstCol; col < kTeletextCols; ++col) {
      const uint8_t c = raw[size_t(col)];
      // Set-At attributes
      switch (c) {
        case 0x09: flash = false; break;
        case 0x0C:
          if (dh || dw) heldPattern = 0;
          dh = dw = false;
          break;
        case 0x18: conceal = true; break;
        case 0x19: separated = false; break;
        case 0x1A: separated = true; break;
        case 0x1C: bg = 0; break;
        case 0x1D: bg = fg; break;
        case 0x1E: hold = true; break;
        default: break;
      }
      TeletextCell cell;
      cell.code = c;
      cell.fg = fg;
      cell.bg = bg;
      cell.flash = flash;
      cell.conceal = conceal;
      cell.boxed = boxed;
      cell.doubleHeight = dh && dhAllowed;
      cell.doubleWidth = dw;
      if (c < 0x20) {
        cell.control = true;
        if (hold && mosaicMode && heldPattern) {
          cell.mosaic = true;
          cell.mosaicPattern = heldPattern;
          cell.separated = heldSeparated;
          cell.ch = teletextMosaicToUnicode(heldPattern);
        } else {
          cell.ch = 0x20;
        }
      } else if (mosaicMode && (c & 0x20)) {
        const uint8_t pattern = uint8_t((c & 0x1F) | ((c & 0x40) >> 1));
        cell.mosaic = true;
        cell.mosaicPattern = pattern;
        cell.separated = separated;
        cell.ch = teletextMosaicToUnicode(pattern);
        heldPattern = pattern;
        heldSeparated = separated;
      } else {
        cell.ch = teletextG0ToUnicode(c, p.subset);
      }
      p.cell(row, col) = cell;
      // Set-After attributes
      if (c <= 0x07) {
        fg = c;
        if (mosaicMode) heldPattern = 0;
        mosaicMode = false;
        conceal = false;
      } else if (c >= 0x10 && c <= 0x17) {
        fg = uint8_t(c - 0x10);
        if (!mosaicMode) heldPattern = 0;
        mosaicMode = true;
        conceal = false;
      } else {
        switch (c) {
          case 0x08: flash = true; break;
          case 0x0A: boxed = false; break;
          case 0x0B: boxed = true; break;
          case 0x0D:
            if (!dh || dw) heldPattern = 0;
            dh = true;
            dw = false;
            break;
          case 0x0E:
            if (dh || !dw) heldPattern = 0;
            dw = true;
            dh = false;
            break;
          case 0x0F:
            if (!dh || !dw) heldPattern = 0;
            dh = dw = true;
            break;
          case 0x1F: hold = false; break;
          default: break;  // 0x1B ESC (second G0 set) is not supported
        }
      }
    }
  }

  void applyX26(TeletextPage& p, std::vector<X26Packet> packets, bool countStats) {
    std::stable_sort(packets.begin(), packets.end(), [](const X26Packet& a, const X26Packet& b) { return a.designation < b.designation; });
    int row = 0, col = 0;
    for (const X26Packet& x : packets) {
      for (int t = 0; t < 13; ++t) {
        const uint8_t* b = x.data.data() + t * 3;
        bool corr = false;
        const int32_t v = hamming2418Decode(uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16), &corr);
        if (v < 0) {
          if (countStats) {
            ++st.hammingErrors;
            ++p.hammingErrors;
          }
          continue;
        }
        if (corr && countStats) ++st.hammingCorrected;
        const int address = v & 0x3F;
        const int mode = (v >> 6) & 0x1F;
        const int data = (v >> 11) & 0x7F;
        if (address >= 40) {
          // row address group
          if (mode == 0x04) {  // set active position
            row = address == 40 ? 24 : address - 40;
            col = data < 40 ? data : 0;
          } else if (mode == 0x07 && address == 63) {  // address display row 0
            row = 0;
            col = 0;
          } else if (mode == 0x1F) {  // termination marker
            return;
          }
          continue;  // other row modes are Level 2.5+
        }
        col = address;
        if (row < 0 || row >= kTeletextRows) continue;
        TeletextCell& cell = p.cell(row, col);
        if (mode == 0x0F) {  // G2 character
          if (data < 0x20) continue;
          cell.ch = teletextG2ToUnicode(uint8_t(data));
        } else if (mode >= 0x10) {  // G0 character with diacritical mark
          if (data < 0x20) continue;
          const int mark = mode & 0x0F;
          uint32_t base = (mode == 0x10 && data == 0x2A) ? uint32_t('@') : uint32_t(data == 0x7F ? 0x25A0 : data);
          if (mark == 0) {
            cell.ch = base;
          } else {
            const uint32_t pc = teletextPrecompose(base, mark);
            cell.ch = pc ? pc : base;
            cell.combining = pc ? 0 : teletextCombiningMark(mark);
          }
        } else {
          continue;  // 0x01 block mosaic G1 / 0x02, 0x0B G3 / 0x08 G0 set change ...: not supported
        }
        cell.mosaic = false;
        cell.separated = false;
        cell.mosaicPattern = 0;
        cell.control = false;
        cell.enhanced = true;
        p.enhanced = true;
      }
    }
  }

  void renderPage(TeletextPage& p, const std::vector<X26Packet>& x26, bool countStats) {
    p.headerText = headerText(p);
    p.cells.assign(size_t(kTeletextRows * kTeletextCols), TeletextCell());
    for (int r = 0; r < kTeletextRows; ++r) renderRow(p, r);
    if (opt.applyEnhancements && !x26.empty()) applyX26(p, x26, countStats);
    // double height: the row below shows the lower halves
    for (int r = 1; r <= 22; ++r) {
      bool any = false;
      for (int c = 0; c < kTeletextCols; ++c) any = any || p.cell(r, c).doubleHeight;
      if (!any) continue;
      for (int c = 0; c < kTeletextCols; ++c) {
        const TeletextCell& up = p.cell(r, c);
        TeletextCell lo;
        if (up.doubleHeight) {
          lo = up;
          lo.doubleHeight = false;
          lo.lowerHalf = true;
        } else {
          lo.bg = up.bg;
          lo.fg = up.fg;
          lo.boxed = up.boxed;
        }
        p.cell(r + 1, c) = lo;
      }
      ++r;  // the replaced row cannot start double height itself
    }
  }

  // ---------------------------------------------------------------------------------------------- PES entry
  Status feedPes(const uint8_t* data, size_t size) {
    ++st.pesPackets;
    if (!data || size < 1) return Status::Error("empty teletext PES payload");
    const uint8_t dataId = data[0];
    if (!((dataId >= 0x10 && dataId <= 0x1F) || (dataId >= 0x99 && dataId <= 0x9B))) {
      ++st.invalidDataIdentifier;
      emit(kSlotDataId, Severity::Warning, "teletext_invalid_data_identifier",
           strf("Teletext PES with data_identifier 0x%02X (expected 0x10..0x1F)", dataId));
      return Status::Error(strf("invalid teletext data_identifier 0x%02X", dataId));
    }
    size_t i = 1;
    while (i + 2 <= size) {
      const uint8_t unitId = data[i];
      const size_t len = data[i + 1];
      if (i + 2 + len > size) {
        ++st.truncatedPes;
        emit(kSlotTruncated, Severity::Warning, "teletext_truncated_pes", "Teletext data unit runs past the end of the PES packet");
        return Status::Error("teletext data unit truncated");
      }
      const uint8_t* f = data + i + 2;
      if (unitId == 0xFF) {
        ++st.stuffingUnits;
      } else if ((unitId == 0x02 || unitId == 0x03 || unitId == 0xC0 || unitId == 0xC1) && len == 0x2C) {
        ++st.dataUnits;
        if (unitId == 0x03) ++st.subtitleDataUnits;
        feedField(unitId, f);
      } else {
        ++st.otherUnits;
      }
      i += 2 + len;
    }
    return Status::Ok();
  }

  void feedField(uint8_t unitId, const uint8_t* f) {
    // f[0]: reserved(2) field_parity(1) line_offset(5); f[1]: framing code
    bool invert = false;
    if (f[1] == 0xE4) {
      invert = false;
    } else if (f[1] == 0x1B) {
      invert = true;  // inverted teletext: all data bits complemented
    } else {
      ++st.framingErrors;
      emit(kSlotFraming, Severity::Warning, "teletext_framing_error", strf("Teletext framing code 0x%02X (expected 0xE4)", f[1]));
      return;
    }
    uint8_t pkt[42];
    for (int k = 0; k < 42; ++k) {
      uint8_t b = f[2 + k];
      if (invert) b = uint8_t(~b);
      pkt[k] = teletextReverseBits(b);
    }
    onPacket(pkt, unitId);
  }

  void flushAll() {
    for (int m = 1; m <= 8; ++m) terminate(m);
  }
};

TeletextDecoder::TeletextDecoder(const Options& options) : impl_(new Impl()) { impl_->opt = options; }
TeletextDecoder::~TeletextDecoder() = default;

void TeletextDecoder::setOptions(const Options& options) {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->opt = options;
}

TeletextDecoder::Options TeletextDecoder::options() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->opt;
}

void TeletextDecoder::setPageCallback(PageCallback cb) {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->cb = std::move(cb);
}

void TeletextDecoder::setEventSink(EventSink* sink, const std::string& source, int pid) {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->em = EventEmitter(sink, source, "Teletext");
  impl_->pid = pid;
}

void TeletextDecoder::setDescriptorEntries(const std::vector<TeletextDescriptorEntry>& entries) {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->descriptors = entries;
}

Status TeletextDecoder::feedPes(const uint8_t* payload, size_t size, int64_t pts, int64_t wallNs) {
  std::vector<TeletextPage> done;
  PageCallback cb;
  Status s;
  {
    std::lock_guard<std::mutex> lock(impl_->mtx);
    impl_->curPts = pts;
    impl_->curWall = wallNs;
    s = impl_->feedPes(payload, size);
    done.swap(impl_->pending);
    cb = impl_->cb;
  }
  if (cb)
    for (const auto& p : done) cb(p);
  return s;
}

Status TeletextDecoder::feedPes(const PesPacket& pkt) {
  const int64_t wall = pkt.arrivalWallNs ? pkt.arrivalWallNs : nowWallNs();
  {
    std::lock_guard<std::mutex> lock(impl_->mtx);
    impl_->curWall = wall;
    const bool sizeOk = pkt.header.packetLength != 0 && (size_t(pkt.header.packetLength) + 6) % 184 == 0;
    const bool headerOk = pkt.header.headerDataLength == 0x24;
    if (!sizeOk) ++impl_->st.pesSizeViolations;
    if (!headerOk) ++impl_->st.pesHeaderLengthViolations;
    if (!sizeOk || !headerOk)
      impl_->emit(kSlotPesSize, Severity::Warning, "teletext_pes_not_en300472",
                  strf("Teletext PES not EN 300 472 conformant (PES_packet_length %u, PES_header_data_length %u; expected N*184-6 and 36)",
                       unsigned(pkt.header.packetLength), unsigned(pkt.header.headerDataLength)));
  }
  return feedPes(pkt.payload.data(), pkt.payload.size(), pkt.pts, wall);
}

void TeletextDecoder::feedPacket42(const uint8_t* packet, int64_t pts, int64_t wallNs, int dataUnitId) {
  if (!packet) return;
  std::vector<TeletextPage> done;
  PageCallback cb;
  {
    std::lock_guard<std::mutex> lock(impl_->mtx);
    impl_->curPts = pts;
    impl_->curWall = wallNs;
    impl_->onPacket(packet, dataUnitId);
    done.swap(impl_->pending);
    cb = impl_->cb;
  }
  if (cb)
    for (const auto& p : done) cb(p);
}

void TeletextDecoder::flush() {
  std::vector<TeletextPage> done;
  PageCallback cb;
  {
    std::lock_guard<std::mutex> lock(impl_->mtx);
    impl_->flushAll();
    done.swap(impl_->pending);
    cb = impl_->cb;
  }
  if (cb)
    for (const auto& p : done) cb(p);
}

void TeletextDecoder::reset() {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  impl_->resetState();
}

bool TeletextDecoder::page(uint16_t pageNo, int subcode, TeletextPage* out) const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  auto it = impl_->cache.find(pageNo);
  if (it == impl_->cache.end()) return false;
  const uint16_t sc = subcode < 0 ? it->second.lastSubcode : uint16_t(subcode);
  auto sit = it->second.subs.find(sc);
  if (sit == it->second.subs.end()) return false;
  if (out) {
    *out = sit->second.page;
    impl_->renderPage(*out, sit->second.x26, false);
  }
  return true;
}

TeletextPage TeletextDecoder::page(uint16_t pageNo, int subcode) const {
  TeletextPage p;
  if (!page(pageNo, subcode, &p)) p.valid = false;
  return p;
}

std::vector<TeletextPageEntry> TeletextDecoder::pageList() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  std::vector<TeletextPageEntry> out;
  out.reserve(impl_->cache.size());
  for (auto& kv : impl_->cache) {
    TeletextPageEntry e;
    e.pageNo = kv.first;
    e.lastWallNs = kv.second.lastWallNs;
    e.subtitle = kv.second.subtitle;
    for (auto& s : kv.second.subs) e.subcodes.push_back(s.first);
    out.push_back(std::move(e));
  }
  return out;
}

bool TeletextDecoder::lastHeader(int magazine, TeletextPage* out) const {
  if (magazine < 1 || magazine > 8) return false;
  std::lock_guard<std::mutex> lock(impl_->mtx);
  const TeletextPage& p = impl_->lastHeaders[size_t(magazine - 1)];
  if (!p.valid) return false;
  if (out) *out = p;
  return true;
}

std::vector<TeletextSubtitleInfo> TeletextDecoder::subtitlePages() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  std::vector<TeletextSubtitleInfo> out;
  for (const auto& e : impl_->descriptors) {
    if (!e.isSubtitle()) continue;
    TeletextSubtitleInfo i;
    i.entry = e;
    i.announced = true;
    auto it = impl_->cache.find(e.pageNo);
    if (it != impl_->cache.end()) {
      i.received = true;
      i.lastWallNs = it->second.lastWallNs;
    }
    out.push_back(i);
  }
  for (const auto& kv : impl_->cache) {
    if (!kv.second.subtitle) continue;
    bool listed = false;
    for (const auto& o : out) listed = listed || o.entry.pageNo == kv.first;
    if (listed) continue;
    TeletextSubtitleInfo i;
    i.entry.pageNo = kv.first;
    i.entry.type = 0;
    i.received = true;
    i.lastWallNs = kv.second.lastWallNs;
    out.push_back(i);
  }
  return out;
}

std::vector<TeletextDescriptorEntry> TeletextDecoder::descriptorEntries() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->descriptors;
}

TeletextStats TeletextDecoder::stats() const {
  std::lock_guard<std::mutex> lock(impl_->mtx);
  return impl_->st;
}

Json TeletextDecoder::toJson(bool withPages) const {
  Json j = Json::object();
  j["stats"] = stats().toJson();
  Json subs = Json::array();
  for (const auto& s : subtitlePages()) {
    Json e = Json::object();
    e["page"] = teletextPageString(s.entry.pageNo);
    e["language"] = s.entry.language;
    e["type"] = int(s.entry.type);
    e["type_name"] = s.entry.type ? s.entry.typeName() : std::string("detected (C6 subtitle flag)");
    e["announced"] = s.announced;
    e["received"] = s.received;
    subs.push_back(e);
  }
  j["subtitle_pages"] = subs;
  Json pages = Json::array();
  for (const auto& e : pageList()) {
    Json pj = Json::object();
    pj["page"] = teletextPageString(e.pageNo);
    Json sc = Json::array();
    for (uint16_t s : e.subcodes) sc.push_back(strf("%04X", s));
    pj["subcodes"] = sc;
    if (e.subtitle) pj["subtitle"] = true;
    if (withPages) {
      TeletextPage p;
      if (page(e.pageNo, -1, &p)) pj["latest"] = p.toJson(false);
    }
    pages.push_back(pj);
  }
  j["pages"] = pages;
  return j;
}

}  // namespace ts
}  // namespace mats
