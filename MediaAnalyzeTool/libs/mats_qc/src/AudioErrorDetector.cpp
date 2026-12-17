#include "mats/qc/AudioErrorDetector.h"

#include <algorithm>
#include <cmath>

#include "mats/core/StringUtil.h"

namespace mats {
namespace qc {

namespace {
double toDb(double ms) { return ms > 1e-30 ? 10.0 * std::log10(ms) : -200.0; }
}  // namespace

AudioErrorDetector::AudioErrorDetector(const Options& opt) : opt_(opt), emitter_(nullptr, "", "Audio") {}

AudioErrorDetector::AudioErrorDetector() : AudioErrorDetector(Options()) {}

void AudioErrorDetector::setOptions(const Options& opt) {
  opt_ = opt;
  if (opt_.analysisBlockSec <= 0) opt_.analysisBlockSec = 0.1;
  if (opt_.dropoutBlockSec <= 0) opt_.dropoutBlockSec = 0.005;
  if (opt_.clipMinRun < 1) opt_.clipMinRun = 1;
}

void AudioErrorDetector::setEventSink(EventSink* sink, const std::string& source) {
  emitter_.setSink(sink);
  if (!source.empty()) emitter_.setSource(source);
}

void AudioErrorDetector::reset() {
  Options o = opt_;
  EventEmitter e = emitter_;
  *this = AudioErrorDetector(o);
  emitter_ = e;
}

void AudioErrorDetector::process(const AudioFrame& frame) {
  if (frame.sampleRate <= 0 || frame.channels <= 0 || frame.nbSamples <= 0) return;
  if (frame.samples.size() < size_t(frame.nbSamples) * size_t(frame.channels)) return;
  const bool reconfig = frame.sampleRate != sampleRate_ || frame.channels != channels_;
  if (reconfig) {
    sampleRate_ = frame.sampleRate;
    channels_ = frame.channels;
    blockSamples_ = std::max<int64_t>(1, int64_t(std::llround(opt_.analysisBlockSec * sampleRate_)));
    dropBlockSamples_ = std::max<int64_t>(1, int64_t(std::llround(opt_.dropoutBlockSec * sampleRate_)));
    blockFill_ = dropBlockFill_ = 0;
    sum_.assign(size_t(channels_), 0.0);
    sumSq_.assign(size_t(channels_), 0.0);
    sumLR_ = 0.0;
    dcSum_.assign(size_t(channels_), 0.0);
    dcSamples_ = 0;
    clipRun_.assign(size_t(channels_), 0);
    dropBlockPeak_ = 0.0;
  }
  // timing
  double frameTime = frame.timeSec;
  if (frameTime < 0.0 && frame.pts != INT64_MIN && opt_.ptsTimeBaseHz > 0) frameTime = double(frame.pts) / opt_.ptsTimeBaseHz;
  const double frameDur = double(frame.nbSamples) / sampleRate_;
  if (!clockValid_) {
    nextTime_ = frameTime >= 0.0 ? frameTime : 0.0;
    blockStart_ = dcStart_ = dropBlockStart_ = nextTime_;
    clockValid_ = true;
  }
  if (frameTime >= 0.0) {
    if (haveLastEnd_) {
      const double delta = frameTime - lastEnd_;
      if (delta > opt_.gapToleranceSec) {
        ++gaps_;
        gapSec_ += delta;
        if (opt_.emitEvents) {
          Json d = Json::object();
          d["expected"] = lastEnd_;
          d["actual"] = frameTime;
          d["gapSec"] = delta;
          emitter_.emit(Severity::Warning, "audio_gap", strf("audio timestamp gap of %.1f ms at %s", delta * 1000.0, formatHms(frameTime).c_str()),
                        -1, int64_t(frameTime * 1e9), d);
        }
      } else if (delta < -opt_.gapToleranceSec) {
        ++overlaps_;
        if (opt_.emitEvents) {
          Json d = Json::object();
          d["expected"] = lastEnd_;
          d["actual"] = frameTime;
          d["overlapSec"] = -delta;
          emitter_.emit(Severity::Warning, "audio_overlap",
                        strf("audio timestamp overlap of %.1f ms at %s", -delta * 1000.0, formatHms(frameTime).c_str()), -1,
                        int64_t(frameTime * 1e9), d);
        }
      }
    }
    lastEnd_ = frameTime + frameDur;
    haveLastEnd_ = true;
  } else if (haveLastEnd_) {
    lastEnd_ += frameDur;
  }

  const int ch = channels_;
  const float* s = frame.samples.data();
  const double invSr = 1.0 / sampleRate_;
  for (int i = 0; i < frame.nbSamples; ++i) {
    const float* p = s + size_t(i) * size_t(ch);
    double framePeak = 0.0;
    for (int c = 0; c < ch; ++c) {
      const double v = p[c];
      const double av = std::fabs(v);
      framePeak = std::max(framePeak, av);
      sum_[size_t(c)] += v;
      sumSq_[size_t(c)] += v * v;
      dcSum_[size_t(c)] += v;
      // clipping runs
      int64_t& run = clipRun_[size_t(c)];
      if (av >= opt_.clipThreshold) {
        ++run;
        if (run == opt_.clipMinRun) {
          ++clip_.runs;
          clip_.clippedSamples += run;
          clipInBlock_ = true;
        } else if (run > opt_.clipMinRun) {
          ++clip_.clippedSamples;
        }
        if (run > clip_.maxRun) clip_.maxRun = run;
      } else {
        run = 0;
      }
    }
    if (ch >= 2) sumLR_ += double(p[0]) * double(p[1]);
    ++dcSamples_;
    ++blockFill_;
    // dropout sub-blocks
    dropBlockPeak_ = std::max(dropBlockPeak_, framePeak);
    ++dropBlockFill_;
    if (dropBlockFill_ >= dropBlockSamples_) {
      const double end = dropBlockStart_ + double(dropBlockSamples_) * invSr;
      dropoutBlockDone(dropBlockStart_, end, dropBlockPeak_);
      dropBlockStart_ = end;
      dropBlockFill_ = 0;
      dropBlockPeak_ = 0.0;
    }
    if (blockFill_ >= blockSamples_) {
      const double end = blockStart_ + double(blockSamples_) * invSr;
      blockDone(blockStart_, end);
      blockStart_ = end;
      blockFill_ = 0;
      std::fill(sum_.begin(), sum_.end(), 0.0);
      std::fill(sumSq_.begin(), sumSq_.end(), 0.0);
      sumLR_ = 0.0;
    }
  }
  clip_.totalDurationSec = double(clip_.clippedSamples) * invSr;
  processedSec_ += frameDur;
  nextTime_ = blockStart_ + double(blockFill_) * invSr;
}

void AudioErrorDetector::updateSustain(Sustain& s, bool cond, double measure, double blockStart, double blockEnd, double sustainSec,
                                       std::vector<Segment>& segs, const char* code, Severity sev, const char* what, const char* unit) {
  if (cond) {
    if (!s.active) {
      s.active = true;
      s.reported = false;
      s.start = blockStart;
      s.measureSum = 0.0;
      s.blocks = 0;
    }
    s.measureSum += measure;
    ++s.blocks;
    if (!s.reported && blockEnd - s.start >= sustainSec - 1e-9) {
      s.reported = true;
      if (opt_.emitEvents) {
        Json d = Json::object();
        d["start"] = s.start;
        d["measure"] = measure;
        emitter_.emit(sev, code, strf("%s detected at %s (%.2f %s)", what, formatHms(s.start).c_str(), measure, unit), -1,
                      int64_t(s.start * 1e9), d);
      }
    }
  } else if (s.active) {
    closeSustain(s, blockStart, segs, code, what);
  }
}

void AudioErrorDetector::closeSustain(Sustain& s, double endSec, std::vector<Segment>& segs, const char* code, const char* what) {
  (void)code;
  (void)what;
  if (!s.active) return;
  s.active = false;
  if (s.reported) {
    Segment seg;
    seg.startSec = s.start;
    seg.endSec = endSec;
    seg.measure = s.blocks > 0 ? s.measureSum / double(s.blocks) : 0.0;
    segs.push_back(seg);
  }
  s.reported = false;
  s.start = -1.0;
}

void AudioErrorDetector::blockDone(double blockStart, double blockEnd) {
  const double n = double(blockSamples_);
  // clipping segments: blocks that contained a clipping run
  updateSustain(clipSustain_, clipInBlock_, double(clip_.maxRun), blockStart, blockEnd, 0.0, clipSegments_, "audio_clipping",
                Severity::Warning, "clipping", "samples max run");
  clipInBlock_ = false;

  // levels
  std::vector<double> levelDb(static_cast<size_t>(channels_));
  for (int c = 0; c < channels_; ++c) levelDb[size_t(c)] = toDb(sumSq_[size_t(c)] / n);

  if (channels_ >= 2) {
    const double l = levelDb[0], r = levelDb[1];
    const bool loudEnough = std::max(l, r) > opt_.imbalanceMinLevelDbfs;
    const double diff = std::fabs(l - r);
    updateSustain(imbalance_, loudEnough && diff > opt_.imbalanceDb, diff, blockStart, blockEnd, opt_.imbalanceSustainSec,
                  imbalanceSegments_, "audio_channel_imbalance", Severity::Warning, "channel imbalance", "dB");
    // normalised cross correlation
    const double el = sumSq_[0], er = sumSq_[1];
    double corr = 0.0;
    if (el > 1e-20 && er > 1e-20) corr = sumLR_ / std::sqrt(el * er);
    lastCorr_ = corr;
    const bool bothAudible = std::min(l, r) > opt_.monoMinLevelDbfs;
    updateSustain(phase_, bothAudible && corr < opt_.phaseCorrThreshold, corr, blockStart, blockEnd, opt_.phaseSustainSec, phaseSegments_,
                  "audio_phase_inverted", Severity::Warning, "phase inversion between L and R", "correlation");
    const bool mono = bothAudible && corr > opt_.monoCorrThreshold && diff < opt_.monoLevelDiffDb;
    updateSustain(mono_, mono, corr, blockStart, blockEnd, opt_.monoSustainSec, monoSegments_, "audio_mono", Severity::Info,
                  "mono content (L = R)", "correlation");
    monoActive_ = mono_.active && mono_.reported;
  }

  // DC offset over 1 s
  if (double(dcSamples_) / sampleRate_ >= opt_.dcBlockSec - 1e-9) {
    double maxOff = 0.0;
    for (int c = 0; c < channels_; ++c) maxOff = std::max(maxOff, std::fabs(dcSum_[size_t(c)] / double(dcSamples_)));
    maxDc_ = std::max(maxDc_, maxOff);
    updateSustain(dcSustain_, maxOff > opt_.dcOffsetThreshold, maxOff, dcStart_, blockEnd, 0.0, dcSegments_, "audio_dc_offset",
                  Severity::Warning, "DC offset", "FS");
    std::fill(dcSum_.begin(), dcSum_.end(), 0.0);
    dcSamples_ = 0;
    dcStart_ = blockEnd;
  }
}

void AudioErrorDetector::dropoutBlockDone(double blockStart, double blockEnd, double peak) {
  const double thr = std::pow(10.0, opt_.dropoutThresholdDbfs / 20.0);
  const double ctx = std::pow(10.0, opt_.dropoutContextDbfs / 20.0);
  const bool silent = peak < thr;
  if (silent) {
    if (!inDrop_) {
      inDrop_ = true;
      dropStart_ = blockStart;
      dropContextOk_ = prevDropBlockPeak_ > ctx;
    }
  } else if (inDrop_) {
    inDrop_ = false;
    const double dur = blockStart - dropStart_;
    if (dropContextOk_ && dur >= opt_.dropoutMinSec - 1e-9 && dur < opt_.dropoutMaxSec) {
      Segment seg;
      seg.startSec = dropStart_;
      seg.endSec = blockStart;
      seg.measure = dur;
      dropouts_.push_back(seg);
      if (opt_.emitEvents) {
        Json d = Json::object();
        d["start"] = seg.startSec;
        d["end"] = seg.endSec;
        d["duration"] = dur;
        emitter_.emit(Severity::Warning, "audio_dropout", strf("audio dropout of %.1f ms at %s", dur * 1000.0, formatHms(dropStart_).c_str()), -1,
                      int64_t(dropStart_ * 1e9), d);
      }
    }
  }
  (void)blockEnd;
  prevDropBlockPeak_ = peak;
}

void AudioErrorDetector::finish() {
  const double end = nextTime_;
  closeSustain(clipSustain_, end, clipSegments_, "audio_clipping", "clipping");
  closeSustain(imbalance_, end, imbalanceSegments_, "audio_channel_imbalance", "imbalance");
  closeSustain(phase_, end, phaseSegments_, "audio_phase_inverted", "phase");
  closeSustain(mono_, end, monoSegments_, "audio_mono", "mono");
  closeSustain(dcSustain_, end, dcSegments_, "audio_dc_offset", "dc");
  inDrop_ = false;
}

Json AudioErrorDetector::toJson() const {
  Json j = Json::object();
  Json c = Json::object();
  c["runs"] = static_cast<long long>(clip_.runs);
  c["clippedSamples"] = static_cast<long long>(clip_.clippedSamples);
  c["maxRun"] = static_cast<long long>(clip_.maxRun);
  c["totalDurationSec"] = clip_.totalDurationSec;
  c["segments"] = segmentsToJson(clipSegments_);
  j["clipping"] = c;
  j["dcOffset"] = Json::object().set("max", maxDc_).set("segments", segmentsToJson(dcSegments_));
  j["channelImbalance"] = segmentsToJson(imbalanceSegments_);
  j["phaseInverted"] = segmentsToJson(phaseSegments_);
  j["mono"] = segmentsToJson(monoSegments_);
  j["dropouts"] = segmentsToJson(dropouts_);
  j["gaps"] = static_cast<long long>(gaps_);
  j["overlaps"] = static_cast<long long>(overlaps_);
  j["totalGapSec"] = gapSec_;
  j["lastCorrelation"] = lastCorr_;
  j["processedSec"] = processedSec_;
  return j;
}

}  // namespace qc
}  // namespace mats
