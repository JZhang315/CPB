// RIFF parser tests: AVI / WAVE header decoders, synthetic AVI and WAVE files and the generated AVI test stream
// (ground truth from ffprobe).
#include <gtest/gtest.h>

#include "test_util.h"

using namespace mats;
using namespace mats::container;
using namespace mats::container::test;

namespace {

Bytes avihPayload(uint32_t frames, uint32_t streams, uint32_t w, uint32_t h, uint32_t flags = 0x10 /* HASINDEX */) {
  Bytes p;
  put32le(p, 40000);  // 25 fps
  put32le(p, 0);
  put32le(p, 0);
  put32le(p, flags);
  put32le(p, frames);
  put32le(p, 0);
  put32le(p, streams);
  put32le(p, 0);
  put32le(p, w);
  put32le(p, h);
  p.insert(p.end(), 16, 0);
  return p;
}

Bytes strhPayload(const std::string& type, const std::string& handler, uint32_t scale, uint32_t rate, uint32_t length, uint32_t sampleSize) {
  Bytes p;
  putStr(p, type);
  putStr(p, handler);
  put32le(p, 0);  // flags
  put16le(p, 0);  // priority
  put16le(p, 0);  // language
  put32le(p, 0);  // initial frames
  put32le(p, scale);
  put32le(p, rate);
  put32le(p, 0);  // start
  put32le(p, length);
  put32le(p, 0);           // suggested buffer
  put32le(p, 0xFFFFFFFF);  // quality
  put32le(p, sampleSize);
  put16le(p, 0);
  put16le(p, 0);
  put16le(p, 0);
  put16le(p, 0);
  return p;
}

Bytes bitmapInfo(uint32_t w, uint32_t h, const std::string& compression, uint32_t bitCount = 24) {
  Bytes p;
  put32le(p, 40);
  put32le(p, w);
  put32le(p, h);
  put16le(p, 1);
  put16le(p, bitCount);
  putStr(p, compression);
  put32le(p, w * h * 3);
  put32le(p, 0);
  put32le(p, 0);
  put32le(p, 0);
  put32le(p, 0);
  return p;
}

struct SynthAvi {
  Bytes file;
  std::vector<uint32_t> sizes;
  std::vector<uint64_t> payloadOffsets;
};

// RIFF AVI: hdrl(avih, strl(strh vids FMP4, strf)), movi(00dc x 3, one odd-sized), idx1
SynthAvi buildAvi(bool withIdx1 = true) {
  SynthAvi s;
  s.sizes = {101, 40, 64};
  Bytes hdrl = list("hdrl", cat({chunk("avih", avihPayload(3, 1, 320, 240, withIdx1 ? 0x10 : 0)),
                                 list("strl", cat({chunk("strh", strhPayload("vids", "FMP4", 1, 25, 3, 0)), chunk("strf", bitmapInfo(320, 240, "FMP4"))}))}));
  Bytes moviBody;
  Bytes idx;
  std::vector<uint64_t> relOffsets;
  for (size_t i = 0; i < s.sizes.size(); ++i) {
    relOffsets.push_back(4 + moviBody.size());  // relative to the 'movi' fourcc
    append(moviBody, chunk("00dc", Bytes(s.sizes[i], static_cast<uint8_t>(0x60 + i))));
  }
  for (size_t i = 0; i < s.sizes.size(); ++i) {
    putStr(idx, "00dc");
    put32le(idx, i == 0 ? 0x10 : 0);
    put32le(idx, static_cast<uint32_t>(relOffsets[i]));
    put32le(idx, s.sizes[i]);
  }
  Bytes movi = list("movi", moviBody);
  Bytes body = cat({hdrl, movi});
  if (withIdx1) append(body, chunk("idx1", idx));
  s.file = riff("AVI ", body);
  // absolute payload offsets: RIFF header 12 + hdrl + LIST header 12 + relative offset - 4 + chunk header 8
  for (uint64_t rel : relOffsets) s.payloadOffsets.push_back(12 + hdrl.size() + 12 + (rel - 4) + 8);
  return s;
}

ContainerReport analyzeBytes(const Bytes& b, InspectorOptions opt = InspectorOptions()) {
  ContainerInspector ins;
  ContainerReport r;
  Status st = ins.analyzeBuffer(b.data(), b.size(), opt, &r, "synthetic.riff");
  EXPECT_TRUE(st.ok()) << st.message();
  return r;
}

}  // namespace

// ------------------------------------------------------------------ header decoders
TEST(RiffDecoders, BitmapInfoHeader) {
  Bytes b = bitmapInfo(640, 360, "FMP4");
  Json j = decodeBitmapInfoHeader(b.data(), b.size());
  EXPECT_FALSE(j.contains("error")) << j.dump();
  EXPECT_EQ(j["biWidth"].asInt(), 640);
  EXPECT_EQ(j["biHeight"].asInt(), 360);
  EXPECT_EQ(j["biBitCount"].asInt(), 24);
  EXPECT_EQ(j["biCompression"].asString(), "FMP4");
  EXPECT_TRUE(decodeBitmapInfoHeader(b.data(), 20).contains("error"));
}

TEST(RiffDecoders, WaveFormatEx) {
  Bytes f = waveFmtPcm(2, 48000, 16);
  Json j = decodeWaveFormatEx(f.data(), f.size());
  EXPECT_FALSE(j.contains("error")) << j.dump();
  EXPECT_EQ(j["wFormatTag"].asInt(), 1);
  EXPECT_EQ(j["nChannels"].asInt(), 2);
  EXPECT_EQ(j["nSamplesPerSec"].asInt(), 48000);
  EXPECT_EQ(j["nAvgBytesPerSec"].asInt(), 192000);
  EXPECT_EQ(j["nBlockAlign"].asInt(), 4);
  EXPECT_EQ(j["wBitsPerSample"].asInt(), 16);
  EXPECT_TRUE(decodeWaveFormatEx(f.data(), 10).contains("error"));
}

TEST(RiffDecoders, AviHeaders) {
  Bytes a = avihPayload(101, 2, 640, 360);
  Json j = decodeAviMainHeader(a.data(), a.size());
  EXPECT_EQ(j["dwMicroSecPerFrame"].asInt(), 40000);
  EXPECT_EQ(j["dwTotalFrames"].asInt(), 101);
  EXPECT_EQ(j["dwStreams"].asInt(), 2);
  EXPECT_EQ(j["dwWidth"].asInt(), 640);
  EXPECT_TRUE(decodeAviMainHeader(a.data(), 30).contains("error"));
  Bytes s = strhPayload("vids", "FMP4", 1, 25, 101, 0);
  Json h = decodeAviStreamHeader(s.data(), s.size());
  EXPECT_EQ(h["fccType"].asString(), "vids");
  EXPECT_EQ(h["fccHandler"].asString(), "FMP4");
  EXPECT_EQ(h["dwRate"].asInt(), 25);
  EXPECT_EQ(h["dwLength"].asInt(), 101);
  EXPECT_TRUE(decodeAviStreamHeader(s.data(), 20).contains("error"));
  EXPECT_TRUE(decodeBext(s.data(), s.size()).contains("error"));
}

TEST(RiffDecoders, Names) {
  EXPECT_STRNE(riffChunkName("avih"), "");
  EXPECT_STRNE(riffChunkName("idx1"), "");
  EXPECT_STREQ(riffChunkName("zzzz"), "");
  EXPECT_STRNE(waveFormatTagName(1), "");
  EXPECT_STRNE(waveFormatTagName(0x55), "");
}

// ------------------------------------------------------------------ synthetic WAVE
TEST(RiffSynthetic, WavePcm) {
  Bytes data(4800, 0);  // 25 ms of 48 kHz stereo 16 bit
  Bytes f = riff("WAVE", cat({chunk("fmt ", waveFmtPcm(2, 48000, 16)), chunk("data", data)}));
  ContainerReport r = analyzeBytes(f);
  EXPECT_EQ(r.format, ContainerFormat::RIFF_WAVE);
  EXPECT_EQ(r.brand, "WAVE");
  EXPECT_FALSE(r.truncated);
  EXPECT_EQ(r.findingCount(Severity::Warning), 0u) << findingCodes(r);
  ASSERT_EQ(r.tracks.size(), 1u);
  const TrackInfo& t = r.tracks[0];
  EXPECT_EQ(t.kind, StreamDescriptor::Kind::Audio);
  EXPECT_EQ(t.codec, "pcm_s16le");
  EXPECT_EQ(t.sampleRate, 48000);
  EXPECT_EQ(t.channels, 2);
  EXPECT_EQ(t.bitsPerSample, 16);
  EXPECT_NEAR(t.durationSec, 0.025, 1e-9);
  EXPECT_EQ(t.totalBytes, 4800u);
  EXPECT_NE(r.root.find("RIFF:WAVE/fmt "), nullptr);
  EXPECT_NE(r.root.find("RIFF:WAVE/data"), nullptr);

  FileReader in;
  in.openMemory(f.data(), f.size());
  RiffParser p;
  ContainerReport r2;
  ASSERT_TRUE(p.parse(in, InspectorOptions(), &r2).ok());
  std::vector<SampleInfo> s;
  ASSERT_TRUE(p.sampleTable(in, 0, 0, 0, &s).ok());
  ASSERT_EQ(s.size(), 1u);
  EXPECT_EQ(s[0].offset, 44u);
  EXPECT_EQ(s[0].size, 4800u);
  EXPECT_FALSE(p.sampleTable(in, 1, 0, 0, &s).ok());
}

TEST(RiffSynthetic, WaveDataSizeBeyondFileAndBadBlockAlign) {
  Bytes fmt = waveFmtPcm(2, 48000, 16);
  fmt[12] = 3;  // nBlockAlign 3 instead of 4
  Bytes dataChunk = chunk("data", Bytes(1000, 0));
  dataChunk[4] = 0x10;  // declare 0x3E8 -> 0x3F0... (more than present)
  dataChunk[5] = 0x27;  // 0x2710 = 10000 bytes
  Bytes f = riff("WAVE", cat({chunk("fmt ", fmt), dataChunk}));
  ContainerReport r = analyzeBytes(f);
  EXPECT_TRUE(r.hasFinding("wave_block_align_invalid")) << findingCodes(r);
  EXPECT_TRUE(r.truncated || r.hasFinding("file_truncated") || r.hasFinding("riff_chunk_overrun") || r.hasFinding("wave_data_size_mismatch"))
      << findingCodes(r);
  EXPECT_GT(r.findingCount(Severity::Warning), 0u);
}

// ------------------------------------------------------------------ synthetic AVI
TEST(RiffSynthetic, AviWithIdx1) {
  SynthAvi s = buildAvi(true);
  InspectorOptions opt;
  opt.includeSampleTable = true;
  ContainerReport r = analyzeBytes(s.file, opt);
  EXPECT_EQ(r.format, ContainerFormat::RIFF_AVI);
  EXPECT_EQ(r.brand, "AVI ");
  EXPECT_FALSE(r.truncated);
  EXPECT_EQ(r.findingCount(Severity::Warning), 0u) << findingCodes(r);
  ASSERT_EQ(r.tracks.size(), 1u);
  const TrackInfo& t = r.tracks[0];
  EXPECT_EQ(t.id, 0u);
  EXPECT_EQ(t.kind, StreamDescriptor::Kind::Video);
  EXPECT_EQ(t.handler, "vids");
  EXPECT_EQ(t.codec, "mpeg4");
  EXPECT_EQ(t.width, 320);
  EXPECT_EQ(t.height, 240);
  EXPECT_DOUBLE_EQ(t.frameRate, 25.0);
  EXPECT_EQ(t.sampleCount, 3u);
  EXPECT_EQ(t.keyFrameCount, 1u);
  EXPECT_EQ(t.totalBytes, 205u);
  ASSERT_EQ(t.samples.size(), 3u);  // includeSampleTable is honoured for RIFF as well
  for (size_t i = 0; i < 3; ++i) {
    EXPECT_EQ(t.samples[i].offset, s.payloadOffsets[i]) << i;
    EXPECT_EQ(t.samples[i].size, s.sizes[i]);
    EXPECT_EQ(t.samples[i].dts, int64_t(i));
    EXPECT_EQ(t.samples[i].sync, i == 0);
    EXPECT_EQ(size_t(s.file[static_cast<size_t>(t.samples[i].offset)]), 0x60 + i);
  }
  EXPECT_NE(r.root.find("RIFF:AVI /LIST:hdrl/avih"), nullptr);
  EXPECT_NE(r.root.find("RIFF:AVI /LIST:hdrl/LIST:strl/strh"), nullptr);
  const Node* movi = r.root.find("RIFF:AVI /LIST:movi");
  ASSERT_NE(movi, nullptr);
  EXPECT_EQ(movi->countChildren("00dc"), 3u);
  EXPECT_TRUE(r.summary["hasIdx1"].asBool());
}

TEST(RiffSynthetic, AviWithoutIndexFallsBackToMoviScan) {
  SynthAvi s = buildAvi(false);
  ContainerReport r = analyzeBytes(s.file);
  EXPECT_TRUE(r.hasFinding("avi_index_missing")) << findingCodes(r);
  ASSERT_EQ(r.tracks.size(), 1u);
  EXPECT_EQ(r.tracks[0].sampleCount, 3u);
  FileReader in;
  in.openMemory(s.file.data(), s.file.size());
  RiffParser p;
  ContainerReport r2;
  ASSERT_TRUE(p.parse(in, InspectorOptions(), &r2).ok());
  std::vector<SampleInfo> v;
  ASSERT_TRUE(p.sampleTable(in, 0, 0, 0, &v).ok());
  ASSERT_EQ(v.size(), 3u);
  for (size_t i = 0; i < 3; ++i) {
    EXPECT_EQ(v[i].offset, s.payloadOffsets[i]);
    EXPECT_EQ(v[i].size, s.sizes[i]);
  }
  EXPECT_FALSE(p.sampleTable(in, 4, 0, 0, &v).ok());
}

// ------------------------------------------------------------------ real file
TEST(RiffFiles, AviMpeg4Mp3) {
  MATS_REQUIRE_TESTDATA(path, "avi_mpeg4.avi");
  ContainerInspector ins;
  ContainerReport r;
  ASSERT_TRUE(ins.analyze(path, &r).ok());
  EXPECT_EQ(r.format, ContainerFormat::RIFF_AVI);
  EXPECT_EQ(r.brand, "AVI ");
  EXPECT_FALSE(r.truncated);
  EXPECT_EQ(r.findingCount(Severity::Warning), 0u) << findingCodes(r);
  ASSERT_EQ(r.tracks.size(), 2u);
  const TrackInfo& v = r.tracks[0];
  EXPECT_EQ(v.id, 0u);
  EXPECT_EQ(v.codec, "mpeg4");
  EXPECT_EQ(v.sampleEntry, "FMP4");
  EXPECT_EQ(v.width, 640);
  EXPECT_EQ(v.height, 360);
  EXPECT_DOUBLE_EQ(v.frameRate, 25.0);
  EXPECT_EQ(v.sampleCount, 101u);  // ffprobe nb_frames 101 (one empty chunk = dropped frame)
  EXPECT_EQ(v.keyFrameCount, 9u);
  EXPECT_EQ(v.totalBytes, 758220u);
  EXPECT_NEAR(v.durationSec, 4.04, 1e-9);
  EXPECT_EQ(v.extra["emptyChunks"].asInt(), 1);
  const TrackInfo& a = r.tracks[1];
  EXPECT_EQ(a.codec, "mp3");
  EXPECT_EQ(a.sampleRate, 48000);
  EXPECT_EQ(a.channels, 1);
  EXPECT_EQ(a.sampleCount, 168u);
  EXPECT_EQ(a.totalBytes, 64512u);
  EXPECT_NEAR(a.durationSec, 4.032, 1e-9);
  EXPECT_TRUE(r.summary["hasIdx1"].asBool());
  EXPECT_TRUE(r.summary["interleaved"].asBool());
  EXPECT_EQ(r.summary["avih"]["dwTotalFrames"].asInt(), 101);
  ASSERT_EQ(r.root.children.size(), 1u);
  const Node& top = r.root.children[0];
  EXPECT_EQ(top.type, "RIFF:AVI ");
  EXPECT_EQ(top.size, r.fileSize);
  EXPECT_EQ(top.countChildren("LIST:movi"), 1u);
  EXPECT_NE(top.findChild("idx1"), nullptr);
}

TEST(RiffFiles, AviSampleTable) {
  MATS_REQUIRE_TESTDATA(path, "avi_mpeg4.avi");
  ContainerInspector ins;
  std::vector<SampleInfo> v;
  ASSERT_TRUE(ins.sampleTable(path, 0, 0, 0, &v).ok());
  ASSERT_EQ(v.size(), 101u);
  uint64_t sum = 0, keys = 0;
  for (const SampleInfo& s : v) {
    sum += s.size;
    keys += s.sync ? 1 : 0;
  }
  EXPECT_EQ(sum, 758220u);
  EXPECT_EQ(keys, 9u);
  EXPECT_EQ(v[0].size, 20067u);  // ffprobe: first packet 20067 bytes, key
  EXPECT_TRUE(v[0].sync);
  EXPECT_EQ(v[1].size, 0u);
  Bytes data;
  ASSERT_TRUE(loadFile(path, &data));
  // chunk header precedes the payload: "00dc" + size
  ASSERT_GE(v[0].offset, 8u);
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(&data[static_cast<size_t>(v[0].offset - 8)]), 4), "00dc");
  EXPECT_EQ(rd32le(&data[static_cast<size_t>(v[0].offset - 4)]), 20067u);
  std::vector<SampleInfo> a;
  ASSERT_TRUE(ins.sampleTable(path, 1, 0, 10, &a).ok());
  ASSERT_EQ(a.size(), 10u);
  EXPECT_EQ(a[0].offset, 10004u);  // ffprobe pos of the first audio packet
  for (const SampleInfo& s : a) EXPECT_EQ(s.size, 384u);
}
