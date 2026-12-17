#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Frame.h"
#include "mats/core/FrameSource.h"
#include "mats/core/Status.h"
#include "mats/qc/AspectDetector.h"
#include "mats/qc/AudioErrorDetector.h"
#include "mats/qc/BlackFrameDetector.h"
#include "mats/qc/FreezeFrameDetector.h"
#include "mats/qc/LoudnessMeter.h"
#include "mats/qc/QcProfile.h"
#include "mats/qc/QcReport.h"
#include "mats/qc/SilenceDetector.h"
#include "mats/qc/VideoErrorDetector.h"

namespace mats {
namespace qc {

struct QcOptions {
  bool allAudioStreams = false;   // analyse every audio stream (default: first audio stream only)
  bool enableVideo = true;
  bool enableAudio = true;
  double maxAnalyzeSec = 0.0;     // stop after this media position (0 = whole file)
  BlackFrameDetector::Options black;
  FreezeFrameDetector::Options freeze;
  SilenceDetector::Options silence;
  AudioErrorDetector::Options audioErrors;
  VideoErrorDetector::Options videoErrors;
  LoudnessMeter::Options loudness;
  // Aspect / active picture area detector: enabled by profile detectors.aspect.enabled or by enableAspect.
  // Profile values (minDurationSec, allowLetterbox, allowPillarbox) override these options when the profile enables it.
  bool enableAspect = false;
  AspectDetector::Options aspect;
  EventSink* eventSink = nullptr;  // receives all detector events live (optional)
  std::string sourceName;          // Event::source for emitted events (default: file name)
  size_t maxEvents = 5000;         // events kept in the report
  bool includeTimeSeries = true;   // momentary/short-term loudness and luma statistics in measurements
  int progressEveryFrames = 25;
};

// progress: fraction 0..1 (-1 when unknown), positionSec = current media position
using QcProgressCallback = std::function<void(double fraction, double positionSec)>;

// Runs all detectors over a FrameSource (pull mode) or over frames pushed by the caller (push mode),
// checks the media descriptor and the measurements against a QcProfile and produces a QcReport.
class QcEngine {
 public:
  explicit QcEngine(const QcProfile& profile, const QcOptions& options = QcOptions());
  ~QcEngine();
  QcEngine(const QcEngine&) = delete;
  QcEngine& operator=(const QcEngine&) = delete;

  // Pull mode: consumes the whole source. Returns an error status when cancelled or the source failed.
  Status run(FrameSource& source, QcProgressCallback progress = nullptr, std::atomic<bool>* cancel = nullptr);

  // Push mode (GUI live path): optional descriptor, then frames in presentation order, then finish().
  void setDescriptor(const MediaDescriptor& descriptor);
  void pushVideo(const VideoFrame& frame);
  void pushAudio(const AudioFrame& frame);  // AudioFrame::streamIndex selects the analysed audio chain
  void noteDecodeErrors(int64_t total);     // running total (e.g. FrameSource::decodeErrors())
  const QcReport& finish();                 // closes detectors, evaluates the profile, builds the report
  bool finished() const { return finished_; }
  const QcReport& report() const { return report_; }

  // Live access to detectors (valid during and after the analysis)
  const BlackFrameDetector& blackDetector() const { return *black_; }
  const FreezeFrameDetector& freezeDetector() const { return *freeze_; }
  const VideoErrorDetector& videoErrors() const { return *videoErr_; }
  const AspectDetector* aspectDetector() const { return aspect_.get(); }  // nullptr when disabled
  // Signalled DAR / AFD for the aspect detector (frames do not carry AFD); no-op when disabled.
  void setSignalledAspect(const AspectDetector::SignalledFormat& sf);
  std::vector<int> audioStreamIndices() const;
  const LoudnessMeter* loudness(int streamIndex = -1) const;         // -1 = primary chain
  const SilenceDetector* silenceDetector(int streamIndex = -1) const;
  const AudioErrorDetector* audioErrors(int streamIndex = -1) const;
  double positionSec() const { return position_; }
  const QcProfile& profile() const { return profile_; }
  const QcOptions& options() const { return options_; }

 private:
  struct AudioChain;
  struct Impl;
  AudioChain* chainFor(int streamIndex, bool create);
  void evaluate();
  void checkDescriptor();
  void checkMeasurements();
  void addItem(const std::string& id, const std::string& category, QcSeverity sev, const std::string& message, const std::string& measured,
               const std::string& expected, std::vector<QcTimeRange> ranges = {});

  QcProfile profile_;
  QcOptions options_;
  std::unique_ptr<Impl> impl_;
  std::unique_ptr<BlackFrameDetector> black_;
  std::unique_ptr<FreezeFrameDetector> freeze_;
  std::unique_ptr<VideoErrorDetector> videoErr_;
  std::unique_ptr<AspectDetector> aspect_;
  std::vector<std::unique_ptr<AudioChain>> audio_;
  QcReport report_;
  MediaDescriptor descriptor_;
  bool haveDescriptor_ = false;
  bool finished_ = false;
  double position_ = 0.0;
  int64_t startedMonoNs_ = 0;
  // timing
  bool haveVideo_ = false, haveAudio_ = false;
  double firstVideoSec_ = -1.0, lastVideoSec_ = -1.0, videoFrameDur_ = 0.04;
  int64_t videoFrames_ = 0;
  double firstAudioSec_ = -1.0, lastAudioEndSec_ = -1.0;
  int primaryAudioIndex_ = -1;
};

}  // namespace qc
}  // namespace mats
