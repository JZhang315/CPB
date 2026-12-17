#include "mats/core/Bytes.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>

#include "mats/core/StringUtil.h"

namespace mats {

std::string toHex(const uint8_t* data, size_t size, bool upper, const char* separator) {
  static const char* lo = "0123456789abcdef";
  static const char* up = "0123456789ABCDEF";
  const char* digits = upper ? up : lo;
  std::string out;
  out.reserve(size * 3);
  for (size_t i = 0; i < size; ++i) {
    if (i && separator && *separator) out += separator;
    out.push_back(digits[data[i] >> 4]);
    out.push_back(digits[data[i] & 15]);
  }
  return out;
}

std::string hexdump(const uint8_t* data, size_t size, size_t baseOffset, size_t bytesPerLine) {
  std::string out;
  if (bytesPerLine == 0) bytesPerLine = 16;
  for (size_t off = 0; off < size; off += bytesPerLine) {
    out += strf("%08zx  ", baseOffset + off);
    for (size_t i = 0; i < bytesPerLine; ++i) {
      if (off + i < size)
        out += strf("%02x ", data[off + i]);
      else
        out += "   ";
      if (i == 7) out += " ";
    }
    out += " |";
    for (size_t i = 0; i < bytesPerLine && off + i < size; ++i) {
      unsigned char c = data[off + i];
      out.push_back(std::isprint(c) ? char(c) : '.');
    }
    out += "|\n";
  }
  return out;
}

bool parseHexOrDec(const std::string& text, int64_t* out) {
  std::string t = trim(text);
  if (t.empty()) return false;
  char* end = nullptr;
  long long v;
  if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X'))
    v = std::strtoll(t.c_str() + 2, &end, 16);
  else
    v = std::strtoll(t.c_str(), &end, 10);
  if (!end || *end != '\0') {
    // maybe bare hex like "1fff"
    v = std::strtoll(t.c_str(), &end, 16);
    if (!end || *end != '\0') return false;
  }
  if (out) *out = v;
  return true;
}

}  // namespace mats
