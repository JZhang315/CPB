#pragma once
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "mats/core/StringUtil.h"

namespace mats {

// Streaming CSV writer (RFC 4180 quoting).
class CsvWriter {
 public:
  explicit CsvWriter(std::ostream& out, char separator = ',') : out_(out), sep_(separator) {}
  void row(const std::vector<std::string>& fields) {
    for (size_t i = 0; i < fields.size(); ++i) {
      if (i) out_ << sep_;
      out_ << csvEscape(fields[i]);
    }
    out_ << "\r\n";
  }
  CsvWriter& field(const std::string& f) {
    if (!first_) out_ << sep_;
    out_ << csvEscape(f);
    first_ = false;
    return *this;
  }
  CsvWriter& field(double v, int precision = 6) {
    std::ostringstream ss;
    ss.precision(precision);
    ss << std::fixed << v;
    return field(ss.str());
  }
  CsvWriter& field(int64_t v) { return field(std::to_string(v)); }
  CsvWriter& field(int v) { return field(std::to_string(v)); }
  void endRow() {
    out_ << "\r\n";
    first_ = true;
  }

 private:
  std::ostream& out_;
  char sep_;
  bool first_ = true;
};

// Parses a CSV text into rows of fields.
std::vector<std::vector<std::string>> parseCsv(const std::string& text, char separator = ',');

}  // namespace mats
