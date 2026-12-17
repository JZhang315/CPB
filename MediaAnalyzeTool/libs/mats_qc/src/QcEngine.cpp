#include "mats/qc/QcEngine.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

#include "LumaUtil.h"
#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {
namespace qc {

namespace {

std::string normCodec(const std::string& in) {
  std::string c = toLower(trim(in));
  if (c == "avc" || c == "h.264" || c == "avc1" || c == "x264") return "h264";
  if (c == "h265" || c == "h.265" || c == "hvc1" || c == "hev1" || c == "x265") return "hevc";
  if (c == "h266" || c == "h.266" || c == "vvc1") return "vvc";
  if (c == "mpeg2" || c == "mpeg-2" || c == "mp2v" || c == "mpeg2 video") return "mpeg2video";
  if (c == "ac-3" || c == "dolby digital") return "ac3";
  if (c == "e-ac-3" || c == "eac-3" || c == "ec-3" || c == "dolby digital plus") return "eac3";
  if (c == "mpa" || c == "mpeg audio" || c == "mp2a") return "mp2";
  return c;
}

std::vector<std::string> containerTokens(const std::string& name) {
  std::vector<std::string> out;
  for (auto& t : split(toLower(name), ',')) {
    std::string s = trim(t);
    if (s == "ts" || s == "m2ts") s = "mpegts";
    if (s == "mkv") s = "matroska";
    if (s == "qt") s = "mov";
    if (!s.empty()) out.push_back(s);
  }
  return out;
}

bool containerMatches(const std::vector<std::string>& allowed, const std::string& actual) {
  const std::vector<std::string> act = containerTokens(actual);
  for (const auto& a : allowed) {
    const std::vector<std::string> al = containerTokens(a);
    for (const auto& x : al)
      for (const auto& y : act)
        if (x == y) return true;
  }
  return false;
}

std::string joinStr(const std::vector<std::string>& v) { return v.empty() ? std::string("any") : join(v, ", "); }
std::string joinInt(const std::vector<int>& v) {
  if (v.empty()) return "any";
  std::vector<std::string> s;
  for (int i : v) s.push_back(std::to_string(i));
  return join(s, ", ");
}
std::string joinDbl(const std::vector<double>& v) {
  if (v.empty()) return "any";
  std::vector<std::string> s;
  for (double d : v) s.push_back(strf("%g", d));
  return join(s, ", ");
}

std::string chromaOf(const StreamDescriptor& s) {
  if (!s.chromaFormat.empty()) return s.chromaFormat;
  const PixelFormatInfo& i = pixelFormatInfo(s.pixelFormat);
  if (s.pixelFormat == PixelFormat::Unknown) return "";
  if (!i.hasChroma) return i.isRgb ? "RGB" : "4:0:0";
  if (i.chromaShiftX == 1 && i.chromaShiftY == 1) return "4:2:0";
  if (i.chromaShiftX == 1 && i.chromaShiftY == 0) return "4:2:2";
  return "4:4:4";
}

int bitDepthOf(const StreamDescriptor& s) {
  if (s.bitDepth > 0) return s.bitDepth;
  return pixelFormatInfo(s.pixelFormat).bitDepth;
}

double levelDecimal(const std::string& codec, int level) {
  if (level < 0) return -1.0;
  const std::string c = normCodec(codec);
  if (c == "hevc" || c == "vvc") return double(level) / 30.0;  // general_level_idc = 30 * level
  if (c == "h264" || c == "mpeg2video") return level == 9 ? 1.1 : double(level) / 10.0;  // level_idc 11 -> 1.1 (9 = 1b)
  if (c == "av1") return 2.0 + double(level / 4) + double(level % 4) / 10.0;  // seq_level_idx: 0 = 2.0, 1 = 2.1, 4 = 3.0 ...
  return double(level);
}

std::string lufs(double v) { return std::isfinite(v) ? strf("%.1f LUFS", v) : std::string("-inf LUFS"); }
std::string dbtp(double v) { return std::isfinite(v) ? strf("%.1f dBTP", v) : std::string("-inf dBTP"); }

std::vector<QcTimeRange> rangesOf(const std::vector<Segment>& segs) {
  std::vector<QcTimeRange> r;
  for (const auto& s : segs) r.push_back({s.startSec, s.endSec});
  return r;
}

class ForwardingSink : public EventSink {
 public:
  ForwardingSink(QcReport* report, const QcOptions* opt) : report_(report), opt_(opt) {}
  void onEvent(const Event& e) override {
    if (report_->events.size() < opt_->maxEvents) report_->events.push_back(e);
    if (opt_->eventSink) opt_->eventSink->onEvent(e);
  }

 private:
  QcReport* report_;
  const QcOptions* opt_;
};

}  // namespace

struct QcEngine::AudioChain {
  int streamIndex = -1;
  LoudnessMeter loudness;
  SilenceDetector silence;
  AudioErrorDetector errors;
  double firstSec = -1.0;
  double lastEndSec = -1.0;
  int64_t frames = 0;
  int channels = 0, sampleRate = 0;
  AudioChain(const QcOptions& o) : loudness(o.loudness), silence(o.silence), errors(o.audioErrors) {}
};

struct QcEngine::Impl {
  ForwardingSink sink;
  detail::FrameClock clock;
  Impl(QcReport* r, const QcOptions* o) : sink(r, o) {}
};

QcEngine::QcEngine(const QcProfile& profile, const QcOptions& options) : profile_(profile), options_(options) {
  impl_.reset(new Impl(&report_, &options_));
  if (profile_.detectors.black.lumaThreshold) options_.black.lumaThreshold = *profile_.detectors.black.lumaThreshold;
  // the freeze detector skips black frames; it must use the same definition of "black"
  options_.freeze.blackLumaThreshold = options_.black.lumaThreshold;
  options_.freeze.blackDarkFraction = options_.black.minDarkFraction;
  if (profile_.detectors.levels.maxIllegalFraction) options_.videoErrors.maxIllegalFraction = *profile_.detectors.levels.maxIllegalFraction;
  black_.reset(new BlackFrameDetector(options_.black));
  freeze_.reset(new FreezeFrameDetector(options_.freeze));
  videoErr_.reset(new VideoErrorDetector(options_.videoErrors));
  const QcProfile::Aspect& pa = profile_.detectors.aspect;
  if (pa.enabled) {
    options_.enableAspect = true;
    if (pa.minDurationSec) options_.aspect.minDurationSec = *pa.minDurationSec;
    options_.aspect.allowLetterbox = pa.allowLetterbox;
    options_.aspect.allowPillarbox = pa.allowPillarbox;
  }
  if (options_.enableAspect) aspect_.reset(new AspectDetector(options_.aspect));
  const std::string src = options_.sourceName;
  black_->setEventSink(&impl_->sink, src);
  freeze_->setEventSink(&impl_->sink, src);
  videoErr_->setEventSink(&impl_->sink, src);
  if (aspect_) aspect_->setEventSink(&impl_->sink, src);
  report_.profileName = profile_.name;
  report_.profileVersion = profile_.version;
  report_.startedAtNs = nowWallNs();
  startedMonoNs_ = nowMonotonicNs();
}

QcEngine::~QcEngine() = default;

QcEngine::AudioChain* QcEngine::chainFor(int streamIndex, bool create) {
  for (auto& c : audio_)
    if (c->streamIndex == streamIndex) return c.get();
  if (!create) return nullptr;
  audio_.emplace_back(new AudioChain(options_));
  AudioChain* c = audio_.back().get();
  c->streamIndex = streamIndex;
  const std::string src = options_.sourceName;
  c->silence.setEventSink(&impl_->sink, src);
  c->errors.setEventSink(&impl_->sink, src);
  return c;
}

std::vector<int> QcEngine::audioStreamIndices() const {
  std::vector<int> v;
  for (const auto& c : audio_) v.push_back(c->streamIndex);
  return v;
}

const LoudnessMeter* QcEngine::loudness(int streamIndex) const {
  if (audio_.empty()) return nullptr;
  if (streamIndex < 0) return &audio_.front()->loudness;
  for (const auto& c : audio_)
    if (c->streamIndex == streamIndex) return &c->loudness;
  return nullptr;
}
const SilenceDetector* QcEngine::silenceDetector(int streamIndex) const {
  if (audio_.empty()) return nullptr;
  if (streamIndex < 0) return &audio_.front()->silence;
  for (const auto& c : audio_)
    if (c->streamIndex == streamIndex) return &c->silence;
  return nullptr;
}
const AudioErrorDetector* QcEngine::audioErrors(int streamIndex) const {
  if (audio_.empty()) return nullptr;
  if (streamIndex < 0) return &audio_.front()->errors;
  for (const auto& c : audio_)
    if (c->streamIndex == streamIndex) return &c->errors;
  return nullptr;
}

void QcEngine::setDescriptor(const MediaDescriptor& d) {
  descriptor_ = d;
  haveDescriptor_ = true;
  report_.fileName = fileName(d.path).empty() ? d.path : fileName(d.path);
  if (options_.sourceName.empty()) {
    const std::string src = report_.fileName;
    black_->setEventSink(&impl_->sink, src);
    freeze_->setEventSink(&impl_->sink, src);
    videoErr_->setEventSink(&impl_->sink, src);
    if (aspect_) aspect_->setEventSink(&impl_->sink, src);
    for (auto& c : audio_) {
      c->silence.setEventSink(&impl_->sink, src);
      c->errors.setEventSink(&impl_->sink, src);
    }
  }
  if (const StreamDescriptor* v = d.firstVideo()) {
    if (v->frameRate > 0) {
      black_->setFrameRate(v->frameRate);
      freeze_->setFrameRate(v->frameRate);
      videoErr_->setFrameRate(v->frameRate);
      if (aspect_) aspect_->setFrameRate(v->frameRate);
      impl_->clock.setFallbackFrameRate(v->frameRate);
      videoFrameDur_ = 1.0 / v->frameRate;
    }
  }
  if (const StreamDescriptor* a = d.firstAudio()) primaryAudioIndex_ = a->index;
}

void QcEngine::pushVideo(const VideoFrame& f) {
  if (!options_.enableVideo || finished_) return;
  const double t = impl_->clock.timeOf(f);
  haveVideo_ = true;
  if (firstVideoSec_ < 0.0) firstVideoSec_ = t;
  lastVideoSec_ = t;
  if (impl_->clock.frameDuration() > 0) videoFrameDur_ = impl_->clock.frameDuration();
  ++videoFrames_;
  position_ = std::max(position_, t);
  black_->process(f);
  freeze_->process(f);
  videoErr_->process(f);
  if (aspect_) aspect_->process(f);
}

void QcEngine::setSignalledAspect(const AspectDetector::SignalledFormat& sf) {
  if (aspect_) aspect_->setSignalledFormat(sf);
}

void QcEngine::pushAudio(const AudioFrame& f) {
  if (!options_.enableAudio || finished_) return;
  int idx = f.streamIndex;
  if (!options_.allAudioStreams) {
    if (primaryAudioIndex_ >= 0 && idx >= 0 && idx != primaryAudioIndex_) return;
    if (!audio_.empty() && audio_.front()->streamIndex != idx) {
      if (audio_.front()->streamIndex < 0 || idx < 0) idx = audio_.front()->streamIndex;  // unknown index: same chain
      else return;
    }
  }
  AudioChain* c = chainFor(idx, true);
  double t = f.timeSec;
  if (t < 0.0 && f.pts != INT64_MIN) t = double(f.pts) / 90000.0;
  if (t < 0.0) t = c->lastEndSec >= 0.0 ? c->lastEndSec : 0.0;
  if (c->firstSec < 0.0) c->firstSec = t;
  c->lastEndSec = t + f.durationSec();
  c->channels = f.channels;
  c->sampleRate = f.sampleRate;
  ++c->frames;
  haveAudio_ = true;
  if (c == audio_.front().get()) {
    if (firstAudioSec_ < 0.0) firstAudioSec_ = t;
    lastAudioEndSec_ = c->lastEndSec;
  }
  position_ = std::max(position_, t);
  c->loudness.process(f);
  c->silence.process(f);
  c->errors.process(f);
}

void QcEngine::noteDecodeErrors(int64_t total) { videoErr_->noteDecodeErrors(total); }

Status QcEngine::run(FrameSource& source, QcProgressCallback progress, std::atomic<bool>* cancel) {
  setDescriptor(source.descriptor());
  VideoFrame vf;
  AudioFrame af;
  int64_t n = 0;
  bool cancelled = false;
  const double total = descriptor_.durationSec;
  while (true) {
    if (cancel && cancel->load()) {
      cancelled = true;
      break;
    }
    const StreamDescriptor::Kind kind = source.next(&vf, &af);
    if (kind == StreamDescriptor::Kind::Video) pushVideo(vf);
    else if (kind == StreamDescriptor::Kind::Audio) pushAudio(af);
    else break;
    ++n;
    if (options_.progressEveryFrames > 0 && (n % options_.progressEveryFrames) == 0) {
      noteDecodeErrors(source.decodeErrors());
      if (progress) {
        double frac = source.progress();
        if (frac < 0.0 && total > 0.0) frac = std::min(1.0, position_ / total);
        progress(frac, position_);
      }
    }
    if (options_.maxAnalyzeSec > 0.0 && position_ >= options_.maxAnalyzeSec) break;
  }
  noteDecodeErrors(source.decodeErrors());
  report_.cancelled = cancelled;
  finish();
  if (progress) progress(1.0, position_);
  const Status le = source.lastError();
  if (!le.ok()) {
    addItem("source.error", "Container", QcSeverity::Fail, "source reported an error: " + le.message(), le.message(), "no errors");
    report_.computeOverall();
  }
  if (cancelled) return Status::Error("cancelled");
  return le;
}

void QcEngine::addItem(const std::string& id, const std::string& category, QcSeverity sev, const std::string& message, const std::string& measured,
                       const std::string& expected, std::vector<QcTimeRange> ranges) {
  QcItem it;
  it.id = id;
  it.category = category;
  it.severity = sev;
  it.message = message;
  it.measured = measured;
  it.expected = expected;
  it.timeRanges = std::move(ranges);
  report_.items.push_back(std::move(it));
}

const QcReport& QcEngine::finish() {
  if (finished_) return report_;
  finished_ = true;
  black_->finish();
  freeze_->finish();
  videoErr_->finish();
  if (aspect_) aspect_->finish();
  for (auto& c : audio_) {
    c->silence.finish();
    c->errors.finish();
  }
  // media duration: descriptor if known, else measured
  double measured = 0.0;
  if (haveVideo_ && lastVideoSec_ >= 0.0) measured = std::max(measured, lastVideoSec_ + videoFrameDur_ - std::max(0.0, firstVideoSec_));
  if (haveAudio_ && lastAudioEndSec_ >= 0.0) measured = std::max(measured, lastAudioEndSec_ - std::max(0.0, firstAudioSec_));
  report_.durationSec = (haveDescriptor_ && descriptor_.durationSec > 0.0 && !report_.cancelled && options_.maxAnalyzeSec <= 0.0)
                            ? descriptor_.durationSec
                            : measured;
  if (report_.durationSec <= 0.0) report_.durationSec = measured;
  if (haveDescriptor_) report_.descriptor = descriptor_.toJson();
  evaluate();
  report_.analysisSec = double(nowMonotonicNs() - startedMonoNs_) / 1e9;
  report_.computeOverall();
  return report_;
}

void QcEngine::evaluate() {
  report_.items.clear();
  if (haveDescriptor_) checkDescriptor();
  checkMeasurements();

  // measurements
  Json m = Json::object();
  if (!audio_.empty()) {
    m["loudness"] = audio_.front()->loudness.toJson();
    Json streams = Json::array();
    for (const auto& c : audio_) {
      Json s = Json::object();
      s["streamIndex"] = c->streamIndex;
      s["frames"] = static_cast<long long>(c->frames);
      s["channels"] = c->channels;
      s["sampleRate"] = c->sampleRate;
      s["loudness"] = c->loudness.toJson();
      s["silence"] = c->silence.toJson();
      s["errors"] = c->errors.toJson();
      if (options_.includeTimeSeries) {
        Json mom = Json::array(), st = Json::array();
        for (const auto& p : c->loudness.momentarySeries().samples()) mom.push_back(Json::array({p.t, p.v}));
        for (const auto& p : c->loudness.shortTermSeries().samples()) st.push_back(Json::array({p.t, p.v}));
        s["momentarySeries"] = mom;
        s["shortTermSeries"] = st;
      }
      streams.push_back(s);
    }
    m["audioStreams"] = streams;
  }
  if (haveVideo_) {
    Json v = Json::object();
    v["frames"] = static_cast<long long>(videoFrames_);
    v["black"] = black_->toJson();
    v["freeze"] = freeze_->toJson();
    Json ve = videoErr_->toJson();
    if (!options_.includeTimeSeries) {
      ve.erase("meanLumaPerSec");
      ve.erase("contrastPerSec");
    }
    v["errors"] = ve;
    if (aspect_) v["aspect"] = aspect_->toJson();
    m["video"] = v;
  }
  Json timing = Json::object();
  if (firstVideoSec_ >= 0.0) timing["firstVideoSec"] = firstVideoSec_;
  if (firstAudioSec_ >= 0.0) timing["firstAudioSec"] = firstAudioSec_;
  if (firstVideoSec_ >= 0.0 && firstAudioSec_ >= 0.0) timing["avOffsetMs"] = (firstAudioSec_ - firstVideoSec_) * 1000.0;
  if (lastVideoSec_ >= 0.0) timing["videoDurationSec"] = lastVideoSec_ + videoFrameDur_ - firstVideoSec_;
  if (lastAudioEndSec_ >= 0.0) timing["audioDurationSec"] = lastAudioEndSec_ - firstAudioSec_;
  m["timing"] = timing;
  report_.measurements = m;
}

void QcEngine::checkDescriptor() {
  const MediaDescriptor& d = descriptor_;
  const QcProfile& p = profile_;
  // container
  if (!p.container.allowed.empty()) {
    const bool ok = containerMatches(p.container.allowed, d.container);
    addItem("container.format", "Container", ok ? QcSeverity::Pass : QcSeverity::Fail, ok ? "container format allowed" : "container format not allowed",
            d.container, joinStr(p.container.allowed));
  } else {
    addItem("container.format", "Container", QcSeverity::Info, "container format", d.container, "any");
  }
  // duration
  {
    const double dur = report_.durationSec;
    bool ok = true;
    std::string exp = "any";
    if (p.video.durationMinSec || p.video.durationMaxSec) {
      if (p.video.durationMinSec && dur < *p.video.durationMinSec) ok = false;
      if (p.video.durationMaxSec && dur > *p.video.durationMaxSec) ok = false;
      exp = strf("%s .. %s", p.video.durationMinSec ? formatHms(*p.video.durationMinSec).c_str() : "0",
                 p.video.durationMaxSec ? formatHms(*p.video.durationMaxSec).c_str() : "inf");
      addItem("duration", "Container", ok ? QcSeverity::Pass : QcSeverity::Fail, ok ? "duration within limits" : "duration outside limits", formatHms(dur), exp);
    } else {
      addItem("duration", "Container", QcSeverity::Info, "duration", formatHms(dur), exp);
    }
  }
  // ---- video
  const StreamDescriptor* v = d.firstVideo();
  if (p.hasVideoSection) {
    if (!v) {
      addItem("video.present", "Video", p.video.required ? QcSeverity::Fail : QcSeverity::Info, "no video stream", "none", p.video.required ? "video stream required" : "optional");
    } else {
      auto pf = [&](const char* id, bool ok, const std::string& what, const std::string& meas, const std::string& exp) {
        addItem(id, "Video", ok ? QcSeverity::Pass : QcSeverity::Fail, (ok ? what + " allowed" : what + " not allowed"), meas, exp);
      };
      const std::string codec = normCodec(v->codec);
      if (!p.video.codecs.empty()) {
        bool ok = false;
        for (const auto& c : p.video.codecs) ok = ok || normCodec(c) == codec;
        pf("video.codec", ok, "video codec", v->codec, joinStr(p.video.codecs));
      } else {
        addItem("video.codec", "Video", QcSeverity::Info, "video codec", v->codec, "any");
      }
      if (!p.video.profiles.empty()) {
        bool ok = false;
        for (const auto& pr : p.video.profiles) ok = ok || toLower(v->profile).find(toLower(pr)) != std::string::npos;
        if (v->profile.empty()) addItem("video.profile", "Video", QcSeverity::Warning, "codec profile unknown", "unknown", joinStr(p.video.profiles));
        else pf("video.profile", ok, "codec profile", v->profile, joinStr(p.video.profiles));
      }
      if (p.video.maxLevel) {
        const double lv = levelDecimal(v->codec, v->level);
        if (lv < 0) addItem("video.level", "Video", QcSeverity::Warning, "codec level unknown", "unknown", strf("<= %.1f", *p.video.maxLevel));
        else pf("video.level", lv <= *p.video.maxLevel + 1e-6, "codec level", strf("%.1f", lv), strf("<= %.1f", *p.video.maxLevel));
      }
      if (!p.video.resolutions.empty() || !p.video.resolutionRanges.empty()) {
        bool ok = false;
        std::vector<std::string> exp;
        for (const auto& r : p.video.resolutions) {
          ok = ok || (r.width == v->width && r.height == v->height);
          exp.push_back(strf("%dx%d", r.width, r.height));
        }
        for (const auto& r : p.video.resolutionRanges) {
          bool in = true;
          if (r.minWidth && v->width < r.minWidth) in = false;
          if (r.maxWidth && v->width > r.maxWidth) in = false;
          if (r.minHeight && v->height < r.minHeight) in = false;
          if (r.maxHeight && v->height > r.maxHeight) in = false;
          ok = ok || in;
          exp.push_back(strf("%d..%dx%d..%d", r.minWidth, r.maxWidth, r.minHeight, r.maxHeight));
        }
        pf("video.resolution", ok, "resolution", strf("%dx%d", v->width, v->height), join(exp, ", "));
      } else {
        addItem("video.resolution", "Video", QcSeverity::Info, "resolution", strf("%dx%d", v->width, v->height), "any");
      }
      if (!p.video.frameRates.empty()) {
        bool ok = false;
        for (double f : p.video.frameRates) ok = ok || std::fabs(f - v->frameRate) <= p.video.frameRateTolerance + 1e-9;
        if (v->frameRate <= 0) addItem("video.frameRate", "Video", QcSeverity::Warning, "frame rate unknown", "unknown", joinDbl(p.video.frameRates));
        else pf("video.frameRate", ok, "frame rate", strf("%.3f fps", v->frameRate), joinDbl(p.video.frameRates) + " fps");
      } else {
        addItem("video.frameRate", "Video", QcSeverity::Info, "frame rate", strf("%.3f fps", v->frameRate), "any");
      }
      if (p.video.scanType != "any") {
        const bool wantInterlaced = p.video.scanType == "interlaced";
        pf("video.scanType", v->interlaced == wantInterlaced, "scan type", v->interlaced ? "interlaced" : "progressive", p.video.scanType);
      }
      if (!p.video.bitDepths.empty()) {
        const int bd = bitDepthOf(*v);
        bool ok = false;
        for (int b : p.video.bitDepths) ok = ok || b == bd;
        if (bd <= 0) addItem("video.bitDepth", "Video", QcSeverity::Warning, "bit depth unknown", "unknown", joinInt(p.video.bitDepths));
        else pf("video.bitDepth", ok, "bit depth", strf("%d bit", bd), joinInt(p.video.bitDepths) + " bit");
      }
      if (!p.video.chromaFormats.empty()) {
        const std::string ch = chromaOf(*v);
        bool ok = false;
        for (const auto& c : p.video.chromaFormats) ok = ok || c == ch;
        if (ch.empty()) addItem("video.chroma", "Video", QcSeverity::Warning, "chroma format unknown", "unknown", joinStr(p.video.chromaFormats));
        else pf("video.chroma", ok, "chroma format", ch, joinStr(p.video.chromaFormats));
      }
      if (p.video.bitrateMinKbps || p.video.bitrateMaxKbps) {
        const int64_t br = v->bitrate > 0 ? v->bitrate : d.bitrate;
        const std::string exp = strf("%s .. %s kbit/s", p.video.bitrateMinKbps ? strf("%.0f", *p.video.bitrateMinKbps).c_str() : "0",
                                     p.video.bitrateMaxKbps ? strf("%.0f", *p.video.bitrateMaxKbps).c_str() : "inf");
        if (br <= 0) {
          addItem("video.bitrate", "Video", QcSeverity::Warning, "video bitrate unknown", "unknown", exp);
        } else {
          const double kbps = double(br) / 1000.0;
          bool ok = true;
          if (p.video.bitrateMinKbps && kbps < *p.video.bitrateMinKbps) ok = false;
          if (p.video.bitrateMaxKbps && kbps > *p.video.bitrateMaxKbps) ok = false;
          addItem("video.bitrate", "Video", ok ? QcSeverity::Pass : QcSeverity::Fail, ok ? "video bitrate within limits" : "video bitrate outside limits",
                  humanBitrate(double(br)) + (v->bitrate > 0 ? "" : " (container)"), exp);
        }
      }
      if (p.video.maxGop) {
        if (v->gopSize <= 0) addItem("video.gop", "Video", QcSeverity::Info, "GOP size unknown", "unknown", strf("<= %d frames", *p.video.maxGop));
        else pf("video.gop", v->gopSize <= *p.video.maxGop, "GOP size", strf("%d frames", v->gopSize), strf("<= %d frames", *p.video.maxGop));
      }
      if (!p.video.colorPrimaries.empty() || !p.video.colorTransfer.empty() || !p.video.colorMatrix.empty()) {
        bool ok = true;
        auto inList = [](const std::vector<int>& l, int x) { return l.empty() || std::find(l.begin(), l.end(), x) != l.end(); };
        ok = ok && inList(p.video.colorPrimaries, v->colorPrimaries);
        ok = ok && inList(p.video.colorTransfer, v->colorTrc);
        ok = ok && inList(p.video.colorMatrix, v->colorSpace);
        const bool unknown = (v->colorPrimaries == 2 && v->colorTrc == 2 && v->colorSpace == 2);
        const std::string meas = strf("primaries %d, transfer %d, matrix %d", v->colorPrimaries, v->colorTrc, v->colorSpace);
        const std::string exp = strf("primaries [%s], transfer [%s], matrix [%s]", joinInt(p.video.colorPrimaries).c_str(),
                                     joinInt(p.video.colorTransfer).c_str(), joinInt(p.video.colorMatrix).c_str());
        if (unknown) addItem("video.color", "Video", QcSeverity::Warning, "colour description unspecified", meas, exp);
        else pf("video.color", ok, "colour description", meas, exp);
      }
    }
  }
  // ---- audio
  const StreamDescriptor* a = d.firstAudio();
  if (p.hasAudioSection) {
    if (!a) {
      addItem("audio.present", "Audio", p.audio.required ? QcSeverity::Fail : QcSeverity::Info, "no audio stream", "none", p.audio.required ? "audio stream required" : "optional");
    } else {
      std::vector<const StreamDescriptor*> streams;
      for (const auto& s : d.streams)
        if (s.isAudio() && (options_.allAudioStreams || s.index == a->index)) streams.push_back(&s);
      for (const StreamDescriptor* s : streams) {
        const std::string sfx = streams.size() > 1 ? strf(" [a:%d]", s->index) : std::string();
        auto pf = [&](const std::string& id, bool ok, const std::string& what, const std::string& meas, const std::string& exp) {
          addItem(id, "Audio", ok ? QcSeverity::Pass : QcSeverity::Fail, (ok ? what + " allowed" : what + " not allowed") + sfx, meas, exp);
        };
        const std::string codec = normCodec(s->codec);
        if (!p.audio.codecs.empty()) {
          bool ok = false;
          for (const auto& c : p.audio.codecs) ok = ok || normCodec(c) == codec;
          pf("audio.codec", ok, "audio codec", s->codec, joinStr(p.audio.codecs));
        } else {
          addItem("audio.codec", "Audio", QcSeverity::Info, "audio codec" + sfx, s->codec, "any");
        }
        if (!p.audio.channels.empty()) {
          bool ok = std::find(p.audio.channels.begin(), p.audio.channels.end(), s->channels) != p.audio.channels.end();
          pf("audio.channels", ok, "channel count", strf("%d (%s)", s->channels, s->channelLayout.c_str()), joinInt(p.audio.channels));
        }
        if (!p.audio.sampleRates.empty()) {
          bool ok = std::find(p.audio.sampleRates.begin(), p.audio.sampleRates.end(), s->sampleRate) != p.audio.sampleRates.end();
          pf("audio.sampleRate", ok, "sample rate", strf("%d Hz", s->sampleRate), joinInt(p.audio.sampleRates) + " Hz");
        }
        if (!p.audio.bitDepths.empty() && s->audioBitDepth > 0) {
          bool ok = std::find(p.audio.bitDepths.begin(), p.audio.bitDepths.end(), s->audioBitDepth) != p.audio.bitDepths.end();
          pf("audio.bitDepth", ok, "audio bit depth", strf("%d bit", s->audioBitDepth), joinInt(p.audio.bitDepths) + " bit");
        }
        if (p.audio.bitrateMinKbps || p.audio.bitrateMaxKbps) {
          const std::string exp = strf("%s .. %s kbit/s", p.audio.bitrateMinKbps ? strf("%.0f", *p.audio.bitrateMinKbps).c_str() : "0",
                                       p.audio.bitrateMaxKbps ? strf("%.0f", *p.audio.bitrateMaxKbps).c_str() : "inf");
          if (s->bitrate <= 0) {
            addItem("audio.bitrate", "Audio", QcSeverity::Info, "audio bitrate unknown" + sfx, "unknown", exp);
          } else {
            const double kbps = double(s->bitrate) / 1000.0;
            bool ok = true;
            if (p.audio.bitrateMinKbps && kbps < *p.audio.bitrateMinKbps) ok = false;
            if (p.audio.bitrateMaxKbps && kbps > *p.audio.bitrateMaxKbps) ok = false;
            pf("audio.bitrate", ok, "audio bitrate", humanBitrate(double(s->bitrate)), exp);
          }
        }
      }
    }
  }
}

void QcEngine::checkMeasurements() {
  const QcProfile& p = profile_;
  const double total = report_.durationSec;
  const double edge = 0.5;  // segments starting/ending within this distance of the edges are "start"/"end" segments

  auto checkSegments = [&](const std::vector<Segment>& segs, const std::string& prefix, const std::string& category, const std::string& what,
                           const std::optional<double>& maxDur, const std::optional<double>& startMax, const std::optional<double>& endMax) {
    std::vector<Segment> start, end, inner;
    for (const auto& s : segs) {
      if (s.startSec <= edge) start.push_back(s);
      else if (total > 0 && s.endSec >= total - edge) end.push_back(s);
      else inner.push_back(s);
    }
    // when start/end limits are not given, edge segments count as inner ones
    if (!startMax) {
      inner.insert(inner.end(), start.begin(), start.end());
      start.clear();
    }
    if (!endMax) {
      inner.insert(inner.end(), end.begin(), end.end());
      end.clear();
    }
    auto longest = [](const std::vector<Segment>& v) {
      double m = 0.0;
      for (const auto& s : v) m = std::max(m, s.durationSec());
      return m;
    };
    if (maxDur) {
      const double m = longest(inner);
      std::vector<Segment> bad;
      for (const auto& s : inner)
        if (s.durationSec() > *maxDur + 1e-6) bad.push_back(s);
      const bool ok = bad.empty();
      addItem(prefix + ".max", category, ok ? QcSeverity::Pass : QcSeverity::Fail,
              ok ? strf("no %s longer than %.1f s (%zu segment(s))", what.c_str(), *maxDur, inner.size())
                 : strf("%zu %s segment(s) longer than %.1f s", bad.size(), what.c_str(), *maxDur),
              strf("longest %.2f s", m), strf("<= %.1f s", *maxDur), rangesOf(ok ? inner : bad));
    } else if (!segs.empty()) {
      addItem(prefix + ".max", category, QcSeverity::Info, strf("%zu %s segment(s) detected", segs.size(), what.c_str()), strf("longest %.2f s", longest(segs)),
              "not checked", rangesOf(segs));
    } else {
      addItem(prefix + ".max", category, QcSeverity::Info, std::string("no ") + what + " detected", "none", "not checked");
    }
    if (startMax) {
      const double m = longest(start);
      const bool ok = m <= *startMax + 1e-6;
      addItem(prefix + ".start", category, ok ? QcSeverity::Pass : QcSeverity::Fail, ok ? what + " at start within allowance" : what + " at start too long",
              strf("%.2f s", m), strf("<= %.1f s", *startMax), rangesOf(start));
    }
    if (endMax) {
      const double m = longest(end);
      const bool ok = m <= *endMax + 1e-6;
      addItem(prefix + ".end", category, ok ? QcSeverity::Pass : QcSeverity::Fail, ok ? what + " at end within allowance" : what + " at end too long",
              strf("%.2f s", m), strf("<= %.1f s", *endMax), rangesOf(end));
    }
  };

  // ---- video detectors
  if (haveVideo_) {
    checkSegments(black_->segments(), "black", "Detector", "black", p.detectors.black.maxDurationSec, p.detectors.black.startMaxSec, p.detectors.black.endMaxSec);
    checkSegments(freeze_->segments(), "freeze", "Detector", "frozen picture", p.detectors.freeze.maxDurationSec, std::nullopt, std::nullopt);
    {
      const auto& segs = videoErr_->illegalLevelSegments();
      if (p.detectors.levels.maxIllegalFraction) {
        const bool ok = segs.empty();
        addItem("levels.illegal", "Detector", ok ? QcSeverity::Pass : QcSeverity::Fail,
                ok ? "luma levels within the legal range" : strf("%zu segment(s) with illegal luma levels", segs.size()),
                strf("max %.2f%% illegal samples", videoErr_->maxIllegalFraction() * 100.0), strf("<= %.2f%% per frame", *p.detectors.levels.maxIllegalFraction * 100.0),
                rangesOf(segs));
      } else {
        addItem("levels.illegal", "Detector", QcSeverity::Info, strf("%zu segment(s) with luma outside 16..235", segs.size()),
                strf("max %.2f%% illegal samples", videoErr_->maxIllegalFraction() * 100.0), "not checked", rangesOf(segs));
      }
    }
    {
      std::vector<Segment> bars = videoErr_->letterboxSegments();
      bars.insert(bars.end(), videoErr_->pillarboxSegments().begin(), videoErr_->pillarboxSegments().end());
      const auto& ap = videoErr_->activePicture();
      const std::string meas = bars.empty() ? "none" : strf("%zu segment(s), last active picture %dx%d", bars.size(), ap.width, ap.height);
      if (!p.detectors.letterbox.allowed) {
        const bool ok = bars.empty();
        addItem("letterbox", "Detector", ok ? QcSeverity::Pass : QcSeverity::Fail, ok ? "no letterbox/pillarbox" : "letterbox/pillarbox detected", meas, "not allowed",
                rangesOf(bars));
      } else {
        addItem("letterbox", "Detector", QcSeverity::Info, bars.empty() ? "no letterbox/pillarbox" : "letterbox/pillarbox detected", meas, "allowed", rangesOf(bars));
      }
    }
    if (aspect_) {
      const auto& es = aspect_->errorSegments();
      const AspectDetector::Result& last = aspect_->lastResult();
      const AspectDetector::Options& ao = aspect_->options();
      const bool ok = es.empty();
      const std::string meas = ok ? std::string("last: ") + (last.valid ? last.message : std::string("no picture analysed"))
                                  : strf("%zu segment(s), first: %s", es.size(), es.front().atStart.message.c_str());
      const std::string exp = strf("letterbox %s, pillarbox %s, windowbox %s, AFD consistent (min %.1f s)", ao.allowLetterbox ? "allowed" : "not allowed",
                                   ao.allowPillarbox ? "allowed" : "not allowed", ao.allowWindowbox ? "allowed" : "not allowed", ao.minDurationSec);
      addItem("aspect", "Detector", ok ? QcSeverity::Pass : QcSeverity::Fail,
              ok ? "active picture area consistent with the coded/signalled aspect ratio" : strf("%zu aspect error segment(s)", es.size()), meas, exp,
              rangesOf(aspect_->segments()));
    }
    {
      const int64_t de = videoErr_->decodeErrors();
      addItem("decode.errors", "Video", de == 0 ? QcSeverity::Pass : QcSeverity::Fail, de == 0 ? "no decode errors" : strf("%lld decode error(s)", static_cast<long long>(de)),
              std::to_string(de), "0");
    }
    {
      const int64_t drops = videoErr_->droppedFrames(), dups = videoErr_->duplicateFrames(), disc = videoErr_->discontinuities();
      const bool ok = drops == 0 && dups == 0 && disc == 0;
      addItem("timing.frames", "Timing", ok ? QcSeverity::Pass : QcSeverity::Warning,
              ok ? "continuous video timestamps" : strf("%lld dropped, %lld duplicated frame(s), %lld discontinuit(y/ies)", static_cast<long long>(drops),
                                                        static_cast<long long>(dups), static_cast<long long>(disc)),
              strf("%lld frames", static_cast<long long>(videoFrames_)), "no drops/duplicates");
    }
    {
      const int64_t flashes = videoErr_->flashWarnings(), comb = videoErr_->combingSegments().size(), fmt = videoErr_->resolutionChanges() + videoErr_->pixelFormatChanges() + videoErr_->sarChanges();
      std::vector<std::string> parts;
      if (flashes) parts.push_back(strf("%lld flash warning(s)", static_cast<long long>(flashes)));
      if (comb) parts.push_back(strf("%lld combing segment(s)", static_cast<long long>(comb)));
      if (fmt) parts.push_back(strf("%lld format change(s)", static_cast<long long>(fmt)));
      const bool ok = parts.empty();
      addItem("video.artefacts", "Video", ok ? QcSeverity::Pass : QcSeverity::Warning, ok ? "no flash/combing/format-change warnings" : join(parts, ", "),
              strf("%lld scene cuts", static_cast<long long>(videoErr_->sceneCuts())), "none", rangesOf(videoErr_->combingSegments()));
    }
  } else if (p.hasVideoSection && p.video.required && !haveDescriptor_) {
    addItem("video.present", "Video", QcSeverity::Fail, "no video frames analysed", "none", "video required");
  }

  // ---- audio
  for (size_t ci = 0; ci < audio_.size(); ++ci) {
    AudioChain& c = *audio_[ci];
    const std::string sfx = audio_.size() > 1 ? strf(" [a:%d]", c.streamIndex) : std::string();
    const LoudnessMeter& lm = c.loudness;
    const QcProfile::Loudness& L = p.audio.loudness;
    const double I = lm.integrated();
    if (L.targetLufs) {
      const double tol = L.toleranceLu ? *L.toleranceLu : 1.0;
      const bool ok = std::isfinite(I) && std::fabs(I - *L.targetLufs) <= tol + 1e-9;
      addItem("loudness.integrated", "Loudness", ok ? QcSeverity::Pass : QcSeverity::Fail,
              (ok ? "integrated loudness within tolerance" : (std::isfinite(I) ? (I < *L.targetLufs ? "integrated loudness below target" : "integrated loudness above target")
                                                                               : "integrated loudness not measurable (all gated)")) + sfx,
              lufs(I), strf("%.1f +/- %.1f LUFS", *L.targetLufs, tol));
    } else {
      addItem("loudness.integrated", "Loudness", QcSeverity::Info, "integrated loudness" + sfx, lufs(I), "not checked");
    }
    const double tp = lm.truePeak();
    if (L.maxTruePeakDbtp) {
      const bool ok = tp <= *L.maxTruePeakDbtp + 1e-9;
      addItem("loudness.truePeak", "Loudness", ok ? QcSeverity::Pass : QcSeverity::Fail, (ok ? "true peak within limit" : "true peak above limit") + sfx, dbtp(tp),
              strf("<= %.1f dBTP", *L.maxTruePeakDbtp));
    } else {
      addItem("loudness.truePeak", "Loudness", QcSeverity::Info, "true peak" + sfx, dbtp(tp), "not checked");
    }
    const double lra = lm.loudnessRange();
    if (L.maxLra) {
      const bool ok = lra <= *L.maxLra + 1e-9;
      addItem("loudness.range", "Loudness", ok ? QcSeverity::Pass : QcSeverity::Fail, (ok ? "loudness range within limit" : "loudness range above limit") + sfx, strf("%.1f LU", lra),
              strf("<= %.1f LU", *L.maxLra));
    } else {
      addItem("loudness.range", "Loudness", QcSeverity::Info, "loudness range" + sfx, strf("%.1f LU", lra), "not checked");
    }
    if (L.maxShortTermLufs) {
      const double v = lm.maxShortTerm();
      const bool ok = v <= *L.maxShortTermLufs + 1e-9;
      addItem("loudness.maxShortTerm", "Loudness", ok ? QcSeverity::Pass : QcSeverity::Fail, (ok ? "max short-term loudness within limit" : "max short-term loudness above limit") + sfx,
              lufs(v), strf("<= %.1f LUFS", *L.maxShortTermLufs));
    } else {
      addItem("loudness.maxShortTerm", "Loudness", QcSeverity::Info, "max short-term loudness" + sfx, lufs(lm.maxShortTerm()), "not checked");
    }
    if (L.maxMomentaryLufs) {
      const double v = lm.maxMomentary();
      const bool ok = v <= *L.maxMomentaryLufs + 1e-9;
      addItem("loudness.maxMomentary", "Loudness", ok ? QcSeverity::Pass : QcSeverity::Fail, (ok ? "max momentary loudness within limit" : "max momentary loudness above limit") + sfx,
              lufs(v), strf("<= %.1f LUFS", *L.maxMomentaryLufs));
    } else {
      addItem("loudness.maxMomentary", "Loudness", QcSeverity::Info, "max momentary loudness" + sfx, lufs(lm.maxMomentary()), "not checked");
    }
    // silence
    checkSegments(c.silence.segments(), "silence", "Detector", "silence", p.audio.silence.maxDurationSec, p.audio.silence.startMaxSec, p.audio.silence.endMaxSec);
    // clipping
    {
      const auto& cs = c.errors.clipping();
      if (p.audio.clipping.maxCount) {
        const bool ok = cs.runs <= *p.audio.clipping.maxCount;
        addItem("clipping", "Detector", ok ? QcSeverity::Pass : QcSeverity::Fail, (ok ? "clipping within limit" : "clipping detected") + sfx,
                strf("%lld run(s), max run %lld samples, %.3f s", static_cast<long long>(cs.runs), static_cast<long long>(cs.maxRun), cs.totalDurationSec),
                strf("<= %d run(s)", *p.audio.clipping.maxCount), rangesOf(c.errors.clippingSegments()));
      } else {
        addItem("clipping", "Detector", cs.runs ? QcSeverity::Warning : QcSeverity::Info, (cs.runs ? "clipping detected" : "no clipping") + sfx,
                strf("%lld run(s)", static_cast<long long>(cs.runs)), "not checked", rangesOf(c.errors.clippingSegments()));
      }
    }
    // other audio errors
    {
      const AudioErrorDetector& e = c.errors;
      std::vector<std::string> parts;
      std::vector<QcTimeRange> ranges;
      auto addSeg = [&](const std::vector<Segment>& s, const char* what) {
        if (s.empty()) return;
        parts.push_back(strf("%zu %s", s.size(), what));
        auto r = rangesOf(s);
        ranges.insert(ranges.end(), r.begin(), r.end());
      };
      addSeg(e.dcOffsetSegments(), "DC offset segment(s)");
      addSeg(e.imbalanceSegments(), "channel imbalance segment(s)");
      addSeg(e.phaseInvertedSegments(), "phase inversion segment(s)");
      addSeg(e.dropouts(), "dropout(s)");
      if (e.gapCount()) parts.push_back(strf("%lld timestamp gap(s)", static_cast<long long>(e.gapCount())));
      if (e.overlapCount()) parts.push_back(strf("%lld timestamp overlap(s)", static_cast<long long>(e.overlapCount())));
      const bool ok = parts.empty();
      std::string meas = ok ? "none" : join(parts, ", ");
      if (!e.monoSegments().empty()) meas += ok ? "mono content (L = R)" : "; mono content (L = R)";
      addItem("audio.errors", "Audio", ok ? QcSeverity::Pass : QcSeverity::Warning, (ok ? "no audio errors" : "audio errors detected") + sfx, meas, "none", ranges);
    }
  }
  if (audio_.empty() && p.hasAudioSection && p.audio.required && !haveDescriptor_) {
    addItem("audio.present", "Audio", QcSeverity::Fail, "no audio frames analysed", "none", "audio required");
  }

  // ---- A/V timing
  if (haveVideo_ && haveAudio_ && firstVideoSec_ >= 0.0 && firstAudioSec_ >= 0.0) {
    const double offsetMs = (firstAudioSec_ - firstVideoSec_) * 1000.0;
    const double vDur = lastVideoSec_ + videoFrameDur_ - firstVideoSec_;
    const double aDur = lastAudioEndSec_ - firstAudioSec_;
    const double driftMs = (aDur - vDur) * 1000.0;
    if (p.timing.avSyncMaxMs) {
      const bool ok = std::fabs(offsetMs) <= *p.timing.avSyncMaxMs + 1e-9;
      addItem("timing.avSync", "Timing", ok ? QcSeverity::Pass : QcSeverity::Fail, ok ? "A/V start offset within limit" : "A/V start offset above limit",
              strf("audio %+.1f ms vs video (end drift %+.1f ms)", offsetMs, driftMs), strf("|offset| <= %.0f ms", *p.timing.avSyncMaxMs));
    } else {
      addItem("timing.avSync", "Timing", QcSeverity::Info, "A/V start offset", strf("audio %+.1f ms vs video (end drift %+.1f ms)", offsetMs, driftMs), "not checked");
    }
    if (p.timing.durationMatchMs) {
      const bool ok = std::fabs(driftMs) <= *p.timing.durationMatchMs + 1e-9;
      addItem("timing.durationMatch", "Timing", ok ? QcSeverity::Pass : QcSeverity::Fail, ok ? "audio and video durations match" : "audio and video durations differ",
              strf("video %.3f s, audio %.3f s", vDur, aDur), strf("|diff| <= %.0f ms", *p.timing.durationMatchMs));
    } else {
      addItem("timing.durationMatch", "Timing", QcSeverity::Info, "audio/video durations", strf("video %.3f s, audio %.3f s", vDur, aDur), "not checked");
    }
  }
}

}  // namespace qc
}  // namespace mats
