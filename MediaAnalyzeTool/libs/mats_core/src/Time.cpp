#include "mats/core/Time.h"

#include <chrono>
#include <cmath>
#include <ctime>

#include "mats/core/StringUtil.h"

namespace mats {

int64_t nowMonotonicNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
int64_t nowWallNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// Proleptic Gregorian UTC breakdown without the C runtime (H. Hinnant's civil_from_days). MSVC's
// gmtime_s rejects negative time_t (pre-1970, e.g. a corrupt DVB MJD) and leaves every tm field at -1;
// strftime then triggers the CRT invalid-parameter handler and aborts the process. This is total
// for any int64 seconds value in the range we can produce and gives identical results everywhere.
static void unixToTmUtc(int64_t secs, std::tm* out) {
  int64_t days = secs / 86400;
  int64_t rem = secs % 86400;
  if (rem < 0) { rem += 86400; --days; }
  const int64_t z = days + 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const int64_t doe = z - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  const int64_t mday = doy - (153 * mp + 2) / 5 + 1;
  const int64_t mon = mp < 10 ? mp + 3 : mp - 9;
  const int64_t year = yoe + era * 400 + (mon <= 2 ? 1 : 0);
  static const int kCumDays[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  *out = std::tm{};
  out->tm_year = int(year - 1900);
  out->tm_mon = int(mon - 1);
  out->tm_mday = int(mday);
  out->tm_hour = int(rem / 3600);
  out->tm_min = int((rem / 60) % 60);
  out->tm_sec = int(rem % 60);
  out->tm_yday = kCumDays[mon - 1] + int(mday) - 1 + (leap && mon > 2 ? 1 : 0);
  out->tm_wday = int(((days % 7) + 11) % 7);  // 1970-01-01 was a Thursday (4)
  out->tm_isdst = 0;
}

static void toTm(int64_t wallNs, bool utc, std::tm* out) {
  const int64_t secs = wallNs / kNsPerSec;
  if (utc) {
    unixToTmUtc(secs, out);
    return;
  }
  std::time_t t = std::time_t(secs);
#if defined(_WIN32)
  const bool ok = localtime_s(out, &t) == 0;
#else
  const bool ok = localtime_r(&t, out) != nullptr;
#endif
  if (!ok) unixToTmUtc(secs, out);  // never hand an invalid tm to strftime
}

std::string formatIso8601(int64_t wallNs, bool withMillis, bool utc) {
  std::tm tm{};
  toTm(wallNs, utc, &tm);
  char buf[64];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm);
  std::string s = buf;
  if (withMillis) s += strf(".%03d", int((wallNs / 1000000) % 1000));
  if (utc) s += "Z";
  else {
    std::strftime(buf, sizeof(buf), "%z", &tm);
    std::string z = buf;
    if (z.size() == 5) s += z.substr(0, 3) + ":" + z.substr(3);
  }
  return s;
}

std::string formatLocalTime(int64_t wallNs, const char* fmt) {
  std::tm tm{};
  toTm(wallNs, false, &tm);
  char buf[128];
  std::strftime(buf, sizeof(buf), fmt, &tm);
  return buf;
}

int64_t ptsDiff(int64_t a, int64_t b) {
  int64_t d = (a - b) & (kPtsWrap - 1);
  if (d >= kPtsWrap / 2) d -= kPtsWrap;
  return d;
}

int64_t pcrDiff(int64_t a, int64_t b) {
  int64_t d = a - b;
  // normalise into (-wrap/2, wrap/2]
  while (d > kPcrWrap / 2) d -= kPcrWrap;
  while (d <= -kPcrWrap / 2) d += kPcrWrap;
  return d;
}

std::string ptsToString(int64_t pts) {
  if (pts == kInvalidTimestamp) return "-";
  return formatHms(ptsToSeconds(pts), true);
}

std::string pcrToString(int64_t pcr) {
  if (pcr == kInvalidTimestamp) return "-";
  double sec = pcrToSeconds(pcr);
  int64_t total = int64_t(std::floor(sec));
  double frac = sec - double(total);
  return strf("%02d:%02d:%02d.%06d", int(total / 3600), int((total / 60) % 60), int(total % 60), int(frac * 1e6));
}

static bool bcd2(uint8_t b, int* out) {
  int hi = b >> 4, lo = b & 15;
  if (hi > 9 || lo > 9) return false;
  *out = hi * 10 + lo;
  return true;
}

bool mjdUtcToUnix(const uint8_t* d, int64_t* unixSeconds) {
  uint32_t mjd = (uint32_t(d[0]) << 8) | d[1];
  int hh, mm, ss;
  if (!bcd2(d[2], &hh) || !bcd2(d[3], &mm) || !bcd2(d[4], &ss)) return false;
  if (hh > 23 || mm > 59 || ss > 60) return false;
  // MJD epoch 1858-11-17; unix epoch is MJD 40587
  int64_t days = int64_t(mjd) - 40587;
  if (unixSeconds) *unixSeconds = days * 86400 + hh * 3600 + mm * 60 + ss;
  return true;
}

std::string mjdUtcToString(const uint8_t* d) {
  int64_t t;
  if (!mjdUtcToUnix(d, &t)) return "invalid";
  return formatUtcSeconds(t);
}

std::string formatUtcSeconds(int64_t unixSeconds) {
  std::tm tm{};
  unixToTmUtc(unixSeconds, &tm);
  return strf("%04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min,
              tm.tm_sec);
}

int bcdDurationToSeconds(const uint8_t* d) {
  int hh, mm, ss;
  if (!bcd2(d[0], &hh) || !bcd2(d[1], &mm) || !bcd2(d[2], &ss)) return -1;
  return hh * 3600 + mm * 60 + ss;
}

}  // namespace mats
