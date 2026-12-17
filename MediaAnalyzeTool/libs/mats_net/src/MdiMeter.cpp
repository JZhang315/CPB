#include "mats/net/MdiMeter.h"

#include <algorithm>
#include <cmath>

#include "mats/core/StringUtil.h"

namespace mats {
namespace net {

// ---------------------------------------------------------------- TsCcTracker

int TsCcTracker::tsPacketSizeFor(size_t size) {
  if (size == 0) return 0;
  if (size % 188 == 0) return 188;
  if (size % 204 == 0) return 204;
  if (size % 192 == 0) return 192;
  return 0;
}

void TsCcTracker::reset() {
  packetSize_ = 0;
  lastCc_.clear();
  packets_ = ccErrors_ = lost_ = 0;
}

TsCcTracker::Result TsCcTracker::feed(const uint8_t* data, size_t size) {
  Result r;
  if (!data || size == 0) return r;
  int ps = packetSize_;
  if (ps == 0 || size % size_t(ps) != 0) {
    ps = tsPacketSizeFor(size);
    if (ps == 0) return r;
    packetSize_ = ps;
  }
  if (lastCc_.empty()) lastCc_.assign(8192, int8_t(-1));
  size_t off = 0;
  // 192 byte packets may carry a 4 byte timestamp before the sync byte
  if (ps == 192 && data[0] != 0x47 && size >= 5 && data[4] == 0x47) off = 4;
  for (size_t pos = 0; pos + size_t(ps) <= size; pos += size_t(ps)) {
    const uint8_t* p = data + pos + off;
    if (p[0] != 0x47) continue;
    ++r.packets;
    int pid = ((p[1] & 0x1F) << 8) | p[2];
    if (pid == 0x1FFF) continue;
    int afc = (p[3] >> 4) & 3;
    int cc = p[3] & 0x0F;
    bool hasPayload = (afc & 1) != 0;
    bool discontinuity = false;
    if ((afc & 2) && p[4] > 0 && (p[5] & 0x80)) discontinuity = true;
    int last = lastCc_[size_t(pid)];
    if (last >= 0 && !discontinuity) {
      if (!hasPayload) {
        // adaptation-only packets must not increment cc
        if (cc != last) {
          ++r.ccErrors;
          lastCc_[size_t(pid)] = int8_t(cc);
        }
        continue;
      }
      int expected = (last + 1) & 0x0F;
      if (cc != expected) {
        if (cc == last) {
          // one duplicate packet is legal (same cc, repeated); treated as OK
        } else {
          ++r.ccErrors;
          int gap = (cc - expected) & 0x0F;
          r.lostEstimate += gap;
        }
      }
    }
    lastCc_[size_t(pid)] = int8_t(cc);
  }
  packets_ += uint64_t(r.packets);
  ccErrors_ += uint64_t(r.ccErrors);
  lost_ += uint64_t(r.lostEstimate);
  return r;
}

// ---------------------------------------------------------------- MdiMeter

MdiMeter::MdiMeter() : MdiMeter(Config()) {}

MdiMeter::MdiMeter(const Config& config)
    : config_(config), dfSeries_(config.historySamples), mlrSeries_(config.historySamples) {
  if (config_.intervalSec <= 0) config_.intervalSec = 1.0;
}

void MdiMeter::reset() {
  stats_ = MdiStats();
  dfSeries_.clear();
  mlrSeries_.clear();
  arrivals_.clear();
  firstNs_ = -1;
  intervalStartNs_ = -1;
  intervalBytes_ = 0;
  intervalLost_ = 0;
  pendingLost_ = 0;
  dfSum_ = mlrSum_ = 0;
  dfHighActive_ = false;
}

void MdiMeter::addLoss(int lostPackets) {
  if (lostPackets <= 0) return;
  if (intervalStartNs_ < 0) pendingLost_ += uint64_t(lostPackets);
  else intervalLost_ += uint64_t(lostPackets);
}

bool MdiMeter::addPacket(int64_t arrivalNs, size_t bytes, int lostPackets) {
  bool closed = false;
  stats_.active = true;
  if (firstNs_ < 0) {
    firstNs_ = arrivalNs;
    intervalStartNs_ = arrivalNs;
    intervalLost_ += pendingLost_;
    pendingLost_ = 0;
  }
  int64_t intervalNs = int64_t(config_.intervalSec * 1e9);
  // close intervals crossed by this arrival (possibly several when nothing arrived for a while)
  while (arrivalNs - intervalStartNs_ >= intervalNs) {
    closeInterval(intervalStartNs_ + intervalNs);
    closed = true;
  }
  if (lostPackets > 0) intervalLost_ += uint64_t(lostPackets);
  arrivals_.push_back(Arrival{arrivalNs, bytes});
  intervalBytes_ += bytes;
  return closed;
}

bool MdiMeter::flush(int64_t nowNs) {
  if (intervalStartNs_ < 0 || arrivals_.empty()) return false;
  closeInterval(nowNs > intervalStartNs_ ? nowNs : intervalStartNs_ + 1);
  return true;
}

void MdiMeter::closeInterval(int64_t endNs) {
  double durationSec = double(endNs - intervalStartNs_) / 1e9;
  if (durationSec <= 0) durationSec = config_.intervalSec;
  double rateBps = config_.nominalBitrate > 0 ? config_.nominalBitrate : double(intervalBytes_) * 8.0 / durationSec;
  double df = 0;
  if (rateBps > 0 && !arrivals_.empty()) {
    // RFC 4445 section 4.1: a virtual buffer receives every packet and is drained at the media rate MR from the
    // first arrival of the interval on:
    //   VB(i,pre)  = sum(S(j), j < i) - MR * (T(i) - T(0))
    //   VB(i,post) = VB(i,pre) + S(i)
    //   DF = (max(VB(i,post)) - min(VB(i,pre))) / MR
    // The buffer level is relative (it may become negative); no clamping, so a stream slower than the nominal
    // rate shows a growing DF exactly as specified.
    const double bytesPerNs = rateBps / 8.0 / 1e9;
    const int64_t t0 = arrivals_.front().t;
    double received = 0;  // bytes received before packet i
    double vbMinPre = 0, vbMaxPost = 0;
    bool first = true;
    for (const Arrival& a : arrivals_) {
      double pre = received - double(a.t - t0) * bytesPerNs;
      double post = pre + double(a.bytes);
      if (first) {
        vbMinPre = pre;
        vbMaxPost = post;
        first = false;
      } else {
        vbMinPre = std::min(vbMinPre, pre);
        vbMaxPost = std::max(vbMaxPost, post);
      }
      received += double(a.bytes);
    }
    df = (vbMaxPost - vbMinPre) * 8.0 / rateBps * 1000.0;  // ms
  }
  double mlr = double(intervalLost_) / durationSec * config_.intervalSec;  // lost packets per interval
  ++stats_.intervals;
  stats_.dfMs = df;
  stats_.mlr = mlr;
  stats_.dfMaxMs = std::max(stats_.dfMaxMs, df);
  stats_.mlrMax = std::max(stats_.mlrMax, mlr);
  dfSum_ += df;
  mlrSum_ += mlr;
  stats_.dfAvgMs = dfSum_ / double(stats_.intervals);
  stats_.mlrAvg = mlrSum_ / double(stats_.intervals);
  stats_.lostPacketsTotal += intervalLost_;
  stats_.mediaRateBps = rateBps;
  double t = double(endNs - firstNs_) / 1e9;
  dfSeries_.push(t, df);
  mlrSeries_.push(t, mlr);

  if (emitter_) {
    if (config_.dfWarningMs > 0) {
      if (df > config_.dfWarningMs && !dfHighActive_) {
        dfHighActive_ = true;
        Json d = Json::object();
        d["dfMs"] = df;
        d["thresholdMs"] = config_.dfWarningMs;
        d["mediaRate"] = rateBps;
        emitter_->emit(Severity::Warning, "mdi_df_high",
                       strf("MDI Delay Factor %.1f ms exceeds %.1f ms", df, config_.dfWarningMs), -1, INT64_MIN, d);
      } else if (df <= config_.dfWarningMs * 0.8 && dfHighActive_) {
        dfHighActive_ = false;
        Json d = Json::object();
        d["dfMs"] = df;
        emitter_->emit(Severity::Info, "mdi_df_normal", strf("MDI Delay Factor back to %.1f ms", df), -1, INT64_MIN, d);
      }
    }
    if (intervalLost_ > 0) {
      Json d = Json::object();
      d["lostPackets"] = static_cast<long long>(intervalLost_);
      d["mlr"] = mlr;
      emitter_->emit(Severity::Error, "mdi_mlr", strf("MDI Media Loss Rate %.0f TS packets lost in interval", mlr), -1,
                     INT64_MIN, d);
    }
  }

  // next interval
  intervalStartNs_ = endNs;
  arrivals_.clear();
  intervalBytes_ = 0;
  intervalLost_ = 0;
}

}  // namespace net
}  // namespace mats
