#pragma once
// Builders for synthetic EBU teletext packets / PES payloads (EN 300 706 / EN 300 472).
#include <cstdint>
#include <string>
#include <vector>

#include "mats/ts/Teletext.h"

namespace ttxutil {

using Bytes = std::vector<uint8_t>;

struct HeaderSpec {
  int magazine = 1;           // 1..8
  uint8_t page = 0x00;        // two hex digits
  uint16_t subcode = 0;       // S4..S1
  bool erase = false;         // C4
  bool newsflash = false;     // C5
  bool subtitle = false;      // C6
  bool suppressHeader = false;
  bool serial = false;        // C11
  int nos = 0;                // C12..C14 (C12 = bit 0)
  std::string text = "MATS TELETEXT TEST HEADER 12:00";  // up to 32 chars (7-bit codes)
};

inline void addr(Bytes& p, int mag, int y) {
  p.push_back(mats::ts::hamming84Encode(uint8_t((mag & 7) | ((y & 1) << 3))));
  p.push_back(mats::ts::hamming84Encode(uint8_t((y >> 1) & 0x0F)));
}

inline void chars(Bytes& p, const std::string& s, size_t n) {
  for (size_t i = 0; i < n; ++i) p.push_back(mats::ts::teletextAddParity(uint8_t(i < s.size() ? s[i] : ' ')));
}

inline Bytes header(const HeaderSpec& h) {
  using mats::ts::hamming84Encode;
  Bytes p;
  addr(p, h.magazine, 0);
  p.push_back(hamming84Encode(uint8_t(h.page & 0x0F)));
  p.push_back(hamming84Encode(uint8_t(h.page >> 4)));
  p.push_back(hamming84Encode(uint8_t(h.subcode & 0x0F)));
  p.push_back(hamming84Encode(uint8_t(((h.subcode >> 4) & 0x07) | (h.erase ? 8 : 0))));
  p.push_back(hamming84Encode(uint8_t((h.subcode >> 8) & 0x0F)));
  p.push_back(hamming84Encode(uint8_t(((h.subcode >> 12) & 0x03) | (h.newsflash ? 4 : 0) | (h.subtitle ? 8 : 0))));
  p.push_back(hamming84Encode(uint8_t(h.suppressHeader ? 1 : 0)));
  p.push_back(hamming84Encode(uint8_t((h.serial ? 1 : 0) | ((h.nos & 7) << 1))));
  chars(p, h.text, 32);
  return p;
}

inline Bytes row(int mag, int y, const std::string& text) {
  Bytes p;
  addr(p, mag, y);
  chars(p, text, 40);
  return p;
}

inline uint32_t triplet(int address, int mode, int data) {
  return uint32_t(address & 0x3F) | (uint32_t(mode & 0x1F) << 6) | (uint32_t(data & 0x7F) << 11);
}

inline Bytes x26(int mag, int designation, std::vector<uint32_t> triplets) {
  Bytes p;
  addr(p, mag, 26);
  p.push_back(mats::ts::hamming84Encode(uint8_t(designation)));
  while (triplets.size() < 13) triplets.push_back(triplet(63, 0x1F, 0));  // termination marker
  for (size_t i = 0; i < 13; ++i) {
    const uint32_t v = mats::ts::hamming2418Encode(triplets[i]);
    p.push_back(uint8_t(v));
    p.push_back(uint8_t(v >> 8));
    p.push_back(uint8_t(v >> 16));
  }
  return p;
}

// PES payload: data_identifier 0x10, one 44-byte data unit per packet (bit reversed, framing code 0xE4).
inline Bytes pesPayload(const std::vector<Bytes>& packets, uint8_t unitId = 0x02, uint8_t dataIdentifier = 0x10,
                        bool inverted = false) {
  Bytes out;
  out.push_back(dataIdentifier);
  int line = 7;
  for (const Bytes& pk : packets) {
    out.push_back(unitId);
    out.push_back(0x2C);
    out.push_back(uint8_t(0xC0 | 0x20 | (line & 0x1F)));
    out.push_back(inverted ? 0x1B : 0xE4);
    for (size_t i = 0; i < 42; ++i) {
      uint8_t b = mats::ts::teletextReverseBits(i < pk.size() ? pk[i] : 0);
      if (inverted) b = uint8_t(~b);
      out.push_back(b);
    }
    if (++line > 22) line = 7;
  }
  return out;
}

}  // namespace ttxutil
