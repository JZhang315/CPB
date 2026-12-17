#include "mats/net/DashSource.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <thread>

#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/net/HttpClient.h"
#include "mats/net/Url.h"

namespace mats {
namespace net {

Json DashStats::toJson() const {
  Json j = Json::object();
  j["dynamic"] = dynamic;
  j["videoRepresentation"] = videoRepresentation;
  j["audioRepresentation"] = audioRepresentation;
  j["videoBandwidth"] = static_cast<long long>(videoBandwidth);
  j["audioBandwidth"] = static_cast<long long>(audioBandwidth);
  j["segmentsDownloaded"] = static_cast<long long>(segmentsDownloaded);
  j["bytesDownloaded"] = static_cast<long long>(bytesDownloaded);
  j["lastSegmentNumber"] = static_cast<long long>(lastSegmentNumber);
  j["lastSegmentDurationSec"] = lastSegmentDurationSec;
  j["lastDownloadMs"] = lastDownloadMs;
  j["downloadRatio"] = downloadRatio;
  j["mpdReloads"] = static_cast<long long>(mpdReloads);
  j["mpdErrors"] = static_cast<long long>(mpdErrors);
  j["segmentErrors"] = static_cast<long long>(segmentErrors);
  j["stalls"] = static_cast<long long>(stalls);
  j["liveEdgeSec"] = liveEdgeSec;
  j["positionSec"] = positionSec;
  j["periodIndex"] = periodIndex;
  return j;
}

namespace {
SourceOptions optionsFromUrl(const std::string& url, const SourceOptions& base) {
  SourceOptions o = base;
  ParsedUrl p;
  if (parseUrl(url, &p)) o.applyUrl(p);
  return o;
}
constexpr int kMaxRetries = 1;
constexpr int kRetryDelayMs = 500;
}  // namespace

struct DashSource::Impl {
  struct Track {
    std::string name;       // "video" / "audio"
    std::string tag;        // name + ":" + representation id
    std::string repId;
    DashRepresentation rep;
    ContentHint hint = ContentHint::FMP4;
    bool initPending = true;
    std::deque<DashSegmentRef> queue;
    double nextFromSec = 0;  // generate segments with start >= nextFromSec
    bool exhausted = false;  // static MPD: all segments generated
    int retries = 0;
  };

  std::string mpdUrl;        // current MPD location (may change via MPD@Location)
  HttpClient client;
  DashMpd mpd;
  DashStats stats;
  size_t periodIndex = 0;
  std::string periodId;
  std::vector<Track> tracks;
  // active download (stream is owned by the reading thread; activeStream mirrors it for interrupt())
  std::unique_ptr<HttpStream> stream;
  std::mutex streamMutex;
  HttpStream* activeStream = nullptr;
  size_t curTrack = 0;
  bool curIsInit = false;
  DashSegmentRef curSeg;
  int64_t curStartMono = 0;
  size_t curBytes = 0;
  size_t curDelivered = 0;
  std::vector<uint8_t> carry;
  int64_t lastMpdFetchMono = 0;
  int64_t lastProgressMono = 0;
  bool stallActive = false;
  int64_t retryNotBeforeMono = 0;
  std::atomic<bool> abort{false};
  mutable std::mutex mutex;
};

DashSource::DashSource(const std::string& url, const SourceOptions& options)
    : InputSource(url, optionsFromUrl(url, options)), impl_(new Impl) {
  // keep the query (CDN tokens) but drop MATS options (video=, audio=, delay=...) and the fragment
  impl_->mpdUrl = removeQueryParams(url, httpSourceOptionKeys());
  size_t h = impl_->mpdUrl.find('#');
  if (h != std::string::npos) impl_->mpdUrl = impl_->mpdUrl.substr(0, h);
}

DashSource::~DashSource() { DashSource::close(); }

bool DashSource::isLive() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->mpd.dynamic;
}

DashStats DashSource::dashStats() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->stats;
}

const DashMpd& DashSource::mpd() const { return impl_->mpd; }

std::string DashSource::description() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  std::string d = "DASH " + url();
  d += impl_->mpd.dynamic ? " (live)" : " (on demand)";
  if (!impl_->stats.videoRepresentation.empty()) d += " video=" + impl_->stats.videoRepresentation;
  if (!impl_->stats.audioRepresentation.empty()) d += " audio=" + impl_->stats.audioRepresentation;
  return d;
}

Status DashSource::fetchMpd(bool initial) {
  Impl& d = *impl_;
  std::string text;
  HttpResponse resp;
  Status s = d.client.getText(d.mpdUrl, &text, &resp);
  d.lastMpdFetchMono = nowMonotonicNs();
  if (!s.ok()) return s;
  DashMpd m;
  std::string err;
  std::string base = resp.finalUrl.empty() ? d.mpdUrl : resp.finalUrl;
  if (!DashMpd::parse(text, base, &m, &err)) return Status::Error(err);
  if (m.periods.empty()) return Status::Error("MPD contains no Period");
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    d.mpd = m;
    if (!initial) ++d.stats.mpdReloads;
    d.stats.dynamic = m.dynamic;
  }
  if (!m.location.empty()) d.mpdUrl = m.location;
  return Status::Ok();
}

Status DashSource::selectTracks(size_t pi, bool keepPositions) {
  Impl& d = *impl_;
  const DashMpd& m = d.mpd;
  if (pi >= m.periods.size()) return Status::Error("period index out of range");
  const DashPeriod& period = m.periods[pi];
  std::vector<Impl::Track> tracks;

  const DashAdaptationSet* video = period.firstVideo();
  if (video) {
    int idx = -1;
    if (!options_.dashVideoRepresentation.empty()) {
      idx = video->findRepresentation(options_.dashVideoRepresentation);
      if (idx < 0) {
        // search all adaptation sets
        for (const DashAdaptationSet& a : period.adaptationSets) {
          int i = a.findRepresentation(options_.dashVideoRepresentation);
          if (i >= 0) {
            video = &a;
            idx = i;
            break;
          }
        }
      }
      if (idx < 0) return Status::Error("video representation '" + options_.dashVideoRepresentation + "' not found in MPD");
    } else {
      idx = video->highestBandwidthIndex(options_.maxBandwidth);
    }
    if (idx >= 0) {
      Impl::Track t;
      t.name = "video";
      t.rep = video->representations[size_t(idx)];
      t.repId = t.rep.id;
      t.tag = "video:" + t.rep.id;
      t.hint = video->isTs() ? ContentHint::TS : ContentHint::FMP4;
      tracks.push_back(t);
    }
  }
  bool tsOnly = !tracks.empty() && tracks[0].hint == ContentHint::TS;
  if (!tsOnly && toLower(options_.dashAudioRepresentation) != "none") {
    const DashAdaptationSet* audio = period.firstAudio();
    int idx = -1;
    if (!options_.dashAudioRepresentation.empty()) {
      for (const DashAdaptationSet& a : period.adaptationSets) {
        int i = a.findRepresentation(options_.dashAudioRepresentation);
        if (i >= 0) {
          audio = &a;
          idx = i;
          break;
        }
      }
      if (idx < 0) return Status::Error("audio representation '" + options_.dashAudioRepresentation + "' not found in MPD");
    } else if (audio) {
      idx = 0;
    }
    if (audio && idx >= 0) {
      Impl::Track t;
      t.name = "audio";
      t.rep = audio->representations[size_t(idx)];
      t.repId = t.rep.id;
      t.tag = "audio:" + t.rep.id;
      t.hint = ContentHint::FMP4;
      tracks.push_back(t);
    }
  }
  if (tracks.empty()) {
    // fall back to the first representation of the first adaptation set (e.g. muxed TS without contentType)
    for (const DashAdaptationSet& a : period.adaptationSets) {
      if (a.representations.empty()) continue;
      Impl::Track t;
      t.name = a.isAudio() ? "audio" : "video";
      t.rep = a.representations[0];
      t.repId = t.rep.id;
      t.tag = t.name + ":" + t.rep.id;
      t.hint = a.isTs() ? ContentHint::TS : ContentHint::FMP4;
      tracks.push_back(t);
      break;
    }
  }
  if (tracks.empty()) return Status::Error("MPD has no usable representation");

  if (keepPositions) {
    // same period: keep delivery positions, refresh representation data (BaseURL/timeline may change)
    for (Impl::Track& nt : tracks) {
      for (const Impl::Track& ot : d.tracks) {
        if (ot.name == nt.name) {
          nt.initPending = ot.initPending || ot.repId != nt.repId;
          nt.queue = ot.queue;
          nt.nextFromSec = ot.nextFromSec;
          nt.exhausted = ot.exhausted;
        }
      }
    }
  }
  d.periodIndex = pi;
  d.periodId = period.id;
  d.tracks = tracks;
  std::lock_guard<std::mutex> lock(d.mutex);
  d.stats.periodIndex = int(pi);
  d.stats.videoRepresentation.clear();
  d.stats.audioRepresentation.clear();
  d.stats.videoBandwidth = d.stats.audioBandwidth = 0;
  for (const Impl::Track& t : d.tracks) {
    if (t.name == "video") {
      d.stats.videoRepresentation = t.repId;
      d.stats.videoBandwidth = t.rep.bandwidth;
    } else {
      d.stats.audioRepresentation = t.repId;
      d.stats.audioBandwidth = t.rep.bandwidth;
    }
  }
  return Status::Ok();
}

Status DashSource::open() {
  close();
  Impl& d = *impl_;
  d.abort = false;
  d.client.setDefaultTimeouts(options_.connectTimeoutMs, options_.httpReadTimeoutMs);
  d.client.setDefaultTlsVerify(options_.tlsVerify);
  d.client.setDefaultUserAgent(options_.userAgent);
  d.client.setDefaultHeaders(options_.httpHeaders);
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    d.stats = DashStats();
  }
  d.tracks.clear();
  d.stream.reset();
  d.carry.clear();
  d.retryNotBeforeMono = 0;
  d.stallActive = false;

  Status s = fetchMpd(true);
  if (!s.ok()) {
    Json det = Json::object();
    det["url"] = d.mpdUrl;
    det["error"] = s.message();
    emitEvent(Severity::Error, "dash_mpd_error", "MPD download/parse failed: " + s.message(), det);
    return fail("DASH MPD error: " + s.message());
  }
  s = selectTracks(d.mpd.dynamic ? d.mpd.periods.size() - 1 : 0, false);
  if (!s.ok()) return fail(s.message());
  if (interruptRequested()) return fail("interrupted");

  // initial positions
  const DashPeriod& period = d.mpd.periods[d.periodIndex];
  if (d.mpd.dynamic) {
    double segDur = DashMpd::segmentDurationSec(d.tracks[0].rep);
    double edge = d.mpd.liveEdgeSec(d.periodIndex, d.tracks[0].rep, nowWallNs(), options_.dashPresentationDelaySec);
    for (Impl::Track& t : d.tracks) {
      double sd = DashMpd::segmentDurationSec(t.rep);
      if (sd <= 0) sd = segDur;
      t.nextFromSec = edge > sd ? edge - sd : 0.0;
    }
    std::lock_guard<std::mutex> lock(d.mutex);
    d.stats.liveEdgeSec = edge;
  } else {
    for (Impl::Track& t : d.tracks) {
      std::vector<DashSegmentRef> refs = DashMpd::segments(period, t.rep, 0, 0);
      t.queue.assign(refs.begin(), refs.end());
      t.exhausted = true;
    }
  }
  d.lastProgressMono = nowMonotonicNs();
  markOpened();
  return Status::Ok();
}

void DashSource::close() {
  Impl& d = *impl_;
  d.abort = true;
  {
    std::lock_guard<std::mutex> lock(d.streamMutex);
    d.activeStream = nullptr;
  }
  if (d.stream) {
    d.stream->abort();
    d.stream->close();
    d.stream.reset();
  }
  d.client.abort();
  d.carry.clear();
  markClosed();
}

void DashSource::interrupt() {
  InputSource::interrupt();
  Impl& d = *impl_;
  d.abort = true;
  d.client.abort();
  std::lock_guard<std::mutex> lock(d.streamMutex);
  if (d.activeStream) d.activeStream->abort();
}

bool DashSource::advancePeriod() {
  Impl& d = *impl_;
  if (d.mpd.dynamic || d.periodIndex + 1 >= d.mpd.periods.size()) return false;
  size_t next = d.periodIndex + 1;
  Status s = selectTracks(next, false);
  if (!s.ok()) {
    setLastError(s.message());
    Json det = Json::object();
    det["period"] = static_cast<long long>(next);
    det["error"] = s.message();
    emitEvent(Severity::Warning, "dash_period_error", "cannot play period " + std::to_string(next) + ": " + s.message(), det);
    d.periodIndex = next;  // skip it
    d.tracks.clear();
    return true;
  }
  const DashPeriod& period = d.mpd.periods[d.periodIndex];
  for (Impl::Track& t : d.tracks) {
    std::vector<DashSegmentRef> refs = DashMpd::segments(period, t.rep, 0, 0);
    t.queue.assign(refs.begin(), refs.end());
    t.exhausted = true;
  }
  Json det = Json::object();
  det["period"] = static_cast<long long>(d.periodIndex);
  det["id"] = period.id;
  det["startSec"] = period.startSec;
  emitEvent(Severity::Info, "dash_period_change", "DASH period " + std::to_string(d.periodIndex) + " started", det);
  return true;
}

bool DashSource::refillQueues() {
  Impl& d = *impl_;
  bool progressed = false;
  if (d.mpd.periods.empty()) return false;
  if (!d.mpd.dynamic) {
    const DashPeriod& period = d.mpd.periods[d.periodIndex];
    for (Impl::Track& t : d.tracks) {
      if (t.exhausted) continue;
      std::vector<DashSegmentRef> refs = DashMpd::segments(period, t.rep, 0, 0);
      t.queue.assign(refs.begin(), refs.end());
      t.exhausted = true;
      progressed = progressed || !refs.empty();
    }
    return progressed;
  }
  int64_t now = nowMonotonicNs();
  double mup = d.mpd.minimumUpdatePeriodSec > 0 ? d.mpd.minimumUpdatePeriodSec : 2.0;
  if (mup < 1.0) mup = 1.0;
  if (now - d.lastMpdFetchMono >= int64_t(mup * 1e9)) {
    std::string oldPeriod = d.periodId;
    Status s = fetchMpd(false);
    if (!s.ok()) {
      {
        std::lock_guard<std::mutex> lock(d.mutex);
        ++d.stats.mpdErrors;
      }
      Json det = Json::object();
      det["url"] = d.mpdUrl;
      det["error"] = s.message();
      emitEvent(Severity::Warning, "dash_mpd_error", "MPD refresh failed: " + s.message(), det);
      setLastError(s.message());
    } else {
      const DashPeriod& last = d.mpd.periods.back();
      bool samePeriod = last.id == oldPeriod || (last.id.empty() && d.mpd.periods.size() - 1 == d.periodIndex);
      Status ts = selectTracks(d.mpd.periods.size() - 1, samePeriod);
      if (!ts.ok()) {
        setLastError(ts.message());
      } else if (!samePeriod) {
        for (Impl::Track& t : d.tracks) {
          t.queue.clear();
          t.nextFromSec = 0;
          t.initPending = true;
        }
      }
    }
  }
  if (d.tracks.empty()) return false;
  const DashPeriod& period = d.mpd.periods[d.periodIndex];
  double edge = d.mpd.liveEdgeSec(d.periodIndex, d.tracks[0].rep, nowWallNs(), options_.dashPresentationDelaySec);
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    d.stats.liveEdgeSec = edge;
  }
  for (Impl::Track& t : d.tracks) {
    if (edge <= t.nextFromSec) continue;
    std::vector<DashSegmentRef> refs = DashMpd::segments(period, t.rep, t.nextFromSec, edge);
    for (const DashSegmentRef& r : refs) {
      if (r.startSec < t.nextFromSec) continue;
      t.queue.push_back(r);
      t.nextFromSec = r.startSec + (r.durationSec > 0 ? r.durationSec * 0.5 : 1e-3);
      progressed = true;
    }
  }
  return progressed;
}

Status DashSource::startDownload(size_t trackIndex, bool init) {
  Impl& d = *impl_;
  Impl::Track& t = d.tracks[trackIndex];
  std::string url;
  int64_t rs = -1, re = -1;
  DashSegmentRef seg;
  if (init) {
    url = DashMpd::initUrl(t.rep, &rs, &re);
    if (url.empty()) {
      t.initPending = false;
      return Status::Ok();
    }
    seg.url = url;
    seg.rangeStart = rs;
    seg.rangeEnd = re;
  } else {
    if (t.queue.empty()) return Status::Ok();
    seg = t.queue.front();
    url = seg.url;
    rs = seg.rangeStart;
    re = seg.rangeEnd;
  }
  HttpRequest req = d.client.makeRequest(url);
  if (rs >= 0) {
    req.rangeStart = rs;
    req.rangeEnd = re;
  }
  std::unique_ptr<HttpStream> st(new HttpStream());
  {
    std::lock_guard<std::mutex> lock(d.streamMutex);
    d.activeStream = st.get();
  }
  HttpResponse resp;
  Status s = st->open(req, &resp);
  if (d.abort.load()) {
    std::lock_guard<std::mutex> lock(d.streamMutex);
    d.activeStream = nullptr;
    return Status::Ok();  // interrupted: read() returns, the reading thread closes the source
  }
  if (s.ok() && !resp.isSuccess()) s = Status::Error("HTTP " + std::to_string(resp.status));
  if (!s.ok()) {
    {
      std::lock_guard<std::mutex> lock(d.streamMutex);
      d.activeStream = nullptr;
    }
    {
      std::lock_guard<std::mutex> lock(d.mutex);
      ++d.stats.segmentErrors;
    }
    Json det = Json::object();
    det["url"] = url;
    det["init"] = init;
    det["error"] = s.message();
    det["status"] = resp.status;
    emitEvent(Severity::Warning, "dash_segment_error",
              std::string(init ? "init" : "media") + " segment download failed: " + url + " (" + s.message() + ")", det);
    setLastError(s.message());
    if (++t.retries <= kMaxRetries) {
      d.retryNotBeforeMono = nowMonotonicNs() + int64_t(kRetryDelayMs) * 1000000LL;
      return Status::Ok();
    }
    t.retries = 0;
    if (init) return fail("DASH init segment unavailable: " + url);
    t.queue.pop_front();  // skip the segment
    return Status::Ok();
  }
  t.retries = 0;
  if (!init) t.queue.pop_front();
  d.stream = std::move(st);
  d.curTrack = trackIndex;
  d.curIsInit = init;
  d.curSeg = seg;
  d.curStartMono = nowMonotonicNs();
  d.curBytes = 0;
  d.curDelivered = 0;
  d.carry.clear();
  return Status::Ok();
}

void DashSource::finishDownload(bool ok, const std::string& error) {
  Impl& d = *impl_;
  Impl::Track& t = d.tracks[d.curTrack];
  int64_t now = nowMonotonicNs();
  if (ok) {
    std::lock_guard<std::mutex> lock(d.mutex);
    if (d.curIsInit) {
      t.initPending = false;
    } else {
      ++d.stats.segmentsDownloaded;
      d.stats.lastSegmentNumber = d.curSeg.number;
      d.stats.lastSegmentDurationSec = d.curSeg.durationSec;
      d.stats.lastDownloadMs = double(now - d.curStartMono) / 1e6;
      d.stats.downloadRatio = d.stats.lastDownloadMs > 0 ? d.curSeg.durationSec * 1000.0 / d.stats.lastDownloadMs : 0;
      d.stats.positionSec = d.mpd.periods[d.periodIndex].startSec + d.curSeg.startSec;
    }
    d.lastProgressMono = now;
    d.stallActive = false;
  } else if (d.abort.load()) {
    // interrupted: not a segment error
  } else {
    {
      std::lock_guard<std::mutex> lock(d.mutex);
      ++d.stats.segmentErrors;
    }
    Json det = Json::object();
    det["url"] = d.curSeg.url;
    det["init"] = d.curIsInit;
    det["error"] = error;
    emitEvent(Severity::Warning, "dash_segment_error", "segment download aborted: " + d.curSeg.url + " (" + error + ")", det);
    setLastError(error);
    if (d.curIsInit) t.initPending = ++t.retries > kMaxRetries ? false : true;
  }
  {
    std::lock_guard<std::mutex> lock(d.streamMutex);
    d.activeStream = nullptr;
  }
  d.stream.reset();
  d.carry.clear();
}

Status DashSource::pumpDownload(DataChunk* chunk, int timeoutMs, bool* delivered) {
  Impl& d = *impl_;
  *delivered = false;
  Impl::Track& t = d.tracks[d.curTrack];
  size_t want = options_.chunkSize ? options_.chunkSize : 64 * 1024;
  if (t.hint == ContentHint::TS) want = std::max<size_t>(188, (want / 188) * 188);
  std::vector<uint8_t> buf(want);
  int n = d.stream->read(buf.data(), want, timeoutMs);
  auto deliver = [&](std::vector<uint8_t>&& data) {
    chunk->data = std::move(data);
    chunk->hint = t.hint;
    chunk->isInit = d.curIsInit;
    chunk->track = t.tag;
    chunk->uri = d.curSeg.url;
    chunk->byteOffset = int64_t(d.curDelivered);
    chunk->mediaTimeSec = d.curIsInit ? -1.0 : d.mpd.periods[d.periodIndex].startSec + d.curSeg.startSec;
    d.curDelivered += chunk->data.size();
    stampChunk(chunk, nowMonotonicNs(), nowWallNs());
    *delivered = true;
  };
  if (n > 0) {
    d.curBytes += size_t(n);
    {
      std::lock_guard<std::mutex> lock(d.mutex);
      d.stats.bytesDownloaded += uint64_t(n);
    }
    if (t.hint == ContentHint::TS) {
      d.carry.insert(d.carry.end(), buf.begin(), buf.begin() + n);
      size_t aligned = (d.carry.size() / 188) * 188;
      if (aligned == 0) return Status::Ok();
      std::vector<uint8_t> out(d.carry.begin(), d.carry.begin() + std::ptrdiff_t(aligned));
      d.carry.erase(d.carry.begin(), d.carry.begin() + std::ptrdiff_t(aligned));
      deliver(std::move(out));
    } else {
      buf.resize(size_t(n));
      deliver(std::move(buf));
    }
    return Status::Ok();
  }
  if (n == 0) {
    if (!d.carry.empty()) {
      std::vector<uint8_t> out = std::move(d.carry);
      d.carry.clear();
      deliver(std::move(out));
    }
    finishDownload(true, "");
    return Status::Ok();
  }
  if (n == -2) return Status::Ok();  // timeout, still downloading
  finishDownload(false, d.stream ? d.stream->lastError() : "read error");
  return Status::Ok();
}

Status DashSource::read(DataChunk* chunk, int timeoutMs) {
  if (!chunk) return Status::Error("null chunk");
  chunk->clear();
  if (!isOpen()) return Status::Error("DASH source not open");
  if (eof()) return Status::Ok();
  Impl& d = *impl_;
  if (timeoutMs < 0) timeoutMs = 0;
  const int64_t deadline = nowMonotonicNs() + int64_t(timeoutMs) * 1000000LL;
  auto remainingMs = [&]() {
    int64_t r = (deadline - nowMonotonicNs()) / 1000000LL;
    return r < 0 ? 0 : int(r);
  };
  while (!d.abort) {
    if (d.stream) {
      bool delivered = false;
      Status s = pumpDownload(chunk, remainingMs(), &delivered);
      if (!s.ok()) return s;
      if (delivered) return Status::Ok();
      if (d.stream) return Status::Ok();  // timeout while downloading
      continue;                           // segment finished -> next
    }
    int64_t now = nowMonotonicNs();
    if (d.retryNotBeforeMono > now) {
      int64_t waitNs = std::min<int64_t>(d.retryNotBeforeMono - now, deadline - now);
      if (waitNs > 0) std::this_thread::sleep_for(std::chrono::nanoseconds(waitNs));
      if (nowMonotonicNs() >= deadline) return Status::Ok();
      continue;
    }
    // init segments first
    bool started = false;
    for (size_t i = 0; i < d.tracks.size() && !started; ++i) {
      if (!d.tracks[i].initPending) continue;
      Status s = startDownload(i, true);
      if (!s.ok()) return s;
      started = true;  // either a stream started, a retry was scheduled or the init was skipped
    }
    if (started) {
      if (!d.stream && d.retryNotBeforeMono <= nowMonotonicNs()) continue;
      continue;
    }
    // next media segment: earliest start, video first on ties
    int best = -1;
    for (size_t i = 0; i < d.tracks.size(); ++i) {
      if (d.tracks[i].queue.empty()) continue;
      if (best < 0 || d.tracks[i].queue.front().startSec < d.tracks[size_t(best)].queue.front().startSec - 1e-6) best = int(i);
    }
    if (best >= 0) {
      Status s = startDownload(size_t(best), false);
      if (!s.ok()) return s;
      continue;
    }
    if (refillQueues()) continue;
    if (!d.mpd.dynamic) {
      if (advancePeriod()) continue;  // multi-period VoD: next period
      setEof(true);
      return Status::Ok();
    }
    // live: wait for the live edge to advance
    double segDur = d.tracks.empty() ? 2.0 : DashMpd::segmentDurationSec(d.tracks[0].rep);
    if (segDur <= 0) segDur = 2.0;
    int64_t stallNs = int64_t((2.0 * segDur + 2.0) * 1e9);
    if (!d.stallActive && now - d.lastProgressMono > stallNs) {
      d.stallActive = true;
      {
        std::lock_guard<std::mutex> lock(d.mutex);
        ++d.stats.stalls;
      }
      Json det = Json::object();
      det["sinceMs"] = double(now - d.lastProgressMono) / 1e6;
      det["liveEdgeSec"] = d.stats.liveEdgeSec;
      emitEvent(Severity::Warning, "dash_stall", strf("no new DASH segment for %.1f s", double(now - d.lastProgressMono) / 1e9), det);
    }
    int rem = remainingMs();
    if (rem <= 0) return Status::Ok();
    std::this_thread::sleep_for(std::chrono::milliseconds(std::min(rem, 100)));
    if (remainingMs() <= 0) return Status::Ok();
  }
  return Status::Ok();
}

}  // namespace net
}  // namespace mats
