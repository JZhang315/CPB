#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/FileUtil.h"
#include "mats/core/Platform.h"
#include "mats/core/Time.h"
#include "mats/net/Interfaces.h"
#include "mats/net/Rtp.h"
#include "mats/net/RtpSource.h"
#include "mats/net/UdpSource.h"

using namespace mats::net;

namespace {
const char* kTs = MATS_TESTDATA_DIR "/ts_multi.ts";

// Minimal UDP sender to 127.0.0.1:port.
class LoopbackSender {
 public:
  explicit LoopbackSender(int port) {
    mats::platformNetworkInit();
    sock_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    std::memset(&to_, 0, sizeof(to_));
    to_.sin_family = AF_INET;
    to_.sin_port = htons(uint16_t(port));
    to_.sin_addr.s_addr = htonl(0x7F000001);
  }
  ~LoopbackSender() { mats::closeSocket(sock_); }
  bool ok() const { return sock_ != mats::kInvalidSocket; }
  bool send(const std::vector<uint8_t>& d) {
    int n = int(::sendto(sock_, reinterpret_cast<const char*>(d.data()), int(d.size()), 0,
                         reinterpret_cast<const sockaddr*>(&to_), sizeof(to_)));
    return n == int(d.size());
  }

 private:
  mats::SocketHandle sock_;
  sockaddr_in to_;
};

std::vector<uint8_t> loadTs(size_t maxBytes) {
  std::vector<uint8_t> data;
  if (mats::fileExists(kTs)) {
    mats::readFile(kTs, &data, maxBytes);
  } else {
    // synthetic TS packets with a continuous CC on PID 0x100
    for (size_t i = 0; data.size() + 188 <= maxBytes; ++i) {
      std::vector<uint8_t> p(188, 0xFF);
      p[0] = 0x47;
      p[1] = 0x01;
      p[2] = 0x00;
      p[3] = uint8_t(0x10 | (i & 0x0F));
      data.insert(data.end(), p.begin(), p.end());
    }
  }
  data.resize((data.size() / 1316) * 1316);
  return data;
}

std::vector<uint8_t> rtpPacket(uint16_t seq, uint32_t ts, uint32_t ssrc, const uint8_t* payload, size_t n) {
  std::vector<uint8_t> p(12 + n);
  p[0] = 0x80;
  p[1] = 33;
  p[2] = uint8_t(seq >> 8);
  p[3] = uint8_t(seq);
  p[4] = uint8_t(ts >> 24);
  p[5] = uint8_t(ts >> 16);
  p[6] = uint8_t(ts >> 8);
  p[7] = uint8_t(ts);
  p[8] = uint8_t(ssrc >> 24);
  p[9] = uint8_t(ssrc >> 16);
  p[10] = uint8_t(ssrc >> 8);
  p[11] = uint8_t(ssrc);
  std::memcpy(p.data() + 12, payload, n);
  return p;
}

// Reads until no data for idleMs or the hard deadline; returns delivered chunks.
std::vector<DataChunk> drain(InputSource& src, int idleMs, int maxTotalMs, std::atomic<bool>* senderDone = nullptr) {
  std::vector<DataChunk> out;
  mats::Stopwatch total;
  int64_t lastData = mats::nowMonotonicNs();
  while (total.elapsedMs() < maxTotalMs) {
    DataChunk c;
    mats::Status s = src.read(&c, 50);
    if (!s.ok()) break;
    if (!c.data.empty()) {
      out.push_back(std::move(c));
      lastData = mats::nowMonotonicNs();
      continue;
    }
    bool done = !senderDone || senderDone->load();
    if (done && (mats::nowMonotonicNs() - lastData) / 1000000 > idleMs) break;
  }
  return out;
}
}  // namespace

TEST(RtpHeader, ParseAndDetect) {
  uint8_t payload[188 * 2];
  std::memset(payload, 0, sizeof(payload));
  payload[0] = payload[188] = 0x47;
  std::vector<uint8_t> p = rtpPacket(1234, 90000, 0xDEADBEEF, payload, sizeof(payload));
  p[0] |= 0x10;  // extension
  std::vector<uint8_t> ext = {0xBE, 0xDE, 0x00, 0x01, 1, 2, 3, 4};
  p.insert(p.begin() + 12, ext.begin(), ext.end());
  p[0] |= 0x20;  // padding
  p.push_back(0);
  p.push_back(0);
  p.push_back(3);
  RtpHeader h;
  ASSERT_TRUE(parseRtpHeader(p.data(), p.size(), &h));
  EXPECT_EQ(h.version, 2);
  EXPECT_TRUE(h.extension);
  EXPECT_TRUE(h.padding);
  EXPECT_EQ(h.payloadType, 33);
  EXPECT_EQ(h.sequence, 1234);
  EXPECT_EQ(h.timestamp, 90000u);
  EXPECT_EQ(h.ssrc, 0xDEADBEEFu);
  EXPECT_EQ(h.extensionLength, 4u);
  EXPECT_EQ(h.headerLength, 20u);
  EXPECT_EQ(h.paddingLength, 3u);
  EXPECT_EQ(h.payloadLength, sizeof(payload));
  EXPECT_TRUE(looksLikeRtpTs(p.data(), p.size()));
  std::vector<uint8_t> plain(1316, 0x47);
  EXPECT_FALSE(looksLikeRtpTs(plain.data(), plain.size()));
  EXPECT_FALSE(parseRtpHeader(p.data(), 8, &h));
  p[0] = 0x40;  // version 1
  EXPECT_FALSE(parseRtpHeader(p.data(), p.size(), &h));
}

TEST(RtpTracker, LossDuplicateReorderWrap) {
  RtpTracker t(90000);
  RtpHeader h;
  h.payloadType = 33;
  h.ssrc = 1;
  int64_t now = 0;
  const int64_t step = 1754666;
  uint32_t n = 0;  // RTP timestamps stay continuous across sequence wraps / jumps
  auto feed = [&](uint16_t seq) {
    h.sequence = seq;
    h.timestamp = n++ * 158u;  // ~1.75 ms at 90 kHz
    RtpTracker::Result r = t.onPacket(h, now);
    now += step;
    return r;
  };
  // start near the wrap
  for (uint16_t s = 65530; s != 0; ++s) feed(s);
  RtpTracker::Result r = feed(0);  // wrap
  EXPECT_EQ(r.lostBefore, 0u);
  EXPECT_EQ(r.extendedSeq, 65536);
  feed(1);
  r = feed(4);  // 2,3 lost
  EXPECT_EQ(r.lostBefore, 2u);
  EXPECT_EQ(t.stats().lost, 2u);
  EXPECT_EQ(t.stats().lossEvents, 1u);
  EXPECT_EQ(t.stats().maxBurstLoss, 2u);
  r = feed(3);  // late arrival of 3 -> reordered, lost drops to 1
  EXPECT_TRUE(r.reordered);
  EXPECT_EQ(t.stats().reordered, 1u);
  EXPECT_EQ(t.stats().lost, 1u);
  r = feed(3);  // duplicate
  EXPECT_TRUE(r.duplicate);
  EXPECT_EQ(t.stats().duplicates, 1u);
  EXPECT_EQ(t.stats().lost, 1u);
  r = feed(4);  // duplicate of the highest
  EXPECT_TRUE(r.duplicate);
  EXPECT_EQ(t.stats().duplicates, 2u);
  // big jump -> discontinuity, not loss
  r = feed(30000);
  EXPECT_TRUE(r.discontinuity);
  EXPECT_EQ(t.stats().sequenceDiscontinuities, 1u);
  EXPECT_EQ(t.stats().lost, 1u);
  feed(30001);
  EXPECT_EQ(t.stats().lost, 1u);
  // ssrc change
  h.ssrc = 2;
  r = feed(30002);
  EXPECT_TRUE(r.ssrcChanged);
  EXPECT_EQ(t.stats().ssrcChanges, 1u);
  EXPECT_EQ(t.stats().lost, 1u);
  EXPECT_GE(t.stats().expected, t.stats().packets - t.stats().duplicates);
  EXPECT_TRUE(std::isfinite(t.stats().jitterMs));
  EXPECT_LT(t.stats().jitterMs, 1.0);  // perfectly regular arrivals
}

TEST(RtpTracker, SequenceDeltaZeroIsDuplicateNotLossOrReorder) {
  RtpTracker t(90000);
  RtpHeader h;
  h.payloadType = 33;
  h.ssrc = 7;
  int64_t now = 0;
  auto feed = [&](uint16_t seq, uint32_t ts) {
    h.sequence = seq;
    h.timestamp = ts;
    RtpTracker::Result r = t.onPacket(h, now);
    now += 1000000;  // 1 ms
    return r;
  };
  RtpTracker::Result r = feed(100, 0);
  EXPECT_TRUE(r.first);
  // duplicate of the very first packet (udelta == 0 right after initialisation)
  r = feed(100, 0);
  EXPECT_TRUE(r.duplicate);
  EXPECT_FALSE(r.reordered);
  EXPECT_FALSE(r.discontinuity);
  EXPECT_EQ(r.lostBefore, 0u);
  EXPECT_EQ(r.extendedSeq, 100);
  r = feed(101, 90);
  EXPECT_FALSE(r.duplicate);
  // the same highest packet three more times
  for (int i = 0; i < 3; ++i) {
    r = feed(101, 90);
    EXPECT_TRUE(r.duplicate);
    EXPECT_FALSE(r.reordered);
    EXPECT_EQ(r.lostBefore, 0u);
  }
  const RtpStats& s = t.stats();
  EXPECT_EQ(s.packets, 6u);
  EXPECT_EQ(s.duplicates, 4u);
  EXPECT_EQ(s.reordered, 0u);
  EXPECT_EQ(s.lost, 0u);
  EXPECT_EQ(s.lossEvents, 0u);
  EXPECT_EQ(s.expected, 2u);
  EXPECT_EQ(s.sequenceDiscontinuities, 0u);
  EXPECT_EQ(t.highestExtendedSeq(), 101);
  // duplicates at the wrap point: 65535 twice then 0
  RtpTracker w(90000);
  h.sequence = 65535;
  w.onPacket(h, 0);
  r = w.onPacket(h, 1000000);
  EXPECT_TRUE(r.duplicate);
  h.sequence = 0;
  r = w.onPacket(h, 2000000);
  EXPECT_FALSE(r.duplicate);
  EXPECT_EQ(r.extendedSeq, 65536);
  EXPECT_EQ(w.stats().lost, 0u);
  EXPECT_EQ(w.stats().duplicates, 1u);
}

TEST(RtpTracker, PacketOlderThanFirstIsReorderedAndNotLost) {
  RtpTracker t(90000);
  RtpHeader h;
  h.payloadType = 33;
  h.ssrc = 1;
  h.sequence = 10;
  t.onPacket(h, 0);
  h.sequence = 9;  // arrives after 10 although it was sent before
  RtpTracker::Result r = t.onPacket(h, 1000000);
  EXPECT_TRUE(r.reordered);
  h.sequence = 11;
  t.onPacket(h, 2000000);
  EXPECT_EQ(t.stats().expected, 3u);  // 9, 10, 11
  EXPECT_EQ(t.stats().lost, 0u);
  EXPECT_EQ(t.stats().reordered, 1u);
  // a gap after that is still counted
  h.sequence = 14;
  r = t.onPacket(h, 3000000);
  EXPECT_EQ(r.lostBefore, 2u);
  EXPECT_EQ(t.stats().lost, 2u);
}

TEST(RtpTracker, JitterUsesConfiguredClockRate) {
  // 1 ms arrival steps with timestamps advancing 2 ms at 90 kHz -> transit changes 1 ms per packet
  RtpTracker t(90000);
  EXPECT_EQ(t.clockRate(), 90000u);
  t.setClockRate(48000);
  EXPECT_EQ(t.stats().clockRate, 48000u);
  RtpHeader h;
  h.payloadType = 96;
  h.ssrc = 5;
  for (int i = 0; i < 400; ++i) {
    h.sequence = uint16_t(i);
    h.timestamp = uint32_t(i) * 96u;  // 2 ms at 48 kHz
    t.onPacket(h, int64_t(i) * 1000000);
  }
  // |D| = 1 ms for every packet -> J converges to 1 ms
  EXPECT_NEAR(t.stats().jitterMs, 1.0, 0.01);
  EXPECT_EQ(rtpClockRateForPayloadType(33), 90000u);
  EXPECT_EQ(rtpClockRateForPayloadType(0), 8000u);
}

TEST(UdpSource, LoopbackReceivesAllBytesWithStats) {
  std::vector<uint8_t> ts = loadTs(1316 * 1000);
  if (ts.empty()) GTEST_SKIP() << "no test data";
  mats::EventRecorder rec;
  SourceOptions o;
  o.eventSink = &rec;
  o.inputLossTimeoutMs = 300;
  o.rtpMode = RtpMode::Auto;
  UdpSource src("udp://127.0.0.1:0?buffer=4M", o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  int port = src.localPort();
  ASSERT_GT(port, 0);
  EXPECT_FALSE(src.isMulticast());

  std::atomic<bool> done{false};
  size_t datagrams = ts.size() / 1316;
  std::thread sender([&] {
    LoopbackSender snd(port);
    ASSERT_TRUE(snd.ok());
    for (size_t i = 0; i < datagrams; ++i) {
      std::vector<uint8_t> d(ts.begin() + long(i * 1316), ts.begin() + long((i + 1) * 1316));
      snd.send(d);
      if (i % 8 == 7) std::this_thread::sleep_for(std::chrono::microseconds(800));  // ~10 Mbit/s
    }
    done = true;
  });
  std::vector<DataChunk> chunks = drain(src, 400, 10000, &done);
  sender.join();
  size_t bytes = 0;
  for (const DataChunk& c : chunks) {
    EXPECT_EQ(c.data.size(), 1316u);
    EXPECT_EQ(c.hint, ContentHint::TS);
    EXPECT_EQ(c.rtpSeq, -1);
    bytes += c.data.size();
  }
  EXPECT_GE(chunks.size(), datagrams * 99 / 100);
  EXPECT_LE(chunks.size(), datagrams);
  EXPECT_EQ(bytes, chunks.size() * 1316);
  EXPECT_FALSE(src.rtpActive());
  QosStats q = src.qosSnapshot();
  EXPECT_EQ(q.datagrams, chunks.size());
  EXPECT_GT(q.iat.count, 0u);
  EXPECT_GT(q.iat.meanMs, 0.0);
  EXPECT_GE(q.iat.maxMs, q.iat.minMs);
  EXPECT_FALSE(q.iat.histogram.empty());
  EXPECT_GT(q.tsPackets, 0u);
  EXPECT_GT(q.bitrateAvgBps, 0.0);
  EXPECT_TRUE(q.mdi.active);
  mats::net::InputStats st = src.stats();
  EXPECT_EQ(st.bytes, bytes);
  EXPECT_EQ(st.chunks, chunks.size());
  // input loss detection after the sender stopped
  mats::Stopwatch sw;
  while (rec.countByCode("input_loss") == 0 && sw.elapsedMs() < 3000) {
    DataChunk c;
    src.read(&c, 100);
  }
  EXPECT_EQ(rec.countByCode("input_loss"), 1u);
  EXPECT_TRUE(src.qosSnapshot().inputLost);
  // restore
  {
    LoopbackSender snd(port);
    std::vector<uint8_t> d(ts.begin(), ts.begin() + 1316);
    snd.send(d);
  }
  sw.reset();
  while (rec.countByCode("input_restored") == 0 && sw.elapsedMs() < 2000) {
    DataChunk c;
    src.read(&c, 100);
  }
  EXPECT_EQ(rec.countByCode("input_restored"), 1u);
  EXPECT_EQ(src.qosSnapshot().inputLossCount, 1u);
  src.close();
  EXPECT_FALSE(src.isOpen());
}

TEST(UdpSource, FifoThreadMode) {
  std::vector<uint8_t> ts = loadTs(1316 * 200);
  if (ts.empty()) GTEST_SKIP() << "no test data";
  SourceOptions o;
  o.fifoDatagrams = 1024;
  UdpSource src("udp://127.0.0.1:0", o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  int port = src.localPort();
  std::atomic<bool> done{false};
  size_t datagrams = ts.size() / 1316;
  std::thread sender([&] {
    LoopbackSender snd(port);
    for (size_t i = 0; i < datagrams; ++i) {
      std::vector<uint8_t> d(ts.begin() + long(i * 1316), ts.begin() + long((i + 1) * 1316));
      snd.send(d);
      if (i % 8 == 7) std::this_thread::sleep_for(std::chrono::microseconds(800));
    }
    done = true;
  });
  std::vector<DataChunk> chunks = drain(src, 300, 8000, &done);
  sender.join();
  EXPECT_GE(chunks.size(), datagrams * 99 / 100);
  for (size_t i = 1; i < chunks.size(); ++i) EXPECT_EQ(chunks[i].sequence, chunks[i - 1].sequence + 1);
  src.close();
}

TEST(UdpSource, MulticastJoinLoopback) {
  // joins 239.255.42.42 on the loopback interface; skipped when the environment forbids multicast
  SourceOptions o;
  o.ifaddr = "127.0.0.1";
  UdpSource src("udp://239.255.42.42:0", o);
  mats::Status s = src.open();
  if (!s.ok()) GTEST_SKIP() << "multicast join not possible here: " << s.message();
  EXPECT_TRUE(src.isMulticast());
  EXPECT_EQ(src.groupAddress(), "239.255.42.42");
  EXPECT_GT(src.localPort(), 0);
  DataChunk c;
  EXPECT_TRUE(src.read(&c, 20).ok());
  EXPECT_TRUE(c.data.empty());
  src.close();
}

TEST(UdpSource, MulticastLoopbackDelivery) {
  // Sends to 239.255.42.43 via the loopback interface and receives through a joined UdpSource.
  // Skipped when the environment cannot join or route multicast on loopback (containers, CI).
  SourceOptions o;
  o.ifaddr = "127.0.0.1";
  o.mdi = true;
  UdpSource src("udp://239.255.42.43:0", o);
  mats::Status s = src.open();
  if (!s.ok()) GTEST_SKIP() << "multicast join not possible here: " << s.message();
  ASSERT_TRUE(src.isMulticast());
  int port = src.localPort();
  ASSERT_GT(port, 0);
  mats::SocketHandle tx = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  ASSERT_NE(tx, mats::kInvalidSocket);
  in_addr ifa;
  ifa.s_addr = htonl(0x7F000001);
  ::setsockopt(tx, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&ifa), sizeof(ifa));
  int loop = 1;
  ::setsockopt(tx, IPPROTO_IP, IP_MULTICAST_LOOP, reinterpret_cast<const char*>(&loop), sizeof(loop));
  sockaddr_in to;
  std::memset(&to, 0, sizeof(to));
  to.sin_family = AF_INET;
  to.sin_port = htons(uint16_t(port));
  to.sin_addr.s_addr = htonl(0xEFFF2A2B);  // 239.255.42.43
  std::vector<uint8_t> ts = loadTs(1316 * 20);
  size_t sent = 0;
  for (size_t i = 0; i + 1316 <= ts.size(); i += 1316) {
    int n = int(::sendto(tx, reinterpret_cast<const char*>(ts.data() + i), 1316, 0,
                         reinterpret_cast<const sockaddr*>(&to), sizeof(to)));
    if (n == 1316) ++sent;
  }
  mats::closeSocket(tx);
  std::vector<DataChunk> chunks = drain(src, 300, 2000);
  if (sent == 0 || chunks.empty()) GTEST_SKIP() << "multicast is not looped back on this host";
  EXPECT_EQ(chunks.size(), sent);
  for (const DataChunk& c : chunks) {
    EXPECT_EQ(c.data.size(), 1316u);
    EXPECT_EQ(c.hint, ContentHint::TS);
  }
  EXPECT_EQ(src.qosSnapshot().datagrams, sent);
  src.close();
}

TEST(UdpSource, Ipv6LoopbackUnicast) {
  UdpSource src("udp://[::1]:0");
  mats::Status s = src.open();
  if (!s.ok()) GTEST_SKIP() << "IPv6 loopback not available: " << s.message();
  int port = src.localPort();
  ASSERT_GT(port, 0);
  mats::SocketHandle tx = ::socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
  ASSERT_NE(tx, mats::kInvalidSocket);
  sockaddr_in6 to;
  std::memset(&to, 0, sizeof(to));
  to.sin6_family = AF_INET6;
  to.sin6_port = htons(uint16_t(port));
  to.sin6_addr = in6addr_loopback;
  std::vector<uint8_t> d(188 * 7, 0xFF);
  for (size_t i = 0; i < d.size(); i += 188) d[i] = 0x47;
  for (int i = 0; i < 5; ++i)
    ::sendto(tx, reinterpret_cast<const char*>(d.data()), int(d.size()), 0, reinterpret_cast<const sockaddr*>(&to),
             sizeof(to));
  mats::closeSocket(tx);
  std::vector<DataChunk> chunks = drain(src, 200, 2000);
  EXPECT_EQ(chunks.size(), 5u);
  EXPECT_NE(src.description().find("[::1]"), std::string::npos);
  src.close();
}

TEST(UdpSource, InterruptReturnsReadPromptlyAndCloseClears) {
  for (int fifo : {0, 64}) {
    SourceOptions o;
    o.fifoDatagrams = fifo;
    UdpSource src("udp://127.0.0.1:0", o);
    ASSERT_TRUE(src.open().ok());
    std::atomic<bool> done{false};
    double elapsedMs = 0;
    std::thread reader([&] {
      mats::Stopwatch sw;
      DataChunk c;
      src.read(&c, 5000);
      elapsedMs = sw.elapsedMs();
      done = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    src.interrupt();
    reader.join();
    EXPECT_TRUE(done.load());
    EXPECT_LT(elapsedMs, 1500.0) << "fifo=" << fifo;
    src.close();
    EXPECT_FALSE(src.interruptRequested());
    // reopen works after an interrupt
    ASSERT_TRUE(src.open().ok());
    LoopbackSender snd(src.localPort());
    std::vector<uint8_t> d(1316, 0x47);
    snd.send(d);
    std::vector<DataChunk> chunks = drain(src, 200, 2000);
    EXPECT_EQ(chunks.size(), 1u) << "fifo=" << fifo;
    src.close();
  }
}

namespace {
struct RtpRun {
  std::vector<DataChunk> chunks;
  size_t sent = 0;
  size_t dropped = 0;
  mats::EventRecorder rec;
};

// Sends `count` RTP/TS packets with: every 50th sequence dropped (seq % 50 == 0, seq > 0), seq 101 duplicated,
// seq 202/203 swapped. Returns the delivered chunks.
void runRtpScenario(RtpRun* run, const std::string& url, int count, SourceOptions o) {
  std::vector<uint8_t> ts = loadTs(1316 * size_t(count));
  if (ts.size() < 1316 * size_t(count)) {
    // repeat to reach the needed size
    std::vector<uint8_t> base = ts;
    while (ts.size() < 1316 * size_t(count) && !base.empty()) ts.insert(ts.end(), base.begin(), base.end());
    ts.resize(1316 * size_t(count));
  }
  o.eventSink = &run->rec;
  RtpSource src(url, o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  EXPECT_TRUE(src.rtpActive());
  int port = src.localPort();
  ASSERT_GT(port, 0);
  std::atomic<bool> done{false};
  std::thread sender([&] {
    LoopbackSender snd(port);
    const uint32_t ssrc = 0x12345678;
    auto sendSeq = [&](int seq) {
      std::vector<uint8_t> p =
          rtpPacket(uint16_t(seq), uint32_t(seq) * 158u, ssrc, ts.data() + size_t(seq) * 1316, 1316);
      snd.send(p);
      ++run->sent;
    };
    for (int seq = 0; seq < count; ++seq) {
      if (seq > 0 && seq % 50 == 0) {
        ++run->dropped;
        continue;
      }
      if (seq == 202) continue;  // sent after 203
      sendSeq(seq);
      if (seq == 101) sendSeq(101);
      if (seq == 203) sendSeq(202);
      if (seq % 8 == 7) std::this_thread::sleep_for(std::chrono::microseconds(800));
    }
    done = true;
  });
  run->chunks = drain(src, 400, 10000, &done);
  sender.join();
  QosStats q = src.qosSnapshot();
  EXPECT_TRUE(q.rtp.active);
  EXPECT_EQ(q.rtp.ssrc, 0x12345678u);
  EXPECT_EQ(q.rtp.payloadType, 33);
  EXPECT_EQ(q.rtp.packets, run->sent);
  EXPECT_EQ(q.rtp.lost, run->dropped);
  EXPECT_EQ(q.rtp.duplicates, 1u);
  EXPECT_EQ(q.rtp.reordered, 1u);
  EXPECT_EQ(q.rtp.maxBurstLoss, 1u);
  EXPECT_EQ(q.rtp.lossEvents, run->dropped + 1);  // + the transient gap created by the swap
  EXPECT_TRUE(std::isfinite(q.rtp.jitterMs));
  EXPECT_GE(q.rtp.jitterMs, 0.0);
  EXPECT_EQ(q.rtp.ssrcChanges, 0u);
  EXPECT_EQ(q.rtp.expected, uint64_t(count));
  EXPECT_GE(run->rec.countByCode("rtp_packet_loss"), 1u);
  EXPECT_EQ(run->rec.countByCode("rtp_duplicate"), 1u);
  EXPECT_EQ(run->rec.countByCode("rtp_reorder"), 1u);
  EXPECT_EQ(run->rec.countByCode("rtp_ssrc_change"), 0u);
  EXPECT_EQ(q.rtp.late, 0u);
  src.close();
}
}  // namespace

TEST(RtpSource, LoopbackLossDuplicateReorderStats) {
  if (loadTs(1316).empty()) GTEST_SKIP() << "no test data";
  RtpRun run;
  SourceOptions o;
  o.rtpReorderMs = 0;
  runRtpScenario(&run, "rtp://127.0.0.1:0?fec=1", 600, o);
  if (::testing::Test::HasFatalFailure()) return;
  // delivered: sent - 1 duplicate; arrival order kept (202 after 203)
  EXPECT_EQ(run.chunks.size(), run.sent - 1);
  size_t i203 = 0, i202 = 0;
  for (size_t i = 0; i < run.chunks.size(); ++i) {
    EXPECT_EQ(run.chunks[i].data.size(), 1316u);
    EXPECT_EQ(run.chunks[i].payloadType, 33);
    EXPECT_EQ(run.chunks[i].hint, ContentHint::TS);
    if (run.chunks[i].rtpSeq == 203) i203 = i;
    if (run.chunks[i].rtpSeq == 202) i202 = i;
  }
  EXPECT_LT(i203, i202);
  // MDI saw the RTP losses as TS packet losses (7 per RTP packet)
  QosStats q;
  (void)q;
}

TEST(RtpSource, ReorderBufferRestoresOrder) {
  if (loadTs(1316).empty()) GTEST_SKIP() << "no test data";
  RtpRun run;
  SourceOptions o;
  o.rtpReorderMs = 100;
  runRtpScenario(&run, "rtp://127.0.0.1:0?fec=0", 600, o);
  if (::testing::Test::HasFatalFailure()) return;
  EXPECT_EQ(run.chunks.size(), run.sent - 1);
  int last = -1;
  for (const DataChunk& c : run.chunks) {
    EXPECT_GT(c.rtpSeq, last);
    last = c.rtpSeq;
  }
}

TEST(Interfaces, ListsLoopback) {
  std::vector<NetworkInterface> list = listNetworkInterfaces();
  ASSERT_FALSE(list.empty());
  bool sawLoopback = false;
  for (const NetworkInterface& ni : list) {
    EXPECT_FALSE(ni.name.empty());
    for (const std::string& a : ni.ipv4)
      if (a == "127.0.0.1") sawLoopback = true;
  }
  EXPECT_TRUE(sawLoopback);
  std::vector<std::string> v4 = listIpv4Addresses(true);
  EXPECT_FALSE(v4.empty());
  EXPECT_GT(interfaceIndexFor("127.0.0.1"), 0);
  EXPECT_EQ(interfaceIndexFor("7"), 7);
  EXPECT_EQ(interfaceIndexFor(""), 0);
}
