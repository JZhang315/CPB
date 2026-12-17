// ISOBMFF (MP4 / MOV / fMP4) parser tests: box headers, codec configuration records, synthetic files and the
// generated test streams (ground truth from ffprobe).
#include <gtest/gtest.h>

#include <algorithm>
#include <set>

#include "test_util.h"

using namespace mats;
using namespace mats::container;
using namespace mats::container::test;

namespace {

// SPS/PPS of testdata/mp4_h264.mp4 (x264, High@3.0, 640x360)
const Bytes kSps = {0x67, 0x64, 0x00, 0x1E, 0xAC, 0xD9, 0x40, 0xA0, 0x2F, 0xF9, 0x70, 0x11, 0x00,
                    0x00, 0x03, 0x00, 0x01, 0x00, 0x00, 0x03, 0x00, 0x32, 0x0F, 0x16, 0x2D, 0x96};
const Bytes kPps = {0x68, 0xEF, 0xBC, 0xB0};

Bytes avcCPayload() {
  Bytes p = {0x01, 0x64, 0x00, 0x1E, 0xFF, 0xE1};
  put16be(p, static_cast<uint32_t>(kSps.size()));
  append(p, kSps);
  put8(p, 1);
  put16be(p, static_cast<uint32_t>(kPps.size()));
  append(p, kPps);
  append(p, Bytes{0xFD, 0xF8, 0xF8, 0x00});  // High profile extension: 4:2:0, 8 bit, no SPS ext
  return p;
}

Bytes matrix() {
  Bytes m;
  const uint32_t v[9] = {0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000};
  for (uint32_t x : v) put32be(m, x);
  return m;
}

Bytes mvhd(uint32_t timescale, uint32_t duration, uint32_t nextTrack) {
  Bytes p;
  put32be(p, 0);
  put32be(p, 0);
  put32be(p, timescale);
  put32be(p, duration);
  put32be(p, 0x00010000);  // rate
  put16be(p, 0x0100);      // volume
  p.insert(p.end(), 10, 0);
  append(p, matrix());
  p.insert(p.end(), 24, 0);
  put32be(p, nextTrack);
  return fullBox("mvhd", 0, 0, p);
}

Bytes tkhd(uint32_t trackId, uint32_t duration, uint32_t w, uint32_t h) {
  Bytes p;
  put32be(p, 0);
  put32be(p, 0);
  put32be(p, trackId);
  put32be(p, 0);
  put32be(p, duration);
  p.insert(p.end(), 8, 0);
  put16be(p, 0);  // layer
  put16be(p, 0);  // alternate group
  put16be(p, 0);  // volume
  put16be(p, 0);
  append(p, matrix());
  put32be(p, w << 16);
  put32be(p, h << 16);
  return fullBox("tkhd", 0, 3, p);
}

Bytes mdhd(uint32_t timescale, uint32_t duration, uint16_t lang) {
  Bytes p;
  put32be(p, 0);
  put32be(p, 0);
  put32be(p, timescale);
  put32be(p, duration);
  put16be(p, lang);
  put16be(p, 0);
  return fullBox("mdhd", 0, 0, p);
}

Bytes hdlr(const std::string& type, const std::string& name) {
  Bytes p;
  put32be(p, 0);
  putStr(p, type);
  p.insert(p.end(), 12, 0);
  putStr(p, name);
  p.push_back(0);
  return fullBox("hdlr", 0, 0, p);
}

Bytes avc1Entry(uint32_t w, uint32_t h) {
  Bytes p(6, 0);
  put16be(p, 1);  // data_reference_index
  p.insert(p.end(), 16, 0);
  put16be(p, w);
  put16be(p, h);
  put32be(p, 0x00480000);
  put32be(p, 0x00480000);
  put32be(p, 0);
  put16be(p, 1);
  p.insert(p.end(), 32, 0);
  put16be(p, 0x18);
  put16be(p, 0xFFFF);
  append(p, box("avcC", avcCPayload()));
  return box("avc1", p);
}

Bytes table(const std::string& type, std::initializer_list<uint32_t> words) {
  Bytes p;
  for (uint32_t w : words) put32be(p, w);
  return fullBox(type, 0, 0, p);
}

struct SynthMp4 {
  Bytes file;
  uint64_t mdatPayload = 0;
  std::vector<uint32_t> sizes;
};

// ftyp + moov(1 AVC track, 3 samples in 1 chunk) + mdat
SynthMp4 buildProgressiveMp4(bool withStss = true) {
  SynthMp4 s;
  s.sizes = {100, 40, 60};
  auto build = [&](uint32_t chunkOffset) {
    Bytes stbl = cat({fullBox("stsd", 0, 0, cat({Bytes{0, 0, 0, 1}, avc1Entry(320, 240)})), table("stts", {1, 3, 512}),
                      withStss ? table("stss", {1, 1}) : Bytes(), table("stsc", {1, 1, 3, 1}),
                      table("stsz", {0, 3, s.sizes[0], s.sizes[1], s.sizes[2]}), table("stco", {1, chunkOffset})});
    Bytes dinf = box("dinf", fullBox("dref", 0, 0, cat({Bytes{0, 0, 0, 1}, fullBox("url ", 0, 1, Bytes())})));
    Bytes minf = box("minf", cat({fullBox("vmhd", 0, 1, Bytes(8, 0)), dinf, box("stbl", stbl)}));
    Bytes mdia = box("mdia", cat({mdhd(12800, 1536, 0x15C7), hdlr("vide", "VideoHandler"), minf}));
    Bytes trak = box("trak", cat({tkhd(1, 120, 320, 240), mdia}));
    Bytes moov = box("moov", cat({mvhd(1000, 120, 2), trak}));
    return cat({ftypBox(), moov});
  };
  Bytes head = build(0);
  s.mdatPayload = head.size() + 8;
  head = build(static_cast<uint32_t>(s.mdatPayload));
  Bytes payload;
  for (size_t i = 0; i < s.sizes.size(); ++i) payload.insert(payload.end(), s.sizes[i], static_cast<uint8_t>(0x10 + i));
  s.file = cat({head, box("mdat", payload)});
  return s;
}

// ftyp + moov(mvex/trex, empty sample tables) + moof(mfhd, traf(tfhd, tfdt, trun)) + mdat
SynthMp4 buildFragmentedMp4(uint32_t sequence = 1) {
  SynthMp4 s;
  s.sizes = {200, 50, 70, 30};
  Bytes stbl = cat({fullBox("stsd", 0, 0, cat({Bytes{0, 0, 0, 1}, avc1Entry(320, 240)})), table("stts", {0}), table("stsc", {0}),
                    table("stsz", {0, 0}), table("stco", {0})});
  Bytes dinf = box("dinf", fullBox("dref", 0, 0, cat({Bytes{0, 0, 0, 1}, fullBox("url ", 0, 1, Bytes())})));
  Bytes minf = box("minf", cat({fullBox("vmhd", 0, 1, Bytes(8, 0)), dinf, box("stbl", stbl)}));
  Bytes mdia = box("mdia", cat({mdhd(12800, 0, 0x55C4), hdlr("vide", "VideoHandler"), minf}));
  Bytes trak = box("trak", cat({tkhd(1, 0, 320, 240), mdia}));
  Bytes mvex = box("mvex", table("trex", {1, 1, 512, 0, 0x01010000}));
  Bytes moov = box("moov", cat({mvhd(1000, 0, 2), trak, mvex}));
  auto moofFor = [&](uint32_t dataOffset) {
    Bytes trunP;
    put32be(trunP, static_cast<uint32_t>(s.sizes.size()));
    put32be(trunP, dataOffset);
    put32be(trunP, 0x02000000);  // first sample: sync
    for (uint32_t sz : s.sizes) put32be(trunP, sz);
    Bytes tfdtP;
    put64be(tfdtP, 0);
    // tfhd flags: default-base-is-moof (0x020000); trun flags: data-offset, first-sample-flags, sample-size
    Bytes traf = box("traf", cat({fullBox("tfhd", 0, 0x020000, Bytes{0, 0, 0, 1}), fullBox("tfdt", 1, 0, tfdtP), fullBox("trun", 0, 0x000205, trunP)}));
    return box("moof", cat({table("mfhd", {sequence}), traf}));
  };
  Bytes moof = moofFor(0);
  moof = moofFor(static_cast<uint32_t>(moof.size() + 8));
  Bytes payload;
  for (size_t i = 0; i < s.sizes.size(); ++i) payload.insert(payload.end(), s.sizes[i], static_cast<uint8_t>(0x20 + i));
  Bytes head = cat({ftypBox("iso6", {"iso6", "cmfc", "dash"}), moov});
  s.mdatPayload = head.size() + moof.size() + 8;
  s.file = cat({head, moof, box("mdat", payload)});
  return s;
}

ContainerReport analyzeBytes(const Bytes& b, InspectorOptions opt = InspectorOptions()) {
  ContainerInspector ins;
  ContainerReport r;
  Status st = ins.analyzeBuffer(b.data(), b.size(), opt, &r, "synthetic.mp4");
  EXPECT_TRUE(st.ok()) << st.message();
  return r;
}

uint64_t sumTopLevelSizes(const ContainerReport& r) {
  uint64_t s = 0;
  for (const Node& n : r.root.children) s += n.size;
  return s;
}

}  // namespace

// ------------------------------------------------------------------ box header / names
TEST(IsobmffBoxHeader, PlainLargeSizeToEndAndUuid) {
  Bytes plain = box("moov", Bytes(4, 0));
  FileReader in;
  in.openMemory(plain.data(), plain.size());
  BoxHeader h;
  ASSERT_TRUE(readBoxHeader(in, 0, in.size(), &h));
  EXPECT_EQ(h.typeStr, "moov");
  EXPECT_EQ(h.size, 12u);
  EXPECT_EQ(h.headerSize, 8u);
  EXPECT_FALSE(h.largeSize);
  EXPECT_FALSE(h.sizeToEnd);

  Bytes large;
  put32be(large, 1);
  putStr(large, "mdat");
  put64be(large, 24);
  large.insert(large.end(), 8, 0xAB);
  in.openMemory(large.data(), large.size());
  ASSERT_TRUE(readBoxHeader(in, 0, in.size(), &h));
  EXPECT_TRUE(h.largeSize);
  EXPECT_EQ(h.size, 24u);
  EXPECT_EQ(h.headerSize, 16u);

  Bytes toEnd;
  put32be(toEnd, 0);
  putStr(toEnd, "mdat");
  toEnd.insert(toEnd.end(), 20, 0);
  in.openMemory(toEnd.data(), toEnd.size());
  ASSERT_TRUE(readBoxHeader(in, 0, in.size(), &h));
  EXPECT_TRUE(h.sizeToEnd);

  Bytes uuid;
  put32be(uuid, 8 + 16 + 4);
  putStr(uuid, "uuid");
  for (int i = 0; i < 16; ++i) put8(uuid, static_cast<uint32_t>(i));
  put32be(uuid, 0);
  in.openMemory(uuid.data(), uuid.size());
  ASSERT_TRUE(readBoxHeader(in, 0, in.size(), &h));
  EXPECT_EQ(h.typeStr, "uuid");
  EXPECT_EQ(h.headerSize, 24u);
  EXPECT_EQ(h.uuid[15], 15);

  // fewer than 8 bytes
  in.openMemory(plain.data(), 7);
  EXPECT_FALSE(readBoxHeader(in, 0, in.size(), &h));
  EXPECT_FALSE(readBoxHeader(in, 4, 2, &h));  // end before pos
}

TEST(IsobmffBoxHeader, Names) {
  EXPECT_STRNE(isobmffBoxName("moov"), "");
  EXPECT_STRNE(isobmffBoxName("stsd"), "");
  EXPECT_STREQ(isobmffBoxName("zzzz"), "");
  EXPECT_TRUE(isobmffIsContainer("moov"));
  EXPECT_TRUE(isobmffIsContainer("trak"));
  EXPECT_TRUE(isobmffIsContainer("stbl"));
  EXPECT_FALSE(isobmffIsContainer("mdat"));
  EXPECT_FALSE(isobmffIsContainer("stsz"));
}

// ------------------------------------------------------------------ codec configuration records
TEST(IsobmffCodecConfig, AvcC) {
  Bytes p = avcCPayload();
  Json j = decodeAvcC(p.data(), p.size());
  EXPECT_FALSE(j.contains("error")) << j.dump();
  EXPECT_EQ(j["AVCProfileIndication"].asInt(), 100);
  EXPECT_EQ(j["AVCLevelIndication"].asInt(), 30);
  EXPECT_EQ(j["profileName"].asString(), "High");
  EXPECT_EQ(j["level"].asString(), "3.0");
  EXPECT_EQ(j["lengthSizeMinusOne"].asInt(), 3);
  EXPECT_EQ(j["numOfSequenceParameterSets"].asInt(), 1);
  EXPECT_EQ(j["sequenceParameterSets"][0]["length"].asInt(), 26);
  EXPECT_EQ(j["pictureParameterSets"][0]["nalType"].asInt(), 8);
  EXPECT_EQ(j["chromaFormatName"].asString(), "4:2:0");
  EXPECT_EQ(j["bit_depth_luma"].asInt(), 8);

  TrackInfo t;
  t.sampleEntry = "avc1";
  t.codec = "h264";
  t.codecConfig = j;
  EXPECT_EQ(codecStringRfc6381(t), "avc1.64001E");

  EXPECT_TRUE(decodeAvcC(p.data(), 3).contains("error"));
  EXPECT_TRUE(decodeAvcC(nullptr, 0).contains("error"));
  // SPS length pointing past the end
  Bytes bad = p;
  bad[6] = 0x7F;
  Json jb = decodeAvcC(bad.data(), bad.size());
  EXPECT_TRUE(jb.contains("error")) << jb.dump();
}

TEST(IsobmffCodecConfig, AudioSpecificConfigAndOpus) {
  const uint8_t asc[] = {0x11, 0x88};  // AAC LC, 48 kHz, mono
  Json a = decodeAudioSpecificConfig(asc, sizeof(asc));
  EXPECT_EQ(a["audioObjectType"].asInt(), 2);
  EXPECT_EQ(a["samplingFrequency"].asInt(), 48000);
  EXPECT_EQ(a["channels"].asInt(), 1);
  const uint8_t asc2[] = {0x12, 0x10};  // AAC LC, 44.1 kHz, stereo
  Json b = decodeAudioSpecificConfig(asc2, sizeof(asc2));
  EXPECT_EQ(b["samplingFrequency"].asInt(), 44100);
  EXPECT_EQ(b["channels"].asInt(), 2);

  Bytes dops = {0x00, 0x02};
  put16be(dops, 312);
  put32be(dops, 48000);
  put16be(dops, 0);
  put8(dops, 0);
  Json o = decodeDOps(dops.data(), dops.size());
  EXPECT_EQ(o["OutputChannelCount"].asInt(), 2);
  EXPECT_EQ(o["PreSkip"].asInt(), 312);
  EXPECT_EQ(o["InputSampleRate"].asInt(), 48000);
  EXPECT_TRUE(decodeDOps(dops.data(), 5).contains("error"));
  EXPECT_TRUE(decodeHvcC(dops.data(), 5).contains("error"));
  EXPECT_TRUE(decodeAv1C(dops.data(), 2).contains("error"));
}

TEST(IsobmffCodecConfig, ProfileNames) {
  EXPECT_EQ(h264ProfileName(66, 0x40), "Constrained Baseline");
  EXPECT_EQ(h264ProfileName(77, 0), "Main");
  EXPECT_EQ(h264ProfileName(100, 0), "High");
  EXPECT_EQ(hevcProfileName(1), "Main");
  EXPECT_EQ(hevcProfileName(2), "Main 10");
  EXPECT_EQ(av1ProfileName(0), "Main");
  EXPECT_EQ(aacObjectTypeName(2), "AAC LC");
  EXPECT_EQ(aacObjectTypeName(5), "SBR (HE-AAC)");
}

// ------------------------------------------------------------------ synthetic files
TEST(IsobmffSynthetic, ProgressiveMp4) {
  SynthMp4 s = buildProgressiveMp4();
  InspectorOptions opt;
  opt.includeSampleTable = true;
  ContainerReport r = analyzeBytes(s.file, opt);
  EXPECT_EQ(r.format, ContainerFormat::ISOBMFF);
  EXPECT_EQ(r.brand, "isom");
  EXPECT_EQ(r.compatibleBrands.size(), 4u);
  EXPECT_FALSE(r.truncated);
  EXPECT_EQ(r.findingCount(Severity::Warning), 0u) << findingCodes(r);
  ASSERT_EQ(r.tracks.size(), 1u);
  const TrackInfo& t = r.tracks[0];
  EXPECT_EQ(t.id, 1u);
  EXPECT_EQ(t.kind, StreamDescriptor::Kind::Video);
  EXPECT_EQ(t.handler, "vide");
  EXPECT_EQ(t.sampleEntry, "avc1");
  EXPECT_EQ(t.codec, "h264");
  EXPECT_EQ(t.codecString, "avc1.64001E");
  EXPECT_EQ(t.width, 320);
  EXPECT_EQ(t.height, 240);
  EXPECT_EQ(t.timescale, 12800u);
  EXPECT_EQ(t.duration, 1536u);
  EXPECT_DOUBLE_EQ(t.frameRate, 25.0);
  EXPECT_EQ(t.language, "eng");
  EXPECT_EQ(t.sampleCount, 3u);
  EXPECT_EQ(t.keyFrameCount, 1u);
  EXPECT_EQ(t.totalBytes, 200u);
  EXPECT_EQ(t.maxSampleSize, 100u);
  EXPECT_FALSE(t.fragmented);
  ASSERT_EQ(t.samples.size(), 3u);
  uint64_t off = s.mdatPayload;
  for (size_t i = 0; i < 3; ++i) {
    EXPECT_EQ(t.samples[i].index, i);
    EXPECT_EQ(t.samples[i].offset, off);
    EXPECT_EQ(t.samples[i].size, s.sizes[i]);
    EXPECT_EQ(t.samples[i].dts, int64_t(512 * i));
    EXPECT_EQ(t.samples[i].duration, 512u);
    EXPECT_EQ(t.samples[i].sync, i == 0);
    EXPECT_EQ(size_t(s.file[static_cast<size_t>(t.samples[i].offset)]), 0x10 + i);
    off += s.sizes[i];
  }
  EXPECT_EQ(r.summary["faststart"].asBool(), true);
  EXPECT_EQ(r.summary["fragmented"].asBool(), false);
  EXPECT_EQ(sumTopLevelSizes(r), s.file.size());
  ASSERT_NE(r.root.find("moov/trak/mdia/minf/stbl/stsd"), nullptr);
  const Node* tkhdNode = r.root.find("moov/trak/tkhd");
  ASSERT_NE(tkhdNode, nullptr);
  EXPECT_EQ(tkhdNode->fields["track_ID"].asInt(), 1);
  EXPECT_EQ(r.descriptor.streams.size(), 1u);
  EXPECT_EQ(r.descriptor.streams[0].codec, "h264");

  // sampleTable() through the parser directly
  FileReader in;
  in.openMemory(s.file.data(), s.file.size());
  IsobmffParser p;
  ContainerReport r2;
  ASSERT_TRUE(p.parse(in, InspectorOptions(), &r2).ok());
  std::vector<SampleInfo> v;
  ASSERT_TRUE(p.sampleTable(1, 1, 5, &v).ok());
  ASSERT_EQ(v.size(), 2u);
  EXPECT_EQ(v[0].index, 1u);
  EXPECT_EQ(v[1].size, 60u);
  EXPECT_FALSE(p.sampleTable(9, 0, 0, &v).ok());
}

TEST(IsobmffSynthetic, AllSyncWithoutStss) {
  ContainerReport r = analyzeBytes(buildProgressiveMp4(false).file);
  ASSERT_EQ(r.tracks.size(), 1u);
  EXPECT_EQ(r.tracks[0].keyFrameCount, 3u);  // no stss: every sample is a sync sample
}

TEST(IsobmffSynthetic, FragmentedMp4) {
  SynthMp4 s = buildFragmentedMp4(7);
  InspectorOptions opt;
  opt.includeSampleTable = true;
  ContainerReport r = analyzeBytes(s.file, opt);
  EXPECT_EQ(r.brand, "iso6");
  EXPECT_EQ(r.findingCount(Severity::Error), 0u) << findingCodes(r);
  ASSERT_EQ(r.tracks.size(), 1u);
  const TrackInfo& t = r.tracks[0];
  EXPECT_TRUE(t.fragmented);
  EXPECT_EQ(t.fragmentCount, 1u);
  EXPECT_EQ(t.sampleCount, 4u);
  EXPECT_EQ(t.keyFrameCount, 1u);
  EXPECT_EQ(t.totalBytes, 350u);
  ASSERT_EQ(t.samples.size(), 4u);
  EXPECT_EQ(t.samples[0].offset, s.mdatPayload);
  EXPECT_EQ(t.samples[3].offset, s.mdatPayload + 320);
  EXPECT_EQ(t.samples[2].dts, 1024);  // default duration from trex
  EXPECT_TRUE(t.samples[0].sync);
  EXPECT_FALSE(t.samples[1].sync);
  ASSERT_EQ(r.fragments.size(), 1u);
  const FragmentInfo& f = r.fragments[0];
  EXPECT_EQ(f.sequenceNumber, 7u);
  ASSERT_EQ(f.tracks.size(), 1u);
  EXPECT_EQ(f.tracks[0].trackId, 1u);
  EXPECT_EQ(f.tracks[0].sampleCount, 4u);
  EXPECT_TRUE(f.tracks[0].hasTfdt);
  EXPECT_TRUE(f.tracks[0].firstSampleIsSync);
  EXPECT_EQ(f.tracks[0].dataSize, 350u);
  EXPECT_EQ(f.tracks[0].durationTicks, 4u * 512u);
  EXPECT_EQ(f.mdatOffset + 8, s.mdatPayload);
  EXPECT_TRUE(r.summary["fragmented"].asBool());
  EXPECT_TRUE(r.summary["hasMvex"].asBool());

  // parseFragments = false: moof listed but no fragment statistics
  InspectorOptions noFrag;
  noFrag.parseFragments = false;
  ContainerReport r2 = analyzeBytes(s.file, noFrag);
  EXPECT_TRUE(r2.fragments.empty());
  ASSERT_EQ(r2.tracks.size(), 1u);
  EXPECT_EQ(r2.tracks[0].sampleCount, 0u);
  EXPECT_NE(r2.root.findChild("moof"), nullptr);
}

TEST(IsobmffSynthetic, FragmentForUnknownTrack) {
  SynthMp4 s = buildFragmentedMp4();
  // patch tfhd track_ID (1 -> 5): find "tfhd" and rewrite the 4 bytes after its FullBox header
  const std::string tag = "tfhd";
  auto it = std::search(s.file.begin(), s.file.end(), tag.begin(), tag.end());
  ASSERT_NE(it, s.file.end());
  const size_t pos = static_cast<size_t>(it - s.file.begin()) + 4 + 4;
  s.file[pos + 3] = 5;
  ContainerReport r = analyzeBytes(s.file);
  EXPECT_TRUE(r.hasFinding("fragment_unknown_track")) << findingCodes(r);
}

// ------------------------------------------------------------------ real files (ffprobe ground truth)
TEST(IsobmffFiles, Mp4H264) {
  MATS_REQUIRE_TESTDATA(path, "mp4_h264.mp4");
  ContainerInspector ins;
  ContainerReport r;
  ASSERT_TRUE(ins.analyze(path, &r).ok());
  EXPECT_EQ(r.format, ContainerFormat::ISOBMFF);
  EXPECT_EQ(r.brand, "isom");
  EXPECT_EQ(r.fileSize, 1306623u);
  EXPECT_FALSE(r.truncated);
  EXPECT_EQ(r.findingCount(Severity::Warning), 0u) << findingCodes(r);
  EXPECT_TRUE(r.hasFinding("edit_list_present"));
  ASSERT_EQ(r.tracks.size(), 2u);
  const TrackInfo& v = r.tracks[0];
  EXPECT_EQ(v.kind, StreamDescriptor::Kind::Video);
  EXPECT_EQ(v.codec, "h264");
  EXPECT_EQ(v.codecString, "avc1.64001E");
  EXPECT_EQ(v.width, 640);
  EXPECT_EQ(v.height, 360);
  EXPECT_EQ(v.timescale, 12800u);
  EXPECT_NEAR(v.durationSec, 8.0, 1e-9);
  EXPECT_DOUBLE_EQ(v.frameRate, 25.0);
  EXPECT_EQ(v.sampleCount, 200u);
  EXPECT_EQ(v.keyFrameCount, 8u);
  EXPECT_EQ(v.totalBytes, 1172376u);
  EXPECT_EQ(v.codecConfig["profileName"].asString(), "High");
  EXPECT_TRUE(v.hasEditList);
  const TrackInfo& a = r.tracks[1];
  EXPECT_EQ(a.kind, StreamDescriptor::Kind::Audio);
  EXPECT_EQ(a.codec, "aac");
  EXPECT_EQ(a.codecString, "mp4a.40.2");
  EXPECT_EQ(a.sampleRate, 48000);
  EXPECT_EQ(a.channels, 1);
  EXPECT_EQ(a.sampleCount, 376u);
  EXPECT_EQ(a.totalBytes, 127100u);
  EXPECT_TRUE(r.summary["faststart"].asBool());
  EXPECT_FALSE(r.summary["fragmented"].asBool());
  EXPECT_EQ(r.summary["trackCount"].asInt(), 2);
  EXPECT_EQ(sumTopLevelSizes(r), r.fileSize);
  ASSERT_EQ(r.root.children.size(), 4u);
  EXPECT_EQ(r.root.children[0].type, "ftyp");
  EXPECT_EQ(r.root.children[1].type, "moov");
  EXPECT_EQ(r.root.children[3].type, "mdat");
  EXPECT_EQ(r.root.find("moov")->countChildren("trak"), 2u);
  const Node* hd = r.root.find("moov/trak[1]/mdia/hdlr");
  ASSERT_NE(hd, nullptr);
  // descriptor
  ASSERT_EQ(r.descriptor.streams.size(), 2u);
  EXPECT_EQ(r.descriptor.container, "mp4");
  EXPECT_TRUE(r.descriptor.streams[0].hasBFrames);       // x264 with B-frames (ffprobe has_b_frames=2)
  EXPECT_EQ(r.descriptor.streams[0].startTimeSec1000, 0);  // ffprobe start_time 0.000
  EXPECT_EQ(r.descriptor.streams[0].frameCount, 200);
}

TEST(IsobmffFiles, Mp4SampleTable) {
  MATS_REQUIRE_TESTDATA(path, "mp4_h264.mp4");
  ContainerInspector ins;
  std::vector<SampleInfo> v;
  ASSERT_TRUE(ins.sampleTable(path, 1, 0, 0, &v).ok());
  ASSERT_EQ(v.size(), 200u);
  uint64_t sum = 0, keys = 0;
  std::set<int64_t> cts;
  for (size_t i = 0; i < v.size(); ++i) {
    sum += v[i].size;
    keys += v[i].sync ? 1 : 0;
    EXPECT_EQ(v[i].dts, int64_t(512 * i));
    cts.insert(v[i].cts);
  }
  EXPECT_EQ(sum, 1172376u);
  EXPECT_EQ(keys, 8u);
  EXPECT_TRUE(v[0].sync);
  EXPECT_EQ(cts.size(), 200u);  // composition times are unique
  // first sample is a length-prefixed NAL unit stream (4-byte lengths) that fits into the sample
  Bytes data;
  ASSERT_TRUE(loadFile(path, &data));
  const uint8_t* p = data.data() + v[0].offset;
  uint32_t nalLen = rd32(p);
  EXPECT_LE(uint64_t(nalLen) + 4, v[0].size);
  // sub range
  std::vector<SampleInfo> w;
  ASSERT_TRUE(ins.sampleTable(path, 2, 370, 100, &w).ok());
  ASSERT_EQ(w.size(), 6u);
  EXPECT_EQ(w[0].index, 370u);
  EXPECT_EQ(w.back().index, 375u);
  EXPECT_FALSE(ins.sampleTable(path, 3, 0, 0, &w).ok());
}

TEST(IsobmffFiles, BufferMatchesFileAndSampleCap) {
  MATS_REQUIRE_TESTDATA(path, "mp4_h264.mp4");
  Bytes data;
  ASSERT_TRUE(loadFile(path, &data));
  ContainerInspector ins;
  ContainerReport fromFile, fromMem;
  InspectorOptions opt;
  opt.includeSampleTable = true;
  opt.maxSamplesPerTrack = 50;
  ASSERT_TRUE(ins.analyze(path, opt, &fromFile).ok());
  ASSERT_TRUE(ins.analyzeBuffer(data.data(), data.size(), opt, &fromMem, "mem.mp4").ok());
  EXPECT_EQ(fromMem.path, "mem.mp4");
  ASSERT_EQ(fromFile.tracks.size(), fromMem.tracks.size());
  for (size_t i = 0; i < fromFile.tracks.size(); ++i) {
    EXPECT_EQ(fromFile.tracks[i].sampleCount, fromMem.tracks[i].sampleCount);
    EXPECT_EQ(fromFile.tracks[i].totalBytes, fromMem.tracks[i].totalBytes);
    EXPECT_EQ(fromFile.tracks[i].samples.size(), 50u);  // capped, statistics still cover everything
  }
  EXPECT_EQ(fromFile.tracks[0].sampleCount, 200u);
  EXPECT_EQ(fromFile.root.nodeCount(), fromMem.root.nodeCount());
  EXPECT_EQ(fromFile.findings.size(), fromMem.findings.size());
  EXPECT_EQ(fromFile.toJson(true)["tree"], fromMem.toJson(true)["tree"]);
}

TEST(IsobmffFiles, FragmentedHevc) {
  MATS_REQUIRE_TESTDATA(path, "mp4_hevc_frag.mp4");
  ContainerInspector ins;
  ContainerReport r;
  ASSERT_TRUE(ins.analyze(path, &r).ok());
  EXPECT_EQ(r.findingCount(Severity::Warning), 0u) << findingCodes(r);
  ASSERT_EQ(r.tracks.size(), 2u);
  const TrackInfo& v = r.tracks[0];
  EXPECT_EQ(v.codec, "hevc");
  EXPECT_EQ(v.sampleEntry, "hvc1");
  EXPECT_EQ(v.codecString.rfind("hvc1.1.6.", 0), 0u) << v.codecString;  // Main profile
  EXPECT_EQ(v.width, 640);
  EXPECT_EQ(v.height, 360);
  EXPECT_TRUE(v.fragmented);
  EXPECT_EQ(v.sampleCount, 100u);
  EXPECT_EQ(v.keyFrameCount, 1u);
  EXPECT_EQ(v.totalBytes, 570031u);
  EXPECT_NEAR(v.durationSec, 4.0, 1e-9);
  const TrackInfo& a = r.tracks[1];
  EXPECT_EQ(a.codec, "aac");
  EXPECT_EQ(a.sampleCount, 189u);
  EXPECT_NEAR(a.durationSec, 4.08, 1e-6);
  ASSERT_EQ(r.fragments.size(), 1u);
  uint64_t fragSamples = 0;
  for (const FragmentTrackRun& t : r.fragments[0].tracks) fragSamples += t.sampleCount;
  EXPECT_EQ(fragSamples, 289u);
  EXPECT_TRUE(r.summary["fragmented"].asBool());
  EXPECT_TRUE(r.summary["hasMvex"].asBool());
  EXPECT_NE(r.root.findChild("mfra"), nullptr);
  EXPECT_NE(r.root.findChild("moof"), nullptr);
  EXPECT_EQ(sumTopLevelSizes(r), r.fileSize);
  std::vector<SampleInfo> s;
  ASSERT_TRUE(ins.sampleTable(path, 1, 0, 0, &s).ok());
  ASSERT_EQ(s.size(), 100u);
  uint64_t sum = 0;
  for (const SampleInfo& x : s) sum += x.size;
  EXPECT_EQ(sum, 570031u);
}

TEST(IsobmffFiles, QuickTimeMov) {
  MATS_REQUIRE_TESTDATA(path, "mov_h264.mov");
  ContainerInspector ins;
  ContainerReport r;
  ASSERT_TRUE(ins.analyze(path, &r).ok());
  EXPECT_EQ(r.brand, "qt  ");
  EXPECT_TRUE(r.hasFinding("moov_after_mdat"));
  EXPECT_FALSE(r.summary["faststart"].asBool());
  EXPECT_EQ(r.findingCount(Severity::Warning), 0u) << findingCodes(r);
  ASSERT_EQ(r.tracks.size(), 2u);
  EXPECT_EQ(r.tracks[0].codec, "h264");
  EXPECT_EQ(r.tracks[0].sampleCount, 100u);
  EXPECT_EQ(r.tracks[0].totalBytes, 572645u);
  EXPECT_EQ(r.tracks[1].codec, "aac");
  EXPECT_EQ(r.tracks[1].sampleCount, 189u);
  EXPECT_NE(r.root.findChild("wide"), nullptr);
  EXPECT_EQ(sumTopLevelSizes(r), r.fileSize);
}

TEST(IsobmffFiles, QcBlackFreeze) {
  MATS_REQUIRE_TESTDATA(path, "qc_black_freeze.mp4");
  ContainerInspector ins;
  ContainerReport r;
  ASSERT_TRUE(ins.analyze(path, &r).ok());
  ASSERT_EQ(r.tracks.size(), 2u);
  EXPECT_EQ(r.tracks[0].width, 320);
  EXPECT_EQ(r.tracks[0].height, 240);
  EXPECT_EQ(r.tracks[0].sampleCount, 200u);
  EXPECT_EQ(r.tracks[0].keyFrameCount, 8u);
  EXPECT_EQ(r.tracks[0].totalBytes, 186470u);
  EXPECT_EQ(r.tracks[1].channels, 2);
  EXPECT_EQ(r.tracks[1].sampleCount, 376u);
  EXPECT_NEAR(r.descriptor.durationSec, 8.0, 0.05);
}
