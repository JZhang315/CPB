#include "mats/net/SrtSource.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

#include "NetUtil.h"
#include "TsUtil.h"
#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/net/MdiMeter.h"

#if defined(MATS_NET_HAVE_SRT)
#  include <srt/srt.h>
#endif

namespace mats {
namespace net {

namespace {
SourceOptions optionsFromUrl(const std::string& url, const SourceOptions& base) {
  SourceOptions o = base;
  ParsedUrl p;
  if (parseUrl(url, &p)) o.applyUrl(p);
  return o;
}
}  // namespace

#if defined(MATS_NET_HAVE_SRT)

namespace {
std::mutex g_srtMutex;
int g_srtRefs = 0;

void srtAcquire() {
  std::lock_guard<std::mutex> lock(g_srtMutex);
  if (g_srtRefs++ == 0) {
    srt_startup();
    srt_setloglevel(3);  // LOG_ERR: keep libsrt quiet on stderr
  }
}

void srtRelease() {
  std::lock_guard<std::mutex> lock(g_srtMutex);
  if (g_srtRefs > 0 && --g_srtRefs == 0) srt_cleanup();
}

std::string srtError() { return std::string(srt_getlasterror_str()); }

bool setFlag(SRTSOCKET s, SRT_SOCKOPT opt, const void* v, int len) { return srt_setsockflag(s, opt, v, len) != SRT_ERROR; }
bool setInt(SRTSOCKET s, SRT_SOCKOPT opt, int v) { return setFlag(s, opt, &v, sizeof(v)); }
bool setInt64(SRTSOCKET s, SRT_SOCKOPT opt, int64_t v) { return setFlag(s, opt, &v, sizeof(v)); }
bool setBool(SRTSOCKET s, SRT_SOCKOPT opt, bool v) {
  int b = v ? 1 : 0;
  return setFlag(s, opt, &b, sizeof(b));
}
bool setString(SRTSOCKET s, SRT_SOCKOPT opt, const std::string& v) { return setFlag(s, opt, v.c_str(), int(v.size())); }

const char* stateName(SRT_SOCKSTATUS st) {
  switch (st) {
    case SRTS_INIT: return "init";
    case SRTS_OPENED: return "opened";
    case SRTS_LISTENING: return "listening";
    case SRTS_CONNECTING: return "connecting";
    case SRTS_CONNECTED: return "connected";
    case SRTS_BROKEN: return "broken";
    case SRTS_CLOSING: return "closing";
    case SRTS_CLOSED: return "closed";
    case SRTS_NONEXIST: return "nonexistent";
  }
  return "?";
}
}  // namespace

struct SrtSource::Impl {
  enum class State { Idle, Connecting, Listening, Connected, Backoff };

  Impl() : iatHist(0.0, 100.0, 100), buffer(65536) {}

  ParsedUrl url;
  std::string mode = "caller";
  SRTSOCKET sock = SRT_INVALID_SOCK;
  SRTSOCKET listener = SRT_INVALID_SOCK;
  int epoll = -1;
  State state = State::Idle;
  bool srtHeld = false;
  detail::SockAddr remote;
  detail::SockAddr local;
  std::atomic<int> localPort{-1};
  int64_t connectStartMono = 0;
  int64_t nextAttemptMono = 0;
  int backoffMs = 1000;
  int attempts = 0;
  bool everConnected = false;
  std::string peer;

  // QoS
  mutable std::mutex qosMutex;
  QosStats qos;
  RateCounter rate{1.0};
  uint64_t payloadBytes = 0;
  int64_t openedMono = 0;
  RunningStats iat;
  Histogram iatHist;
  double iatJitterMs = 0;
  int64_t lastArrivalMono = 0;
  bool inputLost = false;
  TsCcTracker cc;
  std::unique_ptr<MdiMeter> mdi;
  EventEmitter emitter;
  int64_t lastStatsMono = 0;
  std::vector<uint8_t> buffer;

  // peer address: written by the reading thread, read by description() from any thread
  void setPeer(const std::string& p) {
    std::lock_guard<std::mutex> lock(qosMutex);
    peer = p;
  }
  std::string peerName() const {
    std::lock_guard<std::mutex> lock(qosMutex);
    return peer;
  }
};

SrtSource::SrtSource(const std::string& url, const SourceOptions& options)
    : InputSource(url, optionsFromUrl(url, options)), impl_(new Impl) {
  parseUrl(url, &impl_->url);
  impl_->mode = toLower(options_.srtMode);
  if (impl_->mode != "listener" && impl_->mode != "rendezvous") impl_->mode = "caller";
}

SrtSource::~SrtSource() { SrtSource::close(); }

bool SrtSource::available() { return true; }

std::string SrtSource::libraryVersion() {
  uint32_t v = srt_getversion();
  return strf("%u.%u.%u", (v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
}

bool SrtSource::connected() const {
  std::lock_guard<std::mutex> lock(impl_->qosMutex);
  return impl_->qos.srt.connected;
}
int SrtSource::localPort() const { return impl_->localPort; }
std::string SrtSource::mode() const { return impl_->mode; }
const QosStats* SrtSource::qos() const { return &impl_->qos; }

QosStats SrtSource::qosSnapshot() const {
  std::lock_guard<std::mutex> lock(impl_->qosMutex);
  QosStats q = impl_->qos;
  int64_t now = nowMonotonicNs();
  q.bitrateBps = impl_->rate.rate(double(now) / 1e9);
  double up = impl_->openedMono ? double(now - impl_->openedMono) / 1e9 : 0;
  q.bitrateAvgBps = up > 0 ? double(impl_->payloadBytes) * 8.0 / up : 0;
  return q;
}

std::string SrtSource::description() const {
  std::string d = "SRT " + impl_->url.hostPort() + " (" + impl_->mode;
  d += strf(", latency %d ms", options_.srtLatencyMs);
  if (!options_.srtPassphrase.empty()) d += strf(", AES-%d", options_.srtPbKeyLen * 8);
  if (!options_.srtStreamId.empty()) d += ", streamid " + options_.srtStreamId;
  d += ")";
  std::string peer = impl_->peerName();
  if (!peer.empty()) d += " peer " + peer;
  return d;
}

// ---------------------------------------------------------------- socket setup

static Status configureSocket(SRTSOCKET s, const SourceOptions& o, bool caller, bool listenerSocket) {
  if (!listenerSocket) {
    SRT_TRANSTYPE tt = SRTT_LIVE;
    setFlag(s, SRTO_TRANSTYPE, &tt, sizeof(tt));
  }
  setBool(s, SRTO_RCVSYN, false);
  setBool(s, SRTO_SNDSYN, false);
  if (o.srtLatencyMs >= 0) setInt(s, SRTO_LATENCY, o.srtLatencyMs);
  if (!o.srtPassphrase.empty()) {
    if (o.srtPassphrase.size() < 10 || o.srtPassphrase.size() > 79)
      return Status::Error("SRT passphrase must be 10..79 characters");
    if (!setString(s, SRTO_PASSPHRASE, o.srtPassphrase)) return Status::Error("SRTO_PASSPHRASE: " + srtError());
    int keyLen = (o.srtPbKeyLen == 24 || o.srtPbKeyLen == 32) ? o.srtPbKeyLen : 16;
    setInt(s, SRTO_PBKEYLEN, keyLen);
  }
  if (caller && !o.srtStreamId.empty()) {
    if (!setString(s, SRTO_STREAMID, o.srtStreamId)) return Status::Error("SRTO_STREAMID: " + srtError());
  }
  if (o.srtMaxBw >= 0) setInt64(s, SRTO_MAXBW, o.srtMaxBw);
  if (o.srtInputBw > 0) setInt64(s, SRTO_INPUTBW, o.srtInputBw);
  if (o.srtPayloadSize > 0 && !listenerSocket) setInt(s, SRTO_PAYLOADSIZE, o.srtPayloadSize);
  if (caller) setInt(s, SRTO_CONNTIMEO, o.connectTimeoutMs > 0 ? o.connectTimeoutMs : 3000);
  if (listenerSocket) setBool(s, SRTO_REUSEADDR, true);
  return Status::Ok();
}

Status SrtSource::open() {
  close();
  Impl& im = *impl_;
  platformNetworkInit();
  srtAcquire();
  im.srtHeld = true;
  im.state = Impl::State::Idle;
  im.attempts = 0;
  im.backoffMs = options_.reconnectDelayMs > 0 ? options_.reconnectDelayMs : 1000;
  im.everConnected = false;
  im.setPeer("");
  {
    std::lock_guard<std::mutex> lock(im.qosMutex);
    im.qos = QosStats();
    im.rate.clear();
    im.payloadBytes = 0;
    im.iat.reset();
    im.iatHist = Histogram(0.0, 100.0, 100);
    im.iatJitterMs = 0;
    im.lastArrivalMono = 0;
    im.inputLost = false;
    im.cc.reset();
  }
  im.emitter = EventEmitter(eventSink(), sourceName(), "QoS");
  if (options_.mdi) {
    MdiMeter::Config cfg;
    cfg.nominalBitrate = options_.mdiNominalBitrate;
    cfg.dfWarningMs = options_.mdiDfWarningMs;
    im.mdi.reset(new MdiMeter(cfg));
    im.mdi->setEventEmitter(&im.emitter);
  } else {
    im.mdi.reset();
  }
  const ParsedUrl& u = im.url;
  if (u.port < 0) return failClose("SRT URL needs a port: " + url());
  std::string err;
  bool caller = im.mode != "listener";
  if (caller) {
    if (u.host.empty()) return failClose("SRT caller/rendezvous needs a remote host");
    if (!detail::resolveAddress(u.host, u.port, AF_UNSPEC, false, &im.remote, &err)) return failClose(err);
  }
  // local address: listener binds host (or any); rendezvous binds localport (default: remote port)
  int localPort = u.paramInt("localport", caller ? u.port : u.port);
  std::string bindHost = im.mode == "listener" ? u.host : options_.ifaddr;
  if (bindHost == "0.0.0.0" || bindHost == "::" || bindHost == "*") bindHost.clear();
  int family = caller ? im.remote.family() : AF_UNSPEC;
  if (!detail::resolveAddress(bindHost, localPort, family == AF_UNSPEC ? (isIpv6Literal(bindHost) ? AF_INET6 : AF_INET) : family,
                              true, &im.local, &err))
    return failClose(err);
  im.epoll = srt_epoll_create();
  if (im.epoll < 0) return failClose("srt_epoll_create failed: " + srtError());
  Status s;
  if (im.mode == "listener") {
    s = startListen();
    if (!s.ok()) return failClose(s.message());
    im.openedMono = nowMonotonicNs();
    markOpened();
    return Status::Ok();
  }
  s = startConnect();
  if (!s.ok()) return failClose(s.message());
  // wait for the connection (bounded by connectTimeoutMs)
  int timeout = options_.connectTimeoutMs > 0 ? options_.connectTimeoutMs : 3000;
  int64_t deadline = nowMonotonicNs() + int64_t(timeout) * 1000000LL + 500000000LL;
  while (im.state == Impl::State::Connecting) {
    int64_t now = nowMonotonicNs();
    if (now >= deadline) break;
    if (interruptRequested()) return failClose("SRT connect interrupted");
    int64_t remMs = (deadline - now) / 1000000LL;
    Status ps = pollConnect(int(remMs > 100 ? 100 : remMs));
    if (!ps.ok()) return failClose(ps.message());
  }
  if (im.state != Impl::State::Connected) return failClose("SRT connect to " + im.remote.toString() + " timed out");
  im.openedMono = nowMonotonicNs();
  markOpened();
  return Status::Ok();
}

Status SrtSource::failClose(const std::string& message) {
  closeSockets();
  Impl& im = *impl_;
  if (im.srtHeld) {
    srtRelease();
    im.srtHeld = false;
  }
  return fail(message);
}

Status SrtSource::startListen() {
  Impl& im = *impl_;
  im.listener = srt_create_socket();
  if (im.listener == SRT_INVALID_SOCK) return Status::Error("srt_create_socket failed: " + srtError());
  Status s = configureSocket(im.listener, options_, false, true);
  if (!s.ok()) return s;
  if (srt_bind(im.listener, im.local.sa(), im.local.length) == SRT_ERROR)
    return Status::Error("srt_bind " + im.local.toString() + " failed: " + srtError());
  if (srt_listen(im.listener, 1) == SRT_ERROR) return Status::Error("srt_listen failed: " + srtError());
  detail::SockAddr bound;
  int len = int(sizeof(bound.storage));
  if (srt_getsockname(im.listener, bound.sa(), &len) != SRT_ERROR) {
    bound.length = len;
    im.localPort = bound.port();
  }
  int events = SRT_EPOLL_IN | SRT_EPOLL_ERR;
  srt_epoll_add_usock(im.epoll, im.listener, &events);
  im.state = Impl::State::Listening;
  return Status::Ok();
}

Status SrtSource::startConnect() {
  Impl& im = *impl_;
  im.sock = srt_create_socket();
  if (im.sock == SRT_INVALID_SOCK) return Status::Error("srt_create_socket failed: " + srtError());
  Status s = configureSocket(im.sock, options_, true, false);
  if (!s.ok()) return s;
  if (im.mode == "rendezvous") {
    setBool(im.sock, SRTO_RENDEZVOUS, true);
    if (srt_bind(im.sock, im.local.sa(), im.local.length) == SRT_ERROR)
      return Status::Error("srt_bind " + im.local.toString() + " failed: " + srtError());
  } else if (!options_.ifaddr.empty()) {
    detail::SockAddr any = im.local;
    any.setPort(0);
    srt_bind(im.sock, any.sa(), any.length);
  }
  int events = SRT_EPOLL_IN | SRT_EPOLL_OUT | SRT_EPOLL_ERR;
  srt_epoll_add_usock(im.epoll, im.sock, &events);
  if (srt_connect(im.sock, im.remote.sa(), im.remote.length) == SRT_ERROR) {
    std::string e = srtError();
    srt_epoll_remove_usock(im.epoll, im.sock);
    srt_close(im.sock);
    im.sock = SRT_INVALID_SOCK;
    return Status::Error("srt_connect to " + im.remote.toString() + " failed: " + e);
  }
  im.connectStartMono = nowMonotonicNs();
  im.state = Impl::State::Connecting;
  ++im.attempts;
  return Status::Ok();
}

void SrtSource::onConnected(int sockValue) {
  Impl& im = *impl_;
  SRTSOCKET s = SRTSOCKET(sockValue);
  im.sock = s;
  im.state = Impl::State::Connected;
  im.everConnected = true;
  im.backoffMs = options_.reconnectDelayMs > 0 ? options_.reconnectDelayMs : 1000;
  int latency = 0, len = sizeof(latency);
  srt_getsockflag(s, SRTO_RCVLATENCY, &latency, &len);
  detail::SockAddr bound;
  int blen = int(sizeof(bound.storage));
  if (srt_getsockname(s, bound.sa(), &blen) != SRT_ERROR) {
    bound.length = blen;
    im.localPort = bound.port();
  }
  {
    std::lock_guard<std::mutex> lock(im.qosMutex);
    im.qos.srt.connected = true;
    im.qos.srt.latencyMs = latency;
  }
  im.lastStatsMono = 0;
  Json d = Json::object();
  const std::string peer = im.peerName();
  d["peer"] = peer;
  d["mode"] = im.mode;
  d["latencyMs"] = latency;
  d["attempt"] = im.attempts;
  emitEvent(Severity::Info, "srt_connected", "SRT connected" + (peer.empty() ? std::string() : " to " + peer), d);
}

void SrtSource::closeSockets() {
  Impl& im = *impl_;
  if (im.sock != SRT_INVALID_SOCK) {
    if (im.epoll >= 0) srt_epoll_remove_usock(im.epoll, im.sock);
    srt_close(im.sock);
    im.sock = SRT_INVALID_SOCK;
  }
  if (im.listener != SRT_INVALID_SOCK) {
    if (im.epoll >= 0) srt_epoll_remove_usock(im.epoll, im.listener);
    srt_close(im.listener);
    im.listener = SRT_INVALID_SOCK;
  }
  if (im.epoll >= 0) {
    srt_epoll_release(im.epoll);
    im.epoll = -1;
  }
  im.state = Impl::State::Idle;
}

void SrtSource::close() {
  Impl& im = *impl_;
  if (im.state == Impl::State::Connected) {
    std::lock_guard<std::mutex> lock(im.qosMutex);
    im.qos.srt.connected = false;
  }
  closeSockets();
  if (im.srtHeld) {
    srtRelease();
    im.srtHeld = false;
  }
  markClosed();
}

// ---------------------------------------------------------------- state machine

void SrtSource::handleDisconnect(const std::string& reason) {
  Impl& im = *impl_;
  if (im.sock != SRT_INVALID_SOCK) {
    srt_epoll_remove_usock(im.epoll, im.sock);
    srt_close(im.sock);
    im.sock = SRT_INVALID_SOCK;
  }
  {
    std::lock_guard<std::mutex> lock(im.qosMutex);
    im.qos.srt.connected = false;
    ++im.qos.srt.reconnects;
    im.qos.lastLossWallNs = nowWallNs();
  }
  if (im.mdi && im.mdi->flush(nowMonotonicNs())) {
    std::lock_guard<std::mutex> lock(im.qosMutex);
    im.qos.mdi = im.mdi->stats();
  }
  Json d = Json::object();
  d["reason"] = reason;
  d["peer"] = im.peerName();
  emitEvent(Severity::Error, "srt_disconnected", "SRT connection lost: " + reason, d);
  setLastError("SRT connection lost: " + reason);
  if (im.mode == "listener") {
    im.state = Impl::State::Listening;  // the listener socket stays open for the next caller
    return;
  }
  if (!options_.autoReconnect) {
    im.state = Impl::State::Idle;
    return;
  }
  im.state = Impl::State::Backoff;
  im.nextAttemptMono = nowMonotonicNs() + int64_t(im.backoffMs) * 1000000LL;
}

Status SrtSource::pollConnect(int timeoutMs) {
  Impl& im = *impl_;
  SRT_EPOLL_EVENT ev[2];
  int n = srt_epoll_uwait(im.epoll, ev, 2, timeoutMs);
  SRT_SOCKSTATUS st = srt_getsockstate(im.sock);
  bool error = false;
  for (int i = 0; i < n; ++i)
    if (ev[i].fd == im.sock && (ev[i].events & SRT_EPOLL_ERR)) error = true;
  if (st == SRTS_CONNECTED) {
    im.setPeer(im.remote.toString());
    onConnected(int(im.sock));
    return Status::Ok();
  }
  if (error || st == SRTS_BROKEN || st == SRTS_CLOSED || st == SRTS_NONEXIST || st == SRTS_CLOSING) {
    int rej = srt_getrejectreason(im.sock);
    std::string reason = strf("state %s", stateName(st));
    if (rej != 0) reason += std::string(", rejected: ") + srt_rejectreason_str(rej);
    srt_epoll_remove_usock(im.epoll, im.sock);
    srt_close(im.sock);
    im.sock = SRT_INVALID_SOCK;
    im.state = Impl::State::Idle;
    return Status::Error("SRT connect to " + im.remote.toString() + " failed (" + reason + ")");
  }
  int timeout = options_.connectTimeoutMs > 0 ? options_.connectTimeoutMs : 3000;
  if (nowMonotonicNs() - im.connectStartMono > int64_t(timeout) * 1000000LL + 500000000LL) {
    srt_epoll_remove_usock(im.epoll, im.sock);
    srt_close(im.sock);
    im.sock = SRT_INVALID_SOCK;
    im.state = Impl::State::Idle;
    return Status::Error("SRT connect to " + im.remote.toString() + " timed out");
  }
  return Status::Ok();
}

void SrtSource::pollAccept(int timeoutMs) {
  Impl& im = *impl_;
  SRT_EPOLL_EVENT ev[2];
  int n = srt_epoll_uwait(im.epoll, ev, 2, timeoutMs);
  for (int i = 0; i < n; ++i) {
    if (ev[i].fd != im.listener || !(ev[i].events & SRT_EPOLL_IN)) continue;
    detail::SockAddr peer;
    int len = int(sizeof(peer.storage));
    SRTSOCKET s = srt_accept(im.listener, peer.sa(), &len);
    if (s == SRT_INVALID_SOCK) continue;
    peer.length = len;
    im.setPeer(peer.toString());
    setBool(s, SRTO_RCVSYN, false);
    setBool(s, SRTO_SNDSYN, false);
    int events = SRT_EPOLL_IN | SRT_EPOLL_ERR;
    srt_epoll_add_usock(im.epoll, s, &events);
    ++im.attempts;
    onConnected(int(s));
    return;
  }
}

void SrtSource::updateStats(int64_t nowMono) {
  Impl& im = *impl_;
  if (im.sock == SRT_INVALID_SOCK) return;
  if (im.lastStatsMono && nowMono - im.lastStatsMono < 500000000LL) return;
  im.lastStatsMono = nowMono;
  SRT_TRACEBSTATS perf;
  std::memset(&perf, 0, sizeof(perf));
  if (srt_bistats(im.sock, &perf, 0, 1) == SRT_ERROR) return;
  std::lock_guard<std::mutex> lock(im.qosMutex);
  SrtStats& s = im.qos.srt;
  s.rttMs = perf.msRTT;
  s.bandwidthMbps = perf.mbpsBandwidth;
  s.recvRateMbps = perf.mbpsRecvRate;
  s.sendRateMbps = perf.mbpsSendRate;
  s.pktReceived = perf.pktRecvTotal;
  s.pktLost = perf.pktRcvLossTotal;
  s.pktRetransmitted += perf.pktRcvRetrans;  // interval counter (instantaneous=1 does not clear it)
  s.pktDropped = perf.pktRcvDropTotal;
  s.pktBelated += perf.pktRcvBelated;  // interval counter accumulated
  s.pktFlightSize = perf.pktFlightSize;
  s.bytesReceived = int64_t(perf.byteRecvTotal);
  s.rcvBufferBytes = perf.byteRcvBuf;
  s.rcvBufferMs = perf.msRcvBuf;
}

void SrtSource::processMessage(const uint8_t* data, size_t size, int64_t mono, int64_t wall, DataChunk* chunk) {
  Impl& im = *impl_;
  {
    std::lock_guard<std::mutex> lock(im.qosMutex);
    ++im.qos.datagrams;
    if (im.lastArrivalMono) {
      double iatMs = double(mono - im.lastArrivalMono) / 1e6;
      im.iat.add(iatMs);
      im.iatHist.add(iatMs);
      double dev = std::fabs(iatMs - im.iat.mean());
      im.iatJitterMs += (dev - im.iatJitterMs) / 16.0;
      im.qos.iat.count = im.iat.count();
      im.qos.iat.minMs = im.iat.min();
      im.qos.iat.maxMs = im.iat.max();
      im.qos.iat.meanMs = im.iat.mean();
      im.qos.iat.stddevMs = im.iat.stddev();
      im.qos.iat.lastMs = iatMs;
      im.qos.iat.jitterMs = im.iatJitterMs;
      im.qos.iat.histogram = im.iatHist.counts();
    }
    im.lastArrivalMono = mono;
    im.payloadBytes += size;
    im.rate.add(double(mono) / 1e9, double(size) * 8.0);
  }
  if (im.inputLost) {
    im.inputLost = false;
    {
      std::lock_guard<std::mutex> lock(im.qosMutex);
      im.qos.inputLost = false;
    }
    emitEvent(Severity::Info, "input_restored", "SRT data is being received again");
  }
  ContentHint hint = detail::hintForPayload(data, size);
  int lost = 0;
  if (hint == ContentHint::TS) {
    TsCcTracker::Result cr = im.cc.feed(data, size);
    lost = cr.lostEstimate;
    {
      std::lock_guard<std::mutex> lock(im.qosMutex);
      im.qos.tsPackets = im.cc.packets();
      im.qos.ccErrors = im.cc.ccErrors();
    }
    if (im.mdi && im.mdi->addPacket(mono, size, lost)) {
      std::lock_guard<std::mutex> lock(im.qosMutex);
      im.qos.mdi = im.mdi->stats();
    }
  }
  chunk->data.assign(data, data + size);
  chunk->hint = hint;
  stampChunk(chunk, mono, wall);
}

Status SrtSource::read(DataChunk* chunk, int timeoutMs) {
  if (!chunk) return Status::Error("null chunk");
  chunk->clear();
  Impl& im = *impl_;
  if (!isOpen()) return Status::Error("SRT source not open");
  if (timeoutMs < 0) timeoutMs = 0;
  int64_t deadline = nowMonotonicNs() + int64_t(timeoutMs) * 1000000LL;
  while (true) {
    if (interruptRequested()) return Status::Ok();
    int64_t now = nowMonotonicNs();
    int64_t remMs = (deadline - now) / 1000000LL;
    if (remMs < 0) remMs = 0;
    int slice = int(remMs > 100 ? 100 : remMs);
    switch (im.state) {
      case Impl::State::Connected: {
        SRT_EPOLL_EVENT ev[2];
        int n = srt_epoll_uwait(im.epoll, ev, 2, slice);
        bool readable = false, error = false;
        for (int i = 0; i < n; ++i) {
          if (ev[i].fd != im.sock) continue;
          if (ev[i].events & SRT_EPOLL_IN) readable = true;
          if (ev[i].events & SRT_EPOLL_ERR) error = true;
        }
        now = nowMonotonicNs();
        if (readable) {
          SRT_MSGCTRL mc = srt_msgctrl_default;
          int got = srt_recvmsg2(im.sock, reinterpret_cast<char*>(im.buffer.data()), int(im.buffer.size()), &mc);
          if (got > 0) {
            processMessage(im.buffer.data(), size_t(got), now, nowWallNs(), chunk);
            updateStats(now);
            return Status::Ok();
          }
          if (got == SRT_ERROR) {
            int sysErr = 0;
            int code = srt_getlasterror(&sysErr);
            if (code != SRT_EASYNCRCV) {
              handleDisconnect(srtError());
              if (im.state == Impl::State::Idle) return fail("SRT connection lost: " + srtError());
              continue;
            }
          }
        }
        SRT_SOCKSTATUS st = srt_getsockstate(im.sock);
        if (error || st != SRTS_CONNECTED) {
          handleDisconnect(std::string("socket state ") + stateName(st));
          if (im.state == Impl::State::Idle) return fail("SRT connection lost (" + std::string(stateName(st)) + ")");
          continue;
        }
        updateStats(now);
        // input loss detection (connected but silent)
        if (im.lastArrivalMono && options_.inputLossTimeoutMs > 0 && !im.inputLost &&
            now - im.lastArrivalMono > int64_t(options_.inputLossTimeoutMs) * 1000000LL) {
          im.inputLost = true;
          {
            std::lock_guard<std::mutex> lock(im.qosMutex);
            ++im.qos.inputLossCount;
            im.qos.inputLost = true;
            im.qos.lastLossWallNs = nowWallNs();
          }
          if (im.mdi && im.mdi->flush(now)) {
            std::lock_guard<std::mutex> lock(im.qosMutex);
            im.qos.mdi = im.mdi->stats();
          }
          Json d = Json::object();
          d["timeoutMs"] = options_.inputLossTimeoutMs;
          emitEvent(Severity::Error, "input_loss", strf("SRT connected but no data for %d ms", options_.inputLossTimeoutMs), d);
        }
        break;
      }
      case Impl::State::Listening:
        pollAccept(slice);
        break;
      case Impl::State::Connecting: {
        Status s = pollConnect(slice);
        if (!s.ok()) {
          setLastError(s.message());
          if (!options_.autoReconnect) {
            im.state = Impl::State::Idle;
            return s;
          }
          im.state = Impl::State::Backoff;
          im.nextAttemptMono = nowMonotonicNs() + int64_t(im.backoffMs) * 1000000LL;
          Json d = Json::object();
          d["error"] = s.message();
          d["delayMs"] = im.backoffMs;
          emitEvent(Severity::Warning, "srt_reconnecting", strf("SRT reconnect in %d ms: %s", im.backoffMs, s.message().c_str()), d);
          im.backoffMs = std::min(im.backoffMs * 2, options_.reconnectMaxDelayMs > im.backoffMs ? options_.reconnectMaxDelayMs : im.backoffMs);
        }
        break;
      }
      case Impl::State::Backoff: {
        now = nowMonotonicNs();
        if (now >= im.nextAttemptMono) {
          incrementReconnects();
          Json d = Json::object();
          d["attempt"] = im.attempts + 1;
          emitEvent(Severity::Warning, "srt_reconnecting", "SRT reconnecting to " + im.remote.toString(), d);
          Status s = startConnect();
          if (!s.ok()) {
            setLastError(s.message());
            im.nextAttemptMono = nowMonotonicNs() + int64_t(im.backoffMs) * 1000000LL;
            im.backoffMs = std::min(im.backoffMs * 2, options_.reconnectMaxDelayMs > im.backoffMs ? options_.reconnectMaxDelayMs : im.backoffMs);
          }
        } else {
          int64_t waitMs = (im.nextAttemptMono - now) / 1000000LL;
          std::this_thread::sleep_for(std::chrono::milliseconds(waitMs < slice ? (waitMs < 1 ? 1 : waitMs) : slice));
        }
        break;
      }
      case Impl::State::Idle:
        return Status::Error(stats().lastError.empty() ? "SRT source not connected" : stats().lastError);
    }
    if (nowMonotonicNs() >= deadline) return Status::Ok();  // timeout: Ok + empty
  }
}

#else  // ---------------------------------------------------------- no libsrt

struct SrtSource::Impl {
  QosStats qos;
  std::string mode = "caller";
};

SrtSource::SrtSource(const std::string& url, const SourceOptions& options)
    : InputSource(url, optionsFromUrl(url, options)), impl_(new Impl) {
  impl_->mode = toLower(options_.srtMode);
}
SrtSource::~SrtSource() = default;
bool SrtSource::available() { return false; }
std::string SrtSource::libraryVersion() { return ""; }
Status SrtSource::open() { return fail("SRT support not compiled in (MATS_WITH_SRT=OFF / libsrt not found)"); }
void SrtSource::close() { markClosed(); }
Status SrtSource::read(DataChunk* chunk, int) {
  if (chunk) chunk->clear();
  return Status::Error("SRT support not compiled in");
}
std::string SrtSource::description() const { return "SRT " + url() + " (not available in this build)"; }
const QosStats* SrtSource::qos() const { return &impl_->qos; }
QosStats SrtSource::qosSnapshot() const { return impl_->qos; }
bool SrtSource::connected() const { return false; }
int SrtSource::localPort() const { return -1; }
std::string SrtSource::mode() const { return impl_->mode; }
Status SrtSource::failClose(const std::string& message) { return fail(message); }
Status SrtSource::startListen() { return Status::Error("SRT not available"); }
Status SrtSource::startConnect() { return Status::Error("SRT not available"); }
void SrtSource::onConnected(int) {}
void SrtSource::closeSockets() {}
void SrtSource::handleDisconnect(const std::string&) {}
Status SrtSource::pollConnect(int) { return Status::Error("SRT not available"); }
void SrtSource::pollAccept(int) {}
void SrtSource::updateStats(int64_t) {}
void SrtSource::processMessage(const uint8_t*, size_t, int64_t, int64_t, DataChunk*) {}

#endif

}  // namespace net
}  // namespace mats
