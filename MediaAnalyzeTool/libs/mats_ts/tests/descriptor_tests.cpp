#include <gtest/gtest.h>

#include "TsTestUtil.h"
#include "mats/ts/Descriptor.h"
#include "mats/ts/StreamTypes.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

TEST(Descriptor, SplitLoopAndTruncation) {
  Bytes loop = {0x0A, 0x04, 'd', 'e', 'u', 0x01, 0x05, 0x04, 'C', 'U', 'E', 'I', 0x48, 0x10};  // last one truncated
  auto list = parseDescriptors(loop.data(), loop.size());
  ASSERT_EQ(list.size(), 2u);
  EXPECT_EQ(list[0].tag, 0x0A);
  EXPECT_EQ(list[0].length(), 4);
  EXPECT_EQ(list[1].tag, 0x05);
  EXPECT_EQ(registrationOf(list), 0x43554549u);
  EXPECT_NE(findDescriptor(list, 0x0A), nullptr);
  EXPECT_EQ(findDescriptor(list, 0x48), nullptr);
}

TEST(Descriptor, ServiceDescriptorDecode) {
  Bytes d = {0x48, 0x00, 0x01, 0x04, 'M', 'A', 'T', 'S', 0x07, 'C', 'h', 'a', 'n', 'n', 'e', 'l'};
  d[1] = uint8_t(d.size() - 2);
  auto list = parseDescriptors(d.data(), d.size());
  ASSERT_EQ(list.size(), 1u);
  DescriptorContext ctx;
  ctx.table = TableContext::Dvb;
  DescriptorInfo info = decodeDescriptor(list[0], ctx);
  EXPECT_TRUE(info.known);
  EXPECT_TRUE(info.valid);
  EXPECT_EQ(info.name, "service_descriptor");
  EXPECT_EQ(info.fields["service_name"].asString(), "Channel");
  Json arr = descriptorsToJson(list, ctx);
  ASSERT_EQ(arr.size(), 1u);
  EXPECT_NE(arr.dump().find("MATS"), std::string::npos);
}

TEST(Descriptor, Iso639AndUnknown) {
  Bytes d = {0x0A, 0x04, 'f', 'r', 'a', 0x01, 0xEE, 0x02, 0xAB, 0xCD};
  auto list = parseDescriptors(d.data(), d.size());
  ASSERT_EQ(list.size(), 2u);
  DescriptorContext ctx;
  DescriptorInfo lang = decodeDescriptor(list[0], ctx);
  EXPECT_TRUE(lang.known);
  EXPECT_NE(lang.toJson().dump().find("fra"), std::string::npos);
  DescriptorInfo unk = decodeDescriptor(list[1], ctx);
  EXPECT_NE(unk.toJson().dump().find("abcd"), std::string::npos);
}

TEST(StreamTypes, ClassificationAndNames) {
  EXPECT_EQ(classifyEs(0x1B, {}).codec, "h264");
  EXPECT_EQ(classifyEs(0x24, {}).codec, "hevc");
  EXPECT_EQ(classifyEs(0x0F, {}).kind, PidKind::Audio);
  EXPECT_EQ(classifyEs(0x86, {}).kind, PidKind::SCTE35);
  Bytes sub = {0x59, 0x08, 'e', 'n', 'g', 0x10, 0x00, 0x01, 0x00, 0x01};
  EsClassification c = classifyEs(0x06, parseDescriptors(sub.data(), sub.size()));
  EXPECT_EQ(c.kind, PidKind::Subtitle);
  EXPECT_EQ(c.language, "eng");
  Bytes t2 = {0x7F, 0x04, 0x11, 0x00, 0x00, 0x00};
  EXPECT_EQ(classifyEs(0x06, parseDescriptors(t2.data(), t2.size())).kind, PidKind::T2MI);
  EXPECT_EQ(streamTypeName(0x02), "MPEG-2 video");
  EXPECT_STREQ(pidKindName(PidKind::Video), "video");
  EXPECT_TRUE(pidKindIsSection(PidKind::PMT));
  EXPECT_FALSE(pidKindIsSection(PidKind::Audio));
  EXPECT_EQ(codecDisplayName("h264"), "H.264/AVC");
}

TEST(StreamTypes, SniffPayload) {
  EsClassification c;
  Bytes adts = {0xFF, 0xF1, 0x50, 0x80, 0x01, 0x7F, 0xFC};
  EXPECT_TRUE(sniffEsPayload(adts.data(), adts.size(), &c));
  EXPECT_EQ(c.codec, "aac");
  Bytes ac3 = {0x0B, 0x77, 0x00, 0x00, 0x00, 0x40};
  EXPECT_TRUE(sniffEsPayload(ac3.data(), ac3.size(), &c));
  EXPECT_EQ(c.codec, "ac3");
  Bytes av1 = {0x12, 0x00, 0x0A, 0x0B, 0x00};
  EXPECT_TRUE(sniffEsPayload(av1.data(), av1.size(), &c));
  EXPECT_EQ(c.codec, "av1");
}
