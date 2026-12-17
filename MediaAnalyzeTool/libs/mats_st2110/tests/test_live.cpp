#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>

#include "TestUtil.h"
#include "mats/core/Time.h"
#include "mats/st2110/UdpIo.h"

using namespace mats;
using namespace mats::st2110;
using st2110test::findFlow;
using st2110test::smallSpec;

TEST(St2110Live, UdpLoopbackReceive) {
  const uint16_t port = uint16_t(47000 + (nowWallNs() / 1000) % 2000);
  UdpReceiver rx;
  UdpReceiverConfig rc;
  rc.endpoints.push_back(Endpoint(0x7F000001u, port));  // 127.0.0.1 (no multicast, loopback only)
  rc.receiveBufferBytes = 8 * 1024 * 1024;
  Status st = rx.open(rc);
  if (!st.ok()) GTEST_SKIP() << "cannot open UDP socket: " << st.message();

  StreamGenSpec spec = smallSpec(3);
  spec.video.dst = Endpoint(0x7F000001u, port);
  std::vector<GeneratedPacket> pk;
  ASSERT_TRUE(generatePackets(spec, [&](const GeneratedPacket& p) { pk.push_back(p); }).ok());
  ASSERT_EQ(pk.size(), 540u);

  St2110Analyzer a;
  a.addSdp(generateSdp(spec));
  std::atomic<bool> done{false};
  std::atomic<int> received{0};
  std::thread reader([&] {
    Packet p;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (received < int(pk.size()) && std::chrono::steady_clock::now() < deadline) {
      int r = rx.receive(&p, 50);
      if (r == 1) {
        a.onPacket(p.view());
        ++received;
      } else if (r < 0) {
        break;
      }
    }
    done = true;
  });
  UdpSender tx;
  ASSERT_TRUE(tx.open(Endpoint(0x7F000001u, port)).ok());
  for (size_t i = 0; i < pk.size(); ++i) {
    ASSERT_TRUE(tx.send(pk[i].data.data(), pk[i].data.size()).ok());
    if (i % 16 == 15) std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
  reader.join();
  a.finish();
  EXPECT_EQ(received.load(), int(pk.size()));
  int id = findFlow(a, FlowProtocol::St2110_20);
  ASSERT_GE(id, 0);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  EXPECT_EQ(s.info.packets, pk.size());
  EXPECT_EQ(s.info.rtpSeq.lost, 0u);
  EXPECT_EQ(s.video->integrity.completeFrames, 3u);
  EXPECT_FALSE(s.info.timestampsPrecise);
  ASSERT_TRUE(s.timing.has_value());
  EXPECT_TRUE(s.timing->estimated);  // software timestamps, unrelated RTP clock -> relative mode
  VideoFrame f;
  ASSERT_TRUE(a.previewFrame(id, &f));
  VideoGenerator g(spec.video);
  EXPECT_TRUE(f.planes == g.renderFrame(2).planes);
#if defined(__linux__)
  EXPECT_EQ(rx.timestampSource(), TimestampSource::Kernel);
#endif
}

TEST(St2110Live, StreamerCallback) {
  StreamerConfig c;
  c.spec = smallSpec(4);
  c.spec.video.startTaiNs = 0;
  c.realtime = false;
  St2110Analyzer a;
  c.callback = [&](const PacketView& v) { a.onPacket(v); };
  GeneratorStreamer s;
  ASSERT_TRUE(s.start(c).ok());
  for (int i = 0; i < 500 && s.running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  s.stop();
  a.finish();
  EXPECT_EQ(s.packetsSent(), 4u * 180u);
  int id = findFlow(a, FlowProtocol::St2110_20);
  ASSERT_GE(id, 0);
  FlowSnapshot snap;
  ASSERT_TRUE(a.flow(id, &snap));
  EXPECT_EQ(snap.video->integrity.completeFrames, 4u);
  EXPECT_TRUE(snap.timing->compliant);
  EXPECT_FALSE(snap.timing->estimated);
}
