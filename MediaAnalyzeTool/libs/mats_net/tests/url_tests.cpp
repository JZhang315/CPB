#include <gtest/gtest.h>

#include "mats/net/DvbSource.h"
#include "mats/net/FfmpegSource.h"
#include "mats/net/FileSource.h"
#include "mats/net/HlsSource.h"
#include "mats/net/HttpSource.h"
#include "mats/net/InputSource.h"
#include "mats/net/NdiSource.h"
#include "mats/net/RtpSource.h"
#include "mats/net/SdiSource.h"
#include "mats/net/SrtSource.h"
#include "mats/net/UdpSource.h"
#include "mats/net/Url.h"

using namespace mats::net;

TEST(Url, UdpMulticastWithOptions) {
  ParsedUrl u;
  ASSERT_TRUE(parseUrl("udp://239.1.1.1:1234?ifaddr=192.168.1.10&buffer=8M&timeout=2000&fifo=512", &u));
  EXPECT_EQ(u.scheme, "udp");
  EXPECT_EQ(u.host, "239.1.1.1");
  EXPECT_EQ(u.port, 1234);
  EXPECT_TRUE(u.userInfo.empty());
  EXPECT_EQ(u.param("ifaddr"), "192.168.1.10");
  EXPECT_EQ(u.paramInt64("buffer", 0), 8000000);
  EXPECT_EQ(u.paramInt("timeout", 0), 2000);
  EXPECT_EQ(u.paramInt("fifo", 0), 512);
  EXPECT_TRUE(isMulticastAddress(u.host));
  EXPECT_EQ(u.hostPort(), "239.1.1.1:1234");
}

TEST(Url, SourceSpecificMulticast) {
  ParsedUrl u;
  ASSERT_TRUE(parseUrl("udp://10.0.0.5@232.1.1.1:5000", &u));
  EXPECT_EQ(u.userInfo, "10.0.0.5");
  EXPECT_EQ(u.host, "232.1.1.1");
  EXPECT_EQ(u.port, 5000);
  SourceOptions o;
  o.applyUrl(u);
  EXPECT_EQ(o.sourceAddress, "10.0.0.5");
  // VLC style empty source
  ASSERT_TRUE(parseUrl("udp://@239.0.0.1:1234", &u));
  EXPECT_TRUE(u.userInfo.empty());
  EXPECT_EQ(u.host, "239.0.0.1");
}

TEST(Url, Ipv6AndBindAny) {
  ParsedUrl u;
  ASSERT_TRUE(parseUrl("udp://[ff02::1]:1234?ifaddr=2", &u));
  EXPECT_EQ(u.host, "ff02::1");
  EXPECT_EQ(u.port, 1234);
  EXPECT_TRUE(u.isIpv6Host());
  EXPECT_TRUE(isMulticastAddress(u.host));
  EXPECT_EQ(u.hostPort(), "[ff02::1]:1234");
  ASSERT_TRUE(parseUrl("udp://:1234", &u));
  EXPECT_TRUE(u.host.empty());
  EXPECT_EQ(u.port, 1234);
  EXPECT_FALSE(parseUrl("udp://[ff02::1:1234", &u));
  EXPECT_FALSE(parseUrl("udp://1.2.3.4:99999", &u));
  EXPECT_FALSE(parseUrl("udp://1.2.3.4:abc", &u));
}

TEST(Url, SrtOptions) {
  ParsedUrl u;
  ASSERT_TRUE(parseUrl("srt://example.com:9000?mode=listener&latency=250&passphrase=secret%20key&pbkeylen=32&streamid=live/a&maxbw=10M", &u));
  SourceOptions o;
  o.applyUrl(u);
  EXPECT_EQ(o.srtMode, "listener");
  EXPECT_EQ(o.srtLatencyMs, 250);
  EXPECT_EQ(o.srtPassphrase, "secret key");
  EXPECT_EQ(o.srtPbKeyLen, 32);
  EXPECT_EQ(o.srtStreamId, "live/a");
  EXPECT_EQ(o.srtMaxBw, 10000000);
}

TEST(Url, RtpAndFileOptions) {
  ParsedUrl u;
  ASSERT_TRUE(parseUrl("rtp://239.1.1.1:5004?reorder=50&fec=0&rtp=1&mdi=0&df=80", &u));
  SourceOptions o;
  o.applyUrl(u);
  EXPECT_EQ(o.rtpReorderMs, 50);
  EXPECT_FALSE(o.rtpFecDetect);
  EXPECT_EQ(o.rtpMode, RtpMode::Force);
  EXPECT_FALSE(o.mdi);
  EXPECT_DOUBLE_EQ(o.mdiDfWarningMs, 80.0);

  ASSERT_TRUE(parseUrl("file:///data/x.ts?pace=6M&loop=1&chunk=18800&align=0&offset=376", &u));
  EXPECT_EQ(u.scheme, "file");
  EXPECT_EQ(u.path, "/data/x.ts");
  SourceOptions f;
  f.applyUrl(u);
  EXPECT_DOUBLE_EQ(f.paceBitrate, 6000000.0);
  EXPECT_TRUE(f.loop);
  EXPECT_EQ(f.chunkSize, 18800u);
  EXPECT_FALSE(f.alignTs);
  EXPECT_EQ(f.startOffset, 376u);
}

TEST(Url, PlainPathsAreFiles) {
  ParsedUrl u;
  ASSERT_TRUE(parseUrl("/tmp/a b.ts", &u));
  EXPECT_EQ(u.scheme, "file");
  EXPECT_EQ(u.path, "/tmp/a b.ts");
  ASSERT_TRUE(parseUrl("C:\\media\\x.ts", &u));
  EXPECT_EQ(u.scheme, "file");
  EXPECT_EQ(u.path, "C:\\media\\x.ts");
  ASSERT_TRUE(parseUrl("relative/dir/x.ts", &u));
  EXPECT_EQ(u.scheme, "file");
  ASSERT_TRUE(parseUrl("file:///C:/media/x.ts", &u));
  EXPECT_EQ(u.path, "C:/media/x.ts");
  EXPECT_FALSE(parseUrl("", &u));
}

TEST(Url, HttpAndDvb) {
  ParsedUrl u;
  ASSERT_TRUE(parseUrl("https://user:pw@cdn.example.com/live/master.m3u8?variant=2#frag", &u));
  EXPECT_EQ(u.scheme, "https");
  EXPECT_EQ(u.userInfo, "user:pw");
  EXPECT_EQ(u.host, "cdn.example.com");
  EXPECT_EQ(u.port, -1);
  EXPECT_EQ(u.path, "/live/master.m3u8");
  EXPECT_EQ(u.query, "variant=2");
  EXPECT_EQ(u.fragment, "frag");
  EXPECT_EQ(urlPathExtension(u.original), "m3u8");
  EXPECT_EQ(u.base(), "https://user:pw@cdn.example.com/live/master.m3u8");

  ASSERT_TRUE(parseUrl("dvb://adapter0?frontend=0&delsys=dvbt2&freq=474000000&bw=8&plp=0", &u));
  EXPECT_EQ(u.scheme, "dvb");
  EXPECT_EQ(u.host, "adapter0");
  EXPECT_EQ(u.param("delsys"), "dvbt2");
  EXPECT_EQ(u.paramInt64("freq", 0), 474000000);
  EXPECT_EQ(u.paramInt("plp", -1), 0);
}

TEST(Url, ResolveRelative) {
  EXPECT_EQ(resolveUrl("http://h/a/b/master.m3u8", "seg1.ts"), "http://h/a/b/seg1.ts");
  EXPECT_EQ(resolveUrl("http://h/a/b/master.m3u8", "../x/seg1.ts"), "http://h/a/x/seg1.ts");
  EXPECT_EQ(resolveUrl("http://h/a/b/master.m3u8", "/root/seg1.ts"), "http://h/root/seg1.ts");
  EXPECT_EQ(resolveUrl("http://h/a/b/master.m3u8", "//cdn/x.ts"), "http://cdn/x.ts");
  EXPECT_EQ(resolveUrl("http://h/a/b/master.m3u8", "https://o/x.ts"), "https://o/x.ts");
  EXPECT_EQ(resolveUrl("http://h/a/b/master.m3u8?q=1", "?tok=2"), "http://h/a/b/master.m3u8?tok=2");
  EXPECT_EQ(resolveUrl("http://h", "x.ts"), "http://h/x.ts");
  EXPECT_EQ(resolveUrl("http://h/a/./b/../c/m.m3u8", "./d.ts"), "http://h/a/c/d.ts");
  EXPECT_EQ(urlDirectory("http://h/a/b/master.m3u8?x=1"), "http://h/a/b/");
  EXPECT_EQ(urlDirectory("http://h"), "http://h/");
}

TEST(Url, EncodeDecode) {
  EXPECT_EQ(urlDecode("a%20b+c%2F"), "a b c/");
  EXPECT_EQ(urlEncode("a b/c"), "a%20b/c");
  EXPECT_EQ(urlEncode("a b/c", false), "a%20b%2Fc");
  auto q = parseQuery("A=1&b=x%20y&flag&=novalue");
  EXPECT_EQ(q["a"], "1");
  EXPECT_EQ(q["b"], "x y");
  EXPECT_EQ(q["flag"], "1");
  EXPECT_EQ(q.count(""), 0u);
}

TEST(Url, Literals) {
  EXPECT_TRUE(isIpv4Literal("192.168.0.1"));
  EXPECT_FALSE(isIpv4Literal("192.168.0"));
  EXPECT_FALSE(isIpv4Literal("example.com"));
  EXPECT_FALSE(isIpv4Literal("256.1.1.1"));
  EXPECT_TRUE(isIpv6Literal("::1"));
  EXPECT_TRUE(isIpv6Literal("[fe80::1%eth0]"));
  EXPECT_FALSE(isIpv6Literal("host:port"));
  EXPECT_FALSE(isMulticastAddress("10.0.0.1"));
  EXPECT_TRUE(isMulticastAddress("224.0.0.1"));
  EXPECT_TRUE(isMulticastAddress("239.255.255.255"));
  EXPECT_FALSE(isMulticastAddress("240.0.0.1"));
  EXPECT_TRUE(isMulticastAddress("FF3E::8000:1"));
  EXPECT_FALSE(isMulticastAddress("fe80::1"));
}

TEST(SourceFactory, SchemeDispatch) {
  EXPECT_EQ(SourceFactory::schemeOf("/tmp/x.ts"), "file");
  EXPECT_EQ(SourceFactory::schemeOf("UDP://1.2.3.4:5"), "udp");
  EXPECT_TRUE(SourceFactory::supportsScheme("srt"));
  EXPECT_TRUE(SourceFactory::supportsScheme("rtmp"));
  EXPECT_FALSE(SourceFactory::supportsScheme("gopher"));
  mats::Status st;
  auto s = SourceFactory::create("gopher://x", SourceOptions(), &st);
  EXPECT_EQ(s, nullptr);
  EXPECT_FALSE(st.ok());
  s = SourceFactory::create("udp://239.1.1.1:1234", SourceOptions(), &st);
  ASSERT_NE(s, nullptr);
  EXPECT_TRUE(st.ok());
  EXPECT_TRUE(s->isNetwork());
  s = SourceFactory::create("ndi://Camera", SourceOptions(), &st);
  ASSERT_NE(s, nullptr);
  EXPECT_FALSE(s->open().ok());
  s = SourceFactory::create("sdi://0", SourceOptions(), &st);
  ASSERT_NE(s, nullptr);
  EXPECT_FALSE(s->open().ok());
  EXPECT_FALSE(s->stats().lastError.empty());
  mats::Json info = buildInfo();
  EXPECT_TRUE(info.contains("srt"));
  EXPECT_TRUE(info.contains("openssl"));
  EXPECT_TRUE(info.contains("ffmpeg"));
}

TEST(Url, RemoveQueryParamsKeepsForeignParameters) {
  EXPECT_EQ(removeQueryParams("http://h/a.m3u8?variant=1&token=x%20y&Verify=0#frag", httpSourceOptionKeys()),
            "http://h/a.m3u8?token=x%20y");
  EXPECT_EQ(removeQueryParams("http://h/a.mpd?video=v1&audio=none&delay=4", httpSourceOptionKeys()), "http://h/a.mpd");
  EXPECT_EQ(removeQueryParams("http://user:pw@h:8080/p?a=1", {"b"}), "http://user:pw@h:8080/p?a=1");
  EXPECT_EQ(removeQueryParams("http://h/p", {"a"}), "http://h/p");
  EXPECT_EQ(removeQueryParams("/plain/path.ts", {"a"}), "/plain/path.ts");
}

TEST(SourceFactory, CreatesEveryBuiltInSourceType) {
  mats::Status st;
  struct Case {
    const char* url;
    bool (*check)(InputSource*);
  };
  const Case cases[] = {
      {"/tmp/x.ts", [](InputSource* s) { return dynamic_cast<FileSource*>(s) != nullptr; }},
      {"file:///tmp/x.mp4?type=ffmpeg", [](InputSource* s) { return dynamic_cast<FfmpegSource*>(s) != nullptr; }},
      {"udp://:5000", [](InputSource* s) { return dynamic_cast<UdpSource*>(s) != nullptr && !dynamic_cast<RtpSource*>(s); }},
      {"rtp://239.1.1.1:5000", [](InputSource* s) { return dynamic_cast<RtpSource*>(s) != nullptr; }},
      {"srt://127.0.0.1:9000?mode=listener", [](InputSource* s) { return dynamic_cast<SrtSource*>(s) != nullptr; }},
      {"http://h/live.m3u8", [](InputSource* s) { return dynamic_cast<HlsSource*>(s) != nullptr; }},
      {"http://h/progressive.ts", [](InputSource* s) { return dynamic_cast<HttpSource*>(s) != nullptr; }},
      {"https://h/x?type=hls", [](InputSource* s) { return dynamic_cast<HlsSource*>(s) != nullptr; }},
      {"rtmp://h/app/key", [](InputSource* s) { return dynamic_cast<FfmpegSource*>(s) != nullptr; }},
      {"rtsp://h/stream", [](InputSource* s) { return dynamic_cast<FfmpegSource*>(s) != nullptr; }},
      {"ffmpeg:///tmp/a.mkv", [](InputSource* s) { return dynamic_cast<FfmpegSource*>(s) != nullptr; }},
      {"dvb://adapter0?delsys=dvbt2&freq=474&bw=8&plp=1", [](InputSource* s) { return dynamic_cast<DvbSource*>(s) != nullptr; }},
      {"ndi://MACHINE%20(Cam)", [](InputSource* s) { return dynamic_cast<NdiSource*>(s) != nullptr; }},
      {"sdi://0", [](InputSource* s) { return dynamic_cast<SdiSource*>(s) != nullptr; }},
  };
  for (const Case& c : cases) {
    std::unique_ptr<InputSource> src = SourceFactory::create(c.url, SourceOptions(), &st);
    ASSERT_TRUE(src) << c.url << ": " << st.message();
    EXPECT_TRUE(st.ok()) << c.url;
    EXPECT_TRUE(c.check(src.get())) << c.url;
    EXPECT_FALSE(src->description().empty()) << c.url;
  }
}

TEST(FfmpegSource, InputUrlStripsMatsOptions) {
  FfmpegSource a("rtsp://cam.local:554/stream1?ffopts=rtsp_transport=udp&conntimeout=2000&session=abc");
  EXPECT_EQ(a.inputUrl(), "rtsp://cam.local:554/stream1?session=abc");
  EXPECT_TRUE(a.isNetwork());
  FfmpegSource b("ffmpeg:///data/clip.mkv");
  EXPECT_EQ(b.inputUrl(), "/data/clip.mkv");
  EXPECT_FALSE(b.isNetwork());
  FfmpegSource c("file:///data/clip.mp4?type=ffmpeg");
  EXPECT_EQ(c.inputUrl(), "/data/clip.mp4");
  EXPECT_FALSE(c.isNetwork());
  FfmpegSource d("ffmpeg://rist://1.2.3.4:5000?type=ffmpeg");
  EXPECT_EQ(d.inputUrl(), "rist://1.2.3.4:5000");
  EXPECT_TRUE(d.isNetwork());
}

TEST(StubSources, NdiAndSdiReportNotSupported) {
  EXPECT_FALSE(NdiSource::available());
  EXPECT_FALSE(SdiSource::available());
  NdiSource ndi("ndi://Camera");
  mats::Status s = ndi.open();
  EXPECT_FALSE(s.ok());
  EXPECT_NE(s.message().find("not supported"), std::string::npos) << s.message();
  DataChunk c;
  EXPECT_FALSE(ndi.read(&c, 10).ok());
  EXPECT_FALSE(ndi.isOpen());
  SdiSource sdi("sdi://0");
  s = sdi.open();
  EXPECT_FALSE(s.ok());
  EXPECT_NE(s.message().find("not supported"), std::string::npos) << s.message();
  EXPECT_FALSE(sdi.isLive() && sdi.isOpen());
}

TEST(DvbTuneParams, ParsesUrlAndRejectsInvalid) {
  ParsedUrl u;
  ASSERT_TRUE(parseUrl("dvb://adapter1/frontend0?delsys=dvbt2&freq=474&bw=8&plp=3&pid=0,0x11,0x1FFF", &u));
  DvbTuneParams p;
  std::string err;
  ASSERT_TRUE(DvbTuneParams::fromUrl(u, &p, &err)) << err;
  EXPECT_EQ(p.adapter, 1);
  EXPECT_EQ(p.frontend, 0);
  EXPECT_EQ(p.deliverySystem, "dvbt2");
  EXPECT_EQ(p.frequencyHz, 474000000);
  EXPECT_EQ(p.bandwidthHz, 8000000);
  EXPECT_EQ(p.plpId, 3);
  ASSERT_EQ(p.pids.size(), 3u);
  EXPECT_EQ(p.pids[1], 0x11);
  EXPECT_EQ(p.pids[2], 0x1FFF);
  EXPECT_FALSE(p.fullTs);
  EXPECT_NE(p.describe().find("DVB-T2"), std::string::npos);
  ASSERT_TRUE(parseUrl("dvb://0?delsys=dvbs2&freq=11494000&sr=22000000&pol=v", &u));
  ASSERT_TRUE(DvbTuneParams::fromUrl(u, &p, &err)) << err;
  EXPECT_EQ(p.frequencyHz, 11494000000LL);  // kHz for satellite
  EXPECT_EQ(p.symbolRate, 22000000);
  EXPECT_EQ(p.polarization, "v");
  ASSERT_TRUE(parseUrl("dvb://0?delsys=foo&freq=474", &u));
  EXPECT_FALSE(DvbTuneParams::fromUrl(u, &p, &err));
  ASSERT_TRUE(parseUrl("dvb://0?delsys=dvbt", &u));
  EXPECT_FALSE(DvbTuneParams::fromUrl(u, &p, &err));  // no frequency
  // opening a non-existent adapter fails cleanly (no hardware in CI)
  DvbSource src("dvb://adapter97?delsys=dvbt&freq=474");
  EXPECT_FALSE(src.open().ok());
  EXPECT_FALSE(src.isOpen());
}
