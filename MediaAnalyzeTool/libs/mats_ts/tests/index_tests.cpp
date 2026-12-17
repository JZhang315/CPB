#include <gtest/gtest.h>

#include "TsTestUtil.h"
#include "mats/ts/StreamIndex.h"
#include "mats/ts/TsAnalyzer.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

namespace {
TsAnalyzer::Options indexOptions() {
  TsAnalyzer::Options o;
  o.buildIndex = true;
  return o;
}
}  // namespace

TEST(StreamIndex, SyntheticItemsAndDescriptions) {
  SynthStream ss;
  Bytes data = ss.build(1.0);
  TsAnalyzer a(indexOptions());
  a.feed(data.data(), data.size(), 0);
  a.flush();
  auto idx = a.index();
  ASSERT_NE(idx, nullptr);
  ASSERT_EQ(idx->size(), 95u);
  auto counts = idx->pidCounts();
  EXPECT_EQ(counts[0].items[int(IndexLayer::PSI)], 10u);       // PAT every 100 ms
  EXPECT_EQ(counts[0x100].items[int(IndexLayer::PSI)], 10u);   // PMT
  EXPECT_EQ(counts[0x101].items[int(IndexLayer::TS)], 50u);    // PCR packets (20 ms)
  EXPECT_EQ(counts[0x101].items[int(IndexLayer::PES)], 25u);   // PES (40 ms)
  // offset order and packet indices
  auto items = idx->items(0, idx->size());
  for (size_t i = 1; i < items.size(); ++i) EXPECT_LE(items[i - 1].offset, items[i].offset);
  for (auto& it : items) {
    EXPECT_EQ(it.offset, it.packetIndex * 188);
  }
  // descriptions
  EXPECT_EQ(idx->describe(items[0]), "PAT v0 sec 0/0");
  bool pcr = false, pes = false, pmt = false;
  for (auto& it : items) {
    std::string d = idx->describe(it);
    if (it.kind == IndexKind::TsPacket && d.find("Transport Packet { PCR = ") == 0) pcr = true;
    if (it.kind == IndexKind::PesPacket && d.find("PES Packet { PTS = ") == 0) pes = true;
    if (d == "PMT program 1 v0 sec 0/0") pmt = true;
  }
  EXPECT_TRUE(pcr);
  EXPECT_TRUE(pes);
  EXPECT_TRUE(pmt);
  EXPECT_EQ(formatPcrValue(27000000LL * 3600 + 27000 * 5), "97 200 135 000 (01:00:00:005)");
  EXPECT_EQ(formatPtsValue(4552188982LL), "4 552 188 982 (14:02:59:877)");
}

TEST(StreamIndex, FilterSearchAndJump) {
  SynthStream ss;
  Bytes data = ss.build(1.0);
  TsAnalyzer a(indexOptions());
  a.feed(data.data(), data.size(), 0);
  auto idx = a.index();
  ASSERT_NE(idx, nullptr);
  IndexFilter f;
  f.defaultLayers = 0;
  f.pidLayers[0x101] = indexLayerBit(IndexLayer::PES);
  auto pes = idx->filter(f);
  EXPECT_EQ(pes.size(), 25u);
  for (auto p : pes) EXPECT_EQ(idx->item(p).kind, IndexKind::PesPacket);
  IndexFilter t;
  t.text = "pmt program";
  EXPECT_EQ(idx->filter(t).size(), 10u);
  IndexFilter r;
  r.fromOffset = 188 * 500;
  r.toOffset = 188 * 800;
  for (auto p : idx->filter(r)) {
    auto it = idx->item(p);
    EXPECT_GE(it.offset, 188 * 500);
    EXPECT_LE(it.offset, 188 * 800);
  }
  size_t pos = idx->lowerBound(188 * 600 + 1);
  ASSERT_LT(pos, idx->size());
  EXPECT_GT(idx->item(pos).offset, 188 * 600);
  if (pos > 0) {
    EXPECT_LE(idx->item(pos - 1).offset, 188 * 600 + 1);
  }
  EXPECT_EQ(idx->lowerBound(INT64_MAX), idx->size());
}

TEST(StreamIndex, DetailsByRereading) {
  SynthStream ss;
  Bytes data = ss.build(0.5);
  TsAnalyzer a(indexOptions());
  a.feed(data.data(), data.size(), 0);
  auto idx = a.index();
  MemoryByteSource src(data.data(), data.size());
  bool sawTs = false, sawSec = false, sawPes = false;
  for (auto& it : idx->items(0, idx->size())) {
    if (it.kind == IndexKind::TsPacket && !sawTs) {
      IndexItemDetails d = idx->details(it, src);
      ASSERT_TRUE(d.ok) << d.error;
      EXPECT_EQ(d.raw.size(), 188u);
      EXPECT_EQ(d.rawOffset, it.offset);
      const FieldNode* pcr = d.tree.find("program_clock_reference");
      ASSERT_NE(pcr, nullptr);
      EXPECT_EQ(pcr->value, formatPcrValue(it.value));
      ASSERT_NE(d.tree.find("PID"), nullptr);
      EXPECT_EQ(d.tree.find("PID")->value, "0x0101 (257)");
      sawTs = true;
    }
    if (it.kind == IndexKind::Section && it.pid == 0x100 && !sawSec) {
      IndexItemDetails d = idx->details(it, src);
      ASSERT_TRUE(d.ok) << d.error;
      EXPECT_EQ(d.raw, makePmt(1, 0, 0x101, {{0x1B, 0x101, {}}}));
      EXPECT_NE(d.tree.toJson().dump().find("H.264"), std::string::npos);
      ASSERT_NE(d.tree.find("CRC_32"), nullptr);
      sawSec = true;
    }
    if (it.kind == IndexKind::PesPacket && !sawPes) {
      IndexItemDetails d = idx->details(it, src);
      ASSERT_TRUE(d.ok) << d.error;
      ASSERT_GE(d.raw.size(), 14u);
      EXPECT_EQ(d.raw[3], 0xE0);
      ASSERT_NE(d.tree.find("PTS"), nullptr);
      EXPECT_EQ(d.tree.find("PTS")->value, formatPtsValue(it.value));
      EXPECT_EQ(d.tree.find("PTS_DTS_flags")->value, "2");
      EXPECT_EQ(d.tree.find("data_alignment_indicator")->value, "1");
      EXPECT_EQ(d.tree.find("payload_bytes")->value, "12");
      sawPes = true;
    }
  }
  EXPECT_TRUE(sawTs && sawSec && sawPes);
}

TEST(StreamIndex, EsItemsMappedToFileOffsets) {
  // PES payloads spanning several TS packets interleaved with another PID
  Bytes data;
  uint8_t ccPat = 0, ccPmt = 0, ccV = 0, ccX = 0;
  append(data, packetizeSection(0, makePat(1, 0, {{1, 0x100}}), ccPat));
  append(data, packetizeSection(0x100, makePmt(1, 0, 0x101, {{0x1B, 0x101, {}}}), ccPmt));
  std::vector<Bytes> payloads;
  for (int f = 0; f < 4; ++f) {
    Bytes es = {0x00, 0x00, 0x00, 0x01, 0x09, 0xF0};
    for (int i = 0; i < 700; ++i) es.push_back(uint8_t((i * 7 + f) & 0x7F) | 0x01);
    es.insert(es.end(), {0x00, 0x00, 0x01, 0x65});  // a NAL starting deep inside the PES
    for (int i = 0; i < 300; ++i) es.push_back(0x5A);
    payloads.push_back(es);
    auto pk = packetizePes(0x101, makePes(0xE0, 90000 + f * 3600, -1, es), ccV, f == 0 ? 27000000 : -1);
    for (auto& p : pk) {
      append(data, p);
      PacketSpec x;
      x.pid = 0x300;
      x.cc = ccX++;
      x.data = Bytes(30, 0x33);
      append(data, makePacket(x));
    }
  }
  // a final PUSI so the last (bounded) PES is not left pending
  TsAnalyzer a(indexOptions());
  auto idx = a.index();
  std::vector<std::pair<int64_t, size_t>> nalOffsets;  // (es offset, payload index)
  int pesCount = 0;
  a.setPesCallback(
      [&](const PesPacket& p) {
        ++pesCount;
        EXPECT_EQ(p.pid, 0x101);
        EXPECT_EQ(p.payload, payloads[size_t(pesCount - 1)]);
        EXPECT_GT(p.layout.size(), 3u);
        // "mats_codec": find start codes in the payload and add ES items
        for (size_t i = 0; i + 3 < p.payload.size(); ++i) {
          if (p.payload[i] == 0 && p.payload[i + 1] == 0 && p.payload[i + 2] == 1) {
            uint8_t t = p.payload[i + 3] & 0x1F;
            EXPECT_TRUE(idx->addEsItem(0x101, p.esOffset + int64_t(i), t == 9 ? "H264 AUD" : "H264 IDR slice",
                                       t == 9 ? IndexColor::Other : IndexColor::SliceI, p.pts));
            nalOffsets.emplace_back(p.esOffset + int64_t(i), i);
          }
        }
      },
      {0x101});
  a.feed(data.data(), data.size(), 0);
  a.flush();
  EXPECT_EQ(pesCount, 4);
  ASSERT_EQ(nalOffsets.size(), 8u);
  // every ES item must point at the exact file bytes of the start code
  IndexFilter f;
  f.defaultLayers = indexLayerBit(IndexLayer::ES);
  auto es = idx->filter(f);
  ASSERT_EQ(es.size(), 8u);
  for (auto pos : es) {
    IndexItem it = idx->item(pos);
    ASSERT_GE(it.offset, 0);
    ASSERT_LT(size_t(it.offset) + 4, data.size());
    EXPECT_EQ(data[size_t(it.offset)], 0x00);
    EXPECT_EQ(data[size_t(it.offset) + 1], 0x00);
    EXPECT_EQ(data[size_t(it.offset) + 2], 0x01);
    EXPECT_TRUE(data[size_t(it.offset) + 3] == 0x09 || data[size_t(it.offset) + 3] == 0x65);
    EXPECT_EQ(it.packetIndex, it.offset / 188);
    std::string d = idx->describe(it);
    EXPECT_TRUE(d == "H264 AUD" || d == "H264 IDR slice");
  }
  // ES items are merged after the PES item of the same packet
  auto all = idx->items(0, idx->size());
  for (size_t i = 0; i < all.size(); ++i)
    if (all[i].kind == IndexKind::EsUnit && idx->describe(all[i]) == "H264 AUD") {
      ASSERT_GT(i, 0u);
      EXPECT_EQ(all[i - 1].kind, IndexKind::PesPacket);
    }
  EXPECT_EQ(idx->esToFileOffset(0x101, 1LL << 40), -1);
  MemoryByteSource src(data.data(), data.size());
  IndexItemDetails d = idx->details(idx->item(es[1]), src);
  EXPECT_TRUE(d.ok);
  EXPECT_EQ(d.raw.size(), 188u);
}

TEST(StreamIndex, ErrorItems) {
  SynthStream ss;
  int vcount = 0;
  ss.mutate = [&](size_t, char kind, Bytes& pkt) {
    if (kind == 'V' && ++vcount == 10) pkt[3] = uint8_t((pkt[3] & 0xF0) | ((pkt[3] + 1) & 0x0F));
  };
  Bytes data = ss.build(1.0);
  TsAnalyzer a(indexOptions());
  a.feed(data.data(), data.size(), 0);
  auto idx = a.index();
  IndexFilter f;
  f.errorsOnly = true;
  auto errs = idx->filter(f);
  ASSERT_EQ(errs.size(), 1u);
  IndexItem it = idx->item(errs[0]);
  EXPECT_EQ(it.kind, IndexKind::Error);
  EXPECT_EQ(it.color, IndexColor::Error);
  EXPECT_EQ(it.pid, 0x101);
  EXPECT_NE(idx->describe(it).find("continuity"), std::string::npos);
  EXPECT_EQ(idx->pidCounts()[0x101].errors, 1u);
}

TEST(StreamIndex, AllPacketsOptionAndRealFile) {
  const std::string path = testdata("ts_multi.ts");
  if (!fileExists(path)) GTEST_SKIP();
  Bytes data;
  ASSERT_TRUE(loadFile(path, &data));
  TsAnalyzer::Options o = indexOptions();
  o.index.allTsPackets = true;
  TsAnalyzer a(o);
  a.feed(data.data(), data.size(), 0);
  a.flush();
  auto idx = a.index();
  auto counts = idx->pidCounts();
  uint64_t ts = 0;
  for (auto& kv : counts) ts += kv.second.items[int(IndexLayer::TS)];
  EXPECT_EQ(ts, data.size() / 188);
  FileByteSource src;
  ASSERT_TRUE(src.open(path).ok());
  EXPECT_EQ(src.size(), int64_t(data.size()));
  IndexFilter f;
  f.text = "SDT actual";
  auto sdt = idx->filter(f);
  ASSERT_FALSE(sdt.empty());
  IndexItemDetails d = idx->details(idx->item(sdt[0]), src);
  ASSERT_TRUE(d.ok) << d.error;
  EXPECT_NE(d.tree.toJson().dump().find("MATS Service One"), std::string::npos);
  EXPECT_NE(d.toJson().dump().find("raw_hex"), std::string::npos);
}

TEST(PacketPositionMap, RunsAndGaps) {
  PacketPositionMap m;
  for (int i = 0; i < 10; ++i) m.onPacket(100 + i * 188, 188);
  for (int i = 0; i < 5; ++i) m.onPacket(5000 + i * 188, 188);  // after a sync loss
  EXPECT_EQ(m.packetCount(), 15);
  EXPECT_EQ(m.packetIndexOf(100), 0);
  EXPECT_EQ(m.packetIndexOf(100 + 9 * 188), 9);
  EXPECT_EQ(m.packetIndexOf(100 + 9 * 188 + 50), 9);
  EXPECT_EQ(m.packetIndexOf(5000 + 188), 11);
  EXPECT_EQ(m.packetIndexOf(50), -1);
  EXPECT_EQ(m.offsetOf(11), 5000 + 188);
  EXPECT_EQ(m.offsetOf(3), 100 + 3 * 188);
  EXPECT_EQ(m.offsetOf(15), -1);
}

TEST(EsOffsetMap, LookupTrimAndCap) {
  EsOffsetMap m(4);
  m.add(0, 1000, 996);
  m.add(100, 2000, 1880);
  m.add(250, 3000, 2880);
  PesPacket p;
  p.esOffset = 300;
  p.totalBytes = 200 + 14;
  p.header.headerLength = 14;
  PesPacket::EsChunk c;
  c.payloadOffset = 0;
  c.packetOffset = 4000;
  c.posInPacket = 18;
  p.layout.push_back(c);
  m.addPes(p);
  EXPECT_EQ(m.fileOffsetFor(50), 1050);
  EXPECT_EQ(m.packetOffsetFor(50), 996);
  EXPECT_EQ(m.fileOffsetFor(260), 3010);
  EXPECT_EQ(m.fileOffsetFor(310), 4028);
  EXPECT_EQ(m.endEsOffset(), 500);
  EXPECT_EQ(m.fileOffsetFor(500), -1);
  m.add(500, 5000, 4900);  // cap 4: oldest dropped
  EXPECT_EQ(m.size(), 4u);
  EXPECT_EQ(m.fileOffsetFor(50), -1);
  m.trimBefore(320);
  EXPECT_EQ(m.firstEsOffset(), 300);
}

TEST(FieldNode, JsonConversion) {
  Json j = Json::object();
  j["a"] = 5;
  j["b"] = "x";
  Json arr = Json::array();
  Json e = Json::object();
  e["name"] = "service_descriptor";
  e["tag"] = "0x48";
  arr.push_back(e);
  j["descriptors"] = arr;
  FieldNode n = FieldNode::fromJson("root", j);
  ASSERT_EQ(n.children.size(), 3u);
  EXPECT_EQ(n.children[0].value, "5");
  EXPECT_EQ(n.children[2].children[0].name, "[0] service_descriptor");
  ASSERT_NE(n.find("tag"), nullptr);
  EXPECT_EQ(n.find("tag")->value, "0x48");
  Json back = n.toJson();
  EXPECT_EQ(back["name"].asString(), "root");
  EXPECT_EQ(back["children"].size(), 3u);
}
