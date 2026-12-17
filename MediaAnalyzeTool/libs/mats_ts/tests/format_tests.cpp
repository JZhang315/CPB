#include <gtest/gtest.h>

#include "TsTestUtil.h"
#include "mats/ts/StreamFormat.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

TEST(StreamFormat, SyntheticTs) {
  SynthStream ss;
  Bytes ts = ss.build(0.1);
  EXPECT_EQ(detectStreamFormat(ts.data(), ts.size()), StreamFormat::TS188);
  Bytes m2ts;
  for (size_t i = 0; i + 188 <= ts.size(); i += 188) {
    m2ts.insert(m2ts.end(), 4, 0x00);
    m2ts.insert(m2ts.end(), ts.begin() + std::ptrdiff_t(i), ts.begin() + std::ptrdiff_t(i + 188));
  }
  EXPECT_EQ(detectStreamFormat(m2ts.data(), m2ts.size()), StreamFormat::TS192);
  EXPECT_EQ(tsPacketSizeFor(StreamFormat::TS204), 204);
  EXPECT_TRUE(streamFormatIsTs(StreamFormat::TS192));
  EXPECT_FALSE(streamFormatIsTs(StreamFormat::PS));
}

TEST(StreamFormat, Magic) {
  Bytes mp4 = {0, 0, 0, 0x18, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm', 0, 0, 0, 0};
  EXPECT_EQ(detectStreamFormat(mp4.data(), mp4.size()), StreamFormat::ISOBMFF);
  Bytes mkv = {0x1A, 0x45, 0xDF, 0xA3, 0x9F, 0x42, 0x86, 0x81, 0x01};
  EXPECT_EQ(detectStreamFormat(mkv.data(), mkv.size()), StreamFormat::EBML);
  Bytes riff = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'A', 'V', 'I', ' '};
  EXPECT_EQ(detectStreamFormat(riff.data(), riff.size()), StreamFormat::RIFF);
  Bytes ps = {0x00, 0x00, 0x01, 0xBA, 0x44, 0x00, 0x04, 0x00, 0x04, 0x01, 0x01, 0x89, 0xC3, 0xF8};
  EXPECT_EQ(detectStreamFormat(ps.data(), ps.size()), StreamFormat::PS);
  Bytes tiny = {1, 2, 3};
  EXPECT_EQ(detectStreamFormat(tiny.data(), tiny.size()), StreamFormat::Unknown);
  EXPECT_STREQ(streamFormatName(StreamFormat::TS188), "MPEG-TS (188)");
}

TEST(StreamFormat, TestDataFiles) {
  struct Case {
    const char* file;
    StreamFormat fmt;
  } cases[] = {{"ts_multi.ts", StreamFormat::TS188}, {"ts_hevc.ts", StreamFormat::TS188}, {"ps_mpeg2.mpg", StreamFormat::PS},
               {"es_h264.264", StreamFormat::ES_H264}, {"es_hevc.265", StreamFormat::ES_HEVC}, {"es_mpeg2.m2v", StreamFormat::ES_MPEG2V},
               {"es_aac.aac", StreamFormat::ES_AAC_ADTS}, {"es_ac3.ac3", StreamFormat::ES_AC3}, {"es_mp2.mp2", StreamFormat::ES_MPEG_AUDIO},
               {"es_av1.ivf", StreamFormat::IVF}, {"mp4_h264.mp4", StreamFormat::ISOBMFF}, {"mkv_hevc.mkv", StreamFormat::EBML},
               {"avi_mpeg4.avi", StreamFormat::RIFF}};
  int tested = 0;
  for (auto& c : cases) {
    std::string p = testdata(c.file);
    if (!fileExists(p)) continue;
    ++tested;
    EXPECT_EQ(detectStreamFormatFile(p), c.fmt) << c.file;
  }
  if (!tested) GTEST_SKIP() << "no test data";
}
