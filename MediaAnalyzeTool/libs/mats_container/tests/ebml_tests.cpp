// EBML / Matroska / WebM parser tests: vint primitives, block headers and lacing, synthetic files (unknown sizes,
// CRC-32) and the generated test streams (ground truth from ffprobe).
#include <gtest/gtest.h>

#include <algorithm>
#include <set>

#include "mats/core/Crc32.h"
#include "test_util.h"

using namespace mats;
using namespace mats::container;
using namespace mats::container::test;

namespace {

constexpr uint32_t kSegment = 0x18538067, kInfo = 0x1549A966, kTracks = 0x1654AE6B, kTrackEntry = 0xAE, kCluster = 0x1F43B675,
                   kTimestamp = 0xE7, kTimestampScale = 0x2AD7B1, kDuration = 0x4489, kVideo = 0xE0, kAudio = 0xE1,
                   kCodecId = 0x86, kTrackNumber = 0xD7, kTrackUid = 0x73C5, kTrackType = 0x83, kPixelWidth = 0xB0,
                   kPixelHeight = 0xBA, kSamplingFrequency = 0xB5, kChannels = 0x9F, kDefaultDuration = 0x23E383,
                   kCrc = 0xBF, kVoid = 0xEC, kCodecPrivate = 0x63A2;

Bytes infoEl(double durationMs) { return el(kInfo, cat({elUint(kTimestampScale, 1000000), elFloat(kDuration, durationMs), elStr(0x4D80, "test")})); }

Bytes videoTrack(uint64_t number, const std::string& codecId, uint32_t w, uint32_t h) {
  return el(kTrackEntry, cat({elUint(kTrackNumber, number), elUint(kTrackUid, number * 1000), elUint(kTrackType, 1), elStr(kCodecId, codecId),
                              elUint(kDefaultDuration, 40000000), el(kVideo, cat({elUint(kPixelWidth, w), elUint(kPixelHeight, h)}))}));
}

Bytes opusHead(int channels) {
  Bytes p;
  putStr(p, "OpusHead");
  put8(p, 1);
  put8(p, static_cast<uint32_t>(channels));
  put16le(p, 312);
  put32le(p, 48000);
  put16le(p, 0);
  put8(p, 0);
  return p;
}

Bytes audioTrack(uint64_t number) {
  return el(kTrackEntry, cat({elUint(kTrackNumber, number), elUint(kTrackUid, number * 1000), elUint(kTrackType, 2), elStr(kCodecId, "A_OPUS"),
                              el(kCodecPrivate, opusHead(2)), el(kAudio, cat({elFloat(kSamplingFrequency, 48000.0), elUint(kChannels, 2)}))}));
}

// WebM: VP9 video (3 frames, 40 ms) + Opus audio (2 frames)
Bytes buildWebm(bool unknownSizes) {
  Bytes clusterBody = cat({elUint(kTimestamp, 0), simpleBlock(1, 0, true, 100, 0x11), simpleBlock(2, 0, true, 20, 0x22), simpleBlock(1, 40, false, 30, 0x33),
                           simpleBlock(2, 20, true, 20, 0x44), simpleBlock(1, 80, false, 25, 0x55)});
  Bytes segBody = cat({infoEl(120.0), el(kTracks, cat({videoTrack(1, "V_VP9", 320, 240), audioTrack(2)}))});
  if (unknownSizes) {
    append(segBody, elUnknown(kCluster, clusterBody));
    return cat({ebmlHeader("webm"), elUnknown(kSegment, segBody)});
  }
  append(segBody, el(kCluster, clusterBody));
  return cat({ebmlHeader("webm"), el(kSegment, segBody)});
}

ContainerReport analyzeBytes(const Bytes& b, InspectorOptions opt = InspectorOptions()) {
  ContainerInspector ins;
  ContainerReport r;
  Status st = ins.analyzeBuffer(b.data(), b.size(), opt, &r, "synthetic.webm");
  EXPECT_TRUE(st.ok()) << st.message();
  return r;
}

}  // namespace

// ------------------------------------------------------------------ primitives
TEST(EbmlPrimitives, ReadId) {
  uint32_t id = 0;
  const uint8_t ebml[] = {0x1A, 0x45, 0xDF, 0xA3};
  EXPECT_EQ(ebmlReadId(ebml, 4, &id), 4);
  EXPECT_EQ(id, 0x1A45DFA3u);
  const uint8_t one[] = {0xA3};
  EXPECT_EQ(ebmlReadId(one, 1, &id), 1);
  EXPECT_EQ(id, 0xA3u);
  const uint8_t two[] = {0x42, 0x86};
  EXPECT_EQ(ebmlReadId(two, 2, &id), 2);
  EXPECT_EQ(id, 0x4286u);
  const uint8_t zero[] = {0x00, 0x11};
  EXPECT_EQ(ebmlReadId(zero, 2, &id), 0);
  const uint8_t fiveByte[] = {0x08, 0x11, 0x22, 0x33, 0x44};  // IDs are at most 4 bytes
  EXPECT_EQ(ebmlReadId(fiveByte, 5, &id), 0);
  EXPECT_EQ(ebmlReadId(ebml, 3, &id), 0);  // truncated
  EXPECT_EQ(ebmlReadId(nullptr, 4, &id), 0);
}

TEST(EbmlPrimitives, ReadSizeAndVint) {
  uint64_t v = 0;
  bool unknown = true;
  const uint8_t s1[] = {0x81};
  EXPECT_EQ(ebmlReadSize(s1, 1, &v, &unknown), 1);
  EXPECT_EQ(v, 1u);
  EXPECT_FALSE(unknown);
  const uint8_t s2[] = {0x40, 0x02};
  EXPECT_EQ(ebmlReadSize(s2, 2, &v, &unknown), 2);
  EXPECT_EQ(v, 2u);
  const uint8_t s4[] = {0x10, 0x01, 0x02, 0x03};
  EXPECT_EQ(ebmlReadSize(s4, 4, &v, &unknown), 4);
  EXPECT_EQ(v, 0x010203u);
  const uint8_t u1[] = {0xFF};
  EXPECT_EQ(ebmlReadSize(u1, 1, &v, &unknown), 1);
  EXPECT_TRUE(unknown);
  Bytes u8 = ebmlUnknownSize();
  EXPECT_EQ(ebmlReadSize(u8.data(), u8.size(), &v, &unknown), 8);
  EXPECT_TRUE(unknown);
  Bytes big = ebmlSize8(0x123456789AULL);
  EXPECT_EQ(ebmlReadSize(big.data(), big.size(), &v, &unknown), 8);
  EXPECT_EQ(v, 0x123456789AULL);
  EXPECT_FALSE(unknown);
  const uint8_t zero[] = {0x00};
  EXPECT_EQ(ebmlReadSize(zero, 1, &v, &unknown), 0);
  EXPECT_EQ(ebmlReadSize(s2, 1, &v, &unknown), 0);  // truncated
  const uint8_t vint[] = {0x82};
  EXPECT_EQ(ebmlReadVint(vint, 1, &v), 1);
  EXPECT_EQ(v, 2u);
}

TEST(EbmlPrimitives, Registry) {
  const EbmlElementInfo* seg = ebmlElementInfo(kSegment);
  ASSERT_NE(seg, nullptr);
  EXPECT_STREQ(seg->name, "Segment");
  EXPECT_EQ(seg->type, EbmlType::Master);
  const EbmlElementInfo* sb = ebmlElementInfo(0xA3);
  ASSERT_NE(sb, nullptr);
  EXPECT_STREQ(sb->name, "SimpleBlock");
  const EbmlElementInfo* codec = ebmlElementInfo(kCodecId);
  ASSERT_NE(codec, nullptr);
  EXPECT_EQ(codec->type, EbmlType::String);
  EXPECT_EQ(ebmlElementInfo(0x7FFFFF), nullptr);
  EXPECT_STREQ(ebmlTypeName(EbmlType::Uint), "uint");
  EXPECT_STREQ(ebmlTypeName(EbmlType::Master), "master");
}

// ------------------------------------------------------------------ block headers / lacing
TEST(EbmlBlock, NoLacing) {
  const uint8_t d[] = {0x81, 0x00, 0x10, 0x80, 1, 2, 3, 4, 5};
  EbmlBlockHeader h;
  ASSERT_TRUE(ebmlParseBlockHeader(d, sizeof(d), sizeof(d), true, &h));
  EXPECT_TRUE(h.valid);
  EXPECT_EQ(h.trackNumber, 1u);
  EXPECT_EQ(h.timestamp, 16);
  EXPECT_TRUE(h.keyframe);
  EXPECT_EQ(h.lacing, 0);
  EXPECT_EQ(h.headerSize, 4u);
  EXPECT_EQ(h.frameCount, 1u);
  ASSERT_EQ(h.frameSizes.size(), 1u);
  EXPECT_EQ(h.frameSizes[0], 5u);
  // negative relative timestamp, Block (not SimpleBlock): keyframe flag ignored
  const uint8_t n[] = {0x82, 0xFF, 0xF6, 0x80};
  ASSERT_TRUE(ebmlParseBlockHeader(n, sizeof(n), 50, false, &h));
  EXPECT_EQ(h.trackNumber, 2u);
  EXPECT_EQ(h.timestamp, -10);
  EXPECT_FALSE(h.keyframe);
  EXPECT_EQ(h.frameSizes[0], 46u);
  EXPECT_FALSE(ebmlParseBlockHeader(d, 3, sizeof(d), true, &h));  // header incomplete
}

TEST(EbmlBlock, XiphLacing) {
  // 3 frames: 300, 10, 5 bytes
  Bytes d = {0x81, 0x00, 0x00, 0x82, 0x02, 0xFF, 0x2D, 0x0A};
  const uint64_t payload = d.size() + 315;
  EbmlBlockHeader h;
  ASSERT_TRUE(ebmlParseBlockHeader(d.data(), d.size(), payload, true, &h));
  EXPECT_EQ(h.lacing, 1);
  EXPECT_EQ(h.frameCount, 3u);
  EXPECT_EQ(h.headerSize, 8u);
  ASSERT_EQ(h.frameSizes.size(), 3u);
  EXPECT_EQ(h.frameSizes[0], 300u);
  EXPECT_EQ(h.frameSizes[1], 10u);
  EXPECT_EQ(h.frameSizes[2], 5u);
  // lace sizes larger than the payload are rejected
  EXPECT_FALSE(ebmlParseBlockHeader(d.data(), d.size(), d.size() + 100, true, &h));
  // lace size bytes cut off
  EXPECT_FALSE(ebmlParseBlockHeader(d.data(), 6, payload, true, &h));
}

TEST(EbmlBlock, FixedAndEbmlLacing) {
  const uint8_t fixed[] = {0x81, 0x00, 0x00, 0x84, 0x02};
  EbmlBlockHeader h;
  ASSERT_TRUE(ebmlParseBlockHeader(fixed, sizeof(fixed), sizeof(fixed) + 30, true, &h));
  EXPECT_EQ(h.lacing, 2);
  ASSERT_EQ(h.frameSizes.size(), 3u);
  EXPECT_EQ(h.frameSizes[0], 10u);
  EXPECT_EQ(h.frameSizes[1], 10u);
  EXPECT_EQ(h.frameSizes[2], 10u);
  // EBML lacing: 100, 98 (delta -2 -> 61 -> 0xBD), rest 50
  const uint8_t ebml[] = {0x81, 0x00, 0x00, 0x86, 0x02, 0xE4, 0xBD};
  ASSERT_TRUE(ebmlParseBlockHeader(ebml, sizeof(ebml), sizeof(ebml) + 248, true, &h));
  EXPECT_EQ(h.lacing, 3);
  EXPECT_EQ(h.headerSize, 7u);
  ASSERT_EQ(h.frameSizes.size(), 3u);
  EXPECT_EQ(h.frameSizes[0], 100u);
  EXPECT_EQ(h.frameSizes[1], 98u);
  EXPECT_EQ(h.frameSizes[2], 50u);
  // delta making a size negative
  const uint8_t neg[] = {0x81, 0x00, 0x00, 0x86, 0x02, 0x81, 0x80};
  EXPECT_FALSE(ebmlParseBlockHeader(neg, sizeof(neg), 500, true, &h));
}

TEST(EbmlCodecPrivate, OpusHead) {
  Bytes p = opusHead(2);
  Json j = decodeOpusHead(p.data(), p.size());
  EXPECT_FALSE(j.contains("error"));
  EXPECT_EQ(j["channels"].asInt(), 2);
  EXPECT_EQ(j["preSkip"].asInt(), 312);
  EXPECT_EQ(j["inputSampleRate"].asInt(), 48000);
  EXPECT_TRUE(decodeOpusHead(p.data(), 10).contains("error"));
  p[0] = 'X';
  EXPECT_TRUE(decodeOpusHead(p.data(), p.size()).contains("error"));
}

// ------------------------------------------------------------------ synthetic files
TEST(EbmlSynthetic, WebmKnownSizes) {
  Bytes f = buildWebm(false);
  InspectorOptions opt;
  opt.includeSampleTable = true;
  ContainerReport r = analyzeBytes(f, opt);
  EXPECT_EQ(r.format, ContainerFormat::EBML);
  EXPECT_EQ(r.brand, "webm");
  EXPECT_FALSE(r.truncated);
  EXPECT_EQ(r.findingCount(Severity::Error), 0u) << findingCodes(r);
  EXPECT_TRUE(r.hasFinding("missing_cues"));
  EXPECT_FALSE(r.hasFinding("ebml_unknown_size"));
  ASSERT_EQ(r.tracks.size(), 2u);
  const TrackInfo* v = r.track(1);
  ASSERT_NE(v, nullptr);
  EXPECT_EQ(v->kind, StreamDescriptor::Kind::Video);
  EXPECT_EQ(v->codec, "vp9");
  EXPECT_EQ(v->sampleEntry, "V_VP9");
  EXPECT_EQ(v->width, 320);
  EXPECT_EQ(v->height, 240);
  EXPECT_DOUBLE_EQ(v->frameRate, 25.0);
  EXPECT_EQ(v->sampleCount, 3u);
  EXPECT_EQ(v->keyFrameCount, 1u);
  EXPECT_EQ(v->totalBytes, 155u);
  ASSERT_EQ(v->samples.size(), 3u);
  EXPECT_EQ(v->samples[1].cts, 40);
  EXPECT_EQ(v->samples[2].size, 25u);
  EXPECT_EQ(f[static_cast<size_t>(v->samples[1].offset)], 0x33);
  const TrackInfo* a = r.track(2);
  ASSERT_NE(a, nullptr);
  EXPECT_EQ(a->codec, "opus");
  EXPECT_EQ(a->sampleRate, 48000);
  EXPECT_EQ(a->channels, 2);
  EXPECT_EQ(a->sampleCount, 2u);
  EXPECT_EQ(a->codecConfig["preSkip"].asInt(), 312) << a->codecConfig.dump();
  ASSERT_NE(r.root.find("Segment/Tracks/TrackEntry[1]"), nullptr);
  ASSERT_NE(r.root.find("Segment/Cluster"), nullptr);
  EXPECT_EQ(r.root.find("Segment/Cluster")->countChildren("SimpleBlock"), 5u);
  EXPECT_NEAR(r.descriptor.durationSec, 0.12, 1e-9);

  // sampleTable() through the parser
  FileReader in;
  in.openMemory(f.data(), f.size());
  EbmlParser p;
  ContainerReport r2;
  ASSERT_TRUE(p.parse(in, InspectorOptions(), &r2).ok());
  std::vector<SampleInfo> s;
  ASSERT_TRUE(p.sampleTable(in, 1, 1, 0, &s).ok());
  ASSERT_EQ(s.size(), 2u);
  EXPECT_EQ(s[0].index, 1u);
  EXPECT_EQ(s[0].size, 30u);
  EXPECT_FALSE(p.sampleTable(in, 9, 0, 0, &s).ok());
}

TEST(EbmlSynthetic, UnknownSizeLiveStream) {
  ContainerReport r = analyzeBytes(buildWebm(true));
  EXPECT_TRUE(r.hasFinding("ebml_unknown_size")) << findingCodes(r);
  EXPECT_EQ(r.findingCount(Severity::Error), 0u) << findingCodes(r);
  EXPECT_FALSE(r.hasFinding("element_size_overrun"));
  ASSERT_EQ(r.tracks.size(), 2u);
  EXPECT_EQ(r.track(1)->sampleCount, 3u);
  EXPECT_EQ(r.track(2)->sampleCount, 2u);
  const Node* seg = r.root.find("Segment");
  ASSERT_NE(seg, nullptr);
  EXPECT_EQ(seg->offset + seg->size, r.fileSize);  // unknown size resolved to the end of the data
}

TEST(EbmlSynthetic, Crc32Verification) {
  // Info element whose first child is a CRC-32 over the remaining children
  Bytes children = cat({elUint(kTimestampScale, 1000000), elFloat(kDuration, 80.0)});
  const uint32_t crc = crc32Ieee(children.data(), children.size());
  Bytes crcPayload;
  put32le(crcPayload, crc);
  auto build = [&](const Bytes& crcBytes) {
    Bytes info = el(kInfo, cat({el(kCrc, crcBytes), children}));
    Bytes cluster = el(kCluster, cat({elUint(kTimestamp, 0), simpleBlock(1, 0, true, 10), simpleBlock(1, 40, false, 10)}));
    return cat({ebmlHeader("matroska"), el(kSegment, cat({info, el(kTracks, videoTrack(1, "V_VP9", 64, 64)), cluster}))});
  };
  ContainerReport good = analyzeBytes(build(crcPayload));
  EXPECT_FALSE(good.hasFinding("crc32_mismatch")) << findingCodes(good);
  const Node* crcNode = good.root.find("Segment/Info/CRC-32");
  ASSERT_NE(crcNode, nullptr);
  EXPECT_TRUE(crcNode->fields["valid"].asBool());

  Bytes bad = crcPayload;
  bad[0] ^= 0xFF;
  ContainerReport r = analyzeBytes(build(bad));
  EXPECT_TRUE(r.hasFinding("crc32_mismatch")) << findingCodes(r);

  InspectorOptions noCrc;
  noCrc.verifyCrc = false;
  ContainerReport r2 = analyzeBytes(build(bad), noCrc);
  EXPECT_FALSE(r2.hasFinding("crc32_mismatch"));
}

TEST(EbmlSynthetic, MissingMandatoryElementsAndUnknownTrack) {
  // Segment with a cluster only: no Info, no Tracks; the block references an undeclared track
  Bytes f = cat({ebmlHeader("matroska"), el(kSegment, el(kCluster, cat({elUint(kTimestamp, 0), simpleBlock(3, 0, true, 10)})))});
  ContainerReport r = analyzeBytes(f);
  EXPECT_TRUE(r.hasFinding("missing_mandatory_element")) << findingCodes(r);
  EXPECT_TRUE(r.hasFinding("block_unknown_track")) << findingCodes(r);
  // EBML header without any Segment
  ContainerReport r2 = analyzeBytes(ebmlHeader("matroska"));
  EXPECT_TRUE(r2.hasFinding("missing_mandatory_element"));
}

TEST(EbmlSynthetic, WebmCodecNotAllowedAndClusterWithoutTimestamp) {
  Bytes cluster = el(kCluster, cat({simpleBlock(1, 0, true, 10), el(kVoid, Bytes(5, 0))}));
  Bytes f = cat({ebmlHeader("webm"), el(kSegment, cat({infoEl(40.0), el(kTracks, videoTrack(1, "V_MPEG4/ISO/AVC", 64, 64)), cluster}))});
  ContainerReport r = analyzeBytes(f);
  EXPECT_TRUE(r.hasFinding("webm_codec_not_allowed")) << findingCodes(r);
  EXPECT_TRUE(r.hasFinding("cluster_without_timestamp")) << findingCodes(r);
  EXPECT_TRUE(r.hasFinding("codecprivate_missing")) << findingCodes(r);  // AVC needs avcC in CodecPrivate
}

// ------------------------------------------------------------------ real files
TEST(EbmlFiles, MatroskaHevcAc3) {
  MATS_REQUIRE_TESTDATA(path, "mkv_hevc.mkv");
  ContainerInspector ins;
  ContainerReport r;
  ASSERT_TRUE(ins.analyze(path, &r).ok());
  EXPECT_EQ(r.format, ContainerFormat::EBML);
  EXPECT_EQ(r.brand, "matroska");
  EXPECT_FALSE(r.truncated);
  EXPECT_EQ(r.findingCount(Severity::Warning), 0u) << findingCodes(r);
  ASSERT_EQ(r.tracks.size(), 2u);
  const TrackInfo& v = r.tracks[0];
  EXPECT_EQ(v.codec, "hevc");
  EXPECT_EQ(v.sampleEntry, "V_MPEGH/ISO/HEVC");
  EXPECT_EQ(v.codecString.rfind("hvc1.1.6.", 0), 0u) << v.codecString;
  EXPECT_EQ(v.width, 640);
  EXPECT_EQ(v.height, 360);
  EXPECT_DOUBLE_EQ(v.frameRate, 25.0);
  EXPECT_EQ(v.sampleCount, 100u);
  EXPECT_EQ(v.keyFrameCount, 1u);
  EXPECT_EQ(v.totalBytes, 570031u);  // identical HEVC payload as in mp4_hevc_frag.mp4
  const TrackInfo& a = r.tracks[1];
  EXPECT_EQ(a.codec, "ac3");
  EXPECT_EQ(a.sampleRate, 48000);
  EXPECT_EQ(a.channels, 1);
  EXPECT_EQ(a.sampleCount, 125u);
  EXPECT_EQ(a.totalBytes, 48000u);
  EXPECT_NEAR(r.descriptor.durationSec, 4.0, 1e-6);
  ASSERT_EQ(r.root.children.size(), 2u);
  EXPECT_EQ(r.root.children[0].type, "EBML");
  EXPECT_EQ(r.root.children[1].type, "Segment");
  EXPECT_EQ(r.root.children[1].offset + r.root.children[1].size, r.fileSize);
  EXPECT_NE(r.root.find("Segment/Info"), nullptr);
  EXPECT_NE(r.root.find("Segment/Cues"), nullptr);
  EXPECT_NE(r.root.find("Segment/Tracks/TrackEntry[1]"), nullptr);
}

TEST(EbmlFiles, MatroskaSampleTable) {
  MATS_REQUIRE_TESTDATA(path, "mkv_hevc.mkv");
  ContainerInspector ins;
  std::vector<SampleInfo> v;
  ASSERT_TRUE(ins.sampleTable(path, 1, 0, 0, &v).ok());
  ASSERT_EQ(v.size(), 100u);
  uint64_t sum = 0;
  std::set<int64_t> pts;
  for (const SampleInfo& s : v) {
    sum += s.size;
    pts.insert(s.cts);
  }
  EXPECT_EQ(sum, 570031u);
  EXPECT_EQ(pts.size(), 100u);
  EXPECT_EQ(*pts.begin(), 0);
  EXPECT_EQ(*pts.rbegin(), 3960);  // 99 * 40 ms
  EXPECT_TRUE(v[0].sync);
  EXPECT_EQ(v[0].size, 14138u);  // ffprobe packet size of the first frame
  std::vector<SampleInfo> a;
  ASSERT_TRUE(ins.sampleTable(path, 2, 120, 0, &a).ok());
  ASSERT_EQ(a.size(), 5u);
  for (const SampleInfo& s : a) EXPECT_EQ(s.size, 384u);  // AC-3 frames of 384 bytes
}

TEST(EbmlFiles, WebmAv1Opus) {
  MATS_REQUIRE_TESTDATA(path, "webm_av1.webm");
  ContainerInspector ins;
  ContainerReport r;
  ASSERT_TRUE(ins.analyze(path, &r).ok());
  EXPECT_EQ(r.brand, "webm");
  EXPECT_FALSE(r.hasFinding("webm_codec_not_allowed"));
  EXPECT_EQ(r.findingCount(Severity::Warning), 0u) << findingCodes(r);
  ASSERT_EQ(r.tracks.size(), 2u);
  EXPECT_EQ(r.tracks[0].codec, "av1");
  EXPECT_EQ(r.tracks[0].codecString.rfind("av01.0.", 0), 0u) << r.tracks[0].codecString;
  EXPECT_EQ(r.tracks[0].width, 640);
  EXPECT_EQ(r.tracks[0].height, 360);
  EXPECT_EQ(r.tracks[0].sampleCount, 50u);
  EXPECT_EQ(r.tracks[0].totalBytes, 331351u);
  EXPECT_EQ(r.tracks[1].codec, "opus");
  EXPECT_EQ(r.tracks[1].sampleRate, 48000);
  EXPECT_EQ(r.tracks[1].channels, 1);
  EXPECT_EQ(r.tracks[1].sampleCount, 101u);
  EXPECT_EQ(r.tracks[1].totalBytes, 23105u);
  EXPECT_NEAR(r.descriptor.durationSec, 2.008, 1e-6);
}

TEST(EbmlSynthetic, MaxClustersMarksPartial) {
  Bytes clusters;
  for (int c = 0; c < 4; ++c)
    append(clusters, el(kCluster, cat({elUint(kTimestamp, uint64_t(c) * 80), simpleBlock(1, 0, c == 0, 50), simpleBlock(1, 40, false, 20)})));
  Bytes f = cat({ebmlHeader("webm"), el(kSegment, cat({infoEl(320.0), el(kTracks, videoTrack(1, "V_VP9", 64, 64)), clusters}))});
  ContainerReport full = analyzeBytes(f);
  EXPECT_FALSE(full.partial);
  ASSERT_EQ(full.tracks.size(), 1u);
  EXPECT_EQ(full.tracks[0].sampleCount, 8u);
  InspectorOptions opt;
  opt.maxClusters = 1;
  ContainerReport r = analyzeBytes(f, opt);
  EXPECT_TRUE(r.partial);
  ASSERT_EQ(r.tracks.size(), 1u);
  EXPECT_EQ(r.tracks[0].sampleCount, 2u);
  EXPECT_EQ(r.root.find("Segment")->countChildren("Cluster"), 4u);  // still listed, just not scanned
  // tree elision: only the first cluster's blocks become nodes
  InspectorOptions tree;
  tree.maxTreeClusters = 1;
  ContainerReport t = analyzeBytes(f, tree);
  EXPECT_EQ(t.tracks[0].sampleCount, 8u);
  EXPECT_EQ(t.root.find("Segment/Cluster[0]")->countChildren("SimpleBlock"), 2u);
  EXPECT_EQ(t.root.find("Segment/Cluster[3]")->countChildren("SimpleBlock"), 0u);
}
