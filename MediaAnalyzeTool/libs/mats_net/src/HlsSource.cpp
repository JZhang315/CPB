#include "mats/net/HlsSource.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <set>
#include <thread>

#include "TsUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/net/HttpClient.h"

namespace mats {
namespace net {

namespace {

SourceOptions optionsFromUrl(const std::string& url, const SourceOptions& base) {
  SourceOptions o = base;
  ParsedUrl p;
  if (parseUrl(url, &p)) o.applyUrl(p);
  return o;
}

// Removes MATS-specific query options so they are not sent to the server; keeps everything else.
std::string stripMatsParams(const std::string& url) { return removeQueryParams(url, httpSourceOptionKeys()); }

void sleepSlices(int64_t ns, const std::atomic<bool>& stop) {
  int64_t end = nowMonotonicNs() + ns;
  while (!stop.load()) {
    int64_t rem = end - nowMonotonicNs();
    if (rem <= 0) return;
    int64_t slice = rem < 50 * 1000000LL ? rem : 50 * 1000000LL;
    std::this_thread::sleep_for(std::chrono::nanoseconds(slice));
  }
}

ContentHint hintFromExtension(const std::string& uri) {
  std::string ext = urlPathExtension(uri);
  if (ext == "ts" || ext == "m2ts" || ext == "mts") return ContentHint::TS;
  if (ext == "m4s" || ext == "mp4" || ext == "m4v" || ext == "m4a" || ext == "cmfv" || ext == "cmfa") return ContentHint::FMP4;
  return ContentHint::Unknown;
}

ContentHint sniffHint(const std::vector<uint8_t>& d) {
  if (d.size() >= 376 && d[0] == 0x47 && d[188] == 0x47) return ContentHint::TS;
  if (d.size() >= 188 && d[0] == 0x47 && d.size() < 376) return ContentHint::TS;
  if (d.size() >= 8) {
    const char* box = reinterpret_cast<const char*>(d.data()) + 4;
    if (std::memcmp(box, "ftyp", 4) == 0 || std::memcmp(box, "styp", 4) == 0 || std::memcmp(box, "moof", 4) == 0 ||
        std::memcmp(box, "moov", 4) == 0 || std::memcmp(box, "sidx", 4) == 0 || std::memcmp(box, "emsg", 4) == 0 ||
        std::memcmp(box, "prft", 4) == 0)
      return ContentHint::FMP4;
  }
  return ContentHint::Unknown;
}

}  // namespace

Json HlsStats::toJson() const {
  Json j = Json::object();
  j["live"] = live;
  j["variantIndex"] = variantIndex;
  j["variantBandwidth"] = static_cast<long long>(variantBandwidth);
  j["variantUri"] = variantUri;
  j["variantSwitches"] = variantSwitches;
  j["segmentsDownloaded"] = static_cast<long long>(segmentsDownloaded);
  j["bytesDownloaded"] = static_cast<long long>(bytesDownloaded);
  j["currentMediaSequence"] = static_cast<long long>(currentMediaSequence);
  j["lastSegmentDurationSec"] = lastSegmentDurationSec;
  j["lastDownloadMs"] = lastDownloadMs;
  j["downloadRatio"] = downloadRatio;
  j["minDownloadRatio"] = minDownloadRatio;
  j["bufferSec"] = bufferSec;
  j["playlistReloads"] = static_cast<long long>(playlistReloads);
  j["playlistErrors"] = static_cast<long long>(playlistErrors);
  j["segmentErrors"] = static_cast<long long>(segmentErrors);
  j["stalls"] = static_cast<long long>(stalls);
  j["discontinuities"] = static_cast<long long>(discontinuities);
  j["initSegments"] = static_cast<long long>(initSegments);
  j["encrypted"] = encrypted;
  j["targetDuration"] = targetDuration;
  j["mediaSequence"] = static_cast<long long>(mediaSequence);
  j["endList"] = endList;
  return j;
}

struct HlsSource::Impl {
  HttpClient client;
  HttpStream seg;
  std::atomic<bool> closing{false};
  std::atomic<bool> live{false};
  std::atomic<int> pendingVariant{-1};
  std::string requestUrl;
  HlsPlaylist master;
  HlsPlaylist media;
  bool haveMaster = false;
  std::string mediaUrl;
  int variant = -1;
  HlsStats stats;
  mutable std::mutex statsMutex;
  // delivery state
  int64_t nextSeq = 0;
  bool segOpen = false;
  HlsSegment cur;
  int64_t segOffset = 0;
  int64_t segStartMono = 0;
  double segMediaTime = 0;
  ContentHint segHint = ContentHint::Unknown;
  bool segHintResolved = false;
  std::vector<uint8_t> remainder;
  int segRetries = 0;
  std::string mapUri;       // delivered init segment
  int64_t mapLen = -1, mapOff = -1;
  double cumulativeTime = 0;
  int64_t reloadDueMono = 0;
  int64_t lastNewSegmentMono = 0;
  bool stallReported = false;
  std::set<std::string> encryptedReported;

  template <class F>
  void updateStats(F f) {
    std::lock_guard<std::mutex> lock(statsMutex);
    f(stats);
  }

  void resetState() {
    seg.close();
    media = HlsPlaylist();
    mediaUrl.clear();
    pendingVariant.store(-1);
    {
      // master / haveMaster / variant are also read by selectVariant()/description() from other threads
      std::lock_guard<std::mutex> lock(statsMutex);
      master = HlsPlaylist();
      haveMaster = false;
      variant = -1;
      stats = HlsStats();
    }
    nextSeq = 0;
    segOpen = false;
    cur = HlsSegment();
    segOffset = 0;
    segStartMono = 0;
    segMediaTime = 0;
    segHint = ContentHint::Unknown;
    segHintResolved = false;
    remainder.clear();
    segRetries = 0;
    mapUri.clear();
    mapLen = mapOff = -1;
    cumulativeTime = 0;
    reloadDueMono = 0;
    lastNewSegmentMono = 0;
    stallReported = false;
    encryptedReported.clear();
    live.store(false);
  }

  using EmitFn = std::function<void(Severity, const std::string&, const std::string&, Json)>;

  void reportEncryption(const HlsPlaylist& pl, const EmitFn& emit) {
    for (const HlsSegment& s : pl.segments) {
      if (!s.encrypted) continue;
      std::string key = s.key.method + "|" + s.key.uri;
      if (encryptedReported.insert(key).second) {
        Json d = Json::object();
        d["method"] = s.key.method;
        d["keyUri"] = s.key.uri;
        d["keyFormat"] = s.key.keyFormat;
        d["mediaSequence"] = static_cast<long long>(s.mediaSequence);
        emit(Severity::Warning, "hls_encrypted",
             "HLS content is encrypted (" + s.key.method + "); segments are delivered undecrypted", d);
      }
    }
    if (pl.hasEncryption) updateStats([](HlsStats& st) { st.encrypted = true; });
  }

  double targetDuration() const { return media.targetDuration > 0 ? media.targetDuration : 2.0; }

  double bufferAhead() const {
    double d = 0;
    for (const HlsSegment& s : media.segments)
      if (s.mediaSequence >= nextSeq) d += s.duration;
    return d;
  }
};

HlsSource::HlsSource(const std::string& url, const SourceOptions& options)
    : InputSource(url, optionsFromUrl(url, options)), impl_(new Impl) {
  impl_->requestUrl = stripMatsParams(url);
}

HlsSource::~HlsSource() { HlsSource::close(); }

bool HlsSource::isLive() const { return impl_->live.load(); }

HlsStats HlsSource::hlsStats() const {
  std::lock_guard<std::mutex> lock(impl_->statsMutex);
  return impl_->stats;
}

const HlsPlaylist& HlsSource::masterPlaylist() const { return impl_->master; }
const HlsPlaylist& HlsSource::mediaPlaylist() const { return impl_->media; }
int HlsSource::selectedVariant() const {
  std::lock_guard<std::mutex> lock(impl_->statsMutex);
  return impl_->variant;
}

void HlsSource::interrupt() {
  InputSource::interrupt();
  Impl& im = *impl_;
  im.closing.store(true);
  im.client.abort();
  im.seg.abort();
}

Status HlsSource::selectVariant(int index) {
  Impl& im = *impl_;
  std::lock_guard<std::mutex> lock(im.statsMutex);
  if (!im.haveMaster) return Status::Error("no master playlist: variants not available");
  if (index < 0 || size_t(index) >= im.master.variants.size()) return Status::Error("variant index out of range");
  if (im.master.variants[size_t(index)].iFrameOnly) return Status::Error("cannot select an I-frame only variant");
  if (index == im.variant) return Status::Ok();
  im.pendingVariant.store(index);
  return Status::Ok();
}

Status HlsSource::open() {
  close();
  Impl& im = *impl_;
  im.closing.store(false);
  im.resetState();
  im.client.setDefaultTimeouts(options_.connectTimeoutMs, options_.httpReadTimeoutMs);
  im.client.setDefaultTlsVerify(options_.tlsVerify);
  im.client.setDefaultUserAgent(options_.userAgent);
  im.client.setDefaultHeaders(options_.httpHeaders);
  auto emit = [this](Severity sev, const std::string& code, const std::string& msg, Json d) {
    emitEvent(sev, code, msg, std::move(d));
  };

  auto fetchPlaylist = [&](const std::string& url, HlsPlaylist* out, std::string* finalUrl) -> Status {
    std::string text;
    HttpResponse resp;
    Status s = im.client.getText(url, &text, &resp);
    if (!s.ok()) {
      im.updateStats([](HlsStats& st) { ++st.playlistErrors; });
      Json d = Json::object();
      d["url"] = url;
      d["status"] = resp.status;
      emit(Severity::Error, "hls_playlist_error", "playlist request failed: " + s.message(), d);
      return s;
    }
    std::string err;
    if (!HlsPlaylist::parse(text, resp.finalUrl, out, &err)) {
      im.updateStats([](HlsStats& st) { ++st.playlistErrors; });
      Json d = Json::object();
      d["url"] = url;
      emit(Severity::Error, "hls_playlist_error", "invalid playlist: " + err, d);
      return Status::Error("invalid HLS playlist at " + url + ": " + err);
    }
    if (finalUrl) *finalUrl = resp.finalUrl;
    return Status::Ok();
  };

  HlsPlaylist pl;
  std::string finalUrl;
  Status s = fetchPlaylist(im.requestUrl, &pl, &finalUrl);
  if (!s.ok()) return fail(s.message());

  if (interruptRequested()) return fail("interrupted");
  if (pl.isMaster) {
    {
      std::lock_guard<std::mutex> lock(im.statsMutex);
      im.master = pl;
      im.haveMaster = true;
    }
    int idx = -1;
    if (options_.hlsVariant >= 0 && size_t(options_.hlsVariant) < pl.variants.size() &&
        !pl.variants[size_t(options_.hlsVariant)].iFrameOnly)
      idx = options_.hlsVariant;
    else
      idx = pl.selectVariant(options_.maxBandwidth);
    if (idx < 0) return fail("HLS master playlist contains no usable variant streams");
    const HlsVariant& v = pl.variants[size_t(idx)];
    HlsPlaylist media;
    std::string mediaFinal;
    s = fetchPlaylist(v.uri, &media, &mediaFinal);
    if (!s.ok()) return fail(s.message());
    if (media.isMaster) return fail("variant playlist is itself a master playlist: " + v.uri);
    im.media = media;
    im.mediaUrl = mediaFinal;
    im.updateStats([&](HlsStats& st) {
      im.variant = idx;
      st.variantIndex = idx;
      st.variantBandwidth = v.bandwidth;
      st.variantUri = v.uri;
    });
  } else {
    im.media = pl;
    im.mediaUrl = finalUrl;
  }

  // start position
  const HlsPlaylist& media = im.media;
  bool live = !media.endList;
  im.live.store(live);
  size_t startIdx = 0;
  if (live && !media.segments.empty()) {
    int back = options_.hlsLiveStartSegments > 0 ? options_.hlsLiveStartSegments : 3;
    startIdx = media.segments.size() > size_t(back) ? media.segments.size() - size_t(back) : 0;
  }
  im.nextSeq = media.segments.empty() ? media.mediaSequence : media.segments[startIdx].mediaSequence;
  im.cumulativeTime = 0;
  for (size_t i = 0; i < startIdx && i < media.segments.size(); ++i) im.cumulativeTime += media.segments[i].duration;
  int64_t now = nowMonotonicNs();
  im.reloadDueMono = now + int64_t(im.targetDuration() * 1e9);
  im.lastNewSegmentMono = now;
  im.updateStats([&](HlsStats& st) {
    st.live = live;
    st.targetDuration = media.targetDuration;
    st.mediaSequence = media.mediaSequence;
    st.endList = media.endList;
    st.bufferSec = im.bufferAhead();
  });
  im.reportEncryption(media, emit);
  markOpened();
  return Status::Ok();
}

void HlsSource::close() {
  Impl& im = *impl_;
  im.closing.store(true);
  im.client.abort();
  im.seg.abort();
  im.seg.close();
  im.segOpen = false;
  markClosed();
}

Status HlsSource::read(DataChunk* chunk, int timeoutMs) {
  if (!chunk) return Status::Error("null chunk");
  chunk->clear();
  Impl& im = *impl_;
  if (!isOpen()) return Status::Error("HLS source not open");
  if (eof()) return Status::Ok();
  if (timeoutMs < 0) timeoutMs = 0;
  const int64_t deadline = nowMonotonicNs() + int64_t(timeoutMs) * 1000000;
  auto remainingMs = [&deadline]() {
    int64_t rem = (deadline - nowMonotonicNs()) / 1000000;
    return rem < 0 ? 0 : int(rem);
  };
  auto emit = [this](Severity sev, const std::string& code, const std::string& msg, Json d) {
    emitEvent(sev, code, msg, std::move(d));
  };

  // ---- helpers operating on the current segment
  auto finishSegment = [&]() {
    im.seg.close();
    im.segOpen = false;
    double dlMs = double(nowMonotonicNs() - im.segStartMono) / 1e6;
    double ratio = dlMs > 0 ? im.cur.duration / (dlMs / 1000.0) : 0.0;
    im.cumulativeTime += im.cur.duration;
    im.nextSeq = im.cur.mediaSequence + 1;
    im.segRetries = 0;
    im.remainder.clear();
    im.updateStats([&](HlsStats& st) {
      ++st.segmentsDownloaded;
      st.lastSegmentDurationSec = im.cur.duration;
      st.lastDownloadMs = dlMs;
      st.downloadRatio = ratio;
      if (st.segmentsDownloaded == 1 || (ratio > 0 && ratio < st.minDownloadRatio)) st.minDownloadRatio = ratio;
      st.currentMediaSequence = im.cur.mediaSequence;
      st.bufferSec = im.bufferAhead();
    });
  };

  auto segmentError = [&](const std::string& why) {
    im.seg.close();
    im.segOpen = false;
    im.remainder.clear();
    im.updateStats([](HlsStats& st) { ++st.segmentErrors; });
    Json d = Json::object();
    d["uri"] = im.cur.uri;
    d["mediaSequence"] = static_cast<long long>(im.cur.mediaSequence);
    d["error"] = why;
    emit(Severity::Error, "hls_segment_error", "segment download failed: " + why, d);
    setLastError(why);
    if (im.segOffset == 0 && im.segRetries < 1) {
      ++im.segRetries;  // retry the same segment once
    } else {
      im.segRetries = 0;
      im.cumulativeTime += im.cur.duration;
      im.nextSeq = im.cur.mediaSequence + 1;
    }
  };

  auto openSegment = [&](const HlsSegment& seg) -> bool {
    HttpRequest req = im.client.makeRequest(seg.uri);
    req.keepAlive = false;
    if (seg.byteRangeLength >= 0) {
      req.rangeStart = seg.byteRangeOffset < 0 ? 0 : seg.byteRangeOffset;
      req.rangeEnd = req.rangeStart + seg.byteRangeLength - 1;
    }
    im.cur = seg;
    im.segOffset = 0;
    HttpResponse resp;
    Status s = im.seg.open(req, &resp);
    if (!s.ok()) {
      segmentError(s.message());
      return false;
    }
    if (!resp.isSuccess()) {
      segmentError(strf("HTTP %d", resp.status));
      return false;
    }
    im.segOpen = true;
    im.segStartMono = nowMonotonicNs();
    im.segMediaTime = im.cumulativeTime;
    im.remainder.clear();
    im.segHintResolved = false;
    if (options_.hint != ContentHint::Unknown) {
      im.segHint = options_.hint;
      im.segHintResolved = true;
    } else if (!seg.mapUri.empty()) {
      im.segHint = ContentHint::FMP4;
      im.segHintResolved = true;
    } else {
      im.segHint = hintFromExtension(seg.uri);
      if (im.segHint == ContentHint::Unknown)
        im.segHint = static_cast<ContentHint>(contentHintFromMime(resp.contentType(), ""));
      im.segHintResolved = im.segHint != ContentHint::Unknown;
    }
    if (seg.discontinuity) {
      im.updateStats([](HlsStats& st) { ++st.discontinuities; });
      Json d = Json::object();
      d["mediaSequence"] = static_cast<long long>(seg.mediaSequence);
      d["discontinuitySequence"] = static_cast<long long>(seg.discontinuitySequence);
      d["uri"] = seg.uri;
      emit(Severity::Info, "hls_discontinuity", "EXT-X-DISCONTINUITY before media sequence " + std::to_string(seg.mediaSequence), d);
    }
    im.updateStats([&](HlsStats& st) { st.currentMediaSequence = seg.mediaSequence; });
    return true;
  };

  // returns 1 chunk delivered, 0 nothing (timeout budget), 2 segment finished (no data), -1 error (handled)
  auto readSegmentPiece = [&]() -> int {
    size_t want = options_.chunkSize ? options_.chunkSize : 64 * 1024;
    if (im.segHint == ContentHint::TS) {
      want = (want / 188) * 188;
      if (want == 0) want = 188;
    }
    std::vector<uint8_t>& buf = im.remainder;
    bool finished = false;
    if (buf.size() < want) {
      size_t old = buf.size();
      buf.resize(want);
      int n = im.seg.read(buf.data() + old, want - old, remainingMs());
      if (n > 0) {
        buf.resize(old + size_t(n));
        im.updateStats([n](HlsStats& st) { st.bytesDownloaded += uint64_t(n); });
      } else {
        buf.resize(old);
        if (n == 0) finished = true;
        else if (n == -1) {
          if (im.closing.load()) return 0;
          segmentError(im.seg.lastError().empty() ? "read error" : im.seg.lastError());
          return -1;
        }
      }
    }
    if (!im.segHintResolved && !buf.empty() && (buf.size() >= 376 || finished)) {
      ContentHint h = sniffHint(buf);
      if (h != ContentHint::Unknown) im.segHint = h;
      im.segHintResolved = true;
      if (im.segHint == ContentHint::TS && !finished) return 0;  // re-evaluate alignment on the next call
    }
    size_t deliver = buf.size();
    if (!finished && im.segHint == ContentHint::TS) deliver = (deliver / 188) * 188;
    if (deliver > 0) {
      chunk->data.assign(buf.begin(), buf.begin() + ptrdiff_t(deliver));
      buf.erase(buf.begin(), buf.begin() + ptrdiff_t(deliver));
      chunk->hint = im.segHint;
      chunk->uri = im.cur.uri;
      chunk->byteOffset = im.segOffset;
      chunk->mediaTimeSec = im.segMediaTime;
      im.segOffset += int64_t(deliver);
      stampChunk(chunk, nowMonotonicNs(), nowWallNs());
      if (finished && buf.empty()) finishSegment();
      return 1;
    }
    if (finished) {
      finishSegment();
      return 2;
    }
    return 0;
  };

  auto deliverInit = [&](const HlsSegment& seg) -> bool {
    HttpRequest req = im.client.makeRequest(seg.mapUri);
    if (seg.mapByteRangeLength >= 0) {
      req.rangeStart = seg.mapByteRangeOffset < 0 ? 0 : seg.mapByteRangeOffset;
      req.rangeEnd = req.rangeStart + seg.mapByteRangeLength - 1;
    }
    HttpResponse resp;
    Status s = im.client.fetch(req, &resp);
    if (!s.ok() || !resp.isSuccess()) {
      std::string why = s.ok() ? strf("HTTP %d", resp.status) : s.message();
      im.updateStats([](HlsStats& st) { ++st.segmentErrors; });
      Json d = Json::object();
      d["uri"] = seg.mapUri;
      d["init"] = true;
      d["error"] = why;
      emit(Severity::Error, "hls_segment_error", "init segment download failed: " + why, d);
      setLastError(why);
      return false;
    }
    chunk->data = std::move(resp.body);
    chunk->isInit = true;
    chunk->hint = options_.hint != ContentHint::Unknown ? options_.hint : ContentHint::FMP4;
    chunk->uri = seg.mapUri;
    chunk->byteOffset = seg.mapByteRangeOffset < 0 ? 0 : seg.mapByteRangeOffset;
    chunk->mediaTimeSec = im.cumulativeTime;
    stampChunk(chunk, nowMonotonicNs(), nowWallNs());
    im.mapUri = seg.mapUri;
    im.mapLen = seg.mapByteRangeLength;
    im.mapOff = seg.mapByteRangeOffset;
    size_t n = chunk->data.size();
    im.updateStats([n](HlsStats& st) {
      ++st.initSegments;
      st.bytesDownloaded += n;
    });
    return true;
  };

  auto reloadPlaylist = [&]() {
    int64_t now = nowMonotonicNs();
    double td = im.targetDuration();
    double retry = td / 2 > 0.5 ? td / 2 : 0.5;
    std::string text;
    HttpResponse resp;
    Status s = im.client.getText(im.mediaUrl, &text, &resp);
    im.updateStats([](HlsStats& st) { ++st.playlistReloads; });
    HlsPlaylist pl;
    std::string err;
    bool ok = s.ok() && HlsPlaylist::parse(text, resp.finalUrl, &pl, &err) && !pl.isMaster;
    if (!ok) {
      std::string why = !s.ok() ? s.message() : (err.empty() ? "unexpected master playlist" : err);
      im.updateStats([](HlsStats& st) { ++st.playlistErrors; });
      Json d = Json::object();
      d["url"] = im.mediaUrl;
      d["status"] = resp.status;
      emit(Severity::Error, "hls_playlist_error", "playlist reload failed: " + why, d);
      setLastError(why);
      im.reloadDueMono = now + int64_t(retry * 1e9);
      return;
    }
    int64_t prevLast = im.media.lastMediaSequence();
    im.media = pl;
    bool newSegs = pl.lastMediaSequence() > prevLast;
    if (newSegs) {
      im.lastNewSegmentMono = now;
      im.stallReported = false;
      im.reloadDueMono = now + int64_t(im.targetDuration() * 1e9);
    } else {
      im.reloadDueMono = now + int64_t(retry * 1e9);
    }
    if (!pl.segments.empty() && im.nextSeq < pl.segments.front().mediaSequence) {
      Json d = Json::object();
      d["expected"] = static_cast<long long>(im.nextSeq);
      d["first"] = static_cast<long long>(pl.segments.front().mediaSequence);
      emit(Severity::Warning, "hls_sequence_jump",
           strf("playlist no longer contains media sequence %lld, resuming at %lld", (long long)im.nextSeq,
                (long long)pl.segments.front().mediaSequence),
           d);
      im.nextSeq = pl.segments.front().mediaSequence;
    }
    im.live.store(!pl.endList);
    im.updateStats([&](HlsStats& st) {
      st.live = !pl.endList;
      st.targetDuration = pl.targetDuration;
      st.mediaSequence = pl.mediaSequence;
      st.endList = pl.endList;
      st.bufferSec = im.bufferAhead();
    });
    im.reportEncryption(pl, emit);
  };

  auto checkStall = [&]() {
    if (im.media.endList || im.stallReported) return;
    int64_t now = nowMonotonicNs();
    double limit = 3.0 * im.targetDuration();
    if (double(now - im.lastNewSegmentMono) / 1e9 > limit) {
      im.stallReported = true;
      im.updateStats([](HlsStats& st) { ++st.stalls; });
      Json d = Json::object();
      d["secondsWithoutNewSegment"] = double(now - im.lastNewSegmentMono) / 1e9;
      d["lastMediaSequence"] = static_cast<long long>(im.media.lastMediaSequence());
      emit(Severity::Warning, "hls_stall", strf("no new segment for more than %.1f s", limit), d);
    }
  };

  auto applyVariantSwitch = [&]() {
    int idx = im.pendingVariant.exchange(-1);
    if (idx < 0 || idx == im.variant || !im.haveMaster || size_t(idx) >= im.master.variants.size()) return;
    const HlsVariant& v = im.master.variants[size_t(idx)];
    std::string text;
    HttpResponse resp;
    Status s = im.client.getText(v.uri, &text, &resp);
    HlsPlaylist pl;
    std::string err;
    if (!s.ok() || !HlsPlaylist::parse(text, resp.finalUrl, &pl, &err) || pl.isMaster) {
      im.updateStats([](HlsStats& st) { ++st.playlistErrors; });
      Json d = Json::object();
      d["url"] = v.uri;
      emit(Severity::Error, "hls_playlist_error", "variant switch failed: " + (s.ok() ? err : s.message()), d);
      return;
    }
    int from = im.variant;
    im.media = pl;
    im.mediaUrl = resp.finalUrl;
    im.mapUri.clear();  // init segment of the new variant must be delivered again
    im.mapLen = im.mapOff = -1;
    if (!pl.findBySequence(im.nextSeq) && !pl.segments.empty()) {
      size_t back = size_t(options_.hlsLiveStartSegments > 0 ? options_.hlsLiveStartSegments : 3);
      size_t idxStart = (!pl.endList && pl.segments.size() > back) ? pl.segments.size() - back : 0;
      im.nextSeq = pl.segments[idxStart].mediaSequence;
    }
    im.live.store(!pl.endList);
    im.updateStats([&](HlsStats& st) {
      im.variant = idx;
      ++st.variantSwitches;
      st.variantIndex = idx;
      st.variantBandwidth = v.bandwidth;
      st.variantUri = v.uri;
      st.live = !pl.endList;
      st.targetDuration = pl.targetDuration;
      st.mediaSequence = pl.mediaSequence;
      st.endList = pl.endList;
    });
    Json d = Json::object();
    d["from"] = from;
    d["to"] = idx;
    d["bandwidth"] = static_cast<long long>(v.bandwidth);
    d["uri"] = v.uri;
    emit(Severity::Info, "hls_variant_switch", strf("switched to variant %d (%s)", idx, humanBitrate(double(v.bandwidth)).c_str()), d);
    im.reportEncryption(pl, emit);
  };

  // ---- main loop
  int guard = 0;
  while (!im.closing.load()) {
    if (++guard > 10000) return Status::Ok();  // safety net against pathological playlists
    if (im.segOpen) {
      int rc = readSegmentPiece();
      if (rc == 1) return Status::Ok();
      if (rc == 0) return Status::Ok();  // timeout budget used up, segment stays open
      continue;                           // finished or error: pick the next segment
    }
    if (im.pendingVariant.load() >= 0) applyVariantSwitch();
    const HlsSegment* seg = im.media.findBySequence(im.nextSeq);
    if (seg) {
      if (!seg->mapUri.empty() &&
          (seg->mapUri != im.mapUri || seg->mapByteRangeLength != im.mapLen || seg->mapByteRangeOffset != im.mapOff)) {
        if (!deliverInit(*seg)) {
          im.cumulativeTime += seg->duration;
          ++im.nextSeq;
          continue;
        }
        return Status::Ok();
      }
      openSegment(*seg);  // on failure segmentError() advanced/retried
      if (remainingMs() == 0 && !im.segOpen) return Status::Ok();
      continue;
    }
    // nothing to deliver for nextSeq
    if (!im.media.segments.empty() && im.nextSeq < im.media.segments.front().mediaSequence) {
      Json d = Json::object();
      d["expected"] = static_cast<long long>(im.nextSeq);
      d["first"] = static_cast<long long>(im.media.segments.front().mediaSequence);
      emit(Severity::Warning, "hls_sequence_jump", "resuming at the first available media sequence", d);
      im.nextSeq = im.media.segments.front().mediaSequence;
      continue;
    }
    if (im.media.endList) {
      setEof(true);
      return Status::Ok();
    }
    int64_t now = nowMonotonicNs();
    if (now >= im.reloadDueMono) {
      reloadPlaylist();
      checkStall();
      if (im.closing.load()) break;
      if (remainingMs() == 0) return Status::Ok();
      continue;
    }
    checkStall();
    int64_t waitNs = im.reloadDueMono - now;
    if (deadline - now < waitNs) waitNs = deadline - now;
    if (waitNs <= 0) return Status::Ok();
    sleepSlices(waitNs, im.closing);
  }
  return Status::Ok();
}

std::string HlsSource::description() const {
  const Impl& im = *impl_;
  std::string d = "HLS " + im.requestUrl;
  {
    std::lock_guard<std::mutex> lock(im.statsMutex);
    if (im.variant >= 0 && im.haveMaster && size_t(im.variant) < im.master.variants.size())
      d += strf(" variant %d (%s)", im.variant,
                humanBitrate(double(im.master.variants[size_t(im.variant)].bandwidth)).c_str());
  }
  d += im.live.load() ? " live" : " vod";
  return d;
}

}  // namespace net
}  // namespace mats
