#include <gtest/gtest.h>

#include "TestUtil.h"
#include "mats/st2110/Sdp.h"

using namespace mats;
using namespace mats::st2110;

namespace {
const char* kSdp =
    "v=0\r\n"
    "o=- 123456 11 IN IP4 172.16.20.100\r\n"
    "s=CAM 3\r\n"
    "i=Studio A camera 3\r\n"
    "t=0 0\r\n"
    "a=group:DUP primary secondary\r\n"
    "m=video 16400 RTP/AVP 96\r\n"
    "c=IN IP4 239.255.72.33/64\r\n"
    "a=source-filter: incl IN IP4 239.255.72.33 172.16.20.100\r\n"
    "a=rtpmap:96 raw/90000\r\n"
    "a=fmtp:96 sampling=YCbCr-4:2:2; width=1920; height=1080; exactframerate=30000/1001; depth=10; TCS=SDR; "
    "colorimetry=BT709; PM=2110GPM; SSN=ST2110-20:2017; TP=2110TPN; interlace; \r\n"
    "a=ts-refclk:ptp=IEEE1588-2008:08-00-11-FF-FE-21-E1-B0:127\r\n"
    "a=mediaclk:direct=0\r\n"
    "a=mid:primary\r\n"
    "m=video 16400 RTP/AVP 96\r\n"
    "c=IN IP4 239.255.73.33/64\r\n"
    "a=rtpmap:96 raw/90000\r\n"
    "a=fmtp:96 sampling=YCbCr-4:2:2; width=1920; height=1080; exactframerate=30000/1001; depth=10; TCS=SDR; "
    "colorimetry=BT709; PM=2110GPM; SSN=ST2110-20:2017; TP=2110TPN; interlace; \r\n"
    "a=mid:secondary\r\n"
    "m=audio 16402 RTP/AVP 97\r\n"
    "i=Audio 8ch\r\n"
    "c=IN IP4 239.255.72.34/64\r\n"
    "a=rtpmap:97 L24/48000/8\r\n"
    "a=fmtp:97 channel-order=SMPTE2110.(SGRP,SGRP)\r\n"
    "a=ptime:0.125\r\n"
    "m=video 16404 RTP/AVP 100\r\n"
    "c=IN IP4 239.255.72.35/64\r\n"
    "a=rtpmap:100 smpte291/90000\r\n"
    "a=fmtp:100 DID_SDID={0x61,0x02};DID_SDID={0x41,0x05};VPID_Code=133\r\n";
}  // namespace

TEST(St2110Sdp, ParseSt2110) {
  SdpSession s;
  Status st = SdpSession::parse(kSdp, &s);
  ASSERT_TRUE(st.ok()) << st.message();
  EXPECT_EQ(s.name, "CAM 3");
  EXPECT_EQ(s.originAddress, "172.16.20.100");
  ASSERT_EQ(s.media.size(), 4u);
  auto groups = s.groups("DUP");
  ASSERT_EQ(groups.size(), 1u);
  EXPECT_EQ(groups[0][1], "primary");
  EXPECT_EQ(groups[0][2], "secondary");

  const SdpMedia& v = s.media[0];
  EXPECT_EQ(protocolFromSdp(v), FlowProtocol::St2110_20);
  Endpoint d;
  ASSERT_TRUE(s.destination(v, &d));
  EXPECT_EQ(d.toString(), "239.255.72.33:16400");
  uint32_t fd = 0, fs = 0;
  ASSERT_TRUE(v.sourceFilter(&fd, &fs));
  EXPECT_EQ(ipv4ToString(fs), "172.16.20.100");
  VideoFormat f;
  ASSERT_TRUE(videoFormatFromSdp(v, &f));
  EXPECT_EQ(f.width, 1920);
  EXPECT_EQ(f.height, 1080);
  EXPECT_EQ(f.rateNum, 30000);
  EXPECT_EQ(f.rateDen, 1001);
  EXPECT_EQ(f.depth, 10);
  EXPECT_EQ(f.sampling, Sampling::YCbCr422);
  EXPECT_EQ(f.packing, Packing::GPM);
  EXPECT_EQ(f.senderType, SenderType::N);
  EXPECT_TRUE(f.interlaced);
  EXPECT_FALSE(f.segmented);
  EXPECT_EQ(f.colorimetry, "BT709");
  EXPECT_EQ(f.tcs, "SDR");
  EXPECT_EQ(f.ssn, "ST2110-20:2017");
  EXPECT_EQ(v.mid(), "primary");
  EXPECT_EQ(s.findMid("secondary"), &s.media[1]);

  AudioFormat a;
  ASSERT_TRUE(audioFormatFromSdp(s.media[2], &a));
  EXPECT_EQ(a.encoding, "L24");
  EXPECT_EQ(a.sampleRate, 48000);
  EXPECT_EQ(a.channels, 8);
  EXPECT_DOUBLE_EQ(a.ptimeMs, 0.125);
  EXPECT_EQ(a.channelOrder, "SMPTE2110.(SGRP,SGRP)");
  EXPECT_EQ(s.media[2].information, "Audio 8ch");

  auto anc = ancDidSdidFromSdp(s.media[3]);
  ASSERT_EQ(anc.size(), 2u);
  EXPECT_EQ(anc[0].first, 0x61);
  EXPECT_EQ(anc[0].second, 0x02);
  EXPECT_EQ(anc[1].first, 0x41);
  EXPECT_EQ(anc[1].second, 0x05);
  EXPECT_EQ(protocolFromSdp(s.media[3]), FlowProtocol::St2110_40);
}

TEST(St2110Sdp, RoundTrip) {
  SdpSession a;
  ASSERT_TRUE(SdpSession::parse(kSdp, &a).ok());
  std::string text = a.toString();
  SdpSession b;
  ASSERT_TRUE(SdpSession::parse(text, &b).ok());
  EXPECT_TRUE(a == b);
  EXPECT_EQ(text, b.toString());
  VideoFormat fa, fb;
  ASSERT_TRUE(videoFormatFromSdp(a.media[0], &fa));
  ASSERT_TRUE(videoFormatFromSdp(b.media[0], &fb));
  EXPECT_EQ(fa.describe(), fb.describe());

  // fmtp builder round trip
  SdpMedia m;
  m.media = "video";
  m.port = 5000;
  m.formats = {"98"};
  m.setRtpmap(98, "raw", 90000);
  m.setFmtp(98, videoFormatToFmtp(fa));
  VideoFormat fc;
  ASSERT_TRUE(videoFormatFromSdp(m, &fc));
  EXPECT_EQ(fc.width, fa.width);
  EXPECT_EQ(fc.rateNum, fa.rateNum);
  EXPECT_EQ(fc.senderType, fa.senderType);
  EXPECT_EQ(fc.interlaced, fa.interlaced);
}

TEST(St2110Sdp, GeneratedSdpParses) {
  StreamGenSpec spec = st2110test::smallSpec(1);
  spec.includeAudio = true;
  spec.includeAnc = true;
  spec.seamlessLegB = true;
  SdpSession s = generateSdp(spec);
  SdpSession p;
  ASSERT_TRUE(SdpSession::parse(s.toString(), &p).ok());
  EXPECT_TRUE(s == p);
  ASSERT_EQ(p.media.size(), 4u);
  EXPECT_EQ(p.groups("DUP").size(), 1u);
  VideoFormat f;
  ASSERT_TRUE(videoFormatFromSdp(p.media[0], &f));
  EXPECT_EQ(f.width, 320);
  EXPECT_EQ(f.senderType, SenderType::NL);
  AudioFormat a;
  ASSERT_TRUE(audioFormatFromSdp(p.media[2], &a));
  EXPECT_EQ(a.channels, 2);
  EXPECT_EQ(protocolFromSdp(p.media[3]), FlowProtocol::St2110_40);
}
