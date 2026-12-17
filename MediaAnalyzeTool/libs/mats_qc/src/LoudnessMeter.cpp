#include "mats/qc/LoudnessMeter.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>

namespace mats {
namespace qc {

namespace {
constexpr double kNegInf = -std::numeric_limits<double>::infinity();
constexpr double kPi = 3.14159265358979323846;
constexpr double kOffset = 0.691;

// FFmpeg channel mask bits
constexpr uint64_t kFL = 0x1, kFR = 0x2, kFC = 0x4, kLFE = 0x8, kBL = 0x10, kBR = 0x20, kFLC = 0x40, kFRC = 0x80, kBC = 0x100,
                   kSL = 0x200, kSR = 0x400, kLFE2 = 0x0000000800000000ULL;

double besselI0(double x) {
  double sum = 1.0, term = 1.0;
  const double y = x * x / 4.0;
  for (int k = 1; k < 60; ++k) {
    term *= y / (double(k) * double(k));
    sum += term;
    if (term < 1e-14 * sum) break;
  }
  return sum;
}

double jsonSafe(double v) { return std::isfinite(v) ? v : kNegInf; }
}  // namespace

LoudnessMeter::LoudnessMeter(const Options& opt)
    : opt_(opt),
      momentary_(kNegInf),
      shortTerm_(kNegInf),
      maxMomentary_(kNegInf),
      maxShortTerm_(kNegInf),
      momentarySeries_(opt.timeSeriesMaxSamples),
      shortTermSeries_(opt.timeSeriesMaxSamples) {
  if (opt_.hopSec <= 0) opt_.hopSec = 0.1;
  momentaryHops_ = std::max(1, int(std::lround(opt_.momentaryWindowSec / opt_.hopSec)));
  shortTermHops_ = std::max(1, int(std::lround(opt_.shortTermWindowSec / opt_.hopSec)));
}

LoudnessMeter::LoudnessMeter() : LoudnessMeter(Options()) {}

void LoudnessMeter::setOptions(const Options& opt) {
  opt_ = opt;
  if (opt_.hopSec <= 0) opt_.hopSec = 0.1;
  momentaryHops_ = std::max(1, int(std::lround(opt_.momentaryWindowSec / opt_.hopSec)));
  shortTermHops_ = std::max(1, int(std::lround(opt_.shortTermWindowSec / opt_.hopSec)));
  momentarySeries_ = TimeSeries(opt_.timeSeriesMaxSamples);
  shortTermSeries_ = TimeSeries(opt_.timeSeriesMaxSamples);
  reset();
}

void LoudnessMeter::reset() {
  sampleRate_ = channels_ = 0;
  layout_ = 0;
  weights_.clear();
  ch_.clear();
  hopSamples_ = hopFill_ = 0;
  recentHopPowers_.clear();
  momentaryPowers_.clear();
  shortTermPowers_.clear();
  momentary_ = shortTerm_ = maxMomentary_ = maxShortTerm_ = kNegInf;
  truePeakDb_.clear();
  samplePeakDb_.clear();
  momentarySeries_.clear();
  shortTermSeries_.clear();
  processedSamples_ = 0;
  startTime_ = 0.0;
  haveStart_ = false;
  fir_.clear();
}

double LoudnessMeter::powerToLufs(double p) { return p > 0.0 ? -kOffset + 10.0 * std::log10(p) : kNegInf; }
double LoudnessMeter::lufsToPower(double l) { return std::pow(10.0, (l + kOffset) / 10.0); }

LoudnessMeter::BiquadCoeffs LoudnessMeter::preFilterCoeffs(double fs) {
  // High shelf, derived from the 48 kHz reference (see header). Follows the analytical derivation used by
  // libebur128 / pyloudnorm so that the published 48 kHz coefficients are reproduced.
  const double f0 = 1681.974450955533;
  const double G = 3.999843853973347;
  const double Q = 0.7071752369554196;
  const double K = std::tan(kPi * f0 / fs);
  const double Vh = std::pow(10.0, G / 20.0);
  const double Vb = std::pow(Vh, 0.4996667741545416);
  const double a0 = 1.0 + K / Q + K * K;
  BiquadCoeffs c;
  c.b0 = (Vh + Vb * K / Q + K * K) / a0;
  c.b1 = 2.0 * (K * K - Vh) / a0;
  c.b2 = (Vh - Vb * K / Q + K * K) / a0;
  c.a1 = 2.0 * (K * K - 1.0) / a0;
  c.a2 = (1.0 - K / Q + K * K) / a0;
  return c;
}

LoudnessMeter::BiquadCoeffs LoudnessMeter::rlbFilterCoeffs(double fs) {
  const double f0 = 38.13547087602444;
  const double Q = 0.5003270373238773;
  const double K = std::tan(kPi * f0 / fs);
  const double a0 = 1.0 + K / Q + K * K;
  BiquadCoeffs c;
  // numerator kept as [1 -2 1] exactly like the published table (HF gain 1/a0 ~ +0.04 dB is part of the
  // reference response that the -0.691 dB offset was defined against).
  c.b0 = 1.0;
  c.b1 = -2.0;
  c.b2 = 1.0;
  c.a1 = 2.0 * (K * K - 1.0) / a0;
  c.a2 = (1.0 - K / Q + K * K) / a0;
  return c;
}

double LoudnessMeter::kWeightingGainDb(double freqHz, double fs) {
  const std::complex<double> z = std::polar(1.0, -2.0 * kPi * freqHz / fs);  // z^-1
  auto mag = [&](const BiquadCoeffs& c) {
    std::complex<double> num = c.b0 + c.b1 * z + c.b2 * z * z;
    std::complex<double> den = 1.0 + c.a1 * z + c.a2 * z * z;
    return std::abs(num / den);
  };
  const double m = mag(preFilterCoeffs(fs)) * mag(rlbFilterCoeffs(fs));
  return 20.0 * std::log10(m);
}

std::vector<double> LoudnessMeter::inferChannelWeights(int channels, uint64_t mask) {
  std::vector<double> w;
  if (channels <= 0) return w;
  // count bits in mask
  int bits = 0;
  for (uint64_t m = mask; m; m >>= 1) bits += int(m & 1);
  if (mask != 0 && bits == channels) {
    const bool hasSide = (mask & (kSL | kSR)) != 0;
    const bool hasBack = (mask & (kBL | kBR)) != 0;
    for (int bit = 0; bit < 64 && int(w.size()) < channels; ++bit) {
      const uint64_t b = uint64_t(1) << bit;
      if (!(mask & b)) continue;
      if (b == kLFE || b == kLFE2) w.push_back(0.0);
      else if (b == kSL || b == kSR) w.push_back(1.41);
      else if (b == kBL || b == kBR) w.push_back(hasSide && hasBack ? 1.0 : 1.41);  // 5.1: BL/BR are the ITU surrounds
      else w.push_back(1.0);
      (void)kFL; (void)kFR; (void)kFC; (void)kFLC; (void)kFRC; (void)kBC;
    }
    while (int(w.size()) < channels) w.push_back(1.0);
    return w;
  }
  switch (channels) {
    case 6:  // L R C LFE Ls Rs
      w = {1.0, 1.0, 1.0, 0.0, 1.41, 1.41};
      break;
    case 8:  // L R C LFE BL BR SL SR (7.1): back 1.0, side 1.41
      w = {1.0, 1.0, 1.0, 0.0, 1.0, 1.0, 1.41, 1.41};
      break;
    case 3:  // L R C
    case 4:  // quad / L R C BC
    case 5:  // L R C Ls Rs
      w.assign(size_t(channels), 1.0);
      if (channels == 5) {
        w[3] = 1.41;
        w[4] = 1.41;
      }
      break;
    case 7:  // L R C LFE BC SL SR
      w = {1.0, 1.0, 1.0, 0.0, 1.0, 1.41, 1.41};
      break;
    default:
      w.assign(size_t(channels), 1.0);
      break;
  }
  return w;
}

std::vector<double> LoudnessMeter::designInterpolationFir(int L, int tapsPerPhase) {
  std::vector<double> h;
  if (L < 1 || tapsPerPhase < 1) return h;
  const int N = L * tapsPerPhase;
  const double beta = 5.0;
  const double fc = 0.5 / double(L);  // cut-off at the input Nyquist (normalised to the output rate)
  const double i0b = besselI0(beta);
  h.resize(size_t(N));
  double sum = 0.0;
  for (int n = 0; n < N; ++n) {
    const double m = double(n) - double(N - 1) / 2.0;
    const double x = 2.0 * fc * m;
    const double sinc = (std::fabs(x) < 1e-12) ? 1.0 : std::sin(kPi * x) / (kPi * x);
    const double r = 2.0 * m / double(N - 1);
    const double win = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0b;
    h[size_t(n)] = 2.0 * fc * sinc * win;
    sum += h[size_t(n)];
  }
  for (double& v : h) v *= double(L) / sum;  // DC gain L (each phase ~ unity)
  return h;
}

void LoudnessMeter::configure(int sampleRate, int channels, uint64_t layout) {
  sampleRate_ = sampleRate;
  channels_ = channels;
  layout_ = layout;
  if (!opt_.channelWeights.empty()) {
    weights_ = opt_.channelWeights;
    weights_.resize(size_t(channels), 1.0);
  } else {
    weights_ = inferChannelWeights(channels, layout);
  }
  hopSamples_ = std::max<int64_t>(1, int64_t(std::llround(opt_.hopSec * sampleRate)));
  hopFill_ = 0;
  recentHopPowers_.clear();
  // true peak interpolation set-up
  oversampling_ = opt_.truePeakOversampling;
  if (oversampling_ <= 0) oversampling_ = sampleRate < 96000 ? 4 : (sampleRate < 192000 ? 2 : 1);
  tapsPerPhase_ = std::max(2, opt_.truePeakTapsPerPhase);
  fir_ = (opt_.truePeakEnabled && oversampling_ > 1) ? designInterpolationFir(oversampling_, tapsPerPhase_) : std::vector<double>();

  const BiquadCoeffs c1 = preFilterCoeffs(double(sampleRate));
  const BiquadCoeffs c2 = rlbFilterCoeffs(double(sampleRate));
  std::vector<ChannelState> fresh(static_cast<size_t>(channels));
  for (int c = 0; c < channels; ++c) {
    ChannelState& s = fresh[size_t(c)];
    s.stage1.c = c1;
    s.stage2.c = c2;
    s.history.assign(size_t(tapsPerPhase_), 0.0);
    if (c < int(ch_.size())) {  // keep peaks across a reconfiguration
      s.truePeak = ch_[size_t(c)].truePeak;
      s.samplePeak = ch_[size_t(c)].samplePeak;
    }
  }
  ch_ = std::move(fresh);
  truePeakDb_.resize(size_t(channels), kNegInf);
  samplePeakDb_.resize(size_t(channels), kNegInf);
}

void LoudnessMeter::process(const AudioFrame& frame) {
  if (frame.sampleRate <= 0 || frame.channels <= 0 || frame.nbSamples <= 0) return;
  if (frame.samples.size() < size_t(frame.nbSamples) * size_t(frame.channels)) return;
  if (frame.sampleRate != sampleRate_ || frame.channels != channels_ || (frame.channelLayout != 0 && frame.channelLayout != layout_))
    configure(frame.sampleRate, frame.channels, frame.channelLayout);
  if (!haveStart_) {
    startTime_ = frame.timeSec >= 0.0 ? frame.timeSec : 0.0;
    haveStart_ = true;
  }
  const int nch = channels_;
  const float* data = frame.samples.data();
  const bool tp = !fir_.empty();
  const int L = oversampling_;
  const int T = tapsPerPhase_;

  for (int i = 0; i < frame.nbSamples; ++i) {
    const float* smp = data + size_t(i) * size_t(nch);
    for (int c = 0; c < nch; ++c) {
      ChannelState& s = ch_[size_t(c)];
      const double x = smp[c];
      const double ax = std::fabs(x);
      if (ax > s.samplePeak) s.samplePeak = ax;
      // K weighting + power accumulation
      const double y = s.stage2.run(s.stage1.run(x));
      s.hopAcc += y * y;
      // true peak: polyphase interpolation
      if (tp) {
        s.history[s.histPos] = x;
        // compute L interpolated outputs: y_p = sum_k h[p + L*k] * x[n-k]
        for (int p = 0; p < L; ++p) {
          double acc = 0.0;
          size_t idx = s.histPos;
          for (int k = 0; k < T; ++k) {
            acc += fir_[size_t(p + L * k)] * s.history[idx];
            idx = (idx == 0) ? size_t(T - 1) : idx - 1;
          }
          const double aa = std::fabs(acc);
          if (aa > s.truePeak) s.truePeak = aa;
        }
        s.histPos = (s.histPos + 1 == size_t(T)) ? 0 : s.histPos + 1;
      } else if (ax > s.truePeak) {
        s.truePeak = ax;
      }
    }
    ++hopFill_;
    ++processedSamples_;
    if (hopFill_ >= hopSamples_) hopDone();
  }
  for (int c = 0; c < nch; ++c) {
    truePeakDb_[size_t(c)] = ch_[size_t(c)].truePeak > 0 ? 20.0 * std::log10(ch_[size_t(c)].truePeak) : kNegInf;
    samplePeakDb_[size_t(c)] = ch_[size_t(c)].samplePeak > 0 ? 20.0 * std::log10(ch_[size_t(c)].samplePeak) : kNegInf;
  }
}

void LoudnessMeter::hopDone() {
  double p = 0.0;
  for (size_t c = 0; c < ch_.size(); ++c) {
    const double ms = ch_[c].hopAcc / double(hopSamples_);
    ch_[c].hopAcc = 0.0;
    p += weights_[c] * ms;
  }
  hopFill_ = 0;
  recentHopPowers_.push_back(p);
  while (int(recentHopPowers_.size()) > shortTermHops_) recentHopPowers_.pop_front();
  const double t = startTime_ + double(processedSamples_) / double(sampleRate_);

  if (int(recentHopPowers_.size()) >= momentaryHops_) {
    double sum = 0.0;
    for (int k = 0; k < momentaryHops_; ++k) sum += recentHopPowers_[recentHopPowers_.size() - 1 - size_t(k)];
    const double pm = sum / momentaryHops_;
    momentaryPowers_.push_back(pm);
    momentary_ = powerToLufs(pm);
    if (momentary_ > maxMomentary_) maxMomentary_ = momentary_;
    momentarySeries_.push(t, std::isfinite(momentary_) ? momentary_ : -120.0);
  }
  if (int(recentHopPowers_.size()) >= shortTermHops_) {
    double sum = 0.0;
    for (double v : recentHopPowers_) sum += v;
    const double ps = sum / double(recentHopPowers_.size());
    shortTermPowers_.push_back(ps);
    shortTerm_ = powerToLufs(ps);
    if (shortTerm_ > maxShortTerm_) maxShortTerm_ = shortTerm_;
    shortTermSeries_.push(t, std::isfinite(shortTerm_) ? shortTerm_ : -120.0);
  }
}

double LoudnessMeter::relativeThreshold() const {
  const double pa = lufsToPower(opt_.absoluteGateLufs);
  double sum = 0.0;
  size_t n = 0;
  for (double p : momentaryPowers_)
    if (p > pa) {
      sum += p;
      ++n;
    }
  if (n == 0) return kNegInf;
  return powerToLufs(sum / double(n)) + opt_.relativeGateLu;
}

double LoudnessMeter::integrated() const {
  const double rel = relativeThreshold();
  if (!std::isfinite(rel)) return kNegInf;
  const double pa = lufsToPower(opt_.absoluteGateLufs);
  const double pr = lufsToPower(rel);
  double sum = 0.0;
  size_t n = 0;
  for (double p : momentaryPowers_)
    if (p > pa && p > pr) {
      sum += p;
      ++n;
    }
  if (n == 0) return kNegInf;
  return powerToLufs(sum / double(n));
}

double LoudnessMeter::loudnessRange() const {
  const double pa = lufsToPower(opt_.absoluteGateLufs);
  std::vector<double> gated;
  gated.reserve(shortTermPowers_.size());
  double sum = 0.0;
  for (double p : shortTermPowers_)
    if (p > pa) {
      gated.push_back(p);
      sum += p;
    }
  if (gated.empty()) return 0.0;
  const double rel = powerToLufs(sum / double(gated.size())) + opt_.lraRelativeGateLu;
  const double pr = lufsToPower(rel);
  std::vector<double> kept;
  kept.reserve(gated.size());
  for (double p : gated)
    if (p > pr) kept.push_back(p);
  if (kept.size() < 2) return 0.0;
  std::sort(kept.begin(), kept.end());
  const size_t n = kept.size();
  const size_t iLow = size_t(double(n - 1) * 0.10 + 0.5);
  const size_t iHigh = size_t(double(n - 1) * 0.95 + 0.5);
  return powerToLufs(kept[iHigh]) - powerToLufs(kept[iLow]);
}

double LoudnessMeter::truePeak() const {
  double m = kNegInf;
  for (double v : truePeakDb_) m = std::max(m, v);
  return m;
}

double LoudnessMeter::truePeakLinear(int channel) const {
  if (channel < 0 || channel >= int(ch_.size())) return 0.0;
  return ch_[size_t(channel)].truePeak;
}

double LoudnessMeter::samplePeak() const {
  double m = kNegInf;
  for (double v : samplePeakDb_) m = std::max(m, v);
  return m;
}

double LoudnessMeter::processedSec() const { return sampleRate_ > 0 ? double(processedSamples_) / sampleRate_ : 0.0; }

Json LoudnessMeter::toJson() const {
  Json j = Json::object();
  j["integratedLufs"] = jsonSafe(integrated());
  j["loudnessRangeLu"] = loudnessRange();
  j["momentaryLufs"] = jsonSafe(momentary_);
  j["shortTermLufs"] = jsonSafe(shortTerm_);
  j["maxMomentaryLufs"] = jsonSafe(maxMomentary_);
  j["maxShortTermLufs"] = jsonSafe(maxShortTerm_);
  j["truePeakDbtp"] = jsonSafe(truePeak());
  Json tp = Json::array();
  for (double v : truePeakDb_) tp.push_back(jsonSafe(v));
  j["truePeakPerChannelDbtp"] = tp;
  j["samplePeakDbfs"] = jsonSafe(samplePeak());
  Json sp = Json::array();
  for (double v : samplePeakDb_) sp.push_back(jsonSafe(v));
  j["samplePeakPerChannelDbfs"] = sp;
  j["relativeThresholdLufs"] = jsonSafe(relativeThreshold());
  j["sampleRate"] = sampleRate_;
  j["channels"] = channels_;
  Json w = Json::array();
  for (double v : weights_) w.push_back(v);
  j["channelWeights"] = w;
  j["durationSec"] = processedSec();
  j["gatingBlocks"] = static_cast<long long>(momentaryPowers_.size());
  j["truePeakOversampling"] = fir_.empty() ? 1 : oversampling_;
  return j;
}

LoudnessNormalization::Result LoudnessNormalization::suggest(double integratedLufs, double truePeakDbtp, double targetLufs,
                                                             double maxTruePeakDbtp) {
  Result r;
  if (!std::isfinite(integratedLufs) || !std::isfinite(targetLufs)) return r;
  r.valid = true;
  r.gainToTargetDb = targetLufs - integratedLufs;
  r.gainDb = r.gainToTargetDb;
  if (std::isfinite(truePeakDbtp) && std::isfinite(maxTruePeakDbtp) && truePeakDbtp + r.gainDb > maxTruePeakDbtp) {
    r.limiterNeeded = true;
    r.gainDb = maxTruePeakDbtp - truePeakDbtp;
  }
  r.resultingLufs = integratedLufs + r.gainDb;
  r.resultingTruePeakDbtp = std::isfinite(truePeakDbtp) ? truePeakDbtp + r.gainDb : kNegInf;
  return r;
}

}  // namespace qc
}  // namespace mats
