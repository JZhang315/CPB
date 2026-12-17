#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/FileUtil.h"
#include "mats/core/Platform.h"
#include "mats/core/Time.h"
#include "mats/net/InputSource.h"
#include "mats/net/SrtSource.h"

#if defined(MATS_NET_HAVE_SRT)
#  include <srt/srt.h>
#endif

using namespace mats::net;

namespace {
const char* kTs = MATS_TESTDATA_DIR "/ts_multi.ts";

[[maybe_unused]] std::vector<uint8_t> payloadData(size_t messages) {
  std::vector<uint8_t> data;
  if (mats::fileExists(kTs)) mats::readFile(kTs, &data, messages * 1316);
  if (data.size() < messages * 1316) {
    std::vector<uint8_t> base = data;
    if (base.empty()) {
      for (int i = 0; i < 7; ++i) {
        std::vector<uint8_t> p(188, 0xFF);
        p[0] = 0x47;
        p[1] = 0x01;
        p[3] = uint8_t(0x10 | (i & 15));
        base.insert(base.end(), p.begin(), p.end());
      }
    }
    while (data.size() < messages * 1316) data.insert(data.end(), base.begin(), base.end());
  }
  data.resize(messages * 1316);
  return data;
}

[[maybe_unused]] std::vector<DataChunk> drain(InputSource& src, int idleMs, int maxTotalMs, std::atomic<bool>* senderDone) {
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
    if ((!senderDone || senderDone->load()) && (mats::nowMonotonicNs() - lastData) / 1000000 > idleMs) break;
  }
  return out;
}
}  // namespace

TEST(SrtSource, AvailabilityMatchesBuild) {
  mats::Json info = buildInfo();
  EXPECT_EQ(SrtSource::available(), info["srt"].asBool());
  if (!SrtSource::available()) {
    SrtSource src("srt://127.0.0.1:9000");
    mats::Status s = src.open();
    EXPECT_FALSE(s.ok());
    EXPECT_NE(s.message().find("not compiled"), std::string::npos);
    EXPECT_TRUE(SrtSource::libraryVersion().empty());
  } else {
    EXPECT_FALSE(SrtSource::libraryVersion().empty());
  }
}

#if defined(MATS_NET_HAVE_SRT)

namespace {
struct SrtLib {
  SrtLib() { srt_startup(); }
};
SrtLib& srtLib() {
  static SrtLib lib;
  return lib;
}

sockaddr_in loopback(int port) {
  sockaddr_in a;
  std::memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(uint16_t(port));
  a.sin_addr.s_addr = htonl(0x7F000001);
  return a;
}

// Blocking libsrt caller used by the tests.
SRTSOCKET callerConnect(int port, const char* passphrase, const char* streamId, int timeoutMs) {
  SRTSOCKET s = srt_create_socket();
  SRT_TRANSTYPE tt = SRTT_LIVE;
  srt_setsockflag(s, SRTO_TRANSTYPE, &tt, sizeof(tt));
  int latency = 50;
  srt_setsockflag(s, SRTO_LATENCY, &latency, sizeof(latency));
  srt_setsockflag(s, SRTO_CONNTIMEO, &timeoutMs, sizeof(timeoutMs));
  if (passphrase) srt_setsockflag(s, SRTO_PASSPHRASE, passphrase, int(std::strlen(passphrase)));
  if (streamId) srt_setsockflag(s, SRTO_STREAMID, streamId, int(std::strlen(streamId)));
  sockaddr_in a = loopback(port);
  if (srt_connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == SRT_ERROR) {
    srt_close(s);
    return SRT_INVALID_SOCK;
  }
  return s;
}

void sendMessages(SRTSOCKET s, const std::vector<uint8_t>& data, std::atomic<int>* sent) {
  for (size_t off = 0; off + 1316 <= data.size(); off += 1316) {
    int n = srt_sendmsg2(s, reinterpret_cast<const char*>(data.data() + off), 1316, nullptr);
    if (n != 1316) break;
    if (sent) ++*sent;
    std::this_thread::sleep_for(std::chrono::microseconds(1500));
  }
}
}  // namespace

TEST(SrtSource, ListenerReceivesFromCaller) {
  srtLib();
  mats::EventRecorder rec;
  SourceOptions o;
  o.eventSink = &rec;
  o.inputLossTimeoutMs = 500;
  SrtSource src("srt://127.0.0.1:0?mode=listener&latency=50", o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  EXPECT_EQ(src.mode(), "listener");
  int port = src.localPort();
  ASSERT_GT(port, 0);
  EXPECT_FALSE(src.connected());
  // nothing connected yet: read returns Ok + empty within the timeout
  DataChunk c;
  mats::Stopwatch sw;
  ASSERT_TRUE(src.read(&c, 100).ok());
  EXPECT_TRUE(c.data.empty());
  EXPECT_LT(sw.elapsedMs(), 600);

  std::vector<uint8_t> data = payloadData(400);
  std::atomic<bool> done{false};
  std::atomic<int> sent{0};
  std::atomic<bool> connected{false};
  std::thread caller([&] {
    SRTSOCKET s = callerConnect(port, nullptr, "mats-test", 3000);
    if (s == SRT_INVALID_SOCK) {
      done = true;
      return;
    }
    connected = true;
    sendMessages(s, data, &sent);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // let retransmissions settle
    srt_close(s);
    done = true;
  });
  std::vector<DataChunk> chunks = drain(src, 500, 15000, &done);
  caller.join();
  ASSERT_TRUE(connected.load()) << "test caller could not connect";
  EXPECT_GE(int(chunks.size()), sent.load() * 99 / 100);
  EXPECT_LE(int(chunks.size()), sent.load());
  for (const DataChunk& ch : chunks) {
    EXPECT_EQ(ch.data.size(), 1316u);
    EXPECT_EQ(ch.hint, ContentHint::TS);
  }
  EXPECT_EQ(rec.countByCode("srt_connected"), 1u);
  QosStats q = src.qosSnapshot();
  EXPECT_GT(q.datagrams, 0u);
  EXPECT_GT(q.srt.pktReceived, 0);
  EXPECT_GE(q.srt.latencyMs, 50);
  EXPECT_GT(q.iat.count, 0u);
  EXPECT_GT(q.tsPackets, 0u);
  mats::net::InputStats st = src.stats();
  EXPECT_EQ(st.chunks, chunks.size());
  // the caller closed: the listener notices the disconnect and goes back to listening
  sw.reset();
  while (rec.countByCode("srt_disconnected") == 0 && sw.elapsedMs() < 8000) src.read(&c, 100);
  EXPECT_EQ(rec.countByCode("srt_disconnected"), 1u);
  EXPECT_FALSE(src.connected());
  EXPECT_FALSE(src.qosSnapshot().srt.connected);
  EXPECT_TRUE(src.isOpen());
  // a second caller can connect again
  std::thread caller2([&] {
    SRTSOCKET s = callerConnect(port, nullptr, nullptr, 3000);
    if (s != SRT_INVALID_SOCK) {
      sendMessages(s, payloadData(20), nullptr);
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      srt_close(s);
    }
  });
  sw.reset();
  int got = 0;
  while (sw.elapsedMs() < 8000 && got < 10) {
    if (src.read(&c, 100).ok() && !c.data.empty()) ++got;
  }
  caller2.join();
  EXPECT_GE(got, 10);
  EXPECT_EQ(rec.countByCode("srt_connected"), 2u);
  src.close();
  EXPECT_FALSE(src.isOpen());
}

TEST(SrtSource, CallerConnectsToListenerWithPassphraseAndStreamId) {
  srtLib();
  SRTSOCKET listener = srt_create_socket();
  ASSERT_NE(listener, SRT_INVALID_SOCK);
  SRT_TRANSTYPE tt = SRTT_LIVE;
  srt_setsockflag(listener, SRTO_TRANSTYPE, &tt, sizeof(tt));
  const char* pass = "correct horse battery";
  srt_setsockflag(listener, SRTO_PASSPHRASE, pass, int(std::strlen(pass)));
  sockaddr_in a = loopback(0);
  ASSERT_NE(srt_bind(listener, reinterpret_cast<sockaddr*>(&a), sizeof(a)), SRT_ERROR) << srt_getlasterror_str();
  ASSERT_NE(srt_listen(listener, 1), SRT_ERROR);
  sockaddr_in bound;
  int blen = sizeof(bound);
  ASSERT_NE(srt_getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &blen), SRT_ERROR);
  int port = ntohs(bound.sin_port);
  ASSERT_GT(port, 0);

  std::atomic<bool> done{false};
  std::atomic<int> sent{0};
  std::string streamIdSeen;
  std::thread server([&] {
    sockaddr_in peer;
    int plen = sizeof(peer);
    SRTSOCKET s = srt_accept(listener, reinterpret_cast<sockaddr*>(&peer), &plen);  // blocking
    if (s == SRT_INVALID_SOCK) {
      done = true;
      return;
    }
    char sid[512] = {0};
    int slen = sizeof(sid);
    if (srt_getsockflag(s, SRTO_STREAMID, sid, &slen) != SRT_ERROR) streamIdSeen.assign(sid, size_t(slen));
    sendMessages(s, payloadData(200), &sent);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    srt_close(s);
    done = true;
  });

  mats::EventRecorder rec;
  SourceOptions o;
  o.eventSink = &rec;
  o.autoReconnect = false;
  std::string url = "srt://127.0.0.1:" + std::to_string(port) +
                    "?mode=caller&latency=60&passphrase=correct%20horse%20battery&pbkeylen=16&streamid=live/cam1&conntimeout=3000";
  SrtSource src(url, o);
  mats::Stopwatch sw;
  mats::Status st = src.open();
  ASSERT_TRUE(st.ok()) << st.message();
  EXPECT_LT(sw.elapsedMs(), 5000);
  EXPECT_TRUE(src.connected());
  EXPECT_EQ(rec.countByCode("srt_connected"), 1u);
  std::vector<DataChunk> chunks = drain(src, 500, 15000, &done);
  server.join();
  srt_close(listener);
  EXPECT_EQ(streamIdSeen, "live/cam1");
  EXPECT_GE(int(chunks.size()), sent.load() * 99 / 100);
  QosStats q = src.qosSnapshot();
  EXPECT_GT(q.srt.pktReceived, 0);
  EXPECT_GE(q.srt.rttMs, 0.0);
  // without autoReconnect the lost connection surfaces as an error status
  DataChunk c;
  sw.reset();
  mats::Status r = mats::Status::Ok();
  while (r.ok() && sw.elapsedMs() < 8000) r = src.read(&c, 100);
  EXPECT_FALSE(r.ok());
  EXPECT_EQ(rec.countByCode("srt_disconnected"), 1u);
  src.close();
}

TEST(SrtSource, CallerConnectTimeoutIsBounded) {
  srtLib();
  SourceOptions o;
  o.autoReconnect = false;
  SrtSource src("srt://127.0.0.1:1?mode=caller&conntimeout=800", o);
  mats::Stopwatch sw;
  mats::Status st = src.open();
  EXPECT_FALSE(st.ok());
  EXPECT_LT(sw.elapsedMs(), 5000);
  EXPECT_FALSE(src.isOpen());
  EXPECT_FALSE(src.stats().lastError.empty());
}

TEST(SrtSource, RejectsInvalidPassphraseLength) {
  srtLib();
  SrtSource src("srt://127.0.0.1:0?mode=listener&passphrase=short");
  mats::Status st = src.open();
  EXPECT_FALSE(st.ok());
  EXPECT_NE(st.message().find("passphrase"), std::string::npos);
}

#endif  // MATS_NET_HAVE_SRT
