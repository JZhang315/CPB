#include "mats/st2110/Audio30.h"

#include <algorithm>
#include <cmath>

#include "mats/core/StringUtil.h"

namespace mats {
namespace st2110 {

namespace {
double toDb(double linear, double scale) {
  if (linear <= 0) return kSilenceDbfs;
  return std::max(kSilenceDbfs, scale * std::log10(linear));
}
}  // namespace

Json AudioStats::toJson() const {
  Json j = Json::object();
  j["format"] = format.toJson();
  j["formatFromSdp"] = formatFromSdp;
  j["packets"] = packets;
  j["samplesPerChannel"] = samplesPerChannel;
  j["samplesPerPacket"] = samplesPerPacket;
  j["measuredPtimeMs"] = measuredPtimeMs;
  Json pi = Json::object();
  pi["min"] = packetIntervalNs.min();
  pi["avg"] = packetIntervalNs.mean();
  pi["max"] = packetIntervalNs.max();
  j["packetIntervalNs"] = pi;
  j["sizeErrors"] = sizeErrors;
  j["tsDiscontinuities"] = tsDiscontinuities;
  if (format.encoding == "AM824") j["note"] = "AM824: 24-bit sample field decoded as PCM; label bits not decoded (partial)";
  Json lv = Json::array();
  for (const auto& l : levels) {
    Json c = Json::object();
    c["peakDbfs"] = l.peakDbfs;
    c["rmsDbfs"] = l.rmsDbfs;
    c["peakHoldDbfs"] = l.peakHoldDbfs;
    lv.push_back(c);
  }
  j["levels"] = lv;
  return j;
}

AudioAnalyzer::AudioAnalyzer(double levelWindowMs) : windowMs_(levelWindowMs) {}

void AudioAnalyzer::setFormat(const AudioFormat& f) {
  st_.format = f;
  st_.formatFromSdp = f.source == "sdp";
  int ch = std::max(0, f.channels);
  st_.levels.assign(size_t(ch), AudioChannelLevel());
  sumSq_.assign(size_t(ch), 0.0);
  peak_.assign(size_t(ch), 0.0);
  windowSamples_ = std::max<int64_t>(1, int64_t(double(f.sampleRate) * windowMs_ / 1000.0));
  inWindow_ = 0;
  if (f.sampleRate > 0 && f.ptimeMs > 0) st_.samplesPerPacket = int(std::lround(f.sampleRate * f.ptimeMs / 1000.0));
}

void AudioAnalyzer::resetCounters() {
  st_.packets = 0;
  st_.samplesPerChannel = 0;
  st_.sizeErrors = 0;
  st_.tsDiscontinuities = 0;
  st_.packetIntervalNs.reset();
  for (auto& l : st_.levels) l.peakHoldDbfs = kSilenceDbfs;
}

void AudioAnalyzer::flush() {
  if (inWindow_ > 0) publishWindow();
}

void AudioAnalyzer::publishWindow() {
  for (size_t c = 0; c < st_.levels.size(); ++c) {
    AudioChannelLevel& l = st_.levels[c];
    l.peakDbfs = toDb(peak_[c], 20.0);
    l.rmsDbfs = toDb(inWindow_ > 0 ? sumSq_[c] / double(inWindow_) : 0.0, 10.0);
    l.peakHoldDbfs = std::max(l.peakHoldDbfs, l.peakDbfs);
    sumSq_[c] = 0;
    peak_[c] = 0;
  }
  inWindow_ = 0;
}

void AudioAnalyzer::onPacket(const PacketView& p, const RtpHeader& h) {
  ++st_.packets;
  int64_t t = p.timestampNs;
  int ch = st_.format.channels;
  int bps = st_.format.bytesPerSample();
  if (ch <= 0) return;
  size_t frameBytes = size_t(ch) * size_t(bps);
  size_t n = h.payloadSize;
  const uint8_t* d = p.payload + h.headerSize;
  if (n % frameBytes != 0) {
    ++st_.sizeErrors;
    if (events_) events_->emit(Severity::Warning, "audio_size_error", strf("payload of %zu bytes is not a multiple of %zu", n, frameBytes), t);
  }
  int frames = int(n / frameBytes);
  if (haveLast_) {
    st_.packetIntervalNs.add(double(t - lastArrival_));
    st_.measuredPtimeMs = st_.packetIntervalNs.mean() / 1e6;
    int64_t seqStep = seqDiff(h.sequence, lastSeq_, 16);
    if (seqStep > 0) {
      int64_t expected = int64_t(st_.samplesPerPacket > 0 ? st_.samplesPerPacket : frames) * seqStep;
      int64_t actual = int64_t(int32_t(h.timestamp - lastTs_));
      if (actual != expected) {
        ++st_.tsDiscontinuities;
        if (events_)
          events_->emit(Severity::Warning, "audio_ts_discontinuity",
                        strf("RTP timestamp step %lld, expected %lld", (long long)actual, (long long)expected), t);
      }
    }
  }
  if (st_.samplesPerPacket <= 0) st_.samplesPerPacket = frames;
  haveLast_ = true;
  lastTs_ = h.timestamp;
  lastSeq_ = h.sequence;
  lastArrival_ = t;

  const bool am824 = st_.format.encoding == "AM824";
  for (int f = 0; f < frames; ++f) {
    for (int c = 0; c < ch; ++c) {
      const uint8_t* s = d + size_t(f) * frameBytes + size_t(c) * size_t(bps);
      double v;
      if (bps == 2) {
        v = double(int16_t(uint16_t((s[0] << 8) | s[1]))) / 32768.0;
      } else {
        const uint8_t* a = am824 ? s + 1 : s;
        int32_t x = (int32_t(a[0]) << 16) | (int32_t(a[1]) << 8) | int32_t(a[2]);
        if (x & 0x800000) x -= 0x1000000;
        v = double(x) / 8388608.0;
      }
      double a2 = std::fabs(v);
      if (a2 > peak_[size_t(c)]) peak_[size_t(c)] = a2;
      sumSq_[size_t(c)] += v * v;
    }
    ++st_.samplesPerChannel;
    if (++inWindow_ >= windowSamples_) publishWindow();
  }
}

}  // namespace st2110
}  // namespace mats
