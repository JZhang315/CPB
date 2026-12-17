#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/FileUtil.h"
#include "mats/core/Platform.h"
#include "mats/core/Time.h"
#include "mats/net/NetworkMonitor.h"
#include "mats/net/UdpSource.h"

using namespace mats::net;

namespace {
const char* kTs = MATS_TESTDATA_DIR "/ts_multi.ts";

bool waitFor(const std::function<bool()>& pred, int timeoutMs) {
  mats::Stopwatch sw;
  while (sw.elapsedMs() < timeoutMs) {
    if (pred()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return pred();
}

void sendLoopback(int port, int count) {
  mats::platformNetworkInit();
  mats::SocketHandle s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  sockaddr_in to;
  std::memset(&to, 0, sizeof(to));
  to.sin_family = AF_INET;
  to.sin_port = htons(uint16_t(port));
  to.sin_addr.s_addr = htonl(0x7F000001);
  std::vector<uint8_t> d(1316, 0);
  for (int i = 0; i < 7; ++i) {
    d[size_t(i) * 188] = 0x47;
    d[size_t(i) * 188 + 1] = 0x01;
    d[size_t(i) * 188 + 3] = 0x10;
  }
  for (int i = 0; i < count; ++i) {
    for (int k = 0; k < 7; ++k) d[size_t(k) * 188 + 3] = uint8_t(0x10 | ((i * 7 + k) & 0x0F));
    ::sendto(s, reinterpret_cast<const char*>(d.data()), int(d.size()), 0, reinterpret_cast<const sockaddr*>(&to),
             sizeof(to));
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  mats::closeSocket(s);
}
}  // namespace

TEST(NetworkMonitor, UdpSourceStateTransitionsAndCallbacks) {
  mats::EventRecorder rec;
  NetworkMonitor mon;
  mon.setEventSink(&rec);
  mon.setNoDataTimeoutMs(300);
  mon.setReadTimeoutMs(50);
  std::vector<std::pair<std::string, SourceState>> transitions;
  std::mutex tm;
  mon.setStateCallback([&](const std::string& id, SourceState, SourceState to) {
    std::lock_guard<std::mutex> lock(tm);
    transitions.emplace_back(id, to);
  });
  SourceOptions o;
  o.inputLossTimeoutMs = 200;
  ASSERT_TRUE(mon.addSource("cam1", "udp://127.0.0.1:0", o).ok());
  EXPECT_FALSE(mon.addSource("cam1", "udp://127.0.0.1:0", o).ok());  // duplicate id
  EXPECT_FALSE(mon.addSource("bad", "gopher://x", o).ok());
  EXPECT_TRUE(mon.hasSource("cam1"));
  EXPECT_EQ(mon.sourceCount(), 1u);
  std::atomic<int> chunks{0};
  std::atomic<size_t> bytes{0};
  int sub = mon.subscribe("cam1", [&](const std::string& id, const DataChunk& c) {
    EXPECT_EQ(id, "cam1");
    ++chunks;
    bytes += c.data.size();
  });
  std::atomic<int> allChunks{0};
  int subAll = mon.subscribe("", [&](const std::string&, const DataChunk&) { ++allChunks; });
  ASSERT_TRUE(mon.start().ok());
  EXPECT_TRUE(mon.running());
  SourceStatus st;
  ASSERT_TRUE(waitFor([&] { return mon.sourceStatus("cam1", &st) && st.state == SourceState::NoData; }, 3000))
      << sourceStateName(st.state) << " " << st.lastError;
  UdpSource* udp = dynamic_cast<UdpSource*>(mon.source("cam1"));
  ASSERT_NE(udp, nullptr);
  int port = udp->localPort();
  ASSERT_GT(port, 0);
  std::thread sender([&] { sendLoopback(port, 150); });
  ASSERT_TRUE(waitFor([&] { return mon.sourceStatus("cam1", &st) && st.state == SourceState::Receiving; }, 3000));
  sender.join();
  EXPECT_TRUE(waitFor([&] { return chunks.load() >= 100; }, 2000));
  EXPECT_EQ(allChunks.load(), chunks.load());
  EXPECT_EQ(bytes.load(), size_t(chunks.load()) * 1316);
  // no more data -> NoData after the timeout, plus input_loss forwarded with the source id
  ASSERT_TRUE(waitFor([&] { return mon.sourceStatus("cam1", &st) && st.state == SourceState::NoData; }, 3000));
  EXPECT_TRUE(waitFor([&] { return rec.countByCode("input_loss") >= 1; }, 2000));
  bool sourceTagged = false;
  for (const mats::Event& e : rec.events())
    if (e.code == "input_loss" && e.source == "cam1") sourceTagged = true;
  EXPECT_TRUE(sourceTagged);
  EXPECT_GE(rec.countByCode("input_connected"), 1u);
  EXPECT_GE(rec.countByCode("input_receiving"), 1u);
  EXPECT_GE(rec.countByCode("input_no_data"), 1u);
  {
    std::lock_guard<std::mutex> lock(tm);
    ASSERT_GE(transitions.size(), 3u);
    EXPECT_EQ(transitions[0].second, SourceState::Connecting);
    EXPECT_EQ(transitions[1].second, SourceState::NoData);
    EXPECT_EQ(transitions[2].second, SourceState::Receiving);
  }
  EXPECT_TRUE(st.hasQos);
  EXPECT_GT(st.qos.datagrams, 0u);
  EXPECT_GT(st.input.bytes, 0u);
  EXPECT_EQ(st.id, "cam1");
  mats::Json j = mon.allStatusJson();
  EXPECT_TRUE(j["running"].asBool());
  ASSERT_EQ(j["sources"].size(), 1u);
  EXPECT_EQ(j["sources"][0]["id"].asString(), "cam1");
  EXPECT_EQ(j["sources"][0]["state"].asString(), "no_data");
  mon.unsubscribe(sub);
  mon.unsubscribe(subAll);
  int before = chunks.load();
  sendLoopback(port, 5);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_EQ(chunks.load(), before);  // unsubscribed
  EXPECT_TRUE(mon.removeSource("cam1"));
  EXPECT_FALSE(mon.removeSource("cam1"));
  EXPECT_EQ(mon.sourceCount(), 0u);
  mon.stop();
  EXPECT_FALSE(mon.running());
}

TEST(NetworkMonitor, FileSourceEndsAndDeliversEverything) {
  if (!mats::fileExists(kTs)) GTEST_SKIP() << "missing " << kTs;
  NetworkMonitor mon;
  mon.setReadTimeoutMs(50);
  std::atomic<uint64_t> bytes{0};
  mon.subscribe("f", [&](const std::string&, const DataChunk& c) { bytes += c.data.size(); });
  ASSERT_TRUE(mon.addSource("f", kTs).ok());
  ASSERT_TRUE(mon.start().ok());
  SourceStatus st;
  ASSERT_TRUE(waitFor([&] { return mon.sourceStatus("f", &st) && st.state == SourceState::Ended; }, 10000))
      << sourceStateName(st.state);
  EXPECT_EQ(bytes.load(), mats::fileSize(kTs));
  EXPECT_FALSE(st.hasQos);
  EXPECT_EQ(st.reconnectAttempts, 0);
  mon.stop();
}

TEST(NetworkMonitor, ErrorSourceReconnectsWithBackoff) {
  mats::EventRecorder rec;
  NetworkMonitor mon;
  mon.setEventSink(&rec);
  mon.setReconnect(true, 100, 300);
  // listener on a privileged/unusable address: resolve fails -> Error -> reconnect attempts
  ASSERT_TRUE(mon.addSource("bad", "udp://999.999.999.999:1234").ok());
  ASSERT_TRUE(mon.start().ok());
  SourceStatus st;
  ASSERT_TRUE(waitFor([&] { return mon.sourceStatus("bad", &st) && st.reconnectAttempts >= 2; }, 5000));
  EXPECT_EQ(st.state == SourceState::Error || st.state == SourceState::Connecting, true);
  EXPECT_FALSE(st.lastError.empty());
  EXPECT_GE(rec.countByCode("input_error"), 1u);
  EXPECT_GE(rec.countByCode("input_reconnect"), 2u);
  mats::Stopwatch sw;
  mon.stop();
  EXPECT_LT(sw.elapsedMs(), 1500);  // stop interrupts the backoff sleep promptly
  // without reconnect a failing source stays in Error
  NetworkMonitor mon2;
  mon2.setReconnect(false);
  ASSERT_TRUE(mon2.addSource("bad", "udp://999.999.999.999:1234").ok());
  ASSERT_TRUE(mon2.start().ok());
  ASSERT_TRUE(waitFor([&] { return mon2.sourceStatus("bad", &st) && st.state == SourceState::Error; }, 3000));
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  ASSERT_TRUE(mon2.sourceStatus("bad", &st));
  EXPECT_EQ(st.reconnectAttempts, 0);
  // restart resets and retries once
  ASSERT_TRUE(mon2.restartSource("bad").ok());
  ASSERT_TRUE(waitFor([&] { return mon2.sourceStatus("bad", &st) && st.state == SourceState::Error; }, 3000));
  EXPECT_FALSE(mon2.restartSource("nope").ok());
}
