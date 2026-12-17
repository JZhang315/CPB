#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Json.h"
#include "mats/core/Stats.h"

namespace mats {
namespace qc {

// ITU-R BS.1770-4 / EBU R128 loudness meter.
//  - K-weighting: stage 1 high shelf + stage 2 RLB high pass, coefficients derived analytically for any
//    sample rate (pre-filter f0 = 1681.974450955533 Hz, G = 3.999843853973347 dB, Q = 0.7071752369554196;
//    RLB f0 = 38.13547087602444 Hz, Q = 0.5003270373238773). At 48 kHz they match the published table.
//  - Channel weights: 1.0 for L/R/C and back channels, 1.41 for Ls/Rs (surround/side), LFE excluded
//    (inferred from channel count or the FFmpeg-style channel mask in AudioFrame::channelLayout).
//  - Momentary (400 ms), short-term (3 s), both with 100 ms hop; integrated with absolute gate -70 LUFS and
//    relative gate -10 LU; loudness range per EBU Tech 3342 (short-term values, -70 LUFS absolute gate,
//    -20 LU relative gate, 10th..95th percentile).
//  - True peak (BS.1770-4 Annex 2): 4x oversampling (2x for >= 96 kHz) with a 48-tap polyphase FIR.
//    The FIR is a Kaiser (beta = 5) windowed sinc designed at construction (12 taps per phase, cut-off at the
//    input Nyquist): flat within +-0.02 dB to 15 kHz, -0.07 dB at 18 kHz, -0.7 dB at 20 kHz (48 kHz input),
//    images attenuated >= 40 dB above 30 kHz. Equivalent in quality to the filter tabulated in the Recommendation.
// All loudness values are in LUFS (= LKFS), -inf when not yet available.
class LoudnessMeter {
 public:
  struct Options {
    double hopSec = 0.1;
    double momentaryWindowSec = 0.4;
    double shortTermWindowSec = 3.0;
    double absoluteGateLufs = -70.0;
    double relativeGateLu = -10.0;
    double lraRelativeGateLu = -20.0;
    bool truePeakEnabled = true;
    int truePeakOversampling = 0;      // 0 = automatic (4x below 96 kHz, 2x below 192 kHz, else none)
    int truePeakTapsPerPhase = 12;     // 12 x 4 = 48 taps
    size_t timeSeriesMaxSamples = 100000;
    std::vector<double> channelWeights;  // override per channel (empty = infer from count / layout)
  };

  struct BiquadCoeffs {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  };

  LoudnessMeter();
  explicit LoudnessMeter(const Options& opt);
  const Options& options() const { return opt_; }
  void setOptions(const Options& opt);  // resets

  void process(const AudioFrame& frame);
  void reset();

  // Latest values
  double momentary() const { return momentary_; }
  double shortTerm() const { return shortTerm_; }
  double integrated() const;
  double loudnessRange() const;
  double maxMomentary() const { return maxMomentary_; }
  double maxShortTerm() const { return maxShortTerm_; }
  double truePeak() const;  // dBTP, max over channels
  const std::vector<double>& truePeakPerChannel() const { return truePeakDb_; }
  double truePeakLinear(int channel) const;
  double samplePeak() const;  // dBFS, max over channels
  const std::vector<double>& samplePeakPerChannel() const { return samplePeakDb_; }
  double relativeThreshold() const;  // gating threshold used for the integrated value (LUFS)
  size_t gatingBlockCount() const { return momentaryPowers_.size(); }
  double processedSec() const;
  int sampleRate() const { return sampleRate_; }
  int channels() const { return channels_; }
  const std::vector<double>& channelWeights() const { return weights_; }

  const TimeSeries& momentarySeries() const { return momentarySeries_; }
  const TimeSeries& shortTermSeries() const { return shortTermSeries_; }

  Json toJson() const;

  // Helpers (public for tests/tools)
  static BiquadCoeffs preFilterCoeffs(double sampleRate);   // stage 1 high shelf
  static BiquadCoeffs rlbFilterCoeffs(double sampleRate);   // stage 2 high pass
  static double kWeightingGainDb(double freqHz, double sampleRate);
  static std::vector<double> inferChannelWeights(int channels, uint64_t channelLayoutMask);
  static std::vector<double> designInterpolationFir(int oversampling, int tapsPerPhase);  // prototype low-pass, gain = oversampling

 private:
  struct Biquad {
    BiquadCoeffs c;
    double z1 = 0, z2 = 0;
    inline double run(double x) {
      double y = c.b0 * x + z1;
      z1 = c.b1 * x - c.a1 * y + z2;
      z2 = c.b2 * x - c.a2 * y;
      return y;
    }
    void clear() { z1 = z2 = 0; }
  };
  struct ChannelState {
    Biquad stage1, stage2;
    double hopAcc = 0.0;
    std::vector<double> history;  // true-peak FIR history (circular)
    size_t histPos = 0;
    double truePeak = 0.0;
    double samplePeak = 0.0;
  };
  void configure(int sampleRate, int channels, uint64_t layout);
  void hopDone();
  static double powerToLufs(double p);
  static double lufsToPower(double l);

  Options opt_;
  int sampleRate_ = 0;
  int channels_ = 0;
  uint64_t layout_ = 0;
  std::vector<double> weights_;
  std::vector<ChannelState> ch_;
  int64_t hopSamples_ = 0;
  int64_t hopFill_ = 0;
  int momentaryHops_ = 4;
  int shortTermHops_ = 30;
  std::deque<double> recentHopPowers_;   // weighted sum over channels, last shortTermHops_
  std::vector<double> momentaryPowers_;  // one per hop once 400 ms are available (gating blocks)
  std::vector<double> shortTermPowers_;
  double momentary_;
  double shortTerm_;
  double maxMomentary_;
  double maxShortTerm_;
  std::vector<double> truePeakDb_;
  std::vector<double> samplePeakDb_;
  TimeSeries momentarySeries_;
  TimeSeries shortTermSeries_;
  int64_t processedSamples_ = 0;
  double startTime_ = 0.0;
  bool haveStart_ = false;
  // true peak interpolation
  int oversampling_ = 1;
  int tapsPerPhase_ = 12;
  std::vector<double> fir_;  // prototype, length oversampling_*tapsPerPhase_
};

// Suggests a gain to reach a target loudness, taking the true-peak ceiling into account.
struct LoudnessNormalization {
  struct Result {
    bool valid = false;
    double gainDb = 0.0;              // gain to apply
    double resultingLufs = 0.0;       // loudness after applying gainDb
    double resultingTruePeakDbtp = 0.0;
    bool limiterNeeded = false;       // true when the full gain would exceed the true-peak ceiling (gain was reduced)
    double gainToTargetDb = 0.0;      // the unconstrained gain
  };
  static Result suggest(double integratedLufs, double truePeakDbtp, double targetLufs, double maxTruePeakDbtp = 1e9);
};

}  // namespace qc
}  // namespace mats
