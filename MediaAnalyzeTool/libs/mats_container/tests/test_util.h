// Shared helpers for the mats_container tests: test data lookup and byte builders for synthetic
// ISOBMFF boxes, EBML elements and RIFF chunks.
#pragma once
#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <vector>

#include "mats/container/Container.h"
#include "mats/core/Bytes.h"

namespace mats::container::test {

using Bytes = std::vector<uint8_t>;

inline std::string testFile(const std::string& name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }

inline bool loadFile(const std::string& path, Bytes* out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return !out->empty();
}

// Skips the current test when a test data file is missing (testdata/ is generated, see tools/gen_testdata.sh).
#define MATS_REQUIRE_TESTDATA(var, name)                                           \
  const std::string var = ::mats::container::test::testFile(name);                 \
  do {                                                                             \
    std::ifstream probe_(var, std::ios::binary);                                   \
    if (!probe_) GTEST_SKIP() << "test data missing: " << var;                     \
  } while (0)

// ------------------------------------------------------------------ generic byte writers
inline void put8(Bytes& b, uint32_t v) { b.push_back(static_cast<uint8_t>(v & 0xFF)); }
inline void put16be(Bytes& b, uint32_t v) {
  put8(b, v >> 8);
  put8(b, v);
}
inline void put24be(Bytes& b, uint32_t v) {
  put8(b, v >> 16);
  put16be(b, v);
}
inline void put32be(Bytes& b, uint32_t v) {
  put16be(b, v >> 16);
  put16be(b, v);
}
inline void put64be(Bytes& b, uint64_t v) {
  put32be(b, static_cast<uint32_t>(v >> 32));
  put32be(b, static_cast<uint32_t>(v));
}
inline void put16le(Bytes& b, uint32_t v) {
  put8(b, v);
  put8(b, v >> 8);
}
inline void put32le(Bytes& b, uint32_t v) {
  put16le(b, v);
  put16le(b, v >> 16);
}
inline void putStr(Bytes& b, const std::string& s) { b.insert(b.end(), s.begin(), s.end()); }
inline void append(Bytes& b, const Bytes& more) { b.insert(b.end(), more.begin(), more.end()); }
inline Bytes cat(std::initializer_list<Bytes> parts) {
  Bytes out;
  for (const Bytes& p : parts) append(out, p);
  return out;
}

// ------------------------------------------------------------------ ISOBMFF
inline Bytes box(const std::string& type, const Bytes& payload) {
  Bytes b;
  put32be(b, static_cast<uint32_t>(8 + payload.size()));
  putStr(b, type);
  append(b, payload);
  return b;
}
inline Bytes fullBox(const std::string& type, uint8_t version, uint32_t flags, const Bytes& payload) {
  Bytes p;
  put8(p, version);
  put24be(p, flags);
  append(p, payload);
  return box(type, p);
}
inline Bytes ftypBox(const std::string& major = "isom", std::initializer_list<const char*> compat = {"isom", "iso2", "avc1", "mp41"}) {
  Bytes p;
  putStr(p, major);
  put32be(p, 512);
  for (const char* c : compat) putStr(p, c);
  return box("ftyp", p);
}

// ------------------------------------------------------------------ EBML
inline Bytes ebmlId(uint32_t id) {
  Bytes b;
  if (id > 0xFFFFFF) put8(b, id >> 24);
  if (id > 0xFFFF) put8(b, id >> 16);
  if (id > 0xFF) put8(b, id >> 8);
  put8(b, id);
  return b;
}
// Size vint, always 8 bytes long (valid for any size; simplest for tests).
inline Bytes ebmlSize8(uint64_t size) {
  Bytes b;
  put8(b, 0x01);
  for (int i = 6; i >= 0; --i) put8(b, static_cast<uint32_t>(size >> (8 * i)));
  return b;
}
inline Bytes ebmlSizeMin(uint64_t size) {
  Bytes b;
  if (size < 0x7F) {
    put8(b, static_cast<uint32_t>(0x80 | size));
  } else if (size < 0x3FFF) {
    put8(b, static_cast<uint32_t>(0x40 | (size >> 8)));
    put8(b, static_cast<uint32_t>(size));
  } else {
    b = ebmlSize8(size);
  }
  return b;
}
inline Bytes ebmlUnknownSize() { return Bytes{0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}; }
inline Bytes el(uint32_t id, const Bytes& payload) {
  Bytes b = ebmlId(id);
  append(b, ebmlSizeMin(payload.size()));
  append(b, payload);
  return b;
}
inline Bytes elUnknown(uint32_t id, const Bytes& payload) {
  Bytes b = ebmlId(id);
  append(b, ebmlUnknownSize());
  append(b, payload);
  return b;
}
inline Bytes elUint(uint32_t id, uint64_t v) {
  Bytes p;
  int n = 1;
  while (n < 8 && (v >> (8 * n)) != 0) ++n;
  for (int i = n - 1; i >= 0; --i) put8(p, static_cast<uint32_t>(v >> (8 * i)));
  return el(id, p);
}
inline Bytes elStr(uint32_t id, const std::string& s) {
  Bytes p;
  putStr(p, s);
  return el(id, p);
}
inline Bytes elFloat(uint32_t id, double v) {
  uint64_t bits = 0;
  static_assert(sizeof(bits) == sizeof(v), "double size");
  std::memcpy(&bits, &v, sizeof(v));
  Bytes p;
  put64be(p, bits);
  return el(id, p);
}
inline Bytes ebmlHeader(const std::string& docType) {
  return el(0x1A45DFA3, cat({elUint(0x4286, 1), elUint(0x42F7, 1), elUint(0x42F2, 4), elUint(0x42F3, 8), elStr(0x4282, docType),
                             elUint(0x4287, 4), elUint(0x4285, 2)}));
}
inline Bytes simpleBlock(uint64_t track, int16_t ts, bool key, size_t frameBytes, uint8_t fill = 0x55) {
  Bytes p;
  put8(p, static_cast<uint32_t>(0x80 | track));
  put16be(p, static_cast<uint16_t>(ts));
  put8(p, key ? 0x80 : 0x00);
  p.insert(p.end(), frameBytes, fill);
  return el(0xA3, p);
}

// ------------------------------------------------------------------ RIFF
inline Bytes chunk(const std::string& id, const Bytes& payload, bool pad = true) {
  Bytes b;
  putStr(b, id);
  put32le(b, static_cast<uint32_t>(payload.size()));
  append(b, payload);
  if (pad && (payload.size() & 1)) b.push_back(0);
  return b;
}
inline Bytes list(const std::string& type, const Bytes& payload) {
  Bytes p;
  putStr(p, type);
  append(p, payload);
  return chunk("LIST", p);
}
inline Bytes riff(const std::string& form, const Bytes& payload) {
  Bytes p;
  putStr(p, form);
  append(p, payload);
  return chunk("RIFF", p);
}
inline Bytes waveFmtPcm(uint32_t channels, uint32_t rate, uint32_t bits) {
  Bytes f;
  put16le(f, 1);
  put16le(f, channels);
  put32le(f, rate);
  put32le(f, rate * channels * bits / 8);
  put16le(f, channels * bits / 8);
  put16le(f, bits);
  return f;
}

// ------------------------------------------------------------------ report helpers
inline bool anyFindingAtLeast(const ContainerReport& r, Severity s) { return r.findingCount(s) > 0; }
inline std::string findingCodes(const ContainerReport& r) {
  std::string s;
  for (const Event& e : r.findings) s += e.code + "(" + severityName(e.severity) + ") ";
  return s;
}

}  // namespace mats::container::test
