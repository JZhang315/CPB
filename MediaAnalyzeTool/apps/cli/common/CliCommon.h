// Small helpers shared by the MATS CLI tools (header-only). Depends on mats_core only.
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "mats/core/FileUtil.h"
#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace cli {

// Process exit codes used by all tools unless documented otherwise.
constexpr int kExitOk = 0;
constexpr int kExitError = 1;

// Configures mats logging for a console tool: warnings and errors go to stderr by default,
// --verbose shows info messages, --quiet only errors.
inline void setupLogging(bool verbose, bool quiet) {
  if (quiet) setLogLevel(LogLevel::Error);
  else if (verbose) setLogLevel(LogLevel::Info);
  else setLogLevel(LogLevel::Warning);
}

// Prints "<program>: error: <message>" to stderr and returns kExitError.
inline int fail(const char* program, const std::string& message) {
  std::fprintf(stderr, "%s: error: %s\n", program, message.c_str());
  return kExitError;
}

inline void warn(const char* program, const std::string& message) {
  std::fprintf(stderr, "%s: warning: %s\n", program, message.c_str());
}

// Writes text to a file, or to stdout when path is "-".
inline bool writeTextOutput(const std::string& path, const std::string& text) {
  if (path == "-") {
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fflush(stdout);
    return true;
  }
  return writeTextFile(path, text).ok();
}

// Parses "WxH" (also "W*H" / "WXH"). Returns false on malformed input.
inline bool parseSize(const std::string& s, int* w, int* h) {
  size_t x = s.find_first_of("xX*");
  if (x == std::string::npos || x == 0 || x + 1 >= s.size()) return false;
  char* end = nullptr;
  long a = std::strtol(s.c_str(), &end, 10);
  if (end != s.c_str() + x) return false;
  long b = std::strtol(s.c_str() + x + 1, &end, 10);
  if (*end != '\0' || a <= 0 || b <= 0 || a > 65536 || b > 65536) return false;
  *w = int(a);
  *h = int(b);
  return true;
}

// Parses a non-negative integer option value strictly (whole string must be a number).
inline bool parseNonNegative(const std::string& s, long long* out) {
  if (s.empty()) return false;
  char* end = nullptr;
  long long v = std::strtoll(s.c_str(), &end, 10);
  if (*end != '\0' || v < 0) return false;
  *out = v;
  return true;
}

// Fixed precision number, "inf"/"-inf" for infinities, "-" for NaN.
inline std::string fmtNumber(double v, int precision = 3) {
  if (std::isnan(v)) return "-";
  if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
  return strf("%.*f", precision, v);
}

}  // namespace cli
}  // namespace mats
