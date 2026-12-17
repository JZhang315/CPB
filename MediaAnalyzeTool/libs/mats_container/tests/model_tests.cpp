// Data model, utilities, format detection, FileReader and MXF (partial) tests.
#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>

#include "test_util.h"

using namespace mats;
using namespace mats::container;
using namespace mats::container::test;

namespace {

Node makeNode(const std::string& type, uint64_t offset, uint64_t size, uint64_t header = 8) {
  Node n;
  n.type = type;
  n.offset = offset;
  n.size = size;
  n.headerSize = header;
  return n;
}

// moov{ trak{ mdia }, trak{ mdia{ hdlr } }, udta }
Node sampleTree() {
  Node root = makeNode("root", 0, 1000, 0);
  Node moov = makeNode("moov", 0, 500);
  Node trak0 = makeNode("trak", 8, 100);
  trak0.children.push_back(makeNode("mdia", 16, 50));
  Node trak1 = makeNode("trak", 108, 200);
  Node mdia1 = makeNode("mdia", 116, 100);
  mdia1.children.push_back(makeNode("hdlr", 124, 30));
  trak1.children.push_back(mdia1);
  moov.children.push_back(trak0);
  moov.children.push_back(trak1);
  moov.children.push_back(makeNode("udta", 308, 20));
  root.children.push_back(moov);
  return root;
}

}  // namespace

// ------------------------------------------------------------------ Node
TEST(ContainerModel, NodePathLookup) {
  Node root = sampleTree();
  ASSERT_NE(root.find("moov"), nullptr);
  EXPECT_EQ(root.find("moov/trak")->offset, 8u);
  EXPECT_EQ(root.find("moov/trak[0]")->offset, 8u);
  EXPECT_EQ(root.find("moov/trak[1]")->offset, 108u);
  EXPECT_EQ(root.find("/moov/trak[1]/mdia/hdlr")->offset, 124u);
  EXPECT_EQ(root.find("moov/trak[2]"), nullptr);
  EXPECT_EQ(root.find("moov/trak[1]/mdia/stbl"), nullptr);
  EXPECT_EQ(root.find("moov/trak[x]"), nullptr);
  EXPECT_EQ(root.find("moov/trak[1"), nullptr);
  EXPECT_EQ(root.find(""), &root);
  // non-const overload returns a mutable node
  Node* hd = root.find("moov/trak[1]/mdia/hdlr");
  ASSERT_NE(hd, nullptr);
  hd->note = "x";
  EXPECT_EQ(root.children[0].children[1].children[0].children[0].note, "x");
}

TEST(ContainerModel, NodeCountsAndPayload) {
  Node root = sampleTree();
  const Node* moov = root.find("moov");
  ASSERT_NE(moov, nullptr);
  EXPECT_EQ(moov->countChildren("trak"), 2u);
  EXPECT_EQ(moov->countChildren("mvhd"), 0u);
  EXPECT_EQ(moov->findChild("trak", 1)->offset, 108u);
  EXPECT_EQ(moov->findChild("trak", 5), nullptr);
  EXPECT_EQ(root.nodeCount(), 8u);
  EXPECT_EQ(moov->payloadOffset(), 8u);
  EXPECT_EQ(moov->payloadSize(), 492u);
  Node tiny = makeNode("free", 10, 4, 8);  // declared smaller than the header
  EXPECT_EQ(tiny.payloadSize(), 0u);
}

TEST(ContainerModel, NodeJson) {
  Node root = sampleTree();
  root.children[0].fields = Json::object();
  root.children[0].fields["x"] = 1;
  root.children[0].truncated = true;
  Json full = toJson(root);
  EXPECT_EQ(full["type"].asString(), "root");
  ASSERT_TRUE(full["children"].isArray());
  const Json& moov = full["children"][0];
  EXPECT_EQ(moov["type"].asString(), "moov");
  EXPECT_EQ(moov["size"].asInt(), 500);
  EXPECT_TRUE(moov["truncated"].asBool());
  EXPECT_EQ(moov["fields"]["x"].asInt(), 1);
  EXPECT_EQ(moov["children"].size(), 3u);
  Json shallow = root.toJson(false);
  EXPECT_FALSE(shallow.contains("children"));
  EXPECT_EQ(shallow["childCount"].asInt(), 1);
  // JSON round trip
  std::string err;
  Json back = Json::parse(full.dump(), &err);
  EXPECT_TRUE(err.empty()) << err;
  EXPECT_EQ(back, full);
}

// ------------------------------------------------------------------ report
TEST(ContainerModel, ReportHelpers) {
  ContainerReport r;
  r.path = "x.mp4";
  r.format = ContainerFormat::ISOBMFF;
  TrackInfo a;
  a.id = 1;
  a.codec = "h264";
  TrackInfo b;
  b.id = 7;
  b.codec = "aac";
  r.tracks = {a, b};
  Event e1;
  e1.code = "edit_list_present";
  e1.severity = Severity::Info;
  Event e2;
  e2.code = "box_size_overrun";
  e2.severity = Severity::Error;
  r.findings = {e1, e2};
  ASSERT_NE(r.track(7), nullptr);
  EXPECT_EQ(r.track(7)->codec, "aac");
  EXPECT_EQ(r.track(2), nullptr);
  EXPECT_TRUE(r.hasFinding("box_size_overrun"));
  EXPECT_FALSE(r.hasFinding("nope"));
  EXPECT_EQ(r.findingCount(Severity::Info), 2u);
  EXPECT_EQ(r.findingCount(Severity::Warning), 1u);
  EXPECT_EQ(r.findingCount(Severity::Error), 1u);
  EXPECT_EQ(r.findingCount(Severity::Critical), 0u);
  Json j = r.toJson(true);
  EXPECT_EQ(j["format"].asString(), "isobmff");
  EXPECT_EQ(j["tracks"].size(), 2u);
  EXPECT_EQ(j["findings"].size(), 2u);
  EXPECT_TRUE(j.contains("tree"));
  EXPECT_FALSE(r.toJson(false).contains("tree"));
}

TEST(ContainerModel, SampleAndFragmentJson) {
  SampleInfo s;
  s.index = 3;
  s.offset = 1234;
  s.size = 99;
  s.sync = true;
  Json j = s.toJson();
  EXPECT_EQ(j["index"].asInt(), 3);
  EXPECT_EQ(j["offset"].asInt(), 1234);
  EXPECT_EQ(j["size"].asInt(), 99);
  FragmentInfo f;
  f.moofOffset = 100;
  f.sequenceNumber = 5;
  FragmentTrackRun tr;
  tr.trackId = 1;
  tr.sampleCount = 48;
  f.tracks.push_back(tr);
  Json fj = f.toJson();
  EXPECT_EQ(fj["sequenceNumber"].asInt(), 5);
  EXPECT_EQ(fj["tracks"][0]["sampleCount"].asInt(), 48);
  TrackInfo t;
  t.id = 2;
  t.kind = StreamDescriptor::Kind::Audio;
  t.codec = "opus";
  Json tj = t.toJson();
  EXPECT_EQ(tj["id"].asInt(), 2);
  EXPECT_EQ(tj["kind"].asString(), "audio");
  EXPECT_EQ(tj["codec"].asString(), "opus");
}

// ------------------------------------------------------------------ utilities
TEST(ContainerModel, FormatAndKindNames) {
  EXPECT_STREQ(containerFormatName(ContainerFormat::ISOBMFF), "isobmff");
  EXPECT_STREQ(containerFormatName(ContainerFormat::EBML), "ebml");
  EXPECT_STREQ(containerFormatName(ContainerFormat::RIFF_AVI), "riff_avi");
  EXPECT_STREQ(containerFormatName(ContainerFormat::RIFF_WAVE), "riff_wave");
  EXPECT_STREQ(containerFormatName(ContainerFormat::MXF), "mxf");
  EXPECT_STREQ(containerFormatName(ContainerFormat::Unknown), "unknown");
  EXPECT_STREQ(kindName(StreamDescriptor::Kind::Video), "video");
  EXPECT_STREQ(kindName(StreamDescriptor::Kind::Audio), "audio");
}

TEST(ContainerModel, Iso639) {
  EXPECT_EQ(iso639FromPacked(0x55C4), "und");
  EXPECT_EQ(iso639FromPacked(0x15C7), "eng");
  EXPECT_EQ(iso639FromPacked(0), "");
}

TEST(ContainerModel, FixedPointAndTime) {
  EXPECT_DOUBLE_EQ(fixed1616(0x00010000u), 1.0);
  EXPECT_DOUBLE_EQ(fixed1616(0x00018000u), 1.5);
  EXPECT_DOUBLE_EQ(fixed1616(0x02800000u), 640.0);
  EXPECT_DOUBLE_EQ(fixed88(0x0100), 1.0);
  EXPECT_DOUBLE_EQ(fixed88(0x0080), 0.5);
  EXPECT_EQ(mp4TimeToIso(0), "");
  EXPECT_EQ(mp4TimeToIso(2082844800ull), "1970-01-01T00:00:00Z");
  EXPECT_EQ(mp4TimeToIso(2082844800ull + 951782400ull + 3600 + 61), "2000-02-29T01:01:01Z");  // leap day
  EXPECT_EQ(mp4TimeToIso(86400ull), "1904-01-02T00:00:00Z");
}

TEST(ContainerModel, HexPreviewAndSampleFlags) {
  const uint8_t d[] = {0x00, 0xAB, 0xFF, 0x10};
  EXPECT_EQ(hexPreview(d, 3), "00 AB FF");
  EXPECT_EQ(hexPreview(d, 4, 2), "00 AB ..");
  EXPECT_EQ(hexPreview(nullptr, 4), "");
  EXPECT_EQ(hexPreview(d, 0), "");
  Json f = decodeSampleFlags(0x01010000u);
  EXPECT_TRUE(f["isNonSync"].asBool());
  EXPECT_EQ(f["dependsOn"].asInt(), 1);
  Json k = decodeSampleFlags(0x02000000u);
  EXPECT_FALSE(k["isNonSync"].asBool());
  EXPECT_EQ(k["dependsOn"].asInt(), 2);
}

TEST(ContainerModel, CodecMappings) {
  EXPECT_EQ(codecFromSampleEntry("avc1"), "h264");
  EXPECT_EQ(codecFromSampleEntry("avc3"), "h264");
  EXPECT_EQ(codecFromSampleEntry("hvc1"), "hevc");
  EXPECT_EQ(codecFromSampleEntry("hev1"), "hevc");
  EXPECT_EQ(codecFromSampleEntry("av01"), "av1");
  EXPECT_EQ(codecFromSampleEntry("vp09"), "vp9");
  EXPECT_EQ(codecFromSampleEntry("mp4a", 0x40), "aac");
  EXPECT_EQ(codecFromSampleEntry("mp4a", 0x6B), "mp3");
  EXPECT_EQ(codecFromSampleEntry("mp4v", 0x20), "mpeg4");
  EXPECT_EQ(codecFromSampleEntry("mp4v", 0x61), "mpeg2video");
  EXPECT_EQ(codecFromSampleEntry("ac-3"), "ac3");
  EXPECT_EQ(codecFromSampleEntry("ec-3"), "eac3");
  EXPECT_EQ(codecFromSampleEntry("Opus"), "opus");
  EXPECT_EQ(codecFromSampleEntry("fLaC"), "flac");
  EXPECT_EQ(codecFromSampleEntry("wvtt"), "webvtt");
  EXPECT_EQ(codecFromSampleEntry(""), "unknown");

  EXPECT_EQ(codecFromMatroskaId("V_MPEG4/ISO/AVC"), "h264");
  EXPECT_EQ(codecFromMatroskaId("V_MPEGH/ISO/HEVC"), "hevc");
  EXPECT_EQ(codecFromMatroskaId("V_AV1"), "av1");
  EXPECT_EQ(codecFromMatroskaId("V_VP9"), "vp9");
  EXPECT_EQ(codecFromMatroskaId("A_OPUS"), "opus");
  EXPECT_EQ(codecFromMatroskaId("A_AAC/MPEG4/LC"), "aac");
  EXPECT_EQ(codecFromMatroskaId("A_AC3"), "ac3");
  EXPECT_EQ(codecFromMatroskaId("A_EAC3"), "eac3");
  EXPECT_EQ(codecFromMatroskaId("S_TEXT/UTF8"), "subrip");
  EXPECT_EQ(codecFromMatroskaId(""), "unknown");

  EXPECT_EQ(codecFromAviFourcc("FMP4"), "mpeg4");
  EXPECT_EQ(codecFromAviFourcc("xvid"), "mpeg4");
  EXPECT_EQ(codecFromAviFourcc("H264"), "h264");
  EXPECT_EQ(codecFromAviFourcc("MJPG"), "mjpeg");

  EXPECT_EQ(codecFromWaveFormatTag(0x0001, 16), "pcm_s16le");
  EXPECT_EQ(codecFromWaveFormatTag(0x0001, 24), "pcm_s24le");
  EXPECT_EQ(codecFromWaveFormatTag(0x0001, 8), "pcm_u8");
  EXPECT_EQ(codecFromWaveFormatTag(0x0003, 32, true), "pcm_f32le");
  EXPECT_EQ(codecFromWaveFormatTag(0x0055), "mp3");
  EXPECT_EQ(codecFromWaveFormatTag(0x2000), "ac3");
  EXPECT_EQ(codecFromWaveFormatTag(0xFFFE, 24), "pcm_s24le");
  EXPECT_EQ(codecFromWaveFormatTag(0x1234), "wave_0x1234");
}

// ------------------------------------------------------------------ format detection
TEST(ContainerDetect, SyntheticHeaders) {
  Bytes ebml = ebmlHeader("matroska");
  EXPECT_EQ(ContainerInspector::detectFormat(ebml.data(), ebml.size()), ContainerFormat::EBML);
  Bytes avi = riff("AVI ", list("hdrl", Bytes()));
  EXPECT_EQ(ContainerInspector::detectFormat(avi.data(), avi.size()), ContainerFormat::RIFF_AVI);
  Bytes wav = riff("WAVE", chunk("fmt ", waveFmtPcm(2, 48000, 16)));
  EXPECT_EQ(detectFormat(wav.data(), wav.size()), ContainerFormat::RIFF_WAVE);
  Bytes other = riff("CDXA", Bytes(8, 0));
  EXPECT_EQ(ContainerInspector::detectFormat(other.data(), other.size()), ContainerFormat::Unknown);
  Bytes mp4 = ftypBox();
  EXPECT_EQ(ContainerInspector::detectFormat(mp4.data(), mp4.size()), ContainerFormat::ISOBMFF);
  // QuickTime file starting with an unusual box followed by a known one
  Bytes qt = cat({box("abcd", Bytes(8, 0)), box("moov", Bytes())});
  EXPECT_EQ(ContainerInspector::detectFormat(qt.data(), qt.size()), ContainerFormat::ISOBMFF);
  Bytes garbage(256, 0x47);
  EXPECT_EQ(ContainerInspector::detectFormat(garbage.data(), garbage.size()), ContainerFormat::Unknown);
  EXPECT_EQ(ContainerInspector::detectFormat(mp4.data(), 4), ContainerFormat::Unknown);
  EXPECT_EQ(ContainerInspector::detectFormat(nullptr, 100), ContainerFormat::Unknown);
}

TEST(ContainerDetect, HugeFirstBoxSizeDoesNotOverflow) {
  // A first "box" size close to 2^32 must not wrap around in the second-box heuristic.
  Bytes b;
  put32be(b, 0xFFFFFFF8u);
  putStr(b, "abcd");
  b.resize(64, 0);
  EXPECT_EQ(ContainerInspector::detectFormat(b.data(), b.size()), ContainerFormat::Unknown);
}

TEST(ContainerDetect, RealFiles) {
  const struct {
    const char* file;
    ContainerFormat fmt;
  } kCases[] = {{"mp4_h264.mp4", ContainerFormat::ISOBMFF},  {"mp4_hevc_frag.mp4", ContainerFormat::ISOBMFF},
                {"mov_h264.mov", ContainerFormat::ISOBMFF},  {"mkv_hevc.mkv", ContainerFormat::EBML},
                {"webm_av1.webm", ContainerFormat::EBML},    {"avi_mpeg4.avi", ContainerFormat::RIFF_AVI},
                {"qc_black_freeze.mp4", ContainerFormat::ISOBMFF}};
  int found = 0;
  for (const auto& c : kCases) {
    const std::string path = testFile(c.file);
    if (!std::ifstream(path, std::ios::binary)) continue;
    ++found;
    EXPECT_EQ(ContainerInspector::detectFormat(path), c.fmt) << c.file;
  }
  if (found == 0) GTEST_SKIP() << "no test data in " << MATS_TESTDATA_DIR;
}

TEST(ContainerDetect, MissingFileAndUnknownFormat) {
  ContainerInspector ins;
  ContainerReport r;
  EXPECT_FALSE(ins.analyze("/nonexistent/dir/file.mp4", &r).ok());
  EXPECT_EQ(ContainerInspector::detectFormat(std::string("/nonexistent/dir/file.mp4")), ContainerFormat::Unknown);
  Bytes garbage(1000, 0x11);
  Status st = ins.analyzeBuffer(garbage.data(), garbage.size(), InspectorOptions(), &r, "garbage.bin");
  EXPECT_FALSE(st.ok());
  EXPECT_EQ(r.format, ContainerFormat::Unknown);
  EXPECT_EQ(r.path, "garbage.bin");
  EXPECT_EQ(r.root.type, "root");
  EXPECT_FALSE(ins.analyzeBuffer(garbage.data(), garbage.size(), InspectorOptions(), nullptr).ok());
  std::vector<SampleInfo> samples;
  EXPECT_FALSE(ins.sampleTable("/nonexistent/dir/file.mp4", 1, 0, 0, &samples).ok());
  EXPECT_FALSE(ins.sampleTable("/nonexistent/dir/file.mp4", 1, 0, 0, nullptr).ok());
}

// ------------------------------------------------------------------ FileReader
TEST(FileReader, MemorySource) {
  Bytes data(100);
  for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<uint8_t>(i);
  FileReader in;
  EXPECT_FALSE(in.isOpen());
  in.openMemory(data.data(), data.size());
  EXPECT_TRUE(in.isOpen());
  EXPECT_EQ(in.size(), 100u);
  uint8_t buf[16];
  EXPECT_EQ(in.read(90, 16, buf), 10u);
  EXPECT_EQ(buf[0], 90);
  EXPECT_EQ(in.read(100, 1, buf), 0u);
  EXPECT_TRUE(in.readExact(10, 4, buf));
  EXPECT_EQ(buf[3], 13);
  EXPECT_FALSE(in.readExact(98, 4, buf));
  std::vector<uint8_t> v;
  EXPECT_TRUE(in.readVector(0, 0, &v));
  EXPECT_TRUE(v.empty());
  EXPECT_FALSE(in.readVector(50, 51, &v));
  const uint8_t* p = in.view(20, 5);
  ASSERT_NE(p, nullptr);
  EXPECT_EQ(p[4], 24);
  EXPECT_EQ(in.view(99, 2), nullptr);
  EXPECT_TRUE(in.contains(0, 100));
  EXPECT_FALSE(in.contains(1, 100));
  EXPECT_FALSE(in.contains(101, 0));
  EXPECT_FALSE(in.contains(50, UINT64_MAX));  // no overflow
  in.openMemory(Bytes{1, 2, 3});  // owning
  EXPECT_EQ(in.size(), 3u);
  EXPECT_TRUE(in.readExact(0, 3, buf));
  EXPECT_EQ(buf[2], 3);
  in.close();
  EXPECT_FALSE(in.isOpen());
  EXPECT_EQ(in.read(0, 1, buf), 0u);
}

TEST(FileReader, FileSourceAndWindowContract) {
  namespace fs = std::filesystem;
  const fs::path path = fs::temp_directory_path() / "mats_container_reader_test.bin";
  Bytes data(3 * FileReader::kWindowSize + 17);
  for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<uint8_t>((i * 7) & 0xFF);
  {
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  }
  FileReader in;
  ASSERT_TRUE(in.open(path.string()).ok());
  EXPECT_EQ(in.size(), data.size());
  EXPECT_EQ(in.path(), path.string());
  // windowed views at several positions, including the tail
  for (uint64_t off : {uint64_t(0), uint64_t(1000), uint64_t(FileReader::kWindowSize - 3), uint64_t(data.size() - 8)}) {
    const uint8_t* p = in.view(off, 8);
    ASSERT_NE(p, nullptr) << off;
    for (size_t i = 0; i < 8; ++i) EXPECT_EQ(p[i], data[static_cast<size_t>(off) + i]);
  }
  uint8_t buf[32];
  ASSERT_TRUE(in.readExact(FileReader::kWindowSize + 5, 32, buf));
  EXPECT_EQ(buf[0], data[FileReader::kWindowSize + 5]);
  // views larger than the window are refused for files and memory alike
  EXPECT_EQ(in.view(0, FileReader::kWindowSize + 1), nullptr);
  FileReader mem;
  mem.openMemory(data.data(), data.size());
  EXPECT_EQ(mem.view(0, FileReader::kWindowSize + 1), nullptr);
  EXPECT_NE(mem.view(0, FileReader::kWindowSize), nullptr);
  in.close();
  std::error_code ec;
  fs::remove(path, ec);
  EXPECT_FALSE(in.open((fs::temp_directory_path() / "mats_no_such_file.bin").string()).ok());
}

// ------------------------------------------------------------------ MXF (partial support)
namespace {
Bytes mxfPartitionPack(uint8_t kind, uint8_t status, uint64_t headerByteCount) {
  Bytes b = {0x06, 0x0E, 0x2B, 0x34, 0x02, 0x05, 0x01, 0x01, 0x0D, 0x01, 0x02, 0x01, 0x01, kind, status, 0x00};
  Bytes v;
  put16be(v, 1);  // major
  put16be(v, 3);  // minor
  put32be(v, 1);  // KAG
  put64be(v, 0);  // this
  put64be(v, 0);  // previous
  put64be(v, 0);  // footer
  put64be(v, headerByteCount);
  put64be(v, 0);  // index byte count
  put32be(v, 0);  // index SID
  put64be(v, 0);  // body offset
  put32be(v, 1);  // body SID
  const uint8_t op1a[16] = {0x06, 0x0E, 0x2B, 0x34, 0x04, 0x01, 0x01, 0x01, 0x0D, 0x01, 0x02, 0x01, 0x01, 0x01, 0x09, 0x00};
  v.insert(v.end(), op1a, op1a + 16);
  put32be(v, 1);   // essence container count
  put32be(v, 16);  // item size
  const uint8_t avc[16] = {0x06, 0x0E, 0x2B, 0x34, 0x04, 0x01, 0x01, 0x0A, 0x0D, 0x01, 0x03, 0x01, 0x02, 0x10, 0x60, 0x01};
  v.insert(v.end(), avc, avc + 16);
  put8(b, 0x83);  // BER long form, 3 bytes
  put24be(b, static_cast<uint32_t>(v.size()));
  append(b, v);
  return b;
}
Bytes mxfFill(size_t n) {
  Bytes b = {0x06, 0x0E, 0x2B, 0x34, 0x01, 0x01, 0x01, 0x02, 0x03, 0x01, 0x02, 0x10, 0x01, 0x00, 0x00, 0x00};
  put8(b, static_cast<uint32_t>(n));
  b.insert(b.end(), n, 0);
  return b;
}
}  // namespace

TEST(Mxf, UlNames) {
  const uint8_t op1a[16] = {0x06, 0x0E, 0x2B, 0x34, 0x04, 0x01, 0x01, 0x01, 0x0D, 0x01, 0x02, 0x01, 0x01, 0x01, 0x09, 0x00};
  EXPECT_EQ(mxfOperationalPatternName(op1a), "OP1a");
  uint8_t opatom[16];
  std::memcpy(opatom, op1a, 16);
  opatom[12] = 0x10;
  EXPECT_EQ(mxfOperationalPatternName(opatom), "OPAtom");
  uint8_t notOp[16] = {0};
  EXPECT_EQ(mxfOperationalPatternName(notOp), "");
  EXPECT_EQ(mxfEssenceContainerName(notOp), "");
  const uint8_t avc[16] = {0x06, 0x0E, 0x2B, 0x34, 0x04, 0x01, 0x01, 0x0A, 0x0D, 0x01, 0x03, 0x01, 0x02, 0x10, 0x60, 0x01};
  EXPECT_FALSE(mxfEssenceContainerName(avc).empty());
}

TEST(Mxf, HeaderPartitionWithRunIn) {
  Bytes file(100, 0xAA);  // run-in
  append(file, mxfPartitionPack(0x02, 0x04, 40));
  append(file, mxfFill(20));
  append(file, mxfFill(10));
  file.insert(file.end(), 500, 0x00);  // body (not parsed)
  EXPECT_EQ(mxfFindPartitionPack(file.data(), file.size()), 100);
  EXPECT_EQ(ContainerInspector::detectFormat(file.data(), file.size()), ContainerFormat::MXF);

  ContainerInspector ins;
  ContainerReport r;
  ASSERT_TRUE(ins.analyzeBuffer(file.data(), file.size(), InspectorOptions(), &r, "test.mxf").ok());
  EXPECT_EQ(r.format, ContainerFormat::MXF);
  EXPECT_EQ(r.brand, "OP1a");
  EXPECT_TRUE(r.partial);
  EXPECT_FALSE(r.truncated);
  EXPECT_TRUE(r.hasFinding("mxf_partial_support"));
  EXPECT_FALSE(r.hasFinding("mxf_partition_open"));
  EXPECT_EQ(r.findingCount(Severity::Warning), 0u) << findingCodes(r);
  ASSERT_GE(r.root.children.size(), 4u);
  EXPECT_EQ(r.root.children[0].type, "run-in");
  EXPECT_EQ(r.root.children[0].size, 100u);
  const Node& pp = r.root.children[1];
  EXPECT_EQ(pp.offset, 100u);
  EXPECT_EQ(pp.fields["kind"].asString(), "Header");
  EXPECT_EQ(pp.fields["HeaderByteCount"].asInt(), 40);
  EXPECT_EQ(pp.fields["EssenceContainerCount"].asInt(), 1);
  EXPECT_EQ(r.summary["runInBytes"].asInt(), 100);
  EXPECT_EQ(r.summary["essenceContainers"].size(), 1u);
  EXPECT_EQ(r.descriptor.container, "mxf");
  // the two fill packets (header metadata, 40 bytes) are listed, the rest is a single "body" node
  EXPECT_EQ(r.root.children[2].name, "KLV Fill");
  EXPECT_EQ(r.root.children[3].name, "KLV Fill");
  EXPECT_EQ(r.root.children.back().type, "body");
}

TEST(Mxf, OpenPartitionAndTruncatedKlv) {
  Bytes file = mxfPartitionPack(0x02, 0x01, 500);  // header metadata (500 bytes) is cut short
  Bytes fill = mxfFill(100);
  fill.resize(fill.size() - 60);  // KLV declares more than the file holds
  append(file, fill);
  ContainerInspector ins;
  ContainerReport r;
  ASSERT_TRUE(ins.analyzeBuffer(file.data(), file.size(), InspectorOptions(), &r).ok());
  EXPECT_TRUE(r.hasFinding("mxf_partition_open"));
  EXPECT_TRUE(r.hasFinding("box_size_overrun"));
  EXPECT_TRUE(r.truncated);
}

TEST(Mxf, MissingPartitionAndBadKey) {
  // Garbage right after the partition pack
  Bytes file = mxfPartitionPack(0x03, 0x04, 1000);
  file.insert(file.end(), 64, 0x42);
  ContainerInspector ins;
  ContainerReport r;
  ASSERT_TRUE(ins.analyzeBuffer(file.data(), file.size(), InspectorOptions(), &r).ok());
  EXPECT_TRUE(r.hasFinding("mxf_header_partition_missing"));  // body partition first
  EXPECT_TRUE(r.hasFinding("mxf_klv_invalid"));
  // Direct parser call on data without any partition pack
  Bytes none(200, 0x01);
  FileReader in;
  in.openMemory(none.data(), none.size());
  MxfParser p;
  ContainerReport r2;
  ASSERT_TRUE(p.parse(in, InspectorOptions(), &r2).ok());
  EXPECT_TRUE(r2.hasFinding("mxf_partition_missing"));
  EXPECT_EQ(mxfFindPartitionPack(none.data(), none.size()), -1);
  EXPECT_EQ(mxfFindPartitionPack(none.data(), 10), -1);
}

TEST(ContainerDetect, FindingsCarrySourceCategoryAndTime) {
  // An MXF without partition pack produces findings through analyzeBuffer
  Bytes file = mxfPartitionPack(0x02, 0x01, 0);
  ContainerInspector ins;
  ContainerReport r;
  ASSERT_TRUE(ins.analyzeBuffer(file.data(), file.size(), InspectorOptions(), &r, "clip.mxf").ok());
  ASSERT_FALSE(r.findings.empty());
  for (const Event& e : r.findings) {
    EXPECT_EQ(e.category, "Container");
    EXPECT_EQ(e.source, "clip.mxf");
    EXPECT_GT(e.wallTimeNs, 0);
  }
}
