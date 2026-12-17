// Robustness tests: truncated, garbled and deliberately malformed containers must be reported through findings
// (or Status errors for unrecognisable data) without crashing, hanging or reading out of bounds.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>

#include "test_util.h"

using namespace mats;
using namespace mats::container;
using namespace mats::container::test;

namespace {

const char* const kFiles[] = {"mp4_h264.mp4", "mp4_hevc_frag.mp4", "mov_h264.mov",       "mkv_hevc.mkv",
                              "webm_av1.webm", "avi_mpeg4.avi",     "qc_black_freeze.mp4"};

ContainerReport analyzeBytes(const Bytes& b, Status* st = nullptr, InspectorOptions opt = InspectorOptions()) {
  ContainerInspector ins;
  ContainerReport r;
  Status s = ins.analyzeBuffer(b.data(), b.size(), opt, &r, "corrupt");
  if (st) *st = s;
  return r;
}

// Node invariants: every node lies inside the file (sizes are clamped when the declared size lies).
void checkNodeBounds(const Node& n, uint64_t fileSize, const std::string& ctx, int* violations) {
  if (n.offset > fileSize || n.size > fileSize - std::min(n.offset, fileSize)) {
    if (++*violations <= 3)
      ADD_FAILURE() << ctx << ": node " << n.type << " at " << n.offset << " size " << n.size << " exceeds file size " << fileSize;
  }
  for (const Node& c : n.children) checkNodeBounds(c, fileSize, ctx, violations);
}

// Iterations per file of the random corruption test; MATS_FUZZ_ITERATIONS overrides the default (e.g. for soak runs).
int fuzzIterations() {
  const char* env = std::getenv("MATS_FUZZ_ITERATIONS");
  const int v = env ? std::atoi(env) : 0;
  return v > 0 ? v : 250;
}

bool reportsProblem(const ContainerReport& r) { return r.truncated || r.findingCount(Severity::Warning) > 0; }

// ------------------------------------------------------------------ small synthetic inputs
Bytes mp4Skeleton(const Bytes& moovChildren) { return cat({ftypBox(), box("moov", moovChildren), box("mdat", Bytes(64, 0x11))}); }

Bytes stblTrak(const Bytes& stblChildren) {
  Bytes hd;
  put32be(hd, 0);
  putStr(hd, "vide");
  hd.insert(hd.end(), 13, 0);
  Bytes mdhdP;
  for (uint32_t w : {0u, 0u, 1000u, 0u}) put32be(mdhdP, w);
  put32be(mdhdP, 0x55C40000);
  Bytes tkhdP(80, 0);
  tkhdP[11] = 1;  // track_ID 1
  return box("trak", cat({fullBox("tkhd", 0, 3, tkhdP), box("mdia", cat({fullBox("mdhd", 0, 0, mdhdP), fullBox("hdlr", 0, 0, hd), box("minf", box("stbl", stblChildren))}))}));
}

Bytes table(const std::string& type, std::initializer_list<uint32_t> words) {
  Bytes p;
  for (uint32_t w : words) put32be(p, w);
  return fullBox(type, 0, 0, p);
}

}  // namespace

// ------------------------------------------------------------------ truncation sweeps over the real files
TEST(CorruptFiles, TruncationSweep) {
  int tested = 0;
  for (const char* name : kFiles) {
    Bytes full;
    if (!loadFile(testFile(name), &full)) continue;
    ++tested;
    std::vector<size_t> cuts;
    for (size_t c = 1; c < std::min<size_t>(full.size(), 12000); c += 61) cuts.push_back(c);   // header region, dense
    for (size_t i = 1; i < 40; ++i) cuts.push_back(full.size() * i / 40);                        // whole file, sparse
    for (size_t k = 1; k <= 24; ++k) cuts.push_back(full.size() - k);                             // tail (moov / idx1 / cues)
    for (size_t c = full.size() > 9000 ? full.size() - 9000 : 1; c < full.size(); c += 173) cuts.push_back(c);  // trailing metadata
    for (size_t cut : cuts) {
      Bytes part(full.begin(), full.begin() + static_cast<std::ptrdiff_t>(cut));
      Status st;
      ContainerReport r = analyzeBytes(part, &st);
      const std::string ctx = std::string(name) + " cut at " + std::to_string(cut);
      int violations = 0;
      checkNodeBounds(r.root, part.size(), ctx, &violations);
      if (!st.ok()) {
        // only acceptable when the prefix is too short to be recognised
        EXPECT_EQ(r.format, ContainerFormat::Unknown) << ctx << ": " << st.message();
        continue;
      }
      EXPECT_TRUE(reportsProblem(r)) << ctx << " reported no problem; findings: " << findingCodes(r);
    }
  }
  if (!tested) GTEST_SKIP() << "no test data";
}

TEST(CorruptFiles, TruncatedFileOnDiskWithSampleTables) {
  Bytes full;
  if (!loadFile(testFile("mp4_h264.mp4"), &full)) GTEST_SKIP() << "test data missing";
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "mats_container_corrupt_test";
  std::error_code ec;
  fs::create_directories(dir, ec);
  const fs::path path = dir / "truncated.mp4";
  {
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(full.data()), static_cast<std::streamsize>(full.size() / 2));
  }
  ContainerInspector ins;
  ContainerReport r;
  InspectorOptions opt;
  opt.includeSampleTable = true;
  ASSERT_TRUE(ins.analyze(path.string(), opt, &r).ok());
  EXPECT_TRUE(r.truncated);
  EXPECT_TRUE(r.hasFinding("sample_offset_out_of_file") || r.hasFinding("file_truncated")) << findingCodes(r);
  ASSERT_EQ(r.tracks.size(), 2u);
  EXPECT_EQ(r.tracks[0].sampleCount, 200u);  // moov is intact (faststart), the samples point beyond EOF
  std::vector<SampleInfo> v;
  EXPECT_TRUE(ins.sampleTable(path.string(), 1, 0, 0, &v).ok());
  EXPECT_EQ(v.size(), 200u);
  fs::remove_all(dir, ec);
}

// ------------------------------------------------------------------ deterministic fuzzing
TEST(CorruptFiles, RandomByteCorruption) {
  std::mt19937 rng(0xC0FFEEu);
  int tested = 0;
  const auto t0 = std::chrono::steady_clock::now();
  for (const char* name : kFiles) {
    Bytes full;
    if (!loadFile(testFile(name), &full)) continue;
    ++tested;
    InspectorOptions opt;
    opt.includeSampleTable = true;
    opt.maxSamplesPerTrack = 500;
    for (int iter = 0; iter < fuzzIterations(); ++iter) {
      Bytes b = full;
      const int flips = 1 + static_cast<int>(rng() % 12);
      for (int k = 0; k < flips; ++k) {
        size_t pos;
        const auto where = rng() % 4;
        if (where == 0) pos = rng() % b.size();                                                 // anywhere
        else if (where == 1 || where == 2) pos = rng() % std::min<size_t>(b.size(), 16384);    // header
        else pos = b.size() - 1 - rng() % std::min<size_t>(b.size(), 16384);                  // trailer (moov/idx1/cues)
        const auto mode = rng() % 3;
        if (mode == 0) b[pos] ^= static_cast<uint8_t>(1u << (rng() % 8));
        else if (mode == 1) b[pos] = static_cast<uint8_t>(rng());
        else b[pos] = (rng() & 1) ? 0xFF : 0x00;
      }
      Status st;
      ContainerReport r = analyzeBytes(b, &st, opt);
      int violations = 0;
      checkNodeBounds(r.root, b.size(), std::string(name) + " iteration " + std::to_string(iter), &violations);
      // results must be serialisable
      EXPECT_FALSE(r.toJson(true).dump().empty());
    }
  }
  if (!tested) GTEST_SKIP() << "no test data";
  const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  EXPECT_LT(sec, 0.5 * fuzzIterations()) << "fuzz loop took too long (possible pathological loop)";
}

TEST(CorruptFiles, RandomGarbageAndZeros) {
  std::mt19937 rng(42);
  ContainerInspector ins;
  for (size_t n : {size_t(0), size_t(1), size_t(7), size_t(8), size_t(100), size_t(5000)}) {
    Bytes b(n);
    for (auto& x : b) x = static_cast<uint8_t>(rng());
    ContainerReport r;
    Status st = ins.analyzeBuffer(b.data(), b.size(), InspectorOptions(), &r);
    if (st.ok()) {
      int violations = 0;
      checkNodeBounds(r.root, b.size(), "garbage", &violations);
    }
    Bytes z(n, 0);
    ins.analyzeBuffer(z.data(), z.size(), InspectorOptions(), &r);
  }
  // valid magic followed by garbage for every format
  for (const Bytes& head : {ebmlHeader("webm"), ftypBox(), riff("AVI ", Bytes()), riff("WAVE", Bytes())}) {
    for (int iter = 0; iter < 50; ++iter) {
      Bytes b = head;
      const size_t extra = 16 + rng() % 2000;
      for (size_t i = 0; i < extra; ++i) b.push_back(static_cast<uint8_t>(rng()));
      Status st;
      ContainerReport r = analyzeBytes(b, &st);
      EXPECT_TRUE(st.ok()) << st.message();
      int violations = 0;
      checkNodeBounds(r.root, b.size(), "magic+garbage", &violations);
    }
  }
}

// ------------------------------------------------------------------ ISOBMFF bogus sizes / counts
TEST(CorruptIsobmff, BoxSizeTooSmall) {
  Bytes f = ftypBox();
  put32be(f, 4);  // size < 8
  putStr(f, "free");
  f.insert(f.end(), 20, 0);
  ContainerReport r = analyzeBytes(f);
  EXPECT_TRUE(r.hasFinding("box_size_too_small")) << findingCodes(r);
}

TEST(CorruptIsobmff, BoxSizeBeyondFile) {
  Bytes f = cat({ftypBox(), box("free", Bytes(16, 0))});
  Bytes moov = box("moov", Bytes(32, 0));
  moov[0] = 0x00;
  moov[1] = 0x10;  // 1 MiB+ declared
  append(f, moov);
  ContainerReport r = analyzeBytes(f);
  EXPECT_TRUE(r.hasFinding("box_size_overrun")) << findingCodes(r);
  EXPECT_TRUE(r.truncated);
  int violations = 0;
  checkNodeBounds(r.root, f.size(), "overrun", &violations);
}

TEST(CorruptIsobmff, LargeSizeHugeAndTooSmall) {
  Bytes huge = ftypBox();
  put32be(huge, 1);
  putStr(huge, "mdat");
  put64be(huge, 0xFFFFFFFFFFFFFF00ull);
  huge.insert(huge.end(), 100, 0);
  ContainerReport r = analyzeBytes(huge);
  EXPECT_TRUE(r.hasFinding("box_size_overrun")) << findingCodes(r);
  EXPECT_TRUE(r.truncated);

  Bytes small = ftypBox();
  put32be(small, 1);
  putStr(small, "free");
  put64be(small, 10);  // largesize smaller than its own header
  small.insert(small.end(), 40, 0);
  ContainerReport r2 = analyzeBytes(small);
  EXPECT_TRUE(r2.hasFinding("box_size_too_small")) << findingCodes(r2);

  Bytes cut = ftypBox();  // largesize header cut off by EOF
  put32be(cut, 1);
  putStr(cut, "mdat");
  put16be(cut, 0);
  ContainerReport r3 = analyzeBytes(cut);
  EXPECT_TRUE(reportsProblem(r3)) << findingCodes(r3);
}

TEST(CorruptIsobmff, SizeZeroMeansToEnd) {
  Bytes f = cat({ftypBox(), box("moov", Bytes())});
  put32be(f, 0);
  putStr(f, "mdat");
  f.insert(f.end(), 1000, 0x22);
  ContainerReport r = analyzeBytes(f);
  EXPECT_FALSE(r.hasFinding("box_size_overrun"));
  const Node* mdat = r.root.findChild("mdat");
  ASSERT_NE(mdat, nullptr);
  EXPECT_EQ(mdat->offset + mdat->size, f.size());
}

TEST(CorruptIsobmff, HugeSampleCountsDoNotHang) {
  // stsz/stts/stsc/stco declare billions of entries in tiny boxes; must be bounded by the box payload
  const Bytes stbl = cat({table("stts", {1, 0xFFFFFFFFu, 1}), table("stsc", {0xFFFFFFF0u, 1, 1, 1}), table("stsz", {7, 0xFFFFFFFFu}),
                          table("stco", {0xFFFFFFFFu, 100})});
  Bytes f = mp4Skeleton(stblTrak(stbl));
  const auto t0 = std::chrono::steady_clock::now();
  ContainerReport r = analyzeBytes(f);
  const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  EXPECT_LT(sec, 10.0);
  EXPECT_TRUE(reportsProblem(r)) << findingCodes(r);
  ContainerInspector ins;
  InspectorOptions opt;
  opt.includeSampleTable = true;
  opt.maxSamplesPerTrack = 10;
  ContainerReport r2;
  EXPECT_TRUE(ins.analyzeBuffer(f.data(), f.size(), opt, &r2).ok());
  for (const TrackInfo& t : r2.tracks) EXPECT_LE(t.samples.size(), 10u);
}

TEST(CorruptIsobmff, HugeTrunSampleCount) {
  Bytes trunP;
  put32be(trunP, 0xFFFFFFF0u);  // sample_count
  put32be(trunP, 0);            // data offset
  Bytes moof = box("moof", cat({table("mfhd", {1}), box("traf", cat({table("tfhd", {1}), fullBox("trun", 0, 0x000201, trunP)}))}));
  Bytes f = cat({ftypBox(), box("moov", cat({stblTrak(Bytes()), box("mvex", table("trex", {1, 1, 1, 1, 0}))})), moof, box("mdat", Bytes(100, 0))});
  const auto t0 = std::chrono::steady_clock::now();
  ContainerReport r = analyzeBytes(f);
  const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  EXPECT_LT(sec, 10.0);
  EXPECT_TRUE(reportsProblem(r)) << findingCodes(r);
}

TEST(CorruptIsobmff, DeepNesting) {
  Bytes inner = box("free", Bytes(4, 0));
  for (int i = 0; i < 60; ++i) inner = box(i % 2 ? "moov" : "trak", inner);
  Bytes f = cat({ftypBox(), inner});
  InspectorOptions opt;
  opt.maxTreeDepth = 16;
  ContainerReport r = analyzeBytes(f, nullptr, opt);
  EXPECT_TRUE(r.hasFinding("max_depth_reached")) << findingCodes(r);
}

TEST(CorruptIsobmff, TruncatedSyntheticEverywhere) {
  // Every prefix of a small but complete file parses without crashing.
  const Bytes stbl = cat({table("stts", {1, 3, 512}), table("stsc", {1, 1, 3, 1}), table("stsz", {0, 3, 10, 10, 10}), table("stco", {1, 0})});
  Bytes f = mp4Skeleton(stblTrak(stbl));
  for (size_t n = 0; n <= f.size(); ++n) {
    Bytes part(f.begin(), f.begin() + static_cast<std::ptrdiff_t>(n));
    Status st;
    ContainerReport r = analyzeBytes(part, &st);
    int violations = 0;
    if (st.ok()) checkNodeBounds(r.root, part.size(), "prefix " + std::to_string(n), &violations);
  }
}

// ------------------------------------------------------------------ EBML
TEST(CorruptEbml, ElementSizeOverrunAndInvalidId) {
  Bytes seg = el(0x18538067, cat({el(0x1549A966, elUint(0x2AD7B1, 1000000))}));
  Bytes f = cat({ebmlHeader("matroska"), seg});
  // Info declares more than the Segment holds
  Bytes bad = f;
  const Bytes infoId = {0x15, 0x49, 0xA9, 0x66};
  auto it = std::search(bad.begin(), bad.end(), infoId.begin(), infoId.end());
  ASSERT_NE(it, bad.end());
  *(it + 4) = 0x7E;  // 1-byte size 0x7E (126) > available
  ContainerReport r = analyzeBytes(bad);
  EXPECT_TRUE(r.hasFinding("element_size_overrun")) << findingCodes(r);

  // a zero byte where an element ID is expected
  Bytes bad2 = cat({ebmlHeader("matroska"), el(0x18538067, cat({Bytes{0x00, 0x81, 0x00}, el(0x1549A966, elUint(0x2AD7B1, 1000000))}))});
  ContainerReport r2 = analyzeBytes(bad2);
  EXPECT_TRUE(r2.hasFinding("ebml_invalid_id")) << findingCodes(r2);
}

TEST(CorruptEbml, HugeSizesAndUnknownSizeInTheMiddle) {
  Bytes f = ebmlHeader("matroska");
  append(f, ebmlId(0x18538067));
  append(f, ebmlSize8(0x00FFFFFFFFFFFFF0ull));  // huge but not "unknown"
  append(f, el(0x1549A966, elUint(0x2AD7B1, 1000000)));
  ContainerReport r = analyzeBytes(f);
  EXPECT_TRUE(r.hasFinding("element_size_overrun")) << findingCodes(r);
  EXPECT_TRUE(r.truncated);

  // unknown-size Cluster followed by another Cluster: the first ends where the next top-level element starts
  Bytes cl1 = elUnknown(0x1F43B675, cat({elUint(0xE7, 0), simpleBlock(1, 0, true, 10)}));
  Bytes cl2 = el(0x1F43B675, cat({elUint(0xE7, 40), simpleBlock(1, 0, false, 10)}));
  Bytes tracks = el(0x1654AE6B, el(0xAE, cat({elUint(0xD7, 1), elUint(0x83, 1), elStr(0x86, "V_VP9")})));
  Bytes g = cat({ebmlHeader("webm"), el(0x18538067, cat({el(0x1549A966, elUint(0x2AD7B1, 1000000)), tracks, cl1, cl2}))});
  ContainerReport r2 = analyzeBytes(g);
  EXPECT_TRUE(r2.hasFinding("ebml_unknown_size")) << findingCodes(r2);
  ASSERT_EQ(r2.tracks.size(), 1u);
  EXPECT_EQ(r2.tracks[0].sampleCount, 2u);
  EXPECT_EQ(r2.root.find("Segment")->countChildren("Cluster"), 2u);
}

TEST(CorruptEbml, DeepNestingAndBadLacing) {
  Bytes tag = elStr(0x45A3, "leaf");  // TagName
  for (int i = 0; i < 48; ++i) tag = el(0x67C8, tag);  // nested SimpleTag
  Bytes f = cat({ebmlHeader("matroska"), el(0x18538067, el(0x1254C367, el(0x7373, tag)))});
  ContainerReport r = analyzeBytes(f);
  EXPECT_TRUE(r.hasFinding("max_depth_reached")) << findingCodes(r);

  // Xiph laced block whose lace sizes exceed the block
  Bytes block = {0x81, 0x00, 0x00, 0x82, 0x05, 0xFF, 0xFF, 0xFF, 0x10};
  Bytes tracks = el(0x1654AE6B, el(0xAE, cat({elUint(0xD7, 1), elUint(0x83, 2), elStr(0x86, "A_VORBIS")})));
  Bytes g = cat({ebmlHeader("matroska"), el(0x18538067, cat({el(0x1549A966, elUint(0x2AD7B1, 1000000)), tracks,
                                                              el(0x1F43B675, cat({elUint(0xE7, 0), el(0xA3, block)}))}))});
  ContainerReport r2 = analyzeBytes(g);
  EXPECT_TRUE(r2.hasFinding("block_header_invalid")) << findingCodes(r2);
}

// ------------------------------------------------------------------ RIFF
TEST(CorruptRiff, ChunkOverrunAndRiffSizeMismatch) {
  Bytes f = riff("WAVE", cat({chunk("fmt ", waveFmtPcm(1, 8000, 16)), chunk("data", Bytes(100, 0))}));
  Bytes big = f;
  big[4] = 0xFF;  // RIFF size way beyond the file
  big[5] = 0xFF;
  big[6] = 0x00;
  ContainerReport r = analyzeBytes(big);
  EXPECT_TRUE(r.hasFinding("riff_size_mismatch") || r.hasFinding("file_truncated")) << findingCodes(r);
  EXPECT_TRUE(r.truncated);

  Bytes over = f;
  // "fmt " chunk declares 0xFFFFFFF0 bytes
  over[16] = 0xF0;
  over[17] = 0xFF;
  over[18] = 0xFF;
  over[19] = 0xFF;
  ContainerReport r2 = analyzeBytes(over);
  EXPECT_TRUE(r2.hasFinding("riff_chunk_overrun")) << findingCodes(r2);
  int violations = 0;
  checkNodeBounds(r2.root, over.size(), "riff overrun", &violations);
}

TEST(CorruptRiff, OddSizedChunkWithoutPadding) {
  Bytes body = cat({chunk("fmt ", waveFmtPcm(1, 8000, 8)), chunk("LIST", Bytes{'I', 'N', 'F', 'O', 'I', 'S', 'F', 'T', 3, 0, 0, 0, 'a', 'b', 'c'}, false),
                    chunk("data", Bytes(64, 0x80))});
  ContainerReport r = analyzeBytes(riff("WAVE", body));
  EXPECT_TRUE(r.hasFinding("riff_odd_size_unpadded")) << findingCodes(r);
}

TEST(CorruptRiff, DeepListsAndBogusIndex) {
  Bytes inner = chunk("JUNK", Bytes(4, 0));
  for (int i = 0; i < 60; ++i) inner = list("abcd", inner);
  ContainerReport r = analyzeBytes(riff("AVI ", inner));
  EXPECT_TRUE(r.hasFinding("max_depth_reached")) << findingCodes(r);

  // idx1 pointing outside movi / the file
  Bytes avih(56, 0);
  avih[24] = 1;  // dwStreams
  Bytes strh(56, 0);
  std::memcpy(strh.data(), "vidsFMP4", 8);
  strh[20] = 1;  // dwScale
  strh[24] = 25;  // dwRate
  Bytes bih(40, 0);
  bih[0] = 40;
  Bytes idx;
  for (uint32_t i = 0; i < 4; ++i) {
    putStr(idx, "00dc");
    put32le(idx, 0x10);
    put32le(idx, 0x7FFFFF00u + i);
    put32le(idx, 0x10000000u);
  }
  Bytes f = riff("AVI ", cat({list("hdrl", cat({chunk("avih", avih), list("strl", cat({chunk("strh", strh), chunk("strf", bih)}))})),
                              list("movi", chunk("00dc", Bytes(10, 1))), chunk("idx1", idx)}));
  ContainerReport r2 = analyzeBytes(f);
  EXPECT_TRUE(r2.hasFinding("avi_index_invalid") || r2.hasFinding("avi_index_mismatch") || r2.hasFinding("sample_offset_out_of_file"))
      << findingCodes(r2);
  int violations = 0;
  checkNodeBounds(r2.root, f.size(), "bogus idx1", &violations);
}

// ------------------------------------------------------------------ timestamp overflow (UBSan regression tests)
TEST(CorruptTimestamps, HugeTfdtAndEditList) {
  Bytes trunP;
  put32be(trunP, 3);  // sample_count
  for (int i = 0; i < 3; ++i) {
    put32be(trunP, 0xFFFFFFFFu);  // duration
    put32be(trunP, 10);           // size
  }
  Bytes tfdtP;
  put64be(tfdtP, 0xFFFFFFFFFFFFFFF0ull);
  Bytes traf = box("traf", cat({fullBox("tfhd", 0, 0x020000, Bytes{0, 0, 0, 1}), fullBox("tfdt", 1, 0, tfdtP), fullBox("trun", 0, 0x000300, trunP)}));
  Bytes moof = box("moof", cat({table("mfhd", {1}), traf}));
  Bytes elstP;
  put32be(elstP, 1);
  put64be(elstP, 1000);
  put64be(elstP, 0x8000000000000001ull);  // media_time: most negative int64 + 1
  put32be(elstP, 0x00010000);
  Bytes trak = stblTrak(Bytes());
  // insert edts/elst (version 1) into the trak
  Bytes edts = box("edts", fullBox("elst", 1, 0, elstP));
  Bytes trakPayload(trak.begin() + 8, trak.end());
  Bytes newTrak = box("trak", cat({edts, trakPayload}));
  Bytes f = cat({ftypBox(), box("moov", cat({newTrak, box("mvex", table("trex", {1, 1, 1, 1, 0}))})), moof, box("mdat", Bytes(30, 0))});
  InspectorOptions opt;
  opt.includeSampleTable = true;
  Status st;
  ContainerReport r = analyzeBytes(f, &st, opt);
  EXPECT_TRUE(st.ok());
  ASSERT_EQ(r.tracks.size(), 1u);
  EXPECT_EQ(r.tracks[0].sampleCount, 3u);
}

TEST(CorruptTimestamps, HugeEbmlClusterTimestampAndScale) {
  Bytes tracks = el(0x1654AE6B, el(0xAE, cat({elUint(0xD7, 1), elUint(0x83, 1), elStr(0x86, "V_VP9"), elUint(0x23E383, 0xFFFFFFFFFFFFull)})));
  Bytes clusters = cat({el(0x1F43B675, cat({elUint(0xE7, 0x7FFFFFFFFFFFFFF0ull), simpleBlock(1, 0x7FFF, true, 10)})),
                        el(0x1F43B675, cat({elUint(0xE7, 0), simpleBlock(1, -0x7FFF, false, 10)})),
                        el(0x1F43B675, cat({elUint(0xE7, 0xFFFFFFFFFFFFFFFFull), el(0xA0, cat({el(0xA1, Bytes{0x81, 0x00, 0x00, 0x00, 1, 2}), elUint(0x9B, 0xFFFFFFFFFFFFull)}))}))});
  Bytes f = cat({ebmlHeader("matroska"),
                 el(0x18538067, cat({el(0x1549A966, cat({elUint(0x2AD7B1, 0xFFFFFFFFFFFFull)})), tracks, clusters}))});
  InspectorOptions opt;
  opt.includeSampleTable = true;
  Status st;
  ContainerReport r = analyzeBytes(f, &st, opt);
  EXPECT_TRUE(st.ok());
  ASSERT_EQ(r.tracks.size(), 1u);
  EXPECT_EQ(r.tracks[0].sampleCount, 3u);
}
