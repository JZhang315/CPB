#pragma once
#include <cstdarg>
#include <cstdint>
#include <string>
#include <vector>

namespace mats {

// printf style formatting into std::string.
std::string strf(const char* fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;
std::string vstrf(const char* fmt, va_list args);

std::vector<std::string> split(const std::string& s, char delim, bool keepEmpty = false);
std::string join(const std::vector<std::string>& parts, const std::string& sep);
std::string trim(const std::string& s);
std::string toLower(std::string s);
std::string toUpper(std::string s);
bool startsWith(const std::string& s, const std::string& prefix);
bool endsWith(const std::string& s, const std::string& suffix);
bool iequals(const std::string& a, const std::string& b);
std::string replaceAll(std::string s, const std::string& from, const std::string& to);

// "1.23 Mbit/s", "12.3 kbit/s"
std::string humanBitrate(double bitsPerSecond);
// "1.23 MiB"
std::string humanBytes(uint64_t bytes);
// "01:02:03.456"
std::string formatHms(double seconds, bool withMillis = true);
// Escape for CSV field (quotes when needed).
std::string csvEscape(const std::string& field);
// Escape for JSON string content (without surrounding quotes).
std::string jsonEscape(const std::string& s);
// Convert a DVB text string (EN 300 468 Annex A: character table selection byte) to UTF-8.
std::string dvbTextToUtf8(const uint8_t* data, size_t size);
// Printable ASCII of a 4CC (ISOBMFF/RIFF).
std::string fourcc(uint32_t v);

}  // namespace mats
