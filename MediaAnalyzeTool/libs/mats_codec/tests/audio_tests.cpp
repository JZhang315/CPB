#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "mats/codec/AudioEsParser.h"
#include "mats/core/BitReader.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

std::string testFile(const char* name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }
bool loadFile(const char* name, std::vector<uint8_t>* out) { return readFile(testFile(name), out).ok() && !out->empty(); }

std::vector<AudioFrameInfo> analyze(const std::vector<uint8_t>& es, size_t chunk, CodecId codec = CodecId::Unknown,
                                    AudioEsAnalyzer* keep = nullptr) {
  AudioEsAnalyzer local(codec);
  AudioEsAnalyzer& a = keep ? *keep : local;
  for (size_t pos = 0; pos < es.size(); pos += chunk) {
    size_t n = std::min(chunk, es.size() - pos);
    a.feed(es.data() + pos, n);
  }
  a.flush();
  return a.frames();
}

// Builds one E-AC-3 frame (independent substream, 6 blocks, 48 kHz, 3/2 + LFE) of frmsiz+1 words.
std::vector<uint8_t> buildEac3Frame(int frmsiz) {
  BitWriter bw;
  bw.u(16, 0x0B77);
  bw.u(2, 0);                   // strmtyp
  bw.u(3, 0);                   // substreamid
  bw.u(11, uint64_t(frmsiz));   // frmsiz
  bw.u(2, 0);                   // fscod 48 kHz
  bw.u(2, 3);                   // numblkscod -> 6 blocks
  bw.u(3, 7);                   // acmod 3/2
  bw.u(1, 1);                   // lfeon
  bw.u(5, 16);                  // bsid
  bw.u(5, 27);                  // dialnorm
  bw.u(1, 0);                   // compre
  bw.u(1, 0);                   // mixmdate
  bw.u(1, 1);                   // infomdse
  bw.u(3, 0);                   // bsmod
  bw.u(1, 0);                   // copyrightb
  bw.u(1, 1);                   // origbs
  bw.u(2, 0);                   // dsurexmod (acmod >= 6)
  bw.u(1, 0);                   // audprodie
  bw.u(1, 0);                   // sourcefscod
  bw.u(1, 0);                   // addbsie
  bw.byteAlign();
  std::vector<uint8_t> f = bw.take();
  f.resize(size_t(frmsiz + 1) * 2, 0x55);
  return f;
}

// Builds a LOAS/LATM AudioMuxElement with a StreamMuxConfig (first) or useSameStreamMux (later frames).
std::vector<uint8_t> buildLoasFrame(bool withConfig, int payloadBytes) {
  BitWriter p;
  if (withConfig) {
    p.u(1, 0);   // useSameStreamMux
    p.u(1, 0);   // audioMuxVersion
    p.u(1, 1);   // allStreamsSameTimeFraming
    p.u(6, 0);   // numSubFrames
    p.u(4, 0);   // numProgram
    p.u(3, 0);   // numLayer
    p.u(5, 2);   // AOT AAC LC
    p.u(4, 3);   // 48 kHz
    p.u(4, 2);   // stereo
    p.u(1, 0);   // frameLengthFlag
    p.u(1, 0);   // dependsOnCoreCoder
    p.u(1, 0);   // extensionFlag
    p.u(3, 0);   // frameLengthType
    p.u(8, 0xFF);  // latmBufferFullness
    p.u(1, 0);   // otherDataPresent
    p.u(1, 0);   // crcCheckPresent
  } else {
    p.u(1, 1);   // useSameStreamMux
  }
  p.u(8, uint64_t(payloadBytes));  // PayloadLengthInfo
  p.byteAlign();
  for (int i = 0; i < payloadBytes; ++i) p.u(8, uint64_t(0x10 + i));
  std::vector<uint8_t> payload = p.take();
  BitWriter h;
  h.u(11, 0x2B7);
  h.u(13, payload.size());
  std::vector<uint8_t> f = h.take();
  f.insert(f.end(), payload.begin(), payload.end());
  return f;
}

}  // namespace

TEST(Audio, AdtsTestStream) {
  std::vector<uint8_t> es;
  if (!loadFile("es_aac.aac", &es)) GTEST_SKIP() << "es_aac.aac missing";
  AudioEsAnalyzer a;
  std::vector<AudioFrameInfo> frames = analyze(es, es.size(), CodecId::Unknown, &a);
  EXPECT_EQ(a.codec(), CodecId::AAC);
  EXPECT_EQ(a.streamFormat(), StreamFormat::Adts);
  EXPECT_GE(frames.size(), 187u);
  EXPECT_LE(frames.size(), 190u);
  ASSERT_NE(a.lastAdts(), nullptr);
  const AdtsHeader& h = *a.lastAdts();
  EXPECT_EQ(h.profile, 1);
  EXPECT_STREQ(h.profileName(), "AAC LC");
  EXPECT_EQ(h.samplingFrequencyIndex, 3);
  EXPECT_EQ(h.sampleRate, 48000);
  EXPECT_EQ(h.channelConfiguration, 1);
  EXPECT_EQ(h.channels(), 1);
  EXPECT_EQ(h.channelsString(), "mono");
  EXPECT_EQ(h.mpegVersion, 4);
  EXPECT_TRUE(h.protectionAbsent);
  EXPECT_EQ(h.numberOfRawDataBlocks, 0);
  EXPECT_EQ(h.samplesPerFrame(), 1024);
  AudioEsStats st = a.stats();
  EXPECT_EQ(st.frames, int64_t(frames.size()));
  EXPECT_EQ(st.sampleRate, 48000);
  EXPECT_EQ(st.channels, 1);
  EXPECT_EQ(st.bytes, int64_t(es.size()));
  EXPECT_FALSE(st.cbr);  // ABR encoding -> varying frame sizes
  EXPECT_GT(st.bitrateAvgKbps, 100.0);
  EXPECT_LT(st.bitrateAvgKbps, 160.0);
  EXPECT_NEAR(st.durationSec, 4.0, 0.1);
  EXPECT_EQ(st.syncLosses, 0);
  EXPECT_EQ(a.parseErrorCount(), 0);
  int64_t expectedOffset = 0;
  for (const auto& f : frames) {
    EXPECT_EQ(f.offset, expectedOffset);
    EXPECT_EQ(f.samples, 1024);
    EXPECT_EQ(f.sampleRate, 48000);
    EXPECT_EQ(f.channels, 1);
    EXPECT_EQ(f.pts, INT64_MIN);
    EXPECT_FALSE(f.syncError);
    expectedOffset += f.size;
  }
  // the first frame carries the libavcodec signature in a fill element
  EXPECT_TRUE(a.encoderInfo().present);
  EXPECT_NE(a.encoderInfo().text.find("Lavc"), std::string::npos);
  Json hj = a.headerJson();
  EXPECT_EQ(hj["codec"].asString(), "aac");
  EXPECT_TRUE(hj.contains("first_header"));
  NameValueList params = a.encoderParameters();
  bool profile = false;
  for (const auto& kv : params)
    if (kv.first == "Profile") { profile = true; EXPECT_EQ(kv.second, "AAC LC"); }
  EXPECT_TRUE(profile);
  EXPECT_FALSE(a.summary().dump().empty());
}

TEST(Audio, Ac3TestStream) {
  std::vector<uint8_t> es;
  if (!loadFile("es_ac3.ac3", &es)) GTEST_SKIP() << "es_ac3.ac3 missing";
  AudioEsAnalyzer a;
  std::vector<AudioFrameInfo> frames = analyze(es, es.size(), CodecId::Unknown, &a);
  EXPECT_EQ(a.codec(), CodecId::AC3);
  ASSERT_EQ(frames.size(), 125u);
  ASSERT_NE(a.lastAc3(), nullptr);
  const Ac3Header& h = *a.lastAc3();
  EXPECT_FALSE(h.eac3);
  EXPECT_EQ(h.bsid, 8);
  EXPECT_EQ(h.fscod, 0);
  EXPECT_EQ(h.sampleRate, 48000);
  EXPECT_EQ(h.frmsizecod, 20);
  EXPECT_EQ(h.bitrateKbps, 192);
  EXPECT_EQ(h.frameSizeBytes, 768);
  EXPECT_EQ(h.frameSizeWords, 384);
  EXPECT_EQ(h.acmod, 1);
  EXPECT_STREQ(h.acmodName(), "1/0");
  EXPECT_EQ(h.channels(), 1);
  EXPECT_EQ(h.channelsString(), "mono");
  EXPECT_FALSE(h.lfeon);
  EXPECT_EQ(h.dialnorm, 31);
  EXPECT_EQ(h.bsmod, 0);
  EXPECT_FALSE(h.compre);
  EXPECT_TRUE(h.origbs);
  EXPECT_EQ(h.numBlocks(), 6);
  EXPECT_EQ(h.samplesPerFrame(), 1536);
  for (const auto& f : frames) {
    EXPECT_EQ(f.size, 768u);
    EXPECT_EQ(f.samples, 1536);
    EXPECT_EQ(f.bitrateKbps, 192);
  }
  AudioEsStats st = a.stats();
  EXPECT_TRUE(st.cbr);
  EXPECT_NEAR(st.bitrateAvgKbps, 192.0, 0.01);
  EXPECT_NEAR(st.durationSec, 4.0, 0.001);
  EXPECT_EQ(st.bytes, 96000);
  EXPECT_EQ(st.syncLosses, 0);
  EXPECT_EQ(a.parseErrorCount(), 0);
  NameValueList params = a.encoderParameters();
  bool rate = false;
  for (const auto& kv : params)
    if (kv.first == "Bit rate") { rate = true; EXPECT_NE(kv.second.find("192"), std::string::npos); EXPECT_NE(kv.second.find("CBR"), std::string::npos); }
  EXPECT_TRUE(rate);
}

TEST(Audio, Mp2TestStream) {
  std::vector<uint8_t> es;
  if (!loadFile("es_mp2.mp2", &es)) GTEST_SKIP() << "es_mp2.mp2 missing";
  AudioEsAnalyzer a;
  std::vector<AudioFrameInfo> frames = analyze(es, es.size(), CodecId::Unknown, &a);
  EXPECT_EQ(a.codec(), CodecId::MP2);
  ASSERT_EQ(frames.size(), 167u);
  ASSERT_NE(a.lastMpegAudio(), nullptr);
  const MpegAudioHeader& h = *a.lastMpegAudio();
  EXPECT_EQ(h.version, 1);
  EXPECT_EQ(h.layer, 2);
  EXPECT_EQ(h.bitrateKbps, 192);
  EXPECT_EQ(h.sampleRate, 48000);
  EXPECT_EQ(h.mode, 3);
  EXPECT_STREQ(h.modeName(), "mono");
  EXPECT_EQ(h.channels(), 1);
  EXPECT_EQ(h.frameLength, 576);
  EXPECT_EQ(h.samplesPerFrame(), 1152);
  EXPECT_TRUE(h.protectionBit);
  EXPECT_TRUE(h.original);
  EXPECT_FALSE(h.copyright);
  EXPECT_EQ(h.emphasis, 0);
  for (const auto& f : frames) EXPECT_EQ(f.size, 576u);
  AudioEsStats st = a.stats();
  EXPECT_TRUE(st.cbr);
  EXPECT_NEAR(st.bitrateAvgKbps, 192.0, 0.01);
  EXPECT_NEAR(st.durationSec, 167.0 * 1152.0 / 48000.0, 0.001);
  EXPECT_EQ(st.bytes, 96192);
  EXPECT_EQ(a.parseErrorCount(), 0);
}

TEST(Audio, ChunkedFeedingMatchesOneShot) {
  const char* files[] = {"es_aac.aac", "es_ac3.ac3", "es_mp2.mp2"};
  int tested = 0;
  for (const char* name : files) {
    std::vector<uint8_t> es;
    if (!loadFile(name, &es)) continue;
    ++tested;
    std::vector<AudioFrameInfo> ref = analyze(es, es.size());
    ASSERT_FALSE(ref.empty());
    const size_t chunks[] = {1, 7, 188};
    for (size_t cs : chunks) {
      std::vector<AudioFrameInfo> fr = analyze(es, cs);
      ASSERT_EQ(fr.size(), ref.size()) << name << " chunk " << cs;
      for (size_t i = 0; i < fr.size(); ++i) {
        ASSERT_EQ(fr[i].offset, ref[i].offset) << name << " " << cs << " " << i;
        ASSERT_EQ(fr[i].size, ref[i].size) << name << " " << cs << " " << i;
        ASSERT_EQ(fr[i].samples, ref[i].samples);
      }
    }
  }
  if (!tested) GTEST_SKIP() << "no audio test media";
}

TEST(Audio, PtsAttachmentAndLeadingGarbage) {
  std::vector<uint8_t> es;
  if (!loadFile("es_ac3.ac3", &es)) GTEST_SKIP() << "es_ac3.ac3 missing";
  AudioEsAnalyzer a(CodecId::AC3);
  // 100 bytes of garbage, then frames; chunk boundary in the middle of frame 2
  std::vector<uint8_t> garbage(100, 0x5A);
  a.feed(garbage.data(), garbage.size(), 1000);
  size_t cut = 768 * 2 + 300;
  a.feed(es.data(), cut, 90000);
  a.feed(es.data() + cut, es.size() - cut, 180000);
  a.flush();
  const auto& frames = a.frames();
  ASSERT_EQ(frames.size(), 125u);
  EXPECT_EQ(frames[0].offset, 100);
  EXPECT_EQ(frames[0].pts, 90000);  // the chunk's pts applies to the first frame starting in it (garbage tag superseded)
  EXPECT_TRUE(frames[0].syncError);
  EXPECT_EQ(frames[1].pts, INT64_MIN);
  EXPECT_EQ(frames[2].pts, INT64_MIN);  // starts before the third chunk
  EXPECT_EQ(frames[3].pts, 180000);     // first frame starting inside the third chunk
  EXPECT_EQ(frames[4].pts, INT64_MIN);
  EXPECT_EQ(a.stats().syncLosses, 1);
  EXPECT_GE(a.parseErrorCount(), 1);
}

TEST(Audio, Eac3HandBuiltFrame) {
  std::vector<uint8_t> f = buildEac3Frame(511);  // 1024 bytes
  ASSERT_EQ(f.size(), 1024u);
  Ac3Header h;
  ASSERT_TRUE(parseAc3Header(f.data(), f.size(), &h));
  EXPECT_TRUE(h.eac3);
  EXPECT_EQ(h.bsid, 16);
  EXPECT_EQ(h.strmtyp, 0);
  EXPECT_EQ(h.substreamid, 0);
  EXPECT_EQ(h.frmsiz, 511);
  EXPECT_EQ(h.frameSizeBytes, 1024);
  EXPECT_EQ(h.fscod, 0);
  EXPECT_EQ(h.sampleRate, 48000);
  EXPECT_EQ(h.numblkscod, 3);
  EXPECT_EQ(h.numBlocks(), 6);
  EXPECT_EQ(h.acmod, 7);
  EXPECT_TRUE(h.lfeon);
  EXPECT_EQ(h.channels(), 6);
  EXPECT_EQ(h.channelsString(), "5.1");
  EXPECT_EQ(h.dialnorm, 27);
  EXPECT_EQ(h.bitrateKbps, 256);  // 1024 bytes * 8 * 48000 / 1536
  EXPECT_TRUE(h.infomdse);
  EXPECT_TRUE(h.origbs);
  EXPECT_FALSE(h.copyrightb);
  bool eac3 = false;
  EXPECT_EQ(ac3FrameSizeBytes(f.data(), f.size(), &eac3), 1024);
  EXPECT_TRUE(eac3);
  // analyzer: two frames, auto detection must pick E-AC-3
  std::vector<uint8_t> es = f;
  es.insert(es.end(), f.begin(), f.end());
  AudioEsAnalyzer a;
  std::vector<AudioFrameInfo> frames = analyze(es, 100, CodecId::Unknown, &a);
  EXPECT_EQ(a.codec(), CodecId::EAC3);
  ASSERT_EQ(frames.size(), 2u);
  EXPECT_EQ(frames[1].offset, 1024);
  EXPECT_EQ(frames[0].samples, 1536);
  EXPECT_EQ(frames[0].channels, 6);
  EXPECT_TRUE(a.stats().cbr);
  Json j = h.toJson();
  EXPECT_EQ(j["codec"].asString(), "E-AC-3");
}

TEST(Audio, LoasLatmHandBuilt) {
  std::vector<uint8_t> f1 = buildLoasFrame(true, 5);
  std::vector<uint8_t> f2 = buildLoasFrame(false, 5);
  LoasLatmInfo info;
  ASSERT_TRUE(parseLoasHeader(f1.data(), f1.size(), &info));
  EXPECT_EQ(info.audioMuxLengthBytes, int(f1.size() - 3));
  EXPECT_FALSE(info.useSameStreamMux);
  EXPECT_TRUE(info.streamMuxConfigPresent);
  EXPECT_EQ(info.audioMuxVersion, 0);
  EXPECT_TRUE(info.allStreamsSameTimeFraming);
  EXPECT_EQ(info.numSubFrames, 0);
  EXPECT_EQ(info.audioObjectType, 2);
  EXPECT_EQ(info.samplingFrequencyIndex, 3);
  EXPECT_EQ(info.sampleRate, 48000);
  EXPECT_EQ(info.channelConfiguration, 2);
  EXPECT_EQ(info.channels(), 2);
  EXPECT_EQ(info.frameLengthType, 0);
  EXPECT_EQ(info.latmBufferFullness, 0xFF);
  EXPECT_EQ(info.payloadLength, 5);
  EXPECT_TRUE(info.asc.valid);
  EXPECT_TRUE(info.asc.complete);
  EXPECT_EQ(info.asc.samplesPerFrame(), 1024);
  LoasLatmInfo info2;
  ASSERT_TRUE(parseLoasHeader(f2.data(), f2.size(), &info2));
  EXPECT_TRUE(info2.useSameStreamMux);
  EXPECT_FALSE(info2.streamMuxConfigPresent);
  EXPECT_EQ(info2.payloadLength, -1);  // no context
  // analyzer keeps the configuration across frames
  std::vector<uint8_t> es = f1;
  es.insert(es.end(), f2.begin(), f2.end());
  es.insert(es.end(), f2.begin(), f2.end());
  AudioEsAnalyzer a(CodecId::AAC_LATM);
  std::vector<AudioFrameInfo> frames = analyze(es, 3, CodecId::AAC_LATM, &a);
  ASSERT_EQ(frames.size(), 3u);
  EXPECT_EQ(frames[0].size, f1.size());
  EXPECT_EQ(frames[1].size, f2.size());
  EXPECT_EQ(frames[2].offset, int64_t(f1.size() + f2.size()));
  for (const auto& fr : frames) {
    EXPECT_EQ(fr.samples, 1024);
    EXPECT_EQ(fr.sampleRate, 48000);
    EXPECT_EQ(fr.channels, 2);
  }
  ASSERT_NE(a.latmConfig(), nullptr);
  EXPECT_EQ(a.latmConfig()->audioObjectType, 2);
  EXPECT_EQ(a.stats().channels, 2);
  EXPECT_EQ(a.parseErrorCount(), 0);
  // auto detection of LOAS
  AudioEsAnalyzer b;
  analyze(es, es.size(), CodecId::Unknown, &b);
  EXPECT_EQ(b.codec(), CodecId::AAC_LATM);
  EXPECT_EQ(b.frames().size(), 3u);
}

TEST(Audio, HeaderParsersHandBuilt) {
  // MPEG-1 layer III, 128 kbit/s, 44.1 kHz, joint stereo -> 417 bytes
  const uint8_t mp3[] = {0xFF, 0xFB, 0x90, 0x64};
  MpegAudioHeader m;
  ASSERT_TRUE(parseMpegAudioHeader(mp3, sizeof(mp3), &m));
  EXPECT_EQ(m.version, 1);
  EXPECT_EQ(m.layer, 3);
  EXPECT_EQ(m.bitrateKbps, 128);
  EXPECT_EQ(m.sampleRate, 44100);
  EXPECT_EQ(m.mode, 1);
  EXPECT_STREQ(m.modeName(), "joint stereo");
  EXPECT_EQ(m.frameLength, 417);
  EXPECT_EQ(m.samplesPerFrame(), 1152);
  EXPECT_TRUE(m.protectionBit);
  EXPECT_FALSE(parseMpegAudioHeader(mp3, 3, &m));
  // MPEG-2 layer III 24 kHz 32 kbit/s: FF F3 44 C0 -> 72*32000/24000 = 96 bytes, 576 samples
  const uint8_t mp3v2[] = {0xFF, 0xF3, 0x44, 0xC0};
  ASSERT_TRUE(parseMpegAudioHeader(mp3v2, sizeof(mp3v2), &m));
  EXPECT_EQ(m.version, 2);
  EXPECT_EQ(m.layer, 3);
  EXPECT_EQ(m.bitrateKbps, 32);
  EXPECT_EQ(m.sampleRate, 24000);
  EXPECT_EQ(m.frameLength, 96);
  EXPECT_EQ(m.samplesPerFrame(), 576);
  EXPECT_EQ(m.mode, 3);
  // reserved version bits -> invalid
  const uint8_t bad[] = {0xFF, 0xEB, 0x90, 0x64};
  EXPECT_FALSE(parseMpegAudioHeader(bad, sizeof(bad), &m));
  // ADTS with CRC (protection_absent 0) needs 9 bytes
  const uint8_t adts[] = {0xFF, 0xF0, 0x50, 0x80, 0x01, 0x3F, 0xFC, 0x12, 0x34};
  AdtsHeader ah;
  ASSERT_TRUE(parseAdtsHeader(adts, sizeof(adts), &ah));
  EXPECT_FALSE(ah.protectionAbsent);
  EXPECT_EQ(ah.headerSize(), 9);
  EXPECT_EQ(ah.crc, 0x1234);
  EXPECT_EQ(ah.profile, 1);
  EXPECT_EQ(ah.samplingFrequencyIndex, 4);
  EXPECT_EQ(ah.sampleRate, 44100);
  EXPECT_EQ(ah.channelConfiguration, 2);
  EXPECT_EQ(ah.frameLength, 9);
  EXPECT_FALSE(parseAdtsHeader(adts, 8, &ah));
  // AudioSpecificConfig: AAC LC 44.1 kHz stereo
  const uint8_t asc1[] = {0x12, 0x10};
  AudioSpecificConfig asc;
  ASSERT_TRUE(parseAudioSpecificConfig(asc1, sizeof(asc1), &asc));
  EXPECT_EQ(asc.audioObjectType, 2);
  EXPECT_EQ(asc.sampleRate, 44100);
  EXPECT_EQ(asc.channelConfiguration, 2);
  EXPECT_TRUE(asc.complete);
  EXPECT_FALSE(asc.sbrPresent);
  EXPECT_EQ(asc.bitsConsumed, 16u);
  // HE-AAC explicit hierarchical signalling: AOT 5, 22.05 kHz core, stereo, ext 44.1 kHz, AOT 2
  BitWriter bw;
  bw.u(5, 5);
  bw.u(4, 7);
  bw.u(4, 2);
  bw.u(4, 4);
  bw.u(5, 2);
  bw.u(1, 0);
  bw.u(1, 0);
  bw.u(1, 0);
  bw.byteAlign();
  std::vector<uint8_t> asc2 = bw.take();
  ASSERT_TRUE(parseAudioSpecificConfig(asc2.data(), asc2.size(), &asc));
  EXPECT_EQ(asc.audioObjectType, 2);
  EXPECT_TRUE(asc.sbrPresent);
  EXPECT_FALSE(asc.psPresent);
  EXPECT_EQ(asc.sampleRate, 22050);
  EXPECT_EQ(asc.extensionSampleRate, 44100);
  EXPECT_EQ(asc.extensionAudioObjectType, 5);
  EXPECT_TRUE(asc.complete);
  // AC-3 header from the first test frame bytes (hand copied): 48 kHz, 192 kbit/s, 1/0
  const uint8_t ac3[] = {0x0B, 0x77, 0x7A, 0x5D, 0x14, 0x40, 0x2F, 0x84, 0x2B, 0xC2};
  Ac3Header h;
  ASSERT_TRUE(parseAc3Header(ac3, sizeof(ac3), &h));
  EXPECT_EQ(h.crc1, 0x7A5D);
  EXPECT_EQ(h.bitrateKbps, 192);
  EXPECT_EQ(h.acmod, 1);
  EXPECT_EQ(h.dialnorm, 31);
  EXPECT_FALSE(parseAc3Header(ac3, 5, &h));
  const uint8_t ac3bad[] = {0x0B, 0x77, 0x00, 0x00, 0xC0, 0x40};  // fscod 3 reserved
  EXPECT_FALSE(parseAc3Header(ac3bad, sizeof(ac3bad), &h));
  EXPECT_EQ(ac3FrameSizeBytes(ac3bad, sizeof(ac3bad)), 0);
  EXPECT_EQ(aacSamplingFrequency(3), 48000);
  EXPECT_EQ(aacSamplingFrequency(13), 0);
  EXPECT_STREQ(aacAudioObjectTypeName(2), "AAC LC");
  EXPECT_EQ(aacChannelCount(7), 8);
}

TEST(Audio, ResyncAfterCorruption) {
  std::vector<uint8_t> es;
  if (!loadFile("es_mp2.mp2", &es)) GTEST_SKIP() << "es_mp2.mp2 missing";
  // destroy the sync word of frame 10 and insert garbage in the middle
  std::vector<uint8_t> bad = es;
  bad[576 * 10] = 0x00;
  bad.insert(bad.begin() + 576 * 50, 33, 0x77);
  AudioEsAnalyzer a;
  std::vector<AudioFrameInfo> frames = analyze(bad, 1000, CodecId::Unknown, &a);
  EXPECT_GE(frames.size(), 160u);
  EXPECT_LE(frames.size(), 166u);
  EXPECT_GE(a.stats().syncLosses, 2);
  EXPECT_GE(a.parseErrorCount(), 2);
  int syncErrors = 0;
  for (const auto& f : frames) syncErrors += f.syncError ? 1 : 0;
  EXPECT_GE(syncErrors, 2);
}

TEST(Audio, FuzzNeverCrashes) {
  std::mt19937 rng(4242);
  std::vector<std::vector<uint8_t>> files;
  const char* names[] = {"es_aac.aac", "es_ac3.ac3", "es_mp2.mp2"};
  for (const char* n : names) {
    std::vector<uint8_t> es;
    if (loadFile(n, &es)) files.push_back(std::move(es));
  }
  const CodecId codecs[] = {CodecId::Unknown, CodecId::AAC, CodecId::AAC_LATM, CodecId::AC3, CodecId::EAC3, CodecId::MP2, CodecId::MP3};
  for (int iter = 0; iter < 300; ++iter) {
    std::vector<uint8_t> buf;
    if (!files.empty() && (iter % 3) != 0) {
      const std::vector<uint8_t>& src = files[rng() % files.size()];
      size_t len = 1 + rng() % std::min<size_t>(src.size(), 4000);
      size_t start = rng() % (src.size() - len + 1);
      buf.assign(src.begin() + long(start), src.begin() + long(start + len));
      int flips = int(rng() % 30);
      for (int f = 0; f < flips; ++f) buf[rng() % buf.size()] = uint8_t(rng());
    } else {
      size_t len = rng() % 4000;
      buf.resize(len);
      for (auto& b : buf) {
        int r = int(rng() % 8);
        b = r < 2 ? 0xFF : (r < 3 ? 0x0B : (r < 4 ? 0x77 : (r < 5 ? 0x56 : uint8_t(rng()))));
      }
    }
    AudioEsAnalyzer a(codecs[rng() % 7]);
    size_t pos = 0;
    while (pos < buf.size()) {
      size_t n = 1 + rng() % 300;
      if (pos + n > buf.size()) n = buf.size() - pos;
      a.feed(buf.data() + pos, n, (rng() % 2) ? int64_t(pos) : INT64_MIN);
      pos += n;
    }
    a.flush();
    (void)a.stats();
    (void)a.headerJson();
    (void)a.encoderParameters();
    (void)a.summary();
  }
  // header parsers on truncated / random inputs
  const uint8_t junk[16] = {0xFF, 0xF1, 0x0B, 0x77, 0x56, 0xE0, 0xFF, 0xFB, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  for (size_t n = 0; n <= sizeof(junk); ++n) {
    AdtsHeader a; parseAdtsHeader(junk, n, &a);
    LoasLatmInfo l; parseLoasHeader(junk, n, &l);
    Ac3Header c; parseAc3Header(junk, n, &c);
    MpegAudioHeader m; parseMpegAudioHeader(junk, n, &m);
    AudioSpecificConfig s; parseAudioSpecificConfig(junk, n, &s);
    ac3FrameSizeBytes(junk, n, nullptr);
  }
  EXPECT_FALSE(parseAdtsHeader(nullptr, 0, nullptr));
  // garbage only: no frames, no crash
  std::vector<uint8_t> garbage(5000, 0x11);
  AudioEsAnalyzer g;
  analyze(garbage, 500, CodecId::Unknown, &g);
  EXPECT_TRUE(g.frames().empty());
  EXPECT_EQ(g.codec(), CodecId::Unknown);
}
