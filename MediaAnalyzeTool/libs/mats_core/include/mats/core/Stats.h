#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <vector>

namespace mats {

// Online min/max/mean/variance.
class RunningStats {
 public:
  void add(double x) {
    ++n_;
    if (x < min_) min_ = x;
    if (x > max_) max_ = x;
    double delta = x - mean_;
    mean_ += delta / double(n_);
    m2_ += delta * (x - mean_);
    last_ = x;
  }
  void reset() { *this = RunningStats(); }
  uint64_t count() const { return n_; }
  double min() const { return n_ ? min_ : 0.0; }
  double max() const { return n_ ? max_ : 0.0; }
  double mean() const { return mean_; }
  double variance() const { return n_ > 1 ? m2_ / double(n_ - 1) : 0.0; }
  double stddev() const { return std::sqrt(variance()); }
  double last() const { return last_; }

 private:
  uint64_t n_ = 0;
  double min_ = std::numeric_limits<double>::infinity();
  double max_ = -std::numeric_limits<double>::infinity();
  double mean_ = 0, m2_ = 0, last_ = 0;
};

// Time series of (time, value) samples bounded by count and/or time span. Used for plots.
struct TimeSample {
  double t;  // seconds
  double v;
};

class TimeSeries {
 public:
  explicit TimeSeries(size_t maxSamples = 100000, double maxSpanSec = 0) : maxSamples_(maxSamples), maxSpan_(maxSpanSec) {}
  void push(double t, double v) {
    samples_.push_back({t, v});
    while (maxSamples_ && samples_.size() > maxSamples_) samples_.pop_front();
    if (maxSpan_ > 0)
      while (!samples_.empty() && t - samples_.front().t > maxSpan_) samples_.pop_front();
  }
  const std::deque<TimeSample>& samples() const { return samples_; }
  size_t size() const { return samples_.size(); }
  bool empty() const { return samples_.empty(); }
  void clear() { samples_.clear(); }
  double minValue() const {
    double m = std::numeric_limits<double>::infinity();
    for (auto& s : samples_) m = std::min(m, s.v);
    return m;
  }
  double maxValue() const {
    double m = -std::numeric_limits<double>::infinity();
    for (auto& s : samples_) m = std::max(m, s.v);
    return m;
  }
  std::vector<TimeSample> toVector() const { return std::vector<TimeSample>(samples_.begin(), samples_.end()); }

 private:
  std::deque<TimeSample> samples_;
  size_t maxSamples_;
  double maxSpan_;
};

// Sliding window rate counter (bits or packets per second over window).
class RateCounter {
 public:
  explicit RateCounter(double windowSec = 1.0) : window_(windowSec) {}
  void add(double t, double amount) {
    events_.push_back({t, amount});
    total_ += amount;
    trim(t);
  }
  double rate(double now) {
    trim(now);
    if (events_.empty()) return 0.0;
    double span = now - events_.front().t;
    if (span < window_) span = window_;
    return total_ / span;
  }
  void clear() { events_.clear(); total_ = 0; }

 private:
  void trim(double now) {
    while (!events_.empty() && now - events_.front().t > window_) {
      total_ -= events_.front().v;
      events_.pop_front();
    }
  }
  std::deque<TimeSample> events_;
  double total_ = 0;
  double window_;
};

// Histogram with fixed bins.
class Histogram {
 public:
  Histogram(double lo, double hi, int bins) : lo_(lo), hi_(hi), counts_(size_t(bins), 0) {}
  void add(double x) {
    if (counts_.empty()) return;
    double f = (x - lo_) / (hi_ - lo_);
    int b = int(f * double(counts_.size()));
    if (b < 0) b = 0;
    if (b >= int(counts_.size())) b = int(counts_.size()) - 1;
    ++counts_[size_t(b)];
    ++total_;
  }
  const std::vector<uint64_t>& counts() const { return counts_; }
  uint64_t total() const { return total_; }
  double binLow(int i) const { return lo_ + (hi_ - lo_) * double(i) / double(counts_.size()); }
  double binHigh(int i) const { return binLow(i + 1); }

 private:
  double lo_, hi_;
  std::vector<uint64_t> counts_;
  uint64_t total_ = 0;
};

}  // namespace mats
