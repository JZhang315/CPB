#include "mats/ts/TimingSeries.h"

#include <algorithm>

#include "mats/core/Time.h"

namespace mats {
namespace ts {

const char* offsetSeriesTypeName(OffsetSeriesType t) {
  switch (t) {
    case OffsetSeriesType::Pcr: return "pcr";
    case OffsetSeriesType::PcrAccuracy: return "pcr_accuracy_ns";
    case OffsetSeriesType::PcrInterval: return "pcr_interval_ms";
    case OffsetSeriesType::Pts: return "pts";
    case OffsetSeriesType::Dts: return "dts";
    case OffsetSeriesType::PtsMinusPcr: return "pts_minus_pcr_ms";
    case OffsetSeriesType::DtsMinusPcr: return "dts_minus_pcr_ms";
    case OffsetSeriesType::PtsDelta: return "pts_delta_ms";
    case OffsetSeriesType::DtsDelta: return "dts_delta_ms";
    case OffsetSeriesType::Bitrate: return "bitrate_bps";
  }
  return "?";
}

void OffsetSeries::push(int64_t offset, int64_t packetIndex, double value) {
  if (skip_ > 0) {
    --skip_;
    return;
  }
  OffsetSample x;
  x.offset = offset;
  x.packetIndex = packetIndex;
  x.value = value;
  s_.push_back(x);
  skip_ = stride_ - 1;
  if (s_.size() > max_) {
    size_t w = 0;
    for (size_t r = 0; r < s_.size(); r += 2) s_[w++] = s_[r];
    s_.resize(w);
    stride_ *= 2;
    skip_ = stride_ - 1;
  }
}

std::vector<OffsetSample> decimateMinMax(const std::vector<OffsetSample>& in, size_t buckets, int64_t from, int64_t to) {
  std::vector<OffsetSample> out;
  if (in.empty() || buckets == 0) return out;
  // samples are expected in (roughly) offset order; work on a sorted copy of the range
  std::vector<OffsetSample> v;
  v.reserve(in.size());
  for (auto& s : in)
    if (s.offset >= from && s.offset <= to) v.push_back(s);
  if (v.empty()) return out;
  std::stable_sort(v.begin(), v.end(), [](const OffsetSample& a, const OffsetSample& b) { return a.offset < b.offset; });
  if (v.size() <= buckets * 2) return v;
  const int64_t lo = v.front().offset, hi = v.back().offset;
  const double width = double(hi - lo + 1) / double(buckets);
  size_t i = 0;
  for (size_t b = 0; b < buckets && i < v.size(); ++b) {
    const int64_t end = (b + 1 == buckets) ? hi + 1 : lo + int64_t(width * double(b + 1));
    size_t mn = SIZE_MAX, mx = SIZE_MAX;
    for (; i < v.size() && v[i].offset < end; ++i) {
      if (mn == SIZE_MAX || v[i].value < v[mn].value) mn = i;
      if (mx == SIZE_MAX || v[i].value > v[mx].value) mx = i;
    }
    if (mn == SIZE_MAX) continue;
    if (mn == mx) {
      out.push_back(v[mn]);
    } else {
      out.push_back(v[std::min(mn, mx)]);
      out.push_back(v[std::max(mn, mx)]);
    }
  }
  return out;
}

namespace {
// unwraps 33-bit timestamps in arrival order
std::vector<OffsetSample> unwrap(const std::vector<OffsetSample>& in) {
  std::vector<OffsetSample> v = in;
  int64_t prev = 0, acc = 0;
  bool first = true;
  for (auto& s : v) {
    const int64_t raw = int64_t(s.value);
    if (first) {
      acc = raw;
      first = false;
    } else {
      acc += ptsDiff(raw, prev);
    }
    prev = raw;
    s.value = double(acc);
  }
  return v;
}
}  // namespace

std::vector<OffsetSample> presentationOrderDeltas(const std::vector<OffsetSample>& pts) {
  std::vector<OffsetSample> v = unwrap(pts);
  std::stable_sort(v.begin(), v.end(), [](const OffsetSample& a, const OffsetSample& b) { return a.value < b.value; });
  std::vector<OffsetSample> out;
  if (v.size() < 2) return out;
  out.reserve(v.size() - 1);
  for (size_t i = 1; i < v.size(); ++i) {
    OffsetSample s = v[i];
    s.value = (v[i].value - v[i - 1].value) / 90.0;
    out.push_back(s);
  }
  std::stable_sort(out.begin(), out.end(), [](const OffsetSample& a, const OffsetSample& b) { return a.offset < b.offset; });
  return out;
}

std::vector<OffsetSample> decodeOrderDeltas(const std::vector<OffsetSample>& ts) {
  std::vector<OffsetSample> v = unwrap(ts);
  std::vector<OffsetSample> out;
  if (v.size() < 2) return out;
  out.reserve(v.size() - 1);
  for (size_t i = 1; i < v.size(); ++i) {
    OffsetSample s = v[i];
    s.value = (v[i].value - v[i - 1].value) / 90.0;
    out.push_back(s);
  }
  return out;
}

Json offsetSamplesToJson(const std::vector<OffsetSample>& samples) {
  Json arr = Json::array();
  for (auto& s : samples) arr.push_back(Json::array({Json(double(s.offset)), Json(double(s.packetIndex)), Json(s.value)}));
  return arr;
}

}  // namespace ts
}  // namespace mats
