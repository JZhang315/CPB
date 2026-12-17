#pragma once
// Internal: bit reader that records every syntax element it reads into a SyntaxElement tree.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "mats/codec/SyntaxTrace.h"
#include "mats/core/BitReader.h"

namespace mats {
namespace codec {
namespace trace {

// Removes emulation prevention bytes and keeps, for every RBSP byte, the index of the raw byte it came from.
struct Rbsp {
  std::vector<uint8_t> data;
  std::vector<uint32_t> rawIndex;  // size data.size() + 1 (last entry = raw end)
};
// raw = bytes after the NAL header; rawBase = offset of raw[0] inside the unit.
void unescape(const uint8_t* raw, size_t size, uint32_t rawBase, Rbsp* out);
// Identity mapping (no emulation prevention: MPEG-2 / AV1).
void identity(const uint8_t* raw, size_t size, uint32_t rawBase, Rbsp* out);

constexpr size_t kMaxNodes = 200000;

class TraceReader {
 public:
  TraceReader(const Rbsp& rbsp, SyntaxElement* root);

  // --- reads (name is the syntax element name; value recorded as decimal)
  uint32_t u(int n, const std::string& name);
  uint64_t u64(int n, const std::string& name);
  uint32_t f(int n, const std::string& name) { return fixed(n, name); }
  int32_t i(int n, const std::string& name);
  uint32_t ue(const std::string& name);
  int32_t se(const std::string& name);
  bool flag(const std::string& name) { return u(1, name) != 0; }
  uint32_t fixed(int n, const std::string& name);       // "f(n)"
  uint64_t leb128(const std::string& name);              // AV1 leb128()
  uint32_t su(int n, const std::string& name);           // AV1 su(n) (returns two's complement value as int via cast)
  uint32_t ns(uint32_t n, const std::string& name);      // AV1 ns(n)
  uint32_t le(int n, const std::string& name);           // AV1 le(n) little endian bytes
  // Reads n bytes as one element shown as hex (or printable text when text=true).
  void bytes(size_t n, const std::string& name, bool text = false);
  void skipBits(size_t n, const std::string& name);      // reserved / unparsed payload shown as one element
  void byteAlignment(const std::string& name = "alignment_bit");  // zero bits up to the byte boundary (if any)
  void rbspTrailingBits();

  // --- structures
  void push(const std::string& name);
  void pop();
  // Derived / informational value (no bits).
  void info(const std::string& name, const std::string& value);
  void info(const std::string& name, int64_t value);
  // Adds " (text)" to the last element's value.
  void annotate(const std::string& text);
  // Records a syntax error at the current position.
  void error(const std::string& message);
  SyntaxElement* last();

  // --- state
  BitReader& br() { return br_; }
  size_t bitPos() const { return br_.bitPos(); }
  size_t bitsLeft() const { return br_.bitsLeft(); }
  bool overrun() const { return br_.overrun(); }
  bool moreRbspData() const { return br_.moreRbspData(); }
  bool byteAligned() const { return br_.isByteAligned(); }
  bool failed() const { return failed_ || br_.overrun(); }
  void seekBit(size_t pos) { br_.seekBit(pos); }
  const Rbsp& rbsp() const { return rbsp_; }
  int64_t rawBit(size_t rbspBit) const;  // maps an RBSP bit position to a raw unit bit position

 private:
  SyntaxElement& add(const std::string& name, const std::string& desc, size_t startBit, int64_t value, std::string text);
  const Rbsp& rbsp_;
  BitReader br_;
  SyntaxElement* root_;
  std::vector<std::vector<SyntaxElement>*> stackChildren_;
  std::vector<size_t> stackIndex_;   // index of the structure in its parent's children
  std::vector<size_t> stackStart_;   // rbsp start bit of open structures
  size_t nodes_ = 0;
  bool failed_ = false;
};

// RAII structure scope.
class Scope {
 public:
  Scope(TraceReader& r, const std::string& name) : r_(r) { r_.push(name); }
  ~Scope() { r_.pop(); }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  TraceReader& r_;
};

// "name[i]" / "name[i][j]"
std::string idx(const char* name, int64_t i);
std::string idx2(const char* name, int64_t i, int64_t j);
std::string idx3(const char* name, int64_t i, int64_t j, int64_t k);
int ceilLog2(uint64_t v);

}  // namespace trace
}  // namespace codec
}  // namespace mats
