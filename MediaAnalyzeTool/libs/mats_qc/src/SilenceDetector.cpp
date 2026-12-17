#include "mats/qc/SilenceDetector.h"

#include <algorithm>
#include <cmath>

#include "mats/core/StringUtil.h"

namespace mats {
namespace qc {

namespace {
double toDbfs(double meanSquare) { return meanSquare > 1e-30 ? 10.0 * std::log10(meanSquare) : -200.0; }
}  // namespace

SilenceDetector::SilenceDetector(const Options& opt) : opt_(opt), emitter_(nullptr, "", "Audio") {}

SilenceDetector::SilenceDetector() : SilenceDetector(Options()) {}

void SilenceDetector::setOptions(const Options& opt) {
  opt_ = opt;
  if (opt_.blockSec <= 0.0) opt_.blockSec = 0.1;
}

void SilenceDetector::setEventSink(EventSink* sink, const std::string& source) {
  emitter_.setSink(sink);
  if (!source.empty()) emitter_.setSource(source);
}

void SilenceDetector::reset() {
  sampleRate_ = channels_ = 0;
  blockSamples_ = blockFill_ = 0;
  sumSq_.clear();
  allZero_.clear();
  blockStart_ = nextTime_ = 0.0;
  clockValid_ = false;
  inSilence_ = runReported_ = false;
  runStart_ = -1.0;
  runLevelSum_ = 0.0;
  runBlocks_ = 0;
  lastLevelDbfs_ = -200.0;
  lastLevels_.clear();
  lastBlockEnd_ = -1.0;
  processedSec_ = 0.0;
  segments_.clear();
}

void SilenceDetector::process(const AudioFrame& frame) {
  if (frame.sampleRate <= 0 || frame.channels <= 0 || frame.nbSamples <= 0) return;
  if (frame.samples.size() < size_t(frame.nbSamples) * size_t(frame.channels)) return;
  if (frame.sampleRate != sampleRate_ || frame.channels != channels_) {
    // format change: flush partial block and restart accumulation
    sampleRate_ = frame.sampleRate;
    channels_ = frame.channels;
    blockSamples_ = std::max<int64_t>(1, int64_t(std::llround(opt_.blockSec * sampleRate_)));
    blockFill_ = 0;
    sumSq_.assign(size_t(channels_), 0.0);
    allZero_.assign(size_t(channels_), true);
  }
  // establish the clock: prefer timestamps, fall back to running sample count
  double frameTime = frame.timeSec;
  if (frameTime < 0.0 && frame.pts != INT64_MIN && sampleRate_ > 0 && !clockValid_) frameTime = -1.0;
  if (!clockValid_) {
    nextTime_ = frameTime >= 0.0 ? frameTime : 0.0;
    blockStart_ = nextTime_;
    clockValid_ = true;
  } else if (frameTime >= 0.0 && blockFill_ == 0 && std::fabs(frameTime - nextTime_) > 0.05) {
    // resync at block boundaries when timestamps jump (gaps, seeks)
    nextTime_ = frameTime;
    blockStart_ = frameTime;
  }

  const float* s = frame.samples.data();
  const int ch = channels_;
  int64_t idx = 0;
  const int64_t total = frame.nbSamples;
  while (idx < total) {
    const int64_t take = std::min<int64_t>(total - idx, blockSamples_ - blockFill_);
    const float* p = s + size_t(idx) * size_t(ch);
    for (int64_t i = 0; i < take; ++i) {
      for (int c = 0; c < ch; ++c) {
        const double v = p[size_t(i) * size_t(ch) + size_t(c)];
        sumSq_[size_t(c)] += v * v;
        if (v != 0.0) allZero_[size_t(c)] = false;
      }
    }
    idx += take;
    blockFill_ += take;
    if (blockFill_ >= blockSamples_) {
      const double blockEnd = blockStart_ + double(blockSamples_) / sampleRate_;
      blockDone(blockStart_, blockEnd);
      blockStart_ = blockEnd;
      blockFill_ = 0;
      std::fill(sumSq_.begin(), sumSq_.end(), 0.0);
      std::fill(allZero_.begin(), allZero_.end(), true);
    }
  }
  nextTime_ = blockStart_ + double(blockFill_) / sampleRate_;
  processedSec_ += double(frame.nbSamples) / sampleRate_;
}

void SilenceDetector::blockDone(double blockStartSec, double blockEndSec) {
  lastLevels_.resize(size_t(channels_));
  int silentChannels = 0;
  double maxLevel = -200.0;
  for (int c = 0; c < channels_; ++c) {
    const double ms = sumSq_[size_t(c)] / double(blockSamples_);
    const double db = toDbfs(ms);
    lastLevels_[size_t(c)] = db;
    maxLevel = std::max(maxLevel, db);
    const bool silent = opt_.digitalSilence ? allZero_[size_t(c)] : (db < opt_.thresholdDbfs);
    if (silent) ++silentChannels;
  }
  lastLevelDbfs_ = maxLevel;
  lastBlockEnd_ = blockEndSec;
  const bool silent = opt_.anyChannel ? (silentChannels > 0) : (silentChannels == channels_);
  if (silent) {
    if (!inSilence_) {
      inSilence_ = true;
      runReported_ = false;
      runStart_ = blockStartSec;
      runLevelSum_ = 0.0;
      runBlocks_ = 0;
    }
    runLevelSum_ += maxLevel;
    ++runBlocks_;
    if (!runReported_ && blockEndSec - runStart_ >= opt_.minDurationSec - 1e-9) {
      runReported_ = true;
      if (opt_.emitEvents) {
        Json d = Json::object();
        d["start"] = runStart_;
        d["levelDbfs"] = maxLevel;
        emitter_.emit(Severity::Warning, "silence_start", strf("silence starts at %s", formatHms(runStart_).c_str()), -1,
                      int64_t(runStart_ * 1e9), d);
      }
    }
  } else if (inSilence_) {
    endRun(blockStartSec);
  }
}

void SilenceDetector::endRun(double endSec) {
  if (!inSilence_) return;
  inSilence_ = false;
  const double dur = endSec - runStart_;
  if (dur >= opt_.minDurationSec - 1e-9 || runReported_) {
    Segment s;
    s.startSec = runStart_;
    s.endSec = endSec;
    s.measure = runBlocks_ > 0 ? runLevelSum_ / double(runBlocks_) : -200.0;
    segments_.push_back(s);
    if (opt_.emitEvents) {
      Json d = Json::object();
      d["start"] = s.startSec;
      d["end"] = s.endSec;
      d["duration"] = s.durationSec();
      d["levelDbfs"] = s.measure;
      emitter_.emit(Severity::Info, "silence_end", strf("silence ended after %.2f s", s.durationSec()), -1, int64_t(endSec * 1e9), d);
    }
  }
  runReported_ = false;
  runStart_ = -1.0;
}

void SilenceDetector::finish() {
  if (sampleRate_ > 0 && blockFill_ > 0) {
    // evaluate the partial last block as if it were complete
    const int64_t saved = blockSamples_;
    blockSamples_ = blockFill_;
    const double blockEnd = blockStart_ + double(blockFill_) / sampleRate_;
    blockDone(blockStart_, blockEnd);
    blockSamples_ = saved;
    blockStart_ = blockEnd;
    blockFill_ = 0;
    std::fill(sumSq_.begin(), sumSq_.end(), 0.0);
    std::fill(allZero_.begin(), allZero_.end(), true);
  }
  if (inSilence_) endRun(lastBlockEnd_ >= 0.0 ? lastBlockEnd_ : blockStart_);
}

double SilenceDetector::totalSilenceSec() const {
  double s = 0.0;
  for (const auto& seg : segments_) s += seg.durationSec();
  return s;
}

Json SilenceDetector::toJson() const {
  Json j = Json::object();
  j["processedSec"] = processedSec_;
  j["totalSilenceSec"] = totalSilenceSec();
  j["segments"] = segmentsToJson(segments_);
  if (inSilence_) {
    Json cur = Json::object();
    cur["start"] = runStart_;
    cur["open"] = true;
    j["current"] = cur;
  }
  return j;
}

}  // namespace qc
}  // namespace mats
