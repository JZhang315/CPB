#include "mats/net/UdpSource.h"

#include <atomic>
#include <cmath>
#include <map>
#include <thread>

#include "NetUtil.h"
#include "TsUtil.h"
#include "mats/core/Log.h"
#include "mats/core/Queue.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {
namespace net {

namespace {
constexpr size_t kMaxDatagram = 65536;
constexpr int kMaxEventsPerSecond = 20;  // per RTP event code

SourceOptions optionsFromUrl(const std::string& url, const SourceOptions& base) {
  SourceOptions o = base;
  ParsedUrl p;
  if (parseUrl(url, &p)) o.applyUrl(p);
  return o;
}
}  // namespace

struct UdpSource::Impl {
  explicit Impl(int fifoSize) : iatHist(0.0, 100.0, 100), fifo(size_t(fifoSize > 0 ? fifoSize : 0)), buffer(kMaxDatagram) {}

  ParsedUrl url;
  detail::SockAddr group;      // destination / group address (may be wildcard)
  detail::SockAddr bindAddr;
  SocketHandle sock = kInvalidSocket;
  std::atomic<bool> multicast{false};  // atomics: read by description()/accessors from other threads
  bool joined = false;
  std::atomic<int> localPort{-1};
  std::atomic<int> actualRecvBuffer{0};

  // RTP
  bool rtpForced = false;
  std::atomic<bool> rtpActive{false};
  bool rtpDecided = false;
  RtpTracker tracker{90000};
  std::map<int64_t, DataChunk> reorder;  // extended seq -> chunk (when reordering buffer enabled)
  int64_t nextDeliverSeq = -1;

  // QoS
  mutable std::mutex qosMutex;
  QosStats qos;
  RunningStats iat;
  Histogram iatHist;
  double iatJitterMs = 0;
  int64_t lastArrivalMono = 0;
  bool inputLost = false;
  RateCounter rate{1.0};
  uint64_t payloadBytes = 0;
  int64_t openedMono = 0;
  TsCcTracker cc;
  std::unique_ptr<MdiMeter> mdi;
  EventEmitter emitter;
  int64_t eventWindowStartNs = 0;
  std::map<std::string, int> eventCounts;
  uint64_t suppressedEvents = 0;
  uint64_t malformedRtp = 0;

  // receiver thread (fifo mode)
  ThreadSafeQueue<DataChunk> fifo;
  std::thread thread;
  std::atomic<bool> stop{false};
  uint64_t fifoDropsReported = 0;

  std::vector<uint8_t> buffer;
  std::vector<DataChunk> ready;  // chunks ready for delivery (direct mode)
};

UdpSource::UdpSource(const std::string& url, const SourceOptions& options)
    : InputSource(url, optionsFromUrl(url, options)), impl_(new Impl(optionsFromUrl(url, options).fifoDatagrams)) {
  parseUrl(url, &impl_->url);
  impl_->rtpForced = options_.rtpMode == RtpMode::Force || impl_->url.scheme == "rtp";
}

UdpSource::~UdpSource() { UdpSource::close(); }

const ParsedUrl& UdpSource::parsedUrl() const { return impl_->url; }
bool UdpSource::rtpActive() const { return impl_->rtpActive; }
bool UdpSource::isMulticast() const { return impl_->multicast; }
std::string UdpSource::groupAddress() const {
  std::lock_guard<std::mutex> lock(impl_->qosMutex);
  return impl_->group.valid() ? impl_->group.address() : impl_->url.host;
}
int UdpSource::localPort() const { return impl_->localPort; }
const MdiMeter* UdpSource::mdiMeter() const { return impl_->mdi.get(); }
const QosStats* UdpSource::qos() const { return &impl_->qos; }

QosStats UdpSource::qosSnapshot() const {
  std::lock_guard<std::mutex> lock(impl_->qosMutex);
  QosStats q = impl_->qos;
  int64_t now = nowMonotonicNs();
  q.bitrateBps = impl_->rate.rate(double(now) / 1e9);
  double up = impl_->openedMono ? double(now - impl_->openedMono) / 1e9 : 0;
  q.bitrateAvgBps = up > 0 ? double(impl_->payloadBytes) * 8.0 / up : 0;
  q.rtp = impl_->tracker.stats();  // includes FEC / late counters (kept in the tracker's stats struct)
  return q;
}

Status UdpSource::open() {
  close();
  Impl& im = *impl_;
  platformNetworkInit();
  im.stop = false;
  im.rtpActive = im.rtpForced;
  im.rtpDecided = im.rtpForced;
  im.reorder.clear();
  im.nextDeliverSeq = -1;
  {
    std::lock_guard<std::mutex> lock(im.qosMutex);
    im.tracker.reset();
    im.qos = QosStats();
    im.iat.reset();
    im.iatHist = Histogram(0.0, 100.0, 100);
    im.iatJitterMs = 0;
    im.lastArrivalMono = 0;
    im.inputLost = false;
    im.rate.clear();
    im.payloadBytes = 0;
    im.openedMono = 0;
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
  if (u.port < 0) return fail("UDP URL needs a port: " + url());
  std::string err;
  detail::SockAddr group;
  if (!u.host.empty()) {
    if (!detail::resolveAddress(u.host, u.port, AF_UNSPEC, false, &group, &err)) return fail(err);
  } else {
    if (!detail::resolveAddress("", u.port, AF_INET, true, &group, &err)) return fail(err);
  }
  {
    std::lock_guard<std::mutex> lock(im.qosMutex);
    im.group = group;
  }
  im.multicast = !u.host.empty() && group.isMulticast();
  int family = im.group.family();
  im.sock = ::socket(family, SOCK_DGRAM, IPPROTO_UDP);
  if (im.sock == kInvalidSocket) return fail("socket() failed: " + detail::errorString(detail::lastError()));
  detail::setReuseAddr(im.sock);
  if (im.multicast) detail::setReusePort(im.sock);
  int actualRecvBuffer = 0;
  detail::setRecvBuffer(im.sock, options_.recvBufferBytes, &actualRecvBuffer);
  im.actualRecvBuffer = actualRecvBuffer;
#if defined(IPV6_V6ONLY)
  if (family == AF_INET6) detail::setOptInt(im.sock, IPPROTO_IPV6, IPV6_V6ONLY, 1);
#endif
  // bind
  im.bindAddr = im.group;
  if (im.multicast) {
#if MATS_PLATFORM_WINDOWS
    // Windows cannot bind to a multicast group address: bind to the interface / any address
    std::string bindHost = options_.ifaddr.empty() || family == AF_INET6 ? "" : options_.ifaddr;
    if (!detail::resolveAddress(bindHost, u.port, family, true, &im.bindAddr, &err)) {
      closeSocket(im.sock);
      im.sock = kInvalidSocket;
      return fail(err);
    }
#endif
  }
  if (::bind(im.sock, im.bindAddr.sa(), im.bindAddr.length) != 0) {
    int e = detail::lastError();
    // unicast to a non-local address (sender address given): fall back to the wildcard address
    detail::SockAddr any;
    if (!im.multicast && detail::resolveAddress("", u.port, family, true, &any, &err) &&
        ::bind(im.sock, any.sa(), any.length) == 0) {
      im.bindAddr = any;
      MATS_LOG_WARN("net", "udp: bind to %s failed (%s), listening on any address", im.group.toString().c_str(),
                    detail::errorString(e).c_str());
    } else {
      closeSocket(im.sock);
      im.sock = kInvalidSocket;
      return fail("bind to " + im.bindAddr.toString() + " failed: " + detail::errorString(e));
    }
  }
  im.localPort = detail::boundPort(im.sock);
  if (im.multicast) {
    Status js = detail::joinMulticast(im.sock, im.group, options_.sourceAddress, options_.ifaddr);
    if (!js.ok()) {
      closeSocket(im.sock);
      im.sock = kInvalidSocket;
      return fail("multicast join " + im.group.address() + ": " + js.message());
    }
    im.joined = true;
  }
  if (!setSocketNonBlocking(im.sock, true)) {
    closeSocket(im.sock);
    im.sock = kInvalidSocket;
    return fail("cannot set non-blocking mode");
  }
  {
    std::lock_guard<std::mutex> lock(im.qosMutex);
    im.openedMono = nowMonotonicNs();
    im.lastArrivalMono = 0;
  }
  markOpened();
  if (options_.fifoDatagrams > 0) {
    im.fifo.reopen();
    im.fifo.clear();
    im.thread = std::thread([this] {
      Impl& t = *impl_;
      while (!t.stop.load()) {
        int w = detail::waitReadable(t.sock, 20);
        onPollExtra(0);
        if (w > 0) receiveAvailable();
        int64_t now = nowMonotonicNs();
        if (!t.reorder.empty()) flushReorder(now, false);  // release packets whose reorder window expired
        if (w <= 0) checkInputLoss(now);
        for (DataChunk& c : t.ready) {
          if (!t.fifo.push(std::move(c), true)) break;
        }
        t.ready.clear();
        size_t drops = t.fifo.dropped();
        if (drops > t.fifoDropsReported) {
          Json d = Json::object();
          d["dropped"] = static_cast<long long>(drops);
          emitEvent(Severity::Warning, "fifo_overflow", strf("UDP FIFO overflow, %llu datagrams dropped",
                                                              static_cast<unsigned long long>(drops)), d);
          t.fifoDropsReported = drops;
        }
      }
    });
  }
  return Status::Ok();
}

void UdpSource::interrupt() {
  InputSource::interrupt();
  impl_->fifo.close();  // wakes a read() blocked on the FIFO
}

void UdpSource::close() {
  Impl& im = *impl_;
  im.stop = true;
  im.fifo.close();
  if (im.thread.joinable()) im.thread.join();
  if (im.sock != kInvalidSocket) {
    if (im.joined) detail::leaveMulticast(im.sock, im.group, options_.sourceAddress, options_.ifaddr);
    closeSocket(im.sock);
    im.sock = kInvalidSocket;
  }
  im.joined = false;
  im.ready.clear();
  im.reorder.clear();
  markClosed();
}

std::string UdpSource::description() const {
  const Impl& im = *impl_;
  std::string d = (im.url.scheme == "rtp" ? "RTP " : "UDP ") + im.url.hostPort();
  if (im.multicast) {
    d += " multicast";
    if (!options_.sourceAddress.empty()) d += " from " + options_.sourceAddress;
    if (!options_.ifaddr.empty()) d += " via " + options_.ifaddr;
  }
  if (im.rtpActive && im.url.scheme != "rtp") d += " (RTP detected)";
  int rcvbuf = im.actualRecvBuffer.load();
  if (rcvbuf > 0) d += strf(", rcvbuf %d KiB", rcvbuf / 1024);
  return d;
}

// ---------------------------------------------------------------- event throttling

bool UdpSource::allowEvent(const std::string& code, int64_t nowNs) {
  Impl& im = *impl_;
  if (nowNs - im.eventWindowStartNs >= kNsPerSec) {
    im.eventWindowStartNs = nowNs;
    im.eventCounts.clear();
  }
  int& n = im.eventCounts[code];
  if (n >= kMaxEventsPerSecond) {
    ++im.suppressedEvents;
    return false;
  }
  ++n;
  return true;
}

void UdpSource::recordFecPacket(bool rowStream) {
  Impl& im = *impl_;
  bool first;
  {
    std::lock_guard<std::mutex> lock(im.qosMutex);
    RtpStats& rs = im.tracker.stats();
    first = !rs.fecDetected;
    rs.fecDetected = true;
    if (rowStream) ++rs.fecRowPackets;
    else ++rs.fecColPackets;
    im.qos.rtp = rs;
  }
  if (first) {  // event emitted outside the QoS lock (sinks may call qosSnapshot())
    Json d = Json::object();
    d["stream"] = rowStream ? "row (port+4)" : "column (port+2)";
    d["note"] = "detection only, no FEC recovery";
    emitEvent(Severity::Info, "rtp_fec_detected", "SMPTE 2022-1 FEC stream detected (detection only)", d);
  }
}

// ---------------------------------------------------------------- receive path

void UdpSource::checkInputLoss(int64_t nowMono) {
  Impl& im = *impl_;
  if (im.lastArrivalMono == 0 || options_.inputLossTimeoutMs <= 0) return;
  if (im.inputLost) return;
  if (nowMono - im.lastArrivalMono > int64_t(options_.inputLossTimeoutMs) * 1000000LL) {
    im.inputLost = true;
    {
      std::lock_guard<std::mutex> lock(im.qosMutex);
      ++im.qos.inputLossCount;
      im.qos.inputLost = true;
      im.qos.lastLossWallNs = nowWallNs();
    }
    if (im.mdi && im.mdi->flush(nowMono)) {
      std::lock_guard<std::mutex> lock(im.qosMutex);
      im.qos.mdi = im.mdi->stats();
    }
    Json d = Json::object();
    d["timeoutMs"] = options_.inputLossTimeoutMs;
    emitEvent(Severity::Error, "input_loss", strf("no datagrams for %d ms", options_.inputLossTimeoutMs), d);
  }
}

void UdpSource::receiveAvailable() {
  Impl& im = *impl_;
  // drain everything currently queued in the socket (bounded to keep timestamps meaningful)
  for (int i = 0; i < 256; ++i) {
    detail::SockAddr from;
    int n = detail::recvFrom(im.sock, im.buffer.data(), im.buffer.size(), &from);
    if (n == -2) break;
    if (n < 0) {
      int e = detail::lastError();
      MATS_LOG_DEBUG("net", "udp recv error: %s", detail::errorString(e).c_str());
      break;
    }
    int64_t mono = nowMonotonicNs();
    int64_t wall = nowWallNs();
    processDatagram(im.buffer.data(), size_t(n), mono, wall);
  }
}

void UdpSource::processDatagram(const uint8_t* data, size_t size, int64_t mono, int64_t wall) {
  Impl& im = *impl_;
  if (size == 0) return;
  // --- inter-arrival statistics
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
  }
  if (im.inputLost) {
    im.inputLost = false;
    {
      std::lock_guard<std::mutex> lock(im.qosMutex);
      im.qos.inputLost = false;
    }
    emitEvent(Severity::Info, "input_restored", "datagrams are being received again");
  }
  // --- RTP auto detection on the first datagram
  if (!im.rtpDecided && options_.rtpMode == RtpMode::Auto) {
    im.rtpDecided = true;
    im.rtpActive = looksLikeRtpTs(data, size);
    if (im.rtpActive) emitEvent(Severity::Info, "rtp_detected", "RTP encapsulation detected (PT 33 MP2T)");
  }
  DataChunk chunk;
  const uint8_t* payload = data;
  size_t payloadSize = size;
  int lostPackets = 0;
  if (im.rtpActive) {
    RtpHeader h;
    if (!parseRtpHeader(data, size, &h)) {
      ++im.malformedRtp;
      if (allowEvent("rtp_malformed", mono))
        emitEvent(Severity::Warning, "rtp_malformed", strf("malformed RTP packet (%llu bytes)", static_cast<unsigned long long>(size)));
      return;
    }
    RtpTracker::Result r;
    const int previousSeq = im.tracker.stats().lastSeq;
    {
      std::lock_guard<std::mutex> lock(im.qosMutex);
      r = im.tracker.onPacket(h, mono);
      im.qos.rtp = im.tracker.stats();
    }
    if (r.first && !r.ssrcChanged) {
      uint32_t clock = rtpClockRateForPayloadType(h.payloadType);
      if (clock != im.tracker.clockRate()) {
        std::lock_guard<std::mutex> lock(im.qosMutex);
        im.tracker.setClockRate(clock);
        im.qos.rtp = im.tracker.stats();
      }
    }
    if (r.ssrcChanged) {
      Json d = Json::object();
      d["ssrc"] = static_cast<long long>(h.ssrc);
      emitEvent(Severity::Warning, "rtp_ssrc_change", strf("RTP SSRC changed to 0x%08X", h.ssrc), d);
      im.reorder.clear();
      im.nextDeliverSeq = -1;
    }
    if (r.duplicate) {
      if (allowEvent("rtp_duplicate", mono)) {
        Json d = Json::object();
        d["seq"] = h.sequence;
        emitEvent(Severity::Warning, "rtp_duplicate", strf("duplicate RTP packet seq %u", unsigned(h.sequence)), d);
      }
      return;  // never deliver duplicates
    }
    if (r.discontinuity) {
      Json d = Json::object();
      d["seq"] = h.sequence;
      d["previousSeq"] = previousSeq;
      emitEvent(Severity::Error, "rtp_sequence_discontinuity", strf("RTP sequence jump to %u", unsigned(h.sequence)),
                d);
      im.reorder.clear();
      im.nextDeliverSeq = -1;
    }
    if (r.lostBefore > 0) {
      int tsPerPacket = h.payloadLength >= 188 ? int(h.payloadLength / 188) : 1;
      lostPackets = int(r.lostBefore) * tsPerPacket;
      if (allowEvent("rtp_packet_loss", mono)) {
        Json d = Json::object();
        d["lost"] = static_cast<long long>(r.lostBefore);
        d["seq"] = h.sequence;
        d["totalLost"] = static_cast<long long>(im.tracker.stats().lost);
        emitEvent(Severity::Error, "rtp_packet_loss",
                  strf("%llu RTP packet(s) lost before seq %u", static_cast<unsigned long long>(r.lostBefore),
                       unsigned(h.sequence)),
                  d);
      }
      {
        std::lock_guard<std::mutex> lock(im.qosMutex);
        im.qos.lastLossWallNs = wall;
      }
    }
    if (r.reordered && allowEvent("rtp_reorder", mono)) {
      Json d = Json::object();
      d["seq"] = h.sequence;
      emitEvent(Severity::Warning, "rtp_reorder", strf("out-of-order RTP packet seq %u", unsigned(h.sequence)), d);
    }
    payload = data + h.payloadOffset;
    payloadSize = h.payloadLength;
    chunk.rtpSeq = h.sequence;
    chunk.rtpTimestamp = h.timestamp;
    chunk.rtpMarker = h.marker;
    chunk.payloadType = h.payloadType;
    chunk.sequence = r.extendedSeq;  // temporary: replaced by stampChunk; used for reordering
    if (options_.rtpReorderMs > 0 && r.reordered && im.nextDeliverSeq >= 0 && r.extendedSeq < im.nextDeliverSeq) {
      std::lock_guard<std::mutex> lock(im.qosMutex);
      ++im.tracker.stats().late;
      im.qos.rtp = im.tracker.stats();
      return;  // too late for the reordering window
    }
  }
  if (payloadSize == 0) return;
  // --- TS payload: continuity + MDI
  ContentHint hint = detail::hintForPayload(payload, payloadSize);
  if (hint == ContentHint::TS) {
    TsCcTracker::Result cr = im.cc.feed(payload, payloadSize);
    {
      std::lock_guard<std::mutex> lock(im.qosMutex);
      im.qos.tsPackets = im.cc.packets();
      im.qos.ccErrors = im.cc.ccErrors();
    }
    if (!im.rtpActive && cr.lostEstimate > 0) lostPackets = cr.lostEstimate;
    if (im.mdi && im.mdi->addPacket(mono, payloadSize, lostPackets)) {
      std::lock_guard<std::mutex> lock(im.qosMutex);
      im.qos.mdi = im.mdi->stats();  // snapshot copy: qosSnapshot() never touches the meter itself
    }
  }
  {
    std::lock_guard<std::mutex> lock(im.qosMutex);
    im.payloadBytes += payloadSize;
    im.rate.add(double(mono) / 1e9, double(payloadSize) * 8.0);
  }
  chunk.data.assign(payload, payload + payloadSize);
  chunk.hint = hint;
  chunk.arrivalMonoNs = mono;
  chunk.arrivalWallNs = wall;
  if (im.rtpActive && options_.rtpReorderMs > 0) {
    int64_t ext = chunk.sequence;
    im.reorder[ext] = std::move(chunk);
    flushReorder(mono, false);
  } else {
    stampChunk(&chunk, mono, wall);
    im.ready.push_back(std::move(chunk));
  }
}

void UdpSource::flushReorder(int64_t nowMono, bool all) {
  Impl& im = *impl_;
  int64_t windowNs = int64_t(options_.rtpReorderMs) * 1000000LL;
  while (!im.reorder.empty()) {
    auto it = im.reorder.begin();
    bool inOrder = im.nextDeliverSeq < 0 || it->first == im.nextDeliverSeq;
    bool expired = all || (nowMono - it->second.arrivalMonoNs) >= windowNs;
    // deliver when the next expected packet is here, or when the oldest waited long enough (gap stays a gap)
    if (!inOrder && !expired) {
      // also release when the buffer holds a lot more than the window could justify
      if (im.reorder.size() < 512) break;
    }
    DataChunk c = std::move(it->second);
    im.reorder.erase(it);
    im.nextDeliverSeq = c.sequence + 1;
    stampChunk(&c, c.arrivalMonoNs, c.arrivalWallNs);
    im.ready.push_back(std::move(c));
  }
}

Status UdpSource::read(DataChunk* chunk, int timeoutMs) {
  if (!chunk) return Status::Error("null chunk");
  chunk->clear();
  Impl& im = *impl_;
  if (im.sock == kInvalidSocket) return Status::Error("UDP source not open");
  if (timeoutMs < 0) timeoutMs = 0;
  if (options_.fifoDatagrams > 0) {
    std::optional<DataChunk> c = im.fifo.pop(std::chrono::milliseconds(timeoutMs));
    if (c) {
      *chunk = std::move(*c);
      return Status::Ok();
    }
    return Status::Ok();
  }
  int64_t deadline = nowMonotonicNs() + int64_t(timeoutMs) * 1000000LL;
  while (true) {
    if (interruptRequested()) return Status::Ok();
    if (!im.ready.empty()) {
      *chunk = std::move(im.ready.front());
      im.ready.erase(im.ready.begin());
      return Status::Ok();
    }
    int64_t now = nowMonotonicNs();
    int64_t remainingMs = (deadline - now) / 1000000LL;
    if (remainingMs < 0) remainingMs = 0;
    int slice = int(remainingMs > 100 ? 100 : remainingMs);
    int w = detail::waitReadable(im.sock, slice);
    onPollExtra(0);
    now = nowMonotonicNs();
    if (w < 0) return fail("socket wait failed: " + detail::errorString(detail::lastError()));
    if (w > 0) receiveAvailable();
    if (!im.reorder.empty()) flushReorder(now, false);
    if (!im.ready.empty()) continue;
    checkInputLoss(now);
    if (now >= deadline) return Status::Ok();  // timeout: Ok + empty
  }
}

}  // namespace net
}  // namespace mats
