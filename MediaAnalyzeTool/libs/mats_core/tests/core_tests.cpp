#include <gtest/gtest.h>

#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/Crc32.h"
#include "mats/core/Event.h"
#include "mats/core/Frame.h"
#include "mats/core/Json.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/core/Xml.h"

using namespace mats;

TEST(BitReader, BasicAndExpGolomb) {
  // bits: 1010 1100 | 0001 1010 | ...
  const uint8_t d[] = {0xAC, 0x1A, 0xFF, 0x00};
  BitReader br(d, sizeof(d));
  EXPECT_EQ(br.u(4), 0xAu);
  EXPECT_EQ(br.u(4), 0xCu);
  EXPECT_EQ(br.peek(8), 0x1Au);
  EXPECT_EQ(br.u(8), 0x1Au);
  EXPECT_EQ(br.bitsLeft(), 16u);
  br.skip(8);
  EXPECT_EQ(br.u(8), 0u);
  EXPECT_TRUE(br.eof());
  EXPECT_FALSE(br.overrun());
  br.u(1);
  EXPECT_TRUE(br.overrun());

  // ue(v): codeNum 0 -> "1", 1 -> "010", 2 -> "011", 3 -> "00100"
  BitWriter bw;
  bw.ue(0); bw.ue(1); bw.ue(2); bw.ue(3); bw.ue(100); bw.se(-5); bw.se(7); bw.byteAlign();
  std::vector<uint8_t> enc = bw.take();
  BitReader r(enc);
  EXPECT_EQ(r.ue(), 0u);
  EXPECT_EQ(r.ue(), 1u);
  EXPECT_EQ(r.ue(), 2u);
  EXPECT_EQ(r.ue(), 3u);
  EXPECT_EQ(r.ue(), 100u);
  EXPECT_EQ(r.se(), -5);
  EXPECT_EQ(r.se(), 7);
}

TEST(BitReader, EmulationPrevention) {
  const uint8_t nal[] = {0x00, 0x00, 0x03, 0x01, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x03, 0xAB, 0x00, 0x00, 0x03, 0x04};
  std::vector<uint8_t> out = removeEmulationPrevention(nal, sizeof(nal));
  const uint8_t expect[] = {0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x03, 0xAB, 0x00, 0x00, 0x03, 0x04};
  ASSERT_EQ(out.size(), sizeof(expect));
  EXPECT_EQ(0, memcmp(out.data(), expect, sizeof(expect)));
}

TEST(Crc32, Mpeg2KnownVector) {
  // A minimal valid PAT section with correct CRC (verified against an independent implementation)
  const uint8_t pat[] = {0x00, 0xB0, 0x0D, 0x00, 0x01, 0xC1, 0x00, 0x00, 0x00, 0x01, 0xE0, 0x20, 0xA2, 0xC3, 0x29, 0x41};
  // PAT emitted by ffmpeg's mpegts muxer (two programs)
  const uint8_t realPat[] = {0x00, 0xb0, 0x11, 0x00, 0x01, 0xc1, 0x00, 0x00, 0x00, 0x01, 0xf0, 0x00,
                             0x00, 0x02, 0xf0, 0x01, 0x20, 0x82, 0x7a, 0x4d};
  EXPECT_TRUE(verifySectionCrc(realPat, sizeof(realPat)));
  EXPECT_TRUE(verifySectionCrc(pat, sizeof(pat)));
  uint8_t bad[sizeof(pat)];
  memcpy(bad, pat, sizeof(pat));
  bad[5] ^= 0x02;  // flip version
  EXPECT_FALSE(verifySectionCrc(bad, sizeof(bad)));
  // IEEE: "123456789" -> 0xCBF43926
  EXPECT_EQ(crc32Ieee(reinterpret_cast<const uint8_t*>("123456789"), 9), 0xCBF43926u);
}

TEST(Json, RoundTrip) {
  std::string err;
  Json j = Json::parse(R"({"a": 1, "b": [true, null, "xé\n"], "c": {"d": -2.5e3}, "e": "" })", &err);
  ASSERT_TRUE(err.empty()) << err;
  EXPECT_EQ(j["a"].asInt(), 1);
  EXPECT_TRUE(j["b"][0].asBool());
  EXPECT_TRUE(j["b"][1].isNull());
  EXPECT_EQ(j["b"][2].asString(), "x\xC3\xA9\n");
  EXPECT_DOUBLE_EQ(j["c"]["d"].asDouble(), -2500.0);
  EXPECT_EQ(j.get("zz", 42), 42);
  std::string s = j.dump();
  Json j2 = Json::parse(s, &err);
  ASSERT_TRUE(err.empty()) << err;
  EXPECT_EQ(j, j2);
  EXPECT_EQ(Json(3.25).dump(), "3.25");
  EXPECT_EQ(Json(7).dump(), "7");
  Json bad = Json::parse("{\"a\":}", &err);
  EXPECT_FALSE(err.empty());
}

TEST(Xml, Parse) {
  XmlDocument doc;
  std::string err;
  ASSERT_TRUE(doc.parse(R"(<?xml version="1.0"?><!-- c --><MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" mediaPresentationDuration="PT10S">
    <Period id="1"><AdaptationSet mimeType="video/mp4"><Representation id="v1" bandwidth="1000000"/><Representation id="v2" bandwidth="2000000"/></AdaptationSet>
    <Title>A &amp; B</Title></Period></MPD>)", &err)) << err;
  EXPECT_EQ(doc.root().name, "MPD");
  EXPECT_EQ(doc.root().attr("type", ""), "static");
  const XmlNode* period = doc.root().child("Period");
  ASSERT_NE(period, nullptr);
  EXPECT_EQ(period->child("AdaptationSet")->childrenNamed("Representation").size(), 2u);
  EXPECT_EQ(period->child("Title")->text, "A & B");
}

TEST(Time, WrapAware) {
  EXPECT_EQ(ptsDiff(10, kPtsWrap - 10), 20);
  EXPECT_EQ(ptsDiff(kPtsWrap - 10, 10), -20);
  EXPECT_EQ(pcrDiff(100, kPcrWrap - 200), 300);
  EXPECT_EQ(ptsToString(90000 * 3661 + 45000), "01:01:01.500");
  const uint8_t mjd[] = {0xC0, 0x79, 0x12, 0x45, 0x00};  // MJD 49273 = 1993-10-13, 12:45:00
  EXPECT_EQ(mjdUtcToString(mjd), "1993-10-13 12:45:00");
}

// Pre-1970 / corrupt times must format deterministically. MSVC's gmtime_s rejects negative time_t and
// strftime on the resulting tm aborted the process (0xC0000409) on mutated EIT sections.
TEST(Time, UtcFormattingIsTotal) {
  EXPECT_EQ(formatUtcSeconds(0), "1970-01-01 00:00:00");
  EXPECT_EQ(formatUtcSeconds(-1), "1969-12-31 23:59:59");
  EXPECT_EQ(formatUtcSeconds(951782400), "2000-02-29 00:00:00");      // leap day
  EXPECT_EQ(formatUtcSeconds(4102444799LL), "2099-12-31 23:59:59");
  const uint8_t mjd0[] = {0x00, 0x00, 0x00, 0x00, 0x00};  // MJD 0 = 1858-11-17
  EXPECT_EQ(mjdUtcToString(mjd0), "1858-11-17 00:00:00");
  const uint8_t mjdMax[] = {0xFF, 0xFF, 0x23, 0x59, 0x59};  // MJD 65535 = 2038-04-22
  EXPECT_EQ(mjdUtcToString(mjdMax), "2038-04-22 23:59:59");
  EXPECT_EQ(formatIso8601(-2000000000LL, false, true), "1969-12-31T23:59:58Z");
}

TEST(Strings, Helpers) {
  EXPECT_EQ(humanBitrate(1500000), "1.500 Mbit/s");
  EXPECT_EQ(formatHms(3661.5), "01:01:01.500");
  EXPECT_EQ(csvEscape("a,b"), "\"a,b\"");
  EXPECT_EQ(trim("  x "), "x");
  EXPECT_EQ(fourcc(0x61766331), "avc1");
  const uint8_t dvb[] = {0x05, 'A', 0xE9, 0x8A, 'b'};  // latin-9 with CR/LF control
  EXPECT_EQ(dvbTextToUtf8(dvb, sizeof(dvb)), "A\xC3\xA9\nb");
  const uint8_t iso[] = {'C', 0xC2, 'e', 's', 'a', 'r'};  // ISO 6937 acute accent on e
  EXPECT_EQ(dvbTextToUtf8(iso, sizeof(iso)), "C\xC3\xA9sar");
}

TEST(Frame, SampleAccess) {
  VideoFrame f;
  f.allocate(4, 2, PixelFormat::YUV420P10);
  EXPECT_EQ(f.planeWidth(1), 2);
  EXPECT_EQ(f.planeHeight(1), 1);
  f.setSample(0, 3, 1, 1000);
  f.setSample(1, 2, 0, 512);
  EXPECT_EQ(f.sample(0, 3, 1), 1000);
  EXPECT_EQ(f.sample(1, 3, 1), 512);  // chroma shared by 2x2 block
  EXPECT_EQ(rawFrameSize(PixelFormat::YUV420P, 1920, 1080), size_t(1920 * 1080 * 3 / 2));
  EXPECT_EQ(rawFrameSize(PixelFormat::NV12, 1920, 1080), size_t(1920 * 1080 * 3 / 2));
  EXPECT_EQ(pixelFormatFromName("I420"), PixelFormat::YUV420P);
  EXPECT_EQ(pixelFormatFromName("yuv420p10le"), PixelFormat::YUV420P10);
}

TEST(Event, BusAndRecorder) {
  EventBus bus;
  EventRecorder rec;
  int n = 0;
  bus.addListener([&](const Event& e) { ++n; rec.onEvent(e); });
  EventEmitter em(&bus, "test", "ETR290.P1");
  em.emit(Severity::Error, "CC_error", "continuity error", 0x100);
  EXPECT_EQ(n, 1);
  EXPECT_EQ(rec.countByCode("CC_error"), 1u);
  EXPECT_EQ(rec.events()[0].pid, 0x100);
  EXPECT_EQ(rec.events()[0].toJson()["category"].asString(), "ETR290.P1");
}
