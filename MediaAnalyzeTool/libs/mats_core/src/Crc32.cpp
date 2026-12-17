#include "mats/core/Crc32.h"

namespace mats {

namespace {
struct Mpeg2Table {
  uint32_t t[256];
  Mpeg2Table() {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i << 24;
      for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : (c << 1);
      t[i] = c;
    }
  }
};
struct IeeeTable {
  uint32_t t[256];
  IeeeTable() {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : (c >> 1);
      t[i] = c;
    }
  }
};
}  // namespace

uint32_t crc32Mpeg2(const uint8_t* data, size_t size, uint32_t crc) {
  static const Mpeg2Table table;
  for (size_t i = 0; i < size; ++i) crc = (crc << 8) ^ table.t[((crc >> 24) ^ data[i]) & 0xFF];
  return crc;
}

uint32_t crc32Ieee(const uint8_t* data, size_t size, uint32_t crc) {
  static const IeeeTable table;
  crc = ~crc;
  for (size_t i = 0; i < size; ++i) crc = table.t[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

bool verifySectionCrc(const uint8_t* section, size_t size) {
  if (size < 4) return false;
  // CRC over the whole section including the CRC field yields 0 when valid
  return crc32Mpeg2(section, size) == 0;
}

}  // namespace mats
