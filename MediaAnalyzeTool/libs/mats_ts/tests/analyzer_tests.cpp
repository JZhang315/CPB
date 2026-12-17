#include <gtest/gtest.h>

#include <cmath>

#include "TsTestUtil.h"
#include "mats/core/Event.h"
#include "mats/ts/TsAnalyzer.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

namespace {

const Etr290Status* findEtr(const TsSnapshot& s, const std::string& id) {
  for (auto& e : s.etr290)
    if (e.id == id) return &e;
  return nullptr;
}

uint64_t etrCount(const TsSnapshot& s, const std::string& id) {
  const Etr290Status* e = findEtr(s, id);
  return e ? e->count : 0;
}

}  // namespace

TEST(TsAnalyzer, MultiProgramFile) {
  const std::string path = testdata("ts_multi.ts");
  if (!fileExists(path)) GTEST_SKIP() << "missing " << path;
  TsFileAnalyzer fa;
  TsAnalyzer::Options o;
  ASSERT_TRUE(fa.analyzeFile(path, o).ok());
  const TsSnapshot& s = fa.snapshot();
  EXPECT_EQ(s.packetSize, 188);
  EXPECT_TRUE(s.synced);
  EXPECT_GT(s.packets, 1000u);
  EXPECT_EQ(s.ccErrors, 0u);
  EXPECT_EQ(s.crcErrors, 0u);
  EXPECT_EQ(s.syncLosses, 0u);
  ASSERT_EQ(s.services.size(), 2u);
  const ServiceInfo* one = nullptr;
  const ServiceInfo* two = nullptr;
  for (auto& sv : s.services) {
    if (sv.name == "MATS Service One") one = &sv;
    if (sv.name == "MATS Service Two") two = &sv;
  }
  ASSERT_NE(one, nullptr);
  ASSERT_NE(two, nullptr);
  EXPECT_TRUE(one->pmtReceived);
  ASSERT_GE(one->components.size(), 2u);
  const PidInfo* v1 = s.findPid(0x100);
  const PidInfo* a1 = s.findPid(0x101);
  const PidInfo* v2 = s.findPid(0x102);
  const PidInfo* a2 = s.findPid(0x103);
  ASSERT_TRUE(v1 && a1 && v2 && a2);
  EXPECT_EQ(v1->kind, PidKind::Video);
  EXPECT_EQ(v1->codec, "h264");
  EXPECT_EQ(a1->kind, PidKind::Audio);
  EXPECT_EQ(a1->codec, "aac");
  EXPECT_EQ(v2->codec, "mpeg2video");
  EXPECT_EQ(a2->codec, "mp2");
  EXPECT_TRUE(v1->hasPts);
  EXPECT_GT(v1->pesCount, 10u);
  EXPECT_EQ(v1->pesErrors, 0u);
  // timing: ~6 Mbit/s CBR, PCR based clock
  EXPECT_EQ(s.timing.clockSource, "pcr");
  EXPECT_GE(s.timing.referencePcrPid, 0);
  EXPECT_NEAR(s.muxRateBps, 6e6, 0.6e6);
  EXPECT_NEAR(s.timing.muxRateAvgBps, 6e6, 0.6e6);
  EXPECT_GT(s.durationNs, int64_t(1e9));
  const PidInfo* pcrPid = s.findPid(uint16_t(s.timing.referencePcrPid));
  ASSERT_NE(pcrPid, nullptr);
  EXPECT_TRUE(pcrPid->hasPcr);
  EXPECT_GT(pcrPid->pcr.count, 10u);
  // ffmpeg CBR output: PCR derived from byte position -> accurate
  EXPECT_LT(std::fabs(pcrPid->pcr.accuracyMaxNs), 500.0);
  EXPECT_LT(std::fabs(pcrPid->pcr.accuracyMinNs), 500.0);
  EXPECT_EQ(etrCount(s, "PCR_accuracy_error"), 0u);
  // ETR 290 priority 1 must be clean on a well formed file
  for (auto& e : s.etr290)
    if (e.priority == 1) {
      EXPECT_EQ(e.count, 0u) << e.id << ": " << e.lastMessage;
    }
  EXPECT_EQ(etrCount(s, "CRC_error"), 0u);
  EXPECT_EQ(etrCount(s, "Transport_error"), 0u);
  // tables
  bool havePat = false, haveSdt = false;
  for (auto& t : s.tables) {
    if (t.tableId == 0x00 && t.pid == 0) {
      havePat = true;
      EXPECT_TRUE(t.complete);
      EXPECT_FALSE(t.tree.isNull());
      EXPECT_GT(t.repetition.count, 0u);
    }
    if (t.tableId == 0x42) haveSdt = true;
  }
  EXPECT_TRUE(havePat);
  EXPECT_TRUE(haveSdt);
  // bitrate: video PIDs should carry most of the stream
  EXPECT_GT(v1->bitrate.avgBps, 100000.0);
  EXPECT_GT(v1->bitrate.sharePercent, 1.0);
  // report
  Json r = fa.report(false, false);
  EXPECT_TRUE(r["summary"].isObject());
  EXPECT_EQ(r["summary"]["services"].asInt(), 2);
  std::string dump = r.dump();
  EXPECT_NE(dump.find("MATS Service One"), std::string::npos);
}

TEST(TsAnalyzer, HevcAndAv1Files) {
  for (const char* name : {"ts_hevc.ts", "ts_av1.ts"}) {
    const std::string path = testdata(name);
    if (!fileExists(path)) continue;
    TsFileAnalyzer fa;
    ASSERT_TRUE(fa.analyzeFile(path, TsAnalyzer::Options()).ok()) << name;
    const TsSnapshot& s = fa.snapshot();
    ASSERT_GE(s.services.size(), 1u) << name;
    bool video = false;
    for (auto& p : s.pids)
      if (p.kind == PidKind::Video) {
        video = true;
        EXPECT_EQ(p.codec, std::string(name) == "ts_hevc.ts" ? "hevc" : "av1") << name;
        EXPECT_TRUE(p.hasPts);
      }
    EXPECT_TRUE(video) << name;
    EXPECT_EQ(s.ccErrors, 0u);
  }
}

TEST(TsAnalyzer, ChunkSizeIndependence) {
  const std::string path = testdata("ts_multi.ts");
  if (!fileExists(path)) GTEST_SKIP();
  Bytes data;
  ASSERT_TRUE(loadFile(path, &data));
  if (data.size() > 2000000) data.resize(2000000);
  TsAnalyzer a, b;
  a.feed(data.data(), data.size(), 0);
  for (size_t i = 0; i < data.size(); i += 777) b.feed(data.data() + i, std::min<size_t>(777, data.size() - i), 0);
  a.flush();
  b.flush();
  TsSnapshot sa = a.snapshot(), sb = b.snapshot();
  EXPECT_EQ(sa.packets, sb.packets);
  EXPECT_EQ(sa.ccErrors, sb.ccErrors);
  EXPECT_EQ(sa.tables.size(), sb.tables.size());
  ASSERT_EQ(sa.pids.size(), sb.pids.size());
  for (size_t i = 0; i < sa.pids.size(); ++i) {
    EXPECT_EQ(sa.pids[i].packets, sb.pids[i].packets);
    EXPECT_EQ(sa.pids[i].pesCount, sb.pids[i].pesCount);
  }
}

TEST(TsAnalyzer, SyntheticStreamModelAndCallbacks) {
  SynthStream ss;
  Bytes data = ss.build(3.0);
  TsAnalyzer a;
  EventRecorder rec;
  a.setEventSink(&rec);
  int tables = 0, pes = 0, packets = 0;
  a.setTableCallback([&](const TableInfo&) { ++tables; });
  a.setPesCallback([&](const PesPacket& p) {
    ++pes;
    EXPECT_EQ(p.pid, 0x101);
    EXPECT_FALSE(p.payload.empty());
  });
  a.setPacketCallback([&](const TsPacket&, int64_t, int64_t) { ++packets; });
  a.feed(data.data(), data.size(), 0);
  a.flush();
  TsSnapshot s = a.snapshot(true, true);
  EXPECT_EQ(uint64_t(packets), s.packets);
  EXPECT_GE(tables, 2);  // PAT + PMT
  EXPECT_GT(pes, 50);
  ASSERT_EQ(s.services.size(), 1u);
  EXPECT_EQ(s.services[0].programNumber, 1);
  EXPECT_EQ(s.services[0].pmtPid, 0x100);
  EXPECT_EQ(s.services[0].pcrPid, 0x101);
  EXPECT_EQ(s.transportStreamId, 1);
  EXPECT_NEAR(s.muxRateBps, 2e6, 1e3);
  EXPECT_NEAR(double(s.durationNs) / 1e9, 3.0, 0.05);
  const PidInfo* v = s.findPid(0x101);
  ASSERT_NE(v, nullptr);
  EXPECT_EQ(v->kind, PidKind::Video);
  EXPECT_NEAR(v->pcr.interval.avgMs, 20.0, 0.5);
  EXPECT_LT(std::fabs(v->pcr.accuracyMaxNs), 50.0);
  EXPECT_NEAR(v->pts.ptsPcrDeltaMs, 500.0, 5.0);
  EXPECT_NEAR(v->pts.ptsInterval.avgMs, 40.0, 1.0);
  EXPECT_TRUE(s.hasSeries);
  EXPECT_GT(s.series.totalBitrate.size(), 1u);
  EXPECT_NEAR(s.series.totalBitrate.samples().back().v, 2e6, 2e4);
  EXPECT_GT(s.series.pcrInterval.size(), 100u);
  const PidInfo* nul = s.findPid(0x1FFF);
  ASSERT_NE(nul, nullptr);
  EXPECT_EQ(nul->kind, PidKind::Null);
  // a well-formed synthetic stream: no P1/P2 errors
  for (auto& e : s.etr290)
    if (e.priority <= 2) {
      EXPECT_EQ(e.count, 0u) << e.id << ": " << e.lastMessage;
    }
  // table tree on demand
  Json pat = a.tableTree(0, 0, 1);
  EXPECT_TRUE(pat.isObject());
  EXPECT_NE(pat.dump().find("pmt_pid"), std::string::npos);
  // hex view ring
  auto ring = a.lastPackets(0x101);
  ASSERT_EQ(ring.size(), 16u);
  EXPECT_EQ(ring.back().size(), 188u);
  EXPECT_EQ(ring.back()[0], 0x47);
  // json export
  Json j = s.toJson(true, true);
  EXPECT_TRUE(j["series"].isObject());
  EXPECT_EQ(j["services"].size(), 1u);
}

TEST(TsAnalyzer, VersionChangeEvent) {
  Bytes data;
  uint8_t cc = 0;
  for (int i = 0; i < 3; ++i) append(data, packetizeSection(0, makePat(1, 0, {{1, 0x100}}), cc));
  for (int i = 0; i < 3; ++i) append(data, packetizeSection(0, makePat(1, 1, {{1, 0x100}, {2, 0x200}}), cc));
  TsAnalyzer a;
  EventRecorder rec;
  a.setEventSink(&rec);
  a.feed(data.data(), data.size(), 0);
  EXPECT_EQ(rec.countByCode("table_version_change"), 1u);
  TsSnapshot s = a.snapshot();
  EXPECT_EQ(s.services.size(), 2u);
  ASSERT_FALSE(s.tables.empty());
  EXPECT_EQ(s.tables[0].version, 1);
  EXPECT_EQ(s.tables[0].versionChanges, 1u);
}

TEST(TsAnalyzer, Packet192And204) {
  SynthStream ss;
  Bytes base = ss.build(1.0);
  for (int size : {192, 204}) {
    Bytes data;
    for (size_t i = 0; i + 188 <= base.size(); i += 188) {
      if (size == 192) {
        uint8_t ts[4] = {0x00, 0x01, 0x02, 0x03};
        data.insert(data.end(), ts, ts + 4);
      }
      data.insert(data.end(), base.begin() + std::ptrdiff_t(i), base.begin() + std::ptrdiff_t(i + 188));
      if (size == 204) data.insert(data.end(), 16, 0xAB);
    }
    TsAnalyzer a;
    a.feed(data.data(), data.size(), 0);
    TsSnapshot s = a.snapshot();
    EXPECT_EQ(s.packetSize, size);
    EXPECT_EQ(s.packets, base.size() / 188 - (size == 192 ? 1 : 0)) << size;  // the 192 sync aligns after the prefix
    EXPECT_EQ(s.ccErrors, 0u) << size;
    EXPECT_EQ(s.services.size(), 1u);
    auto ring = a.lastPackets(0);
    ASSERT_FALSE(ring.empty());
    EXPECT_EQ(ring.back().size(), size_t(size == 192 ? 192 : size));
  }
}

TEST(TsAnalyzer, EventRateLimit) {
  // every packet carries a CC error
  Bytes data;
  for (int i = 0; i < 2000; ++i) {
    PacketSpec s;
    s.pid = 0x300;
    s.cc = uint8_t((i * 2) & 0x0F);
    s.data = Bytes(10, 0);
    append(data, makePacket(s));
  }
  TsAnalyzer::Options o;
  o.maxEventsPerSecond = 50;
  TsAnalyzer a(o);
  EventRecorder rec;
  a.setEventSink(&rec);
  a.feed(data.data(), data.size(), 0);
  a.flush();
  TsSnapshot s = a.snapshot();
  EXPECT_EQ(s.ccErrors, 1999u);
  EXPECT_LE(rec.countByCode("Continuity_count_error"), 50u * 2u);
  EXPECT_GE(rec.countByCode("events_suppressed"), 1u);
}

TEST(TsAnalyzer, LiveModeTickRaisesTimeouts) {
  SynthStream ss;
  Bytes data = ss.build(0.5);
  TsAnalyzer::Options o;
  o.liveMode = true;
  TsAnalyzer a(o);
  EventRecorder rec;
  a.setEventSink(&rec);
  const int64_t t0 = 1000 * kNsPerSec;
  a.feed(data.data(), data.size(), t0);
  EXPECT_EQ(rec.countByCode("PAT_error"), 0u);
  a.tick(t0 + 2 * kNsPerSec);  // input dead for 2 s
  EXPECT_GE(rec.countByCode("PAT_error"), 1u);
  EXPECT_GE(rec.countByCode("PMT_error"), 1u);
  EXPECT_EQ(a.snapshot().timing.clockSource, "arrival");
}

TEST(TsAnalyzer, ResetAndOptions) {
  SynthStream ss;
  Bytes data = ss.build(0.5);
  TsAnalyzer a;
  a.feed(data.data(), data.size(), 0);
  EXPECT_GT(a.packetCount(), 0u);
  TsAnalyzer::Options o;
  o.packetRingSize = 4;
  a.setOptions(o);
  EXPECT_EQ(a.options().packetRingSize, 16);  // pending until reset
  a.reset();
  EXPECT_EQ(a.options().packetRingSize, 4);
  EXPECT_EQ(a.packetCount(), 0u);
  a.feed(data.data(), data.size(), 0);
  EXPECT_EQ(a.lastPackets(0x101).size(), 4u);
}

TEST(TsFileAnalyzer, RejectsNonTs) {
  TsFileAnalyzer fa;
  EXPECT_FALSE(fa.analyzeFile(testdata("does_not_exist.ts"), TsAnalyzer::Options()).ok());
  const std::string ps = testdata("ps_mpeg2.mpg");
  if (fileExists(ps)) {
    EXPECT_FALSE(fa.analyzeFile(ps, TsAnalyzer::Options()).ok());
  }
}
