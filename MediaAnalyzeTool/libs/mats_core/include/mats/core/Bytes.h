#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mats {

// Big-endian readers (MPEG/DVB byte order).
inline uint8_t rd8(const uint8_t* p) { return p[0]; }
inline uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
inline uint32_t rd24(const uint8_t* p) { return (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2]; }
inline uint32_t rd32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
inline uint64_t rd64(const uint8_t* p) { return (uint64_t(rd32(p)) << 32) | rd32(p + 4); }
// Little-endian readers (ISOBMFF is BE, RIFF/EBML sizes vary; YUV/WAV are LE).
inline uint16_t rd16le(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t rd32le(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline uint64_t rd64le(const uint8_t* p) { return uint64_t(rd32le(p)) | (uint64_t(rd32le(p + 4)) << 32); }

inline void wr16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
inline void wr24(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 16); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v); }
inline void wr32(uint8_t* p, uint32_t v) { wr16(p, uint16_t(v >> 16)); wr16(p + 2, uint16_t(v)); }
inline void wr64(uint8_t* p, uint64_t v) { wr32(p, uint32_t(v >> 32)); wr32(p + 4, uint32_t(v)); }

// Non-owning byte view (C++17 has no std::span).
struct ByteView {
  const uint8_t* data = nullptr;
  size_t size = 0;
  ByteView() = default;
  ByteView(const uint8_t* d, size_t n) : data(d), size(n) {}
  explicit ByteView(const std::vector<uint8_t>& v) : data(v.data()), size(v.size()) {}
  bool empty() const { return size == 0; }
  const uint8_t* begin() const { return data; }
  const uint8_t* end() const { return data + size; }
  uint8_t operator[](size_t i) const { return data[i]; }
  ByteView sub(size_t off, size_t n = size_t(-1)) const {
    if (off > size) return ByteView();
    size_t avail = size - off;
    return ByteView(data + off, n < avail ? n : avail);
  }
  std::vector<uint8_t> toVector() const { return std::vector<uint8_t>(data, data + size); }
};

// Hex helpers.
std::string toHex(const uint8_t* data, size_t size, bool upper = false, const char* separator = "");
inline std::string toHex(const std::vector<uint8_t>& v, bool upper = false, const char* sep = "") {
  return toHex(v.data(), v.size(), upper, sep);
}
std::string hexdump(const uint8_t* data, size_t size, size_t baseOffset = 0, size_t bytesPerLine = 16);

// Parses "0x1F", "1f", "31" style; returns false on failure.
bool parseHexOrDec(const std::string& text, int64_t* out);

}  // namespace mats
