#include "mats/net/HttpSource.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

#include "TsUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/net/DashSource.h"
#include "mats/net/HlsSource.h"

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

bool isHlsContentType(const std::string& ct) {
  return ct == "application/vnd.apple.mpegurl" || ct == "application/x-mpegurl" || ct == "audio/mpegurl" ||
         ct == "audio/x-mpegurl" || ct == "application/mpegurl";
}
bool isDashContentType(const std::string& ct) { return ct == "application/dash+xml"; }
bool looksTextual(const std::string& ct) {
  return ct.empty() || startsWith(ct, "text/") || ct == "application/octet-stream" || ct.find("xml") != std::string::npos ||
         ct.find("mpegurl") != std::string::npos;
}

ContentHint sniffHint(const std::vector<uint8_t>& d) {
  if (d.size() >= 376 && d[0] == 0x47 && d[188] == 0x47) return ContentHint::TS;
  if (d.size() >= 8) {
    const char* box = reinterpret_cast<const char*>(d.data()) + 4;
    if (std::memcmp(box, "ftyp", 4) == 0 || std::memcmp(box, "styp", 4) == 0 || std::memcmp(box, "moof", 4) == 0 ||
        std::memcmp(box, "moov", 4) == 0 || std::memcmp(box, "sidx", 4) == 0)
      return ContentHint::FMP4;
  }
  return ContentHint::Unknown;
}

}  // namespace

struct HttpSource::Impl {
  HttpStream stream;
  HttpResponse response;                  // writes guarded by mutex (read by description() from other threads)
  std::unique_ptr<InputSource> delegate;  // assignment guarded by mutex
  mutable std::mutex mutex;
  std::atomic<bool> closing{false};
  std::string requestUrl;
  int64_t offset = 0;         // next body byte to deliver (position in the resource)
  int64_t contentLength = -1;
  ContentHint hint = ContentHint::Unknown;
  bool hintSniffed = false;
  std::vector<uint8_t> pending;  // received but not yet delivered (alignment remainder / sniff bytes)
  bool bodyDone = false;
  // reconnection
  bool reconnecting = false;
  int failures = 0;
  int backoffMs = 0;
  int64_t nextRetryMono = 0;
  int64_t skipBytes = 0;      // discard after a 200 answer to a Range request

  void reset() {
    stream.close();
    {
      std::lock_guard<std::mutex> lock(mutex);
      response = HttpResponse();
      delegate.reset();
      contentLength = -1;
    }
    offset = 0;
    hint = ContentHint::Unknown;
    hintSniffed = false;
    pending.clear();
    bodyDone = false;
    reconnecting = false;
    failures = 0;
    backoffMs = 0;
    nextRetryMono = 0;
    skipBytes = 0;
  }
};

HttpSource::HttpSource(const std::string& url, const SourceOptions& options)
    : InputSource(url, optionsFromUrl(url, options)), impl_(new Impl) {
  impl_->requestUrl = stripMatsParams(url);
}

HttpSource::~HttpSource() { HttpSource::close(); }

int64_t HttpSource::contentLength() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->contentLength;
}
std::string HttpSource::contentType() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->response.contentType();
}
const HttpResponse& HttpSource::response() const { return impl_->response; }
int HttpSource::httpStatus() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->response.status;
}
InputSource* HttpSource::delegate() const { return impl_->delegate.get(); }

bool HttpSource::isLive() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->delegate ? impl_->delegate->isLive() : false;
}

QosStats HttpSource::qosSnapshot() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->delegate ? impl_->delegate->qosSnapshot() : QosStats();
}

void HttpSource::interrupt() {
  InputSource::interrupt();
  Impl& im = *impl_;
  im.closing.store(true);
  im.stream.abort();
  std::lock_guard<std::mutex> lock(im.mutex);
  if (im.delegate) im.delegate->interrupt();
}

namespace {
HttpRequest requestFor(const SourceOptions& o, const std::string& url) {
  HttpRequest r;
  r.url = url;
  r.connectTimeoutMs = o.connectTimeoutMs;
  r.readTimeoutMs = o.httpReadTimeoutMs;
  r.tlsVerify = o.tlsVerify;
  r.userAgent = o.userAgent;
  r.headers = o.httpHeaders;
  r.keepAlive = false;
  return r;
}
}  // namespace

Status HttpSource::open() {
  close();
  Impl& im = *impl_;
  im.closing.store(false);
  im.reset();
  HttpRequest req = requestFor(options_, im.requestUrl);
  HttpResponse response;
  Status s = im.stream.open(req, &response);
  {
    std::lock_guard<std::mutex> lock(im.mutex);
    im.response = response;
  }
  if (!s.ok()) return fail(s.message());
  if (interruptRequested()) {
    im.stream.close();
    return fail("interrupted");
  }
  if (!im.response.isSuccess()) {
    Json d = Json::object();
    d["status"] = im.response.status;
    d["url"] = im.response.finalUrl;
    emitEvent(Severity::Error, "http_error", strf("HTTP %d for %s", im.response.status, im.response.finalUrl.c_str()), d);
    im.stream.close();
    return fail(strf("HTTP %d for %s", im.response.status, im.response.finalUrl.c_str()));
  }
  {
    std::lock_guard<std::mutex> lock(im.mutex);
    im.contentLength = im.response.contentLength();
  }
  std::string ct = im.response.contentType();

  auto delegateTo = [this, &im](InputSource* src) {
    im.stream.close();
    src->setEventSink(eventSink());
    src->setSourceName(sourceName());
    {
      std::lock_guard<std::mutex> lock(im.mutex);
      im.delegate.reset(src);
    }
    Status ds = im.delegate->open();
    if (!ds.ok()) {
      std::lock_guard<std::mutex> lock(im.mutex);
      im.delegate.reset();
      return fail(ds.message());
    }
    markOpened();
    return Status::Ok();
  };
  if (isHlsContentType(ct)) return delegateTo(new HlsSource(url(), options_));
  if (isDashContentType(ct)) return delegateTo(new DashSource(url(), options_));

  // sniff small textual bodies for playlists / manifests served with a generic content type
  if (looksTextual(ct) && (im.contentLength < 0 || im.contentLength <= 4 * 1024 * 1024)) {
    size_t want = 1024;
    im.pending.resize(want);
    size_t got = 0;
    while (got < want && !im.stream.eof()) {
      int n = im.stream.read(im.pending.data() + got, want - got, options_.httpReadTimeoutMs);
      if (n <= 0) break;
      got += size_t(n);
    }
    im.pending.resize(got);
    if (im.stream.eof()) im.bodyDone = true;
    std::string head(im.pending.begin(), im.pending.end());
    size_t start = 0;
    if (head.size() >= 3 && uint8_t(head[0]) == 0xEF && uint8_t(head[1]) == 0xBB && uint8_t(head[2]) == 0xBF) start = 3;
    while (start < head.size() && std::isspace(static_cast<unsigned char>(head[start]))) ++start;
    if (head.compare(start, 7, "#EXTM3U") == 0) return delegateTo(new HlsSource(url(), options_));
    if (head.find("<MPD") != std::string::npos) return delegateTo(new DashSource(url(), options_));
  }

  im.hint = options_.hint != ContentHint::Unknown
                ? options_.hint
                : static_cast<ContentHint>(contentHintFromMime(ct, im.response.finalUrl));
  im.hintSniffed = im.hint != ContentHint::Unknown;
  if (!im.hintSniffed && !im.pending.empty()) {
    ContentHint h = sniffHint(im.pending);
    if (h != ContentHint::Unknown) {
      im.hint = h;
      im.hintSniffed = true;
    }
  }
  markOpened();
  return Status::Ok();
}

void HttpSource::close() {
  Impl& im = *impl_;
  im.closing.store(true);
  im.stream.abort();
  im.stream.close();
  if (im.delegate) im.delegate->close();
  markClosed();
}

namespace {
void sleepSlices(int64_t ns, const std::atomic<bool>& stop) {
  int64_t end = nowMonotonicNs() + ns;
  while (!stop.load()) {
    int64_t rem = end - nowMonotonicNs();
    if (rem <= 0) return;
    int64_t slice = rem < 50 * 1000000LL ? rem : 50 * 1000000LL;
    std::this_thread::sleep_for(std::chrono::nanoseconds(slice));
  }
}
}  // namespace

Status HttpSource::read(DataChunk* chunk, int timeoutMs) {
  if (!chunk) return Status::Error("null chunk");
  chunk->clear();
  Impl& im = *impl_;
  if (!isOpen()) return Status::Error("HTTP source not open");
  if (im.delegate) {
    Status s = im.delegate->read(chunk, timeoutMs);
    if (s.ok() && !chunk->data.empty()) recordChunk(chunk->data.size(), chunk->arrivalMonoNs, chunk->arrivalWallNs);
    if (im.delegate->eof()) setEof(true);
    return s;
  }
  if (eof()) return Status::Ok();
  if (im.closing.load()) return Status::Ok();
  if (timeoutMs < 0) timeoutMs = 0;
  int64_t deadline = nowMonotonicNs() + int64_t(timeoutMs) * 1000000;

  // ---- reconnection state machine
  if (im.reconnecting) {
    int64_t now = nowMonotonicNs();
    if (now < im.nextRetryMono) {
      int64_t wait = im.nextRetryMono - now;
      if (deadline - now < wait) wait = deadline - now;
      if (wait > 0) sleepSlices(wait, im.closing);
      return Status::Ok();
    }
    int64_t resumeAt = im.offset + int64_t(im.pending.size());
    HttpRequest req = requestFor(options_, im.requestUrl);
    req.rangeStart = resumeAt;
    HttpResponse resp;
    Status s = im.stream.open(req, &resp);
    bool ok = s.ok() && (resp.status == 206 || resp.status == 200);
    if (!ok) {
      im.stream.close();
      ++im.failures;
      std::string why = s.ok() ? strf("HTTP %d", resp.status) : s.message();
      if (im.failures >= 3) {
        im.reconnecting = false;
        return fail("reconnect failed after " + std::to_string(im.failures) + " attempts: " + why);
      }
      im.backoffMs = im.backoffMs * 2;
      if (im.backoffMs > options_.reconnectMaxDelayMs) im.backoffMs = options_.reconnectMaxDelayMs;
      im.nextRetryMono = nowMonotonicNs() + int64_t(im.backoffMs) * 1000000;
      return Status::Ok();
    }
    {
      std::lock_guard<std::mutex> lock(im.mutex);
      im.response = resp;
    }
    im.skipBytes = (resp.status == 200 && resumeAt > 0) ? resumeAt : 0;  // server ignored the Range header
    im.reconnecting = false;
    im.failures = 0;
    incrementReconnects();
    Json d = Json::object();
    d["offset"] = static_cast<long long>(resumeAt);
    d["status"] = resp.status;
    emitEvent(Severity::Info, "http_reconnected", "HTTP connection re-established at byte " + std::to_string(resumeAt), d);
  }

  // discard bytes when the server answered 200 to a Range request
  while (im.skipBytes > 0) {
    uint8_t tmp[16384];
    size_t want = im.skipBytes < int64_t(sizeof(tmp)) ? size_t(im.skipBytes) : sizeof(tmp);
    int rem = int((deadline - nowMonotonicNs()) / 1000000);
    if (rem <= 0) return Status::Ok();
    int n = im.stream.read(tmp, want, rem);
    if (n > 0) im.skipBytes -= n;
    else if (n == -2) return Status::Ok();
    else return fail("connection lost while resuming download");
  }

  // ---- normal progressive read
  size_t want = options_.chunkSize ? options_.chunkSize : 64 * 1024;
  if (im.hint == ContentHint::TS) {
    want = (want / 188) * 188;
    if (want == 0) want = 188;
  }
  std::vector<uint8_t>& buf = im.pending;
  if (!im.bodyDone && buf.size() < want) {
    size_t old = buf.size();
    buf.resize(want);
    int rem = int((deadline - nowMonotonicNs()) / 1000000);
    if (rem < 0) rem = 0;
    int n = im.stream.read(buf.data() + old, want - old, rem);
    if (n > 0) {
      buf.resize(old + size_t(n));
    } else {
      buf.resize(old);
      if (n == 0) {
        im.bodyDone = true;
      } else if (n == -1) {
        if (im.closing.load()) return Status::Ok();
        std::string err = im.stream.lastError();
        im.stream.close();
        bool incomplete = im.contentLength < 0 || im.offset + int64_t(buf.size()) < im.contentLength;
        if (options_.autoReconnect && incomplete) {
          im.reconnecting = true;
          im.failures = 1;
          im.backoffMs = options_.reconnectDelayMs > 0 ? options_.reconnectDelayMs : 1000;
          im.nextRetryMono = nowMonotonicNs() + int64_t(im.backoffMs) * 1000000;
          Json d = Json::object();
          d["error"] = err;
          d["offset"] = static_cast<long long>(im.offset + int64_t(buf.size()));
          emitEvent(Severity::Warning, "http_reconnect", "HTTP connection lost, reconnecting: " + err, d);
          setLastError(err);
        } else if (!incomplete) {
          im.bodyDone = true;  // all bytes were received anyway
        } else {
          return fail(err.empty() ? "HTTP read error" : err);
        }
      }
    }
  }
  if (!im.hintSniffed && !buf.empty()) {
    ContentHint h = sniffHint(buf);
    if (h != ContentHint::Unknown || buf.size() >= 376 || im.bodyDone) {
      im.hint = h;
      im.hintSniffed = true;
      if (im.hint == ContentHint::TS) return Status::Ok();  // alignment applies from the next call
    }
  }
  size_t deliver = buf.size();
  if (!im.bodyDone && im.hint == ContentHint::TS) deliver = (deliver / 188) * 188;
  if (deliver == 0) {
    if (im.bodyDone) setEof(true);
    return Status::Ok();
  }
  chunk->data.assign(buf.begin(), buf.begin() + ptrdiff_t(deliver));
  buf.erase(buf.begin(), buf.begin() + ptrdiff_t(deliver));
  chunk->hint = im.hint;
  chunk->uri = im.response.finalUrl;
  chunk->byteOffset = im.offset;
  im.offset += int64_t(deliver);
  stampChunk(chunk, nowMonotonicNs(), nowWallNs());
  if (im.bodyDone && buf.empty()) setEof(true);
  if (im.contentLength >= 0 && im.offset >= im.contentLength && buf.empty()) setEof(true);
  return Status::Ok();
}

std::string HttpSource::description() const {
  const Impl& im = *impl_;
  std::lock_guard<std::mutex> lock(im.mutex);
  if (im.delegate) return im.delegate->description();
  std::string d = "HTTP " + im.requestUrl;
  std::string ct = im.response.contentType();
  if (!ct.empty()) d += " (" + ct;
  if (im.contentLength >= 0) d += (ct.empty() ? " (" : ", ") + humanBytes(uint64_t(im.contentLength));
  if (!ct.empty() || im.contentLength >= 0) d += ")";
  return d;
}

}  // namespace net
}  // namespace mats
