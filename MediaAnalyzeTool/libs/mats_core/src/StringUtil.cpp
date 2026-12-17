#include "mats/core/StringUtil.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace mats {

std::string vstrf(const char* fmt, va_list args) {
  va_list copy;
  va_copy(copy, args);
  char small[512];
  int n = vsnprintf(small, sizeof(small), fmt, copy);
  va_end(copy);
  if (n < 0) return std::string();
  if (size_t(n) < sizeof(small)) return std::string(small, size_t(n));
  std::string out(size_t(n) + 1, '\0');
  vsnprintf(&out[0], out.size(), fmt, args);
  out.resize(size_t(n));
  return out;
}

std::string strf(const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  std::string s = vstrf(fmt, args);
  va_end(args);
  return s;
}

std::vector<std::string> split(const std::string& s, char delim, bool keepEmpty) {
  std::vector<std::string> out;
  size_t start = 0;
  while (true) {
    size_t pos = s.find(delim, start);
    std::string part = s.substr(start, pos == std::string::npos ? std::string::npos : pos - start);
    if (keepEmpty || !part.empty()) out.push_back(part);
    if (pos == std::string::npos) break;
    start = pos + 1;
  }
  return out;
}

std::string join(const std::vector<std::string>& parts, const std::string& sep) {
  std::string out;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i) out += sep;
    out += parts[i];
  }
  return out;
}

std::string trim(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::string toLower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return s;
}
std::string toUpper(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  return s;
}
bool startsWith(const std::string& s, const std::string& prefix) {
  return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}
bool endsWith(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
bool iequals(const std::string& a, const std::string& b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}
std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
  if (from.empty()) return s;
  size_t pos = 0;
  while ((pos = s.find(from, pos)) != std::string::npos) {
    s.replace(pos, from.size(), to);
    pos += to.size();
  }
  return s;
}

std::string humanBitrate(double bps) {
  if (bps < 0) bps = 0;
  if (bps >= 1e9) return strf("%.3f Gbit/s", bps / 1e9);
  if (bps >= 1e6) return strf("%.3f Mbit/s", bps / 1e6);
  if (bps >= 1e3) return strf("%.1f kbit/s", bps / 1e3);
  return strf("%.0f bit/s", bps);
}

std::string humanBytes(uint64_t bytes) {
  const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
  double v = double(bytes);
  int u = 0;
  while (v >= 1024.0 && u < 4) {
    v /= 1024.0;
    ++u;
  }
  return u == 0 ? strf("%llu B", static_cast<unsigned long long>(bytes)) : strf("%.2f %s", v, units[u]);
}

std::string formatHms(double seconds, bool withMillis) {
  bool neg = seconds < 0;
  if (neg) seconds = -seconds;
  int64_t total = int64_t(std::floor(seconds));
  int ms = int(std::lround((seconds - double(total)) * 1000.0));
  if (ms >= 1000) {
    ms -= 1000;
    ++total;
  }
  int h = int(total / 3600), m = int((total / 60) % 60), s = int(total % 60);
  std::string out = withMillis ? strf("%02d:%02d:%02d.%03d", h, m, s, ms) : strf("%02d:%02d:%02d", h, m, s);
  return neg ? "-" + out : out;
}

std::string csvEscape(const std::string& f) {
  bool needs = f.find_first_of(",\"\r\n;") != std::string::npos;
  if (!needs) return f;
  std::string out = "\"";
  for (char c : f) {
    if (c == '"') out += "\"\"";
    else out.push_back(c);
  }
  out += "\"";
  return out;
}

std::string jsonEscape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) out += strf("\\u%04x", c);
        else out.push_back(char(c));
    }
  }
  return out;
}

static void appendUtf8(std::string& out, uint32_t cp) {
  if (cp < 0x80) out.push_back(char(cp));
  else if (cp < 0x800) {
    out.push_back(char(0xC0 | (cp >> 6)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(char(0xE0 | (cp >> 12)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(char(0xF0 | (cp >> 18)));
    out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  }
}

// ISO 6937 (default DVB table) -> Unicode for the 0xA0..0xFF range (non-combining part); combining diacritics
// 0xC1..0xCF are approximated by dropping the accent (keeps the base letter).
static uint32_t iso6937ToUnicode(uint8_t c) {
  static const uint16_t table[0x60] = {
      0x00A0, 0x00A1, 0x00A2, 0x00A3, 0x0000, 0x00A5, 0x0000, 0x00A7, 0x00A4, 0x2018, 0x201C, 0x00AB, 0x2190, 0x2191, 0x2192, 0x2193,
      0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00D7, 0x00B5, 0x00B6, 0x00B7, 0x00F7, 0x2019, 0x201D, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x00BF,
      0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
      0x2015, 0x00B9, 0x00AE, 0x00A9, 0x2122, 0x266A, 0x00AC, 0x00A6, 0x0000, 0x0000, 0x0000, 0x0000, 0x215B, 0x215C, 0x215D, 0x215E,
      0x2126, 0x00C6, 0x0110, 0x00AA, 0x0126, 0x0000, 0x0132, 0x013F, 0x0141, 0x00D8, 0x0152, 0x00BA, 0x00DE, 0x0166, 0x014A, 0x0149,
      0x0138, 0x00E6, 0x0111, 0x00F0, 0x0127, 0x0131, 0x0133, 0x0140, 0x0142, 0x00F8, 0x0153, 0x00DF, 0x00FE, 0x0167, 0x014B, 0x00AD};
  if (c < 0xA0) return c;
  uint32_t u = table[c - 0xA0];
  return u ? u : 0xFFFD;
}

std::string dvbTextToUtf8(const uint8_t* data, size_t size) {
  std::string out;
  if (!data || size == 0) return out;
  size_t i = 0;
  enum { ISO6937, LATIN_N, UTF8, UCS2, GB2312, BIG5, UTF16 } enc = ISO6937;
  int latinTable = 0;  // ISO 8859-N
  uint8_t first = data[0];
  if (first >= 0x20) {
    enc = ISO6937;
  } else {
    i = 1;
    if (first >= 0x01 && first <= 0x0B) {
      enc = LATIN_N;
      latinTable = first + 4;  // 0x01 -> 8859-5 ... 0x0B -> 8859-15
    } else if (first == 0x10 && size >= 3) {
      enc = LATIN_N;
      latinTable = data[2];
      i = 3;
    } else if (first == 0x11) enc = UCS2;
    else if (first == 0x13) enc = GB2312;
    else if (first == 0x14) enc = BIG5;
    else if (first == 0x15) enc = UTF8;
    else if (first == 0x1F && size >= 2) {
      enc = UTF8;  // encoding_type_id (Freesat/other) - treat as UTF-8 best effort
      i = 2;
    } else enc = ISO6937;
  }
  for (; i < size; ++i) {
    uint8_t c = data[i];
    if (enc == UTF8) {
      out.push_back(char(c));
      continue;
    }
    if (enc == UCS2 || enc == UTF16) {
      if (i + 1 < size) {
        uint32_t cp = (uint32_t(c) << 8) | data[i + 1];
        ++i;
        if (cp == 0xE086 || cp == 0xE087) continue;  // emphasis on/off
        appendUtf8(out, cp);
      }
      continue;
    }
    if (enc == GB2312 || enc == BIG5) {
      // unsupported multibyte tables: emit replacement for high bytes
      if (c >= 0x80) {
        if (i + 1 < size) ++i;
        appendUtf8(out, 0xFFFD);
      } else out.push_back(char(c));
      continue;
    }
    // single byte encodings
    if (c < 0x20) {
      if (c == 0x0A) out.push_back('\n');  // CR/LF in DVB
      continue;
    }
    if (c >= 0x80 && c <= 0x9F) {
      // control codes: 0x86 emphasis on, 0x87 emphasis off, 0x8A CR/LF
      if (c == 0x8A) out.push_back('\n');
      continue;
    }
    if (c < 0x80) {
      out.push_back(char(c));
      continue;
    }
    if (enc == LATIN_N) {
      if (latinTable == 1 || latinTable == 9 || latinTable == 15) {
        // Latin-1 / Latin-9 are close enough for most practical cases (mapping 8859-15 specials)
        uint32_t cp = c;
        if (latinTable == 15) {
          switch (c) {
            case 0xA4: cp = 0x20AC; break;
            case 0xA6: cp = 0x0160; break;
            case 0xA8: cp = 0x0161; break;
            case 0xB4: cp = 0x017D; break;
            case 0xB8: cp = 0x017E; break;
            case 0xBC: cp = 0x0152; break;
            case 0xBD: cp = 0x0153; break;
            case 0xBE: cp = 0x0178; break;
            default: break;
          }
        }
        appendUtf8(out, cp);
      } else if (latinTable == 5) {  // Cyrillic
        appendUtf8(out, c == 0xA0 ? 0xA0 : (c >= 0xA1 ? 0x0401 + (c - 0xA1) : c));
      } else if (latinTable == 7) {  // Greek
        appendUtf8(out, c >= 0xB4 ? 0x0384 + (c - 0xB4) : c);
      } else {
        appendUtf8(out, c);  // approximate
      }
      continue;
    }
    // ISO 6937
    if (c >= 0xC1 && c <= 0xCF) {
      // combining diacritical mark followed by base letter: emit base letter with best-effort precomposition
      if (i + 1 < size) {
        uint8_t base = data[i + 1];
        ++i;
        uint32_t cp = base;
        // handle common precomposed cases
        struct M { uint8_t acc; char base; uint16_t cp; };
        static const M m[] = {
            {0xC1, 'A', 0xC0}, {0xC1, 'E', 0xC8}, {0xC1, 'I', 0xCC}, {0xC1, 'O', 0xD2}, {0xC1, 'U', 0xD9},
            {0xC1, 'a', 0xE0}, {0xC1, 'e', 0xE8}, {0xC1, 'i', 0xEC}, {0xC1, 'o', 0xF2}, {0xC1, 'u', 0xF9},
            {0xC2, 'A', 0xC1}, {0xC2, 'E', 0xC9}, {0xC2, 'I', 0xCD}, {0xC2, 'O', 0xD3}, {0xC2, 'U', 0xDA}, {0xC2, 'Y', 0xDD},
            {0xC2, 'a', 0xE1}, {0xC2, 'e', 0xE9}, {0xC2, 'i', 0xED}, {0xC2, 'o', 0xF3}, {0xC2, 'u', 0xFA}, {0xC2, 'y', 0xFD},
            {0xC3, 'A', 0xC2}, {0xC3, 'E', 0xCA}, {0xC3, 'I', 0xCE}, {0xC3, 'O', 0xD4}, {0xC3, 'U', 0xDB},
            {0xC3, 'a', 0xE2}, {0xC3, 'e', 0xEA}, {0xC3, 'i', 0xEE}, {0xC3, 'o', 0xF4}, {0xC3, 'u', 0xFB},
            {0xC4, 'A', 0xC3}, {0xC4, 'N', 0xD1}, {0xC4, 'O', 0xD5}, {0xC4, 'a', 0xE3}, {0xC4, 'n', 0xF1}, {0xC4, 'o', 0xF5},
            {0xC8, 'A', 0xC4}, {0xC8, 'E', 0xCB}, {0xC8, 'I', 0xCF}, {0xC8, 'O', 0xD6}, {0xC8, 'U', 0xDC},
            {0xC8, 'a', 0xE4}, {0xC8, 'e', 0xEB}, {0xC8, 'i', 0xEF}, {0xC8, 'o', 0xF6}, {0xC8, 'u', 0xFC}, {0xC8, 'y', 0xFF},
            {0xCA, 'A', 0xC5}, {0xCA, 'a', 0xE5}, {0xCB, 'C', 0xC7}, {0xCB, 'c', 0xE7},
            {0xCF, 'C', 0x10C}, {0xCF, 'c', 0x10D}, {0xCF, 'S', 0x160}, {0xCF, 's', 0x161}, {0xCF, 'Z', 0x17D}, {0xCF, 'z', 0x17E},
            {0xCF, 'E', 0x11A}, {0xCF, 'e', 0x11B}, {0xCF, 'R', 0x158}, {0xCF, 'r', 0x159}, {0xCF, 'N', 0x147}, {0xCF, 'n', 0x148},
            {0xC2, 'C', 0x106}, {0xC2, 'c', 0x107}, {0xC2, 'S', 0x15A}, {0xC2, 's', 0x15B}, {0xC2, 'Z', 0x179}, {0xC2, 'z', 0x17A},
            {0xC2, 'N', 0x143}, {0xC2, 'n', 0x144}, {0xC2, 'L', 0x139}, {0xC2, 'l', 0x13A}, {0xC2, 'R', 0x154}, {0xC2, 'r', 0x155},
            {0xCE, 'A', 0x104}, {0xCE, 'a', 0x105}, {0xCE, 'E', 0x118}, {0xCE, 'e', 0x119},
            {0xC7, 'Z', 0x17B}, {0xC7, 'z', 0x17C}, {0xCD, 'O', 0x150}, {0xCD, 'o', 0x151}, {0xCD, 'U', 0x170}, {0xCD, 'u', 0x171},
        };
        for (const auto& e : m)
          if (e.acc == c && e.base == char(base)) {
            cp = e.cp;
            break;
          }
        appendUtf8(out, cp);
      }
      continue;
    }
    appendUtf8(out, iso6937ToUnicode(c));
  }
  return out;
}

std::string fourcc(uint32_t v) {
  std::string s;
  for (int shift = 24; shift >= 0; shift -= 8) {
    unsigned char c = (v >> shift) & 0xFF;
    s.push_back(std::isprint(c) ? char(c) : '.');
  }
  return s;
}

}  // namespace mats
