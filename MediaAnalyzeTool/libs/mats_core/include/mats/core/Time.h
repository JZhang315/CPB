#pragma once
#include <cstdint>
#include <string>

namespace mats {

constexpr int64_t kNsPerSec = 1000000000LL;
constexpr int64_t kPtsClockHz = 90000;              // PTS/DTS/PCR-base clock
constexpr int64_t kPcrClockHz = 27000000;           // PCR full clock (base*300+ext)
constexpr int64_t kPtsWrap = (int64_t(1) << 33);    // 33-bit PTS/DTS/PCR-base wrap
constexpr int64_t kPcrWrap = kPtsWrap * 300;        // 27 MHz PCR wrap
constexpr int64_t kInvalidTimestamp = INT64_MIN;

int64_t nowMonotonicNs();  // steady clock
int64_t nowWallNs();       // system clock since epoch
std::string formatIso8601(int64_t wallNs, bool withMillis = true, bool utc = false);
std::string formatLocalTime(int64_t wallNs, const char* fmt = "%Y-%m-%d %H:%M:%S");

// Signed wrap-aware difference a-b for 33-bit 90 kHz timestamps.
int64_t ptsDiff(int64_t a, int64_t b);
// Signed wrap-aware difference a-b for 27 MHz PCR values (42 bit equivalent).
int64_t pcrDiff(int64_t a, int64_t b);
inline double ptsToSeconds(int64_t pts) { return double(pts) / double(kPtsClockHz); }
inline double pcrToSeconds(int64_t pcr) { return double(pcr) / double(kPcrClockHz); }
inline int64_t pcrToPts(int64_t pcr) { return pcr / 300; }
// "hh:mm:ss.mmm" from 90 kHz value.
std::string ptsToString(int64_t pts);
// "hh:mm:ss.uuuuuu" from 27 MHz.
std::string pcrToString(int64_t pcr);

// MJD/UTC (EN 300 468 Annex C) -> unix time; returns false if invalid BCD.
bool mjdUtcToUnix(const uint8_t* data5, int64_t* unixSeconds);
std::string mjdUtcToString(const uint8_t* data5);  // "YYYY-MM-DD HH:MM:SS"
// Unix seconds -> UTC "YYYY-MM-DD HH:MM:SS". Pure computation (no gmtime): safe for any value,
// including pre-1970 times from corrupt input, and identical on all platforms.
std::string formatUtcSeconds(int64_t unixSeconds);
// BCD encoded "HHMMSS" 3 bytes -> seconds; returns -1 on invalid BCD.
int bcdDurationToSeconds(const uint8_t* data3);

// Simple stopwatch.
class Stopwatch {
 public:
  Stopwatch() : start_(nowMonotonicNs()) {}
  void reset() { start_ = nowMonotonicNs(); }
  int64_t elapsedNs() const { return nowMonotonicNs() - start_; }
  double elapsedMs() const { return double(elapsedNs()) / 1e6; }
  double elapsedSec() const { return double(elapsedNs()) / 1e9; }

 private:
  int64_t start_;
};

}  // namespace mats
