// HttpClient / HttpSource / HlsPlaylist / HlsSource tests against an in-process HTTP/1.1 server on 127.0.0.1.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../src/NetUtil.h"
#include "TestHttpServer.h"
#include "mats/core/Event.h"
#include "mats/core/FileUtil.h"
#include "mats/core/Platform.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/net/HlsPlaylist.h"
#include "mats/net/HlsSource.h"
#include "mats/net/HttpClient.h"
#include "mats/net/HttpSource.h"
#include "mats/net/NetworkMonitor.h"

using namespace mats::net;
using mats::net::test::TestHttpServer;

namespace {

const char* kTs = MATS_TESTDATA_DIR "/ts_multi.ts";

std::string pattern(size_t n, uint8_t seed = 0) {
  std::string s(n, '\0');
  for (size_t i = 0; i < n; ++i) s[i] = char(uint8_t((i * 7 + seed) & 0xFF));
  return s;
}

// TS payload: real packets from testdata when available, else synthetic sync-aligned packets.
std::string tsSegment(int index, int packets) {
  static std::vector<uint8_t> file;
  static bool loaded = false;
  if (!loaded) {
    loaded = true;
    if (mats::fileExists(kTs)) mats::readFile(kTs, &file, 188ull * 8000);
  }
  std::string out;
  size_t start = size_t(index) * size_t(packets) * 188;
  if (file.size() >= start + size_t(packets) * 188) {
    out.assign(reinterpret_cast<const char*>(file.data()) + start, size_t(packets) * 188);
    return out;
  }
  out.resize(size_t(packets) * 188, char(0xFF));
  for (int i = 0; i < packets; ++i) {
    char* p = &out[size_t(i) * 188];
    p[0] = 0x47;
    p[1] = 0x01;
    p[2] = 0x00;
    p[3] = char(0x10 | (i & 0x0F));
  }
  return out;
}

struct Fixture : public ::testing::Test {
  TestHttpServer server;
  void SetUp() override { ASSERT_TRUE(server.start()); }
  void TearDown() override { server.stop(); }
};

}  // namespace

// ================================================================ HttpClient

TEST_F(Fixture, HttpClientFetchContentLength) {
  TestHttpServer::Route r;
  r.body = pattern(50000);
  server.addRoute("/plain.bin", r);
  HttpClient client;
  HttpResponse resp;
  mats::Status s = client.fetch(client.makeRequest(server.url("/plain.bin")), &resp);
  ASSERT_TRUE(s.ok()) << s.message();
  EXPECT_EQ(resp.status, 200);
  EXPECT_EQ(resp.contentLength(), 50000);
  EXPECT_EQ(resp.contentType(), "application/octet-stream");
  EXPECT_EQ(resp.header("server"), "mats-test");
  ASSERT_EQ(resp.body.size(), 50000u);
  EXPECT_EQ(std::memcmp(resp.body.data(), r.body.data(), 50000), 0);
  EXPECT_EQ(resp.finalUrl, server.url("/plain.bin"));
  EXPECT_EQ(resp.redirects, 0);
  // streaming through HttpStream in small pieces
  HttpStream stream;
  HttpResponse hdr;
  ASSERT_TRUE(stream.open(client.makeRequest(server.url("/plain.bin")), &hdr).ok());
  std::vector<uint8_t> all;
  uint8_t buf[7000];
  while (!stream.eof()) {
    int n = stream.read(buf, sizeof(buf), 2000);
    ASSERT_GE(n, 0) << stream.lastError();
    if (n == 0) break;
    all.insert(all.end(), buf, buf + n);
  }
  EXPECT_EQ(all.size(), 50000u);
  EXPECT_EQ(stream.bodyBytesRead(), 50000);
}

TEST_F(Fixture, HttpClientFetchChunked) {
  TestHttpServer::Route r;
  r.body = pattern(30000, 3);
  r.chunked = true;
  r.contentType = "video/mp2t";
  server.addRoute("/chunked.bin", r);
  HttpClient client;
  HttpResponse resp;
  mats::Status s = client.fetch(client.makeRequest(server.url("/chunked.bin")), &resp);
  ASSERT_TRUE(s.ok()) << s.message();
  EXPECT_EQ(resp.status, 200);
  EXPECT_EQ(resp.header("transfer-encoding"), "chunked");
  EXPECT_EQ(resp.contentLength(), -1);
  ASSERT_EQ(resp.body.size(), 30000u);
  EXPECT_EQ(std::memcmp(resp.body.data(), r.body.data(), 30000), 0);
  EXPECT_EQ(contentHintFromMime(resp.contentType(), resp.finalUrl), int(ContentHint::TS));
}

TEST_F(Fixture, HttpClientRedirectAndStatus) {
  TestHttpServer::Route target;
  target.body = "hello";
  target.contentType = "text/plain";
  server.addRoute("/target.txt", target);
  TestHttpServer::Route redir;
  redir.status = 302;
  redir.location = "/target.txt";  // relative Location
  server.addRoute("/redirect", redir);
  HttpClient client;
  std::string text;
  HttpResponse resp;
  mats::Status s = client.getText(server.url("/redirect"), &text, &resp);
  ASSERT_TRUE(s.ok()) << s.message();
  EXPECT_EQ(text, "hello");
  EXPECT_EQ(resp.redirects, 1);
  EXPECT_EQ(resp.finalUrl, server.url("/target.txt"));
  EXPECT_EQ(server.requests("/redirect"), 1);
  EXPECT_EQ(server.requests("/target.txt"), 1);
  // redirect limit
  HttpRequest limited = client.makeRequest(server.url("/redirect"));
  limited.maxRedirects = 0;
  EXPECT_FALSE(client.fetch(limited, &resp).ok());
  // 404 is not a transport error
  s = client.fetch(client.makeRequest(server.url("/missing")), &resp);
  EXPECT_TRUE(s.ok());
  EXPECT_EQ(resp.status, 404);
  EXPECT_FALSE(resp.isSuccess());
  EXPECT_FALSE(client.getText(server.url("/missing"), &text).ok());
  // HEAD has no body
  HttpRequest head = client.makeRequest(server.url("/target.txt"));
  head.method = "HEAD";
  ASSERT_TRUE(client.fetch(head, &resp).ok());
  EXPECT_EQ(resp.status, 200);
  EXPECT_TRUE(resp.body.empty());
  EXPECT_EQ(resp.contentLength(), 5);
}

TEST_F(Fixture, HttpClientRangeRequest) {
  TestHttpServer::Route r;
  r.body = pattern(100000, 9);
  r.supportsRange = true;
  server.addRoute("/range.bin", r);
  HttpClient client;
  HttpRequest req = client.makeRequest(server.url("/range.bin"));
  req.rangeStart = 1000;
  req.rangeEnd = 1999;
  HttpResponse resp;
  ASSERT_TRUE(client.fetch(req, &resp).ok());
  EXPECT_EQ(resp.status, 206);
  ASSERT_EQ(resp.body.size(), 1000u);
  EXPECT_EQ(std::memcmp(resp.body.data(), r.body.data() + 1000, 1000), 0);
  EXPECT_EQ(resp.header("content-range"), "bytes 1000-1999/100000");
  // open ended range
  req.rangeStart = 99000;
  req.rangeEnd = -1;
  ASSERT_TRUE(client.fetch(req, &resp).ok());
  EXPECT_EQ(resp.status, 206);
  EXPECT_EQ(resp.body.size(), 1000u);
}

TEST_F(Fixture, HttpClientReadTimeout) {
  TestHttpServer::Route slow;
  slow.noResponse = true;
  slow.delayMs = 2000;
  server.addRoute("/slow", slow);
  HttpClient client;
  HttpRequest req = client.makeRequest(server.url("/slow"));
  req.readTimeoutMs = 300;
  req.connectTimeoutMs = 1000;
  HttpResponse resp;
  mats::Stopwatch sw;
  mats::Status s = client.fetch(req, &resp);
  double elapsed = sw.elapsedSec();
  EXPECT_FALSE(s.ok());
  EXPECT_LT(elapsed, 1.5);
  EXPECT_NE(s.message().find("timeout"), std::string::npos) << s.message();
  // connection refused is reported, not hung
  HttpRequest refused = client.makeRequest("http://127.0.0.1:1/x");
  refused.connectTimeoutMs = 1000;
  sw.reset();
  EXPECT_FALSE(client.fetch(refused, &resp).ok());
  EXPECT_LT(sw.elapsedSec(), 2.0);
}

TEST(HttpClientTls, AvailabilityIsReported) {
  HttpClient client;
  HttpResponse resp;
  HttpRequest req = client.makeRequest("https://127.0.0.1:1/");
  req.connectTimeoutMs = 500;
  mats::Status s = client.fetch(req, &resp);
  EXPECT_FALSE(s.ok());
  if (!HttpClient::tlsAvailable()) {
    EXPECT_NE(s.message().find("HTTPS not available"), std::string::npos) << s.message();
    EXPECT_TRUE(HttpClient::tlsLibraryVersion().empty());
  } else {
    EXPECT_FALSE(HttpClient::tlsLibraryVersion().empty());
  }
  EXPECT_EQ(contentHintFromMime("video/mp4; codecs=\"avc1\"", ""), int(ContentHint::FMP4));
  EXPECT_EQ(contentHintFromMime("", "http://h/a/seg.m4s?x=1"), int(ContentHint::FMP4));
  EXPECT_EQ(contentHintFromMime("application/octet-stream", "http://h/a/seg.ts"), int(ContentHint::TS));
  EXPECT_EQ(contentHintFromMime("text/plain", "http://h/a/x.txt"), int(ContentHint::Unknown));
}

// ================================================================ HlsPlaylist

TEST(HlsPlaylist, ParseMaster) {
  const char* text =
      "#EXTM3U\n"
      "#EXT-X-VERSION:6\n"
      "#EXT-X-INDEPENDENT-SEGMENTS\n"
      "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aac\",NAME=\"English, US\",LANGUAGE=\"en\",DEFAULT=YES,AUTOSELECT=YES,"
      "CHANNELS=\"2\",URI=\"audio/en/index.m3u8\"\n"
      "#EXT-X-STREAM-INF:BANDWIDTH=1280000,AVERAGE-BANDWIDTH=1000000,CODECS=\"avc1.64001f,mp4a.40.2\","
      "RESOLUTION=1280x720,FRAME-RATE=25.000,AUDIO=\"aac\"\r\n"
      "v720/index.m3u8\r\n"
      "#EXT-X-STREAM-INF:BANDWIDTH=2560000,RESOLUTION=1920x1080,FRAME-RATE=50,CODECS=\"avc1.640028,mp4a.40.2\",AUDIO=\"aac\"\n"
      "https://cdn.example.com/v1080/index.m3u8\n"
      "# a comment\n"
      "#EXT-X-STREAM-INF:BANDWIDTH=640000,RESOLUTION=640x360\n"
      "v360/index.m3u8\n"
      "#EXT-X-I-FRAME-STREAM-INF:BANDWIDTH=200000,CODECS=\"avc1.64001f\",RESOLUTION=1280x720,URI=\"iframe/index.m3u8\"\n"
      "#EXT-X-SESSION-DATA:DATA-ID=\"com.example.title\",VALUE=\"Test\"\n";
  HlsPlaylist pl;
  std::string err;
  ASSERT_TRUE(HlsPlaylist::parse(text, "http://h/live/master.m3u8", &pl, &err)) << err;
  EXPECT_TRUE(pl.isMaster);
  EXPECT_EQ(pl.version, 6);
  EXPECT_TRUE(pl.independentSegments);
  ASSERT_EQ(pl.variants.size(), 4u);
  EXPECT_EQ(pl.variants[0].uri, "http://h/live/v720/index.m3u8");
  EXPECT_EQ(pl.variants[0].bandwidth, 1280000);
  EXPECT_EQ(pl.variants[0].averageBandwidth, 1000000);
  EXPECT_EQ(pl.variants[0].codecs, "avc1.64001f,mp4a.40.2");
  EXPECT_EQ(pl.variants[0].width, 1280);
  EXPECT_EQ(pl.variants[0].height, 720);
  EXPECT_DOUBLE_EQ(pl.variants[0].frameRate, 25.0);
  EXPECT_EQ(pl.variants[0].audioGroup, "aac");
  EXPECT_EQ(pl.variants[1].uri, "https://cdn.example.com/v1080/index.m3u8");
  EXPECT_DOUBLE_EQ(pl.variants[1].frameRate, 50.0);
  EXPECT_EQ(pl.variants[2].bandwidth, 640000);
  EXPECT_TRUE(pl.variants[3].iFrameOnly);
  EXPECT_EQ(pl.variants[3].uri, "http://h/live/iframe/index.m3u8");
  ASSERT_EQ(pl.renditions.size(), 1u);
  EXPECT_EQ(pl.renditions[0].type, "AUDIO");
  EXPECT_EQ(pl.renditions[0].groupId, "aac");
  EXPECT_EQ(pl.renditions[0].name, "English, US");
  EXPECT_EQ(pl.renditions[0].language, "en");
  EXPECT_TRUE(pl.renditions[0].isDefault);
  EXPECT_TRUE(pl.renditions[0].autoselect);
  EXPECT_EQ(pl.renditions[0].channels, "2");
  EXPECT_EQ(pl.renditions[0].uri, "http://h/live/audio/en/index.m3u8");
  ASSERT_EQ(pl.sessionData.size(), 1u);
  EXPECT_EQ(pl.selectVariant(0), 1);         // highest
  EXPECT_EQ(pl.selectVariant(1500000), 0);   // capped
  EXPECT_EQ(pl.selectVariant(100000), 2);    // nothing fits -> lowest (I-frame variant ignored)
  EXPECT_FALSE(HlsPlaylist::parse("not a playlist", "", &pl, &err));
  EXPECT_FALSE(err.empty());
}

TEST(HlsPlaylist, ParseMedia) {
  const char* text =
      "\xEF\xBB\xBF#EXTM3U\r\n"
      "#EXT-X-VERSION:7\r\n"
      "#EXT-X-TARGETDURATION:6\r\n"
      "#EXT-X-MEDIA-SEQUENCE:100\r\n"
      "#EXT-X-DISCONTINUITY-SEQUENCE:3\r\n"
      "#EXT-X-PLAYLIST-TYPE:VOD\r\n"
      "#EXT-X-MAP:URI=\"init.mp4\",BYTERANGE=\"720@0\"\r\n"
      "#EXT-X-PROGRAM-DATE-TIME:2024-05-01T10:00:00.000Z\r\n"
      "#EXTINF:6.006,Segment one\r\n"
      "#EXT-X-BYTERANGE:1000@0\r\n"
      "main.mp4\r\n"
      "#EXTINF:5.994,\r\n"
      "#EXT-X-BYTERANGE:2000\r\n"
      "main.mp4\r\n"
      "#EXT-X-DISCONTINUITY\r\n"
      "#EXT-X-KEY:METHOD=AES-128,URI=\"https://keys.example.com/k1\",IV=0x0123456789abcdef0123456789abcdef\r\n"
      "#EXTINF:6,\r\n"
      "#EXT-X-BYTERANGE:500@5000\r\n"
      "main.mp4\r\n"
      "#EXT-X-KEY:METHOD=NONE\r\n"
      "#EXT-X-GAP\r\n"
      "#EXT-X-BITRATE:1200\r\n"
      "#EXTINF:6,\r\n"
      "../other/seg.ts\r\n"
      "#EXT-X-SERVER-CONTROL:CAN-BLOCK-RELOAD=YES,PART-HOLD-BACK=1.0\r\n"
      "#EXT-X-PART-INF:PART-TARGET=0.5\r\n"
      "#EXT-X-PART:DURATION=0.5,URI=\"part1.m4s\"\r\n"
      "#EXT-X-FOO:bar\r\n"
      "#EXT-X-ENDLIST\r\n";
  HlsPlaylist pl;
  std::string err;
  ASSERT_TRUE(HlsPlaylist::parse(text, "http://h/vod/index.m3u8", &pl, &err)) << err;
  EXPECT_FALSE(pl.isMaster);
  EXPECT_EQ(pl.version, 7);
  EXPECT_DOUBLE_EQ(pl.targetDuration, 6.0);
  EXPECT_EQ(pl.mediaSequence, 100);
  EXPECT_EQ(pl.discontinuitySequence, 3);
  EXPECT_EQ(pl.playlistType, "VOD");
  EXPECT_TRUE(pl.endList);
  EXPECT_TRUE(pl.hasEncryption);
  EXPECT_TRUE(pl.lowLatency);
  EXPECT_EQ(pl.partCount, 1);
  EXPECT_DOUBLE_EQ(pl.partTargetDuration, 0.5);
  ASSERT_EQ(pl.unknownTags.size(), 1u);
  EXPECT_EQ(pl.unknownTags[0], "EXT-X-FOO");
  ASSERT_EQ(pl.segments.size(), 4u);
  const HlsSegment& s0 = pl.segments[0];
  EXPECT_EQ(s0.uri, "http://h/vod/main.mp4");
  EXPECT_DOUBLE_EQ(s0.duration, 6.006);
  EXPECT_EQ(s0.title, "Segment one");
  EXPECT_EQ(s0.byteRangeLength, 1000);
  EXPECT_EQ(s0.byteRangeOffset, 0);
  EXPECT_EQ(s0.mapUri, "http://h/vod/init.mp4");
  EXPECT_EQ(s0.mapByteRangeLength, 720);
  EXPECT_EQ(s0.mapByteRangeOffset, 0);
  EXPECT_EQ(s0.programDateTime, "2024-05-01T10:00:00.000Z");
  EXPECT_EQ(s0.mediaSequence, 100);
  EXPECT_EQ(s0.discontinuitySequence, 3);
  EXPECT_FALSE(s0.discontinuity);
  EXPECT_FALSE(s0.encrypted);
  const HlsSegment& s1 = pl.segments[1];
  EXPECT_EQ(s1.byteRangeLength, 2000);
  EXPECT_EQ(s1.byteRangeOffset, 1000);  // continuation
  EXPECT_EQ(s1.mediaSequence, 101);
  EXPECT_TRUE(s1.programDateTime.empty());
  const HlsSegment& s2 = pl.segments[2];
  EXPECT_TRUE(s2.discontinuity);
  EXPECT_EQ(s2.discontinuitySequence, 4);
  EXPECT_TRUE(s2.encrypted);
  EXPECT_EQ(s2.key.method, "AES-128");
  EXPECT_EQ(s2.key.uri, "https://keys.example.com/k1");
  EXPECT_EQ(s2.key.iv, "0x0123456789abcdef0123456789abcdef");
  EXPECT_EQ(s2.byteRangeOffset, 5000);
  EXPECT_EQ(s2.byteRangeLength, 500);
  const HlsSegment& s3 = pl.segments[3];
  EXPECT_FALSE(s3.encrypted);
  EXPECT_TRUE(s3.gap);
  EXPECT_EQ(s3.bitrate, 1200);
  EXPECT_EQ(s3.uri, "http://h/other/seg.ts");
  EXPECT_EQ(s3.byteRangeLength, -1);
  EXPECT_EQ(s3.mediaSequence, 103);
  EXPECT_NEAR(pl.totalDuration(), 24.0, 1e-9);
  EXPECT_EQ(pl.lastMediaSequence(), 103);
  EXPECT_EQ(pl.findBySequence(102), &pl.segments[2]);
  EXPECT_EQ(pl.findBySequence(99), nullptr);
  EXPECT_EQ(pl.findBySequence(104), nullptr);
  EXPECT_EQ(pl.selectVariant(0), -1);

  auto a = HlsPlaylist::parseAttributes("A=1,B=\"x,y\",C=NO, D=\"q\"");
  EXPECT_EQ(a["A"], "1");
  EXPECT_EQ(a["B"], "x,y");
  EXPECT_EQ(a["C"], "NO");
  EXPECT_EQ(a["D"], "q");
  EXPECT_EQ(a.size(), 4u);
}

// ================================================================ HlsSource end-to-end

namespace {
std::string mediaPlaylistTs(const std::string& prefix, int firstSeq, int count, double dur, bool endList,
                            const std::vector<size_t>* sizesOut = nullptr) {
  (void)sizesOut;
  std::string p = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:" + std::to_string(int(dur + 0.5)) +
                  "\n#EXT-X-MEDIA-SEQUENCE:" + std::to_string(firstSeq) + "\n";
  for (int i = 0; i < count; ++i) {
    p += mats::strf("#EXTINF:%.3f,\n", dur);
    p += prefix + "s" + std::to_string(firstSeq + i) + ".ts\n";
  }
  if (endList) p += "#EXT-X-ENDLIST\n";
  return p;
}

// Reads until eof or the hard deadline; returns delivered chunks.
std::vector<DataChunk> drain(InputSource& src, double maxSec, int perReadMs = 200) {
  std::vector<DataChunk> out;
  mats::Stopwatch sw;
  while (!src.eof() && sw.elapsedSec() < maxSec) {
    DataChunk c;
    mats::Status s = src.read(&c, perReadMs);
    if (!s.ok()) break;
    if (!c.data.empty()) out.push_back(std::move(c));
  }
  return out;
}
}  // namespace

TEST_F(Fixture, HlsSourceMasterVariantSegmentsInOrder) {
  TestHttpServer::Route master;
  master.contentType = "application/vnd.apple.mpegurl";
  master.body =
      "#EXTM3U\n#EXT-X-VERSION:3\n"
      "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"en\",DEFAULT=YES,URI=\"audio.m3u8\"\n"
      "#EXT-X-STREAM-INF:BANDWIDTH=500000,RESOLUTION=640x360,AUDIO=\"a\"\nlow/index.m3u8\n"
      "#EXT-X-STREAM-INF:BANDWIDTH=2000000,RESOLUTION=1280x720,AUDIO=\"a\"\nhigh/index.m3u8\n";
  server.addRoute("/hls/master.m3u8", master);
  TestHttpServer::Route high;
  high.contentType = "application/vnd.apple.mpegurl";
  high.body = mediaPlaylistTs("", 0, 4, 4.0, true);
  server.addRoute("/hls/high/index.m3u8", high);
  TestHttpServer::Route low;
  low.contentType = "application/vnd.apple.mpegurl";
  low.body = mediaPlaylistTs("", 0, 1, 4.0, true);
  server.addRoute("/hls/low/index.m3u8", low);
  std::vector<size_t> sizes;
  for (int i = 0; i < 4; ++i) {
    TestHttpServer::Route seg;
    seg.contentType = "video/mp2t";
    seg.body = tsSegment(i, 1000 + 100 * i);
    sizes.push_back(seg.body.size());
    server.addRoute("/hls/high/s" + std::to_string(i) + ".ts", seg);
  }
  TestHttpServer::Route seg0;
  seg0.body = tsSegment(0, 50);
  server.addRoute("/hls/low/s0.ts", seg0);

  mats::EventRecorder events;
  SourceOptions o;
  o.eventSink = &events;
  o.chunkSize = 7 * 188 * 10;  // 13160: forces several chunks per segment
  HlsSource src(server.url("/hls/master.m3u8"), o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  EXPECT_EQ(src.selectedVariant(), 1);
  EXPECT_FALSE(src.isLive());
  ASSERT_EQ(src.masterPlaylist().variants.size(), 2u);
  EXPECT_EQ(src.masterPlaylist().renditions.size(), 1u);
  EXPECT_EQ(src.mediaPlaylist().segments.size(), 4u);

  std::vector<DataChunk> chunks = drain(src, 10.0);
  EXPECT_TRUE(src.eof());
  ASSERT_FALSE(chunks.empty());
  std::vector<std::string> uris;
  std::map<std::string, size_t> bytesPerUri;
  size_t total = 0;
  for (const DataChunk& c : chunks) {
    EXPECT_EQ(c.hint, ContentHint::TS);
    EXPECT_EQ(c.data.size() % 188, 0u);
    EXPECT_FALSE(c.isInit);
    EXPECT_EQ(c.data[0], 0x47);
    if (uris.empty() || uris.back() != c.uri) uris.push_back(c.uri);
    bytesPerUri[c.uri] += c.data.size();
    total += c.data.size();
  }
  ASSERT_EQ(uris.size(), 4u);
  for (int i = 0; i < 4; ++i) {
    EXPECT_EQ(uris[size_t(i)], server.url("/hls/high/s" + std::to_string(i) + ".ts"));
    EXPECT_EQ(bytesPerUri[uris[size_t(i)]], sizes[size_t(i)]);
  }
  EXPECT_EQ(total, sizes[0] + sizes[1] + sizes[2] + sizes[3]);
  EXPECT_DOUBLE_EQ(chunks.front().mediaTimeSec, 0.0);
  EXPECT_DOUBLE_EQ(chunks.back().mediaTimeSec, 12.0);
  HlsStats st = src.hlsStats();
  EXPECT_EQ(st.segmentsDownloaded, 4u);
  EXPECT_EQ(st.bytesDownloaded, total);
  EXPECT_EQ(st.variantIndex, 1);
  EXPECT_EQ(st.variantBandwidth, 2000000);
  EXPECT_EQ(st.segmentErrors, 0u);
  EXPECT_EQ(st.playlistErrors, 0u);
  EXPECT_GT(st.downloadRatio, 1.0);
  EXPECT_TRUE(st.endList);
  EXPECT_EQ(src.stats().bytes, total);
  EXPECT_EQ(events.countByCode("hls_segment_error"), 0u);
  EXPECT_EQ(server.requests("/hls/low/index.m3u8"), 0);

  // explicit variant selection + bandwidth cap
  SourceOptions o2;
  o2.hlsVariant = 0;
  HlsSource low0(server.url("/hls/master.m3u8"), o2);
  ASSERT_TRUE(low0.open().ok());
  EXPECT_EQ(low0.selectedVariant(), 0);
  std::vector<DataChunk> lowChunks = drain(low0, 5.0);
  EXPECT_TRUE(low0.eof());
  EXPECT_EQ(low0.hlsStats().segmentsDownloaded, 1u);
  SourceOptions o3;
  o3.maxBandwidth = 1000000;
  HlsSource capped(server.url("/hls/master.m3u8") + "?maxbandwidth=1000000", o3);
  ASSERT_TRUE(capped.open().ok());
  EXPECT_EQ(capped.selectedVariant(), 0);
  // missing segment -> event, others still delivered
  TestHttpServer::Route broken;
  broken.contentType = "application/vnd.apple.mpegurl";
  broken.body = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\ns0.ts\n#EXTINF:4,\nmissing.ts\n#EXTINF:4,\ns1.ts\n#EXT-X-ENDLIST\n";
  server.addRoute("/hls/high/broken.m3u8", broken);
  mats::EventRecorder ev2;
  SourceOptions o4;
  o4.eventSink = &ev2;
  HlsSource br(server.url("/hls/high/broken.m3u8"), o4);
  ASSERT_TRUE(br.open().ok());
  std::vector<DataChunk> brChunks = drain(br, 5.0);
  EXPECT_TRUE(br.eof());
  EXPECT_EQ(br.hlsStats().segmentsDownloaded, 2u);
  EXPECT_GE(br.hlsStats().segmentErrors, 1u);
  EXPECT_GE(ev2.countByCode("hls_segment_error"), 1u);
}

TEST_F(Fixture, HlsSourceLiveUpdateDeliversEachSegmentOnce) {
  std::vector<size_t> sizes;
  for (int i = 0; i < 6; ++i) {
    TestHttpServer::Route seg;
    seg.contentType = "video/mp2t";
    seg.body = tsSegment(i, 20 + i);
    sizes.push_back(seg.body.size());
    server.addRoute("/live/s" + std::to_string(i) + ".ts", seg);
  }
  TestHttpServer::Route pl;
  pl.contentType = "application/vnd.apple.mpegurl";
  pl.dynamicBody = [](int idx) {
    if (idx == 1) return mediaPlaylistTs("", 0, 3, 1.0, false);  // 0,1,2
    if (idx == 2) return mediaPlaylistTs("", 2, 3, 1.0, false);  // 2,3,4 (overlap: 2 must not repeat)
    return mediaPlaylistTs("", 3, 3, 1.0, true);                 // 3,4,5 + ENDLIST
  };
  server.addRoute("/live/index.m3u8", pl);
  mats::EventRecorder events;
  SourceOptions o;
  o.eventSink = &events;
  o.hlsLiveStartSegments = 3;
  HlsSource src(server.url("/live/index.m3u8"), o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  EXPECT_TRUE(src.isLive());
  std::vector<DataChunk> chunks = drain(src, 8.0);
  EXPECT_TRUE(src.eof());
  std::vector<std::string> uris;
  for (const DataChunk& c : chunks) {
    EXPECT_EQ(c.hint, ContentHint::TS);
    if (uris.empty() || uris.back() != c.uri) uris.push_back(c.uri);
  }
  ASSERT_EQ(uris.size(), 6u);
  for (int i = 0; i < 6; ++i) EXPECT_EQ(uris[size_t(i)], server.url("/live/s" + std::to_string(i) + ".ts"));
  HlsStats st = src.hlsStats();
  EXPECT_EQ(st.segmentsDownloaded, 6u);
  EXPECT_GE(st.playlistReloads, 2u);
  EXPECT_EQ(st.playlistErrors, 0u);
  EXPECT_EQ(st.currentMediaSequence, 5);
  EXPECT_FALSE(src.isLive());
  EXPECT_EQ(events.countByCode("hls_sequence_jump"), 0u);
  EXPECT_EQ(events.countByCode("hls_stall"), 0u);
  for (int i = 0; i < 6; ++i) EXPECT_EQ(server.requests("/live/s" + std::to_string(i) + ".ts"), 1);
}

TEST_F(Fixture, HlsSourceFmp4InitSegmentAndEncryptionEvent) {
  std::string init(64, '\0');
  init[3] = 0x40;  // size 64
  std::memcpy(&init[4], "ftyp", 4);
  std::string media1(4000, '\x55');
  media1[3] = char(0xA0);
  std::memcpy(&media1[4], "moof", 4);
  std::string media2 = media1;
  media2[8] = 7;
  TestHttpServer::Route r;
  r.body = init;
  r.contentType = "video/mp4";
  server.addRoute("/fmp4/init.mp4", r);
  r.body = media1;
  server.addRoute("/fmp4/s1.m4s", r);
  r.body = media2;
  server.addRoute("/fmp4/s2.m4s", r);
  TestHttpServer::Route pl;
  pl.contentType = "application/vnd.apple.mpegurl";
  pl.body =
      "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-TARGETDURATION:4\n#EXT-X-MEDIA-SEQUENCE:10\n"
      "#EXT-X-MAP:URI=\"init.mp4\"\n"
      "#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"skd://key1\",KEYFORMAT=\"com.apple.streamingkeydelivery\"\n"
      "#EXTINF:4,\ns1.m4s\n#EXT-X-DISCONTINUITY\n#EXTINF:4,\ns2.m4s\n#EXT-X-ENDLIST\n";
  server.addRoute("/fmp4/index.m3u8", pl);
  mats::EventRecorder events;
  SourceOptions o;
  o.eventSink = &events;
  HlsSource src(server.url("/fmp4/index.m3u8"), o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  std::vector<DataChunk> chunks = drain(src, 5.0);
  EXPECT_TRUE(src.eof());
  ASSERT_GE(chunks.size(), 3u);
  EXPECT_TRUE(chunks[0].isInit);
  EXPECT_EQ(chunks[0].hint, ContentHint::FMP4);
  EXPECT_EQ(chunks[0].uri, server.url("/fmp4/init.mp4"));
  ASSERT_EQ(chunks[0].data.size(), init.size());
  EXPECT_EQ(std::memcmp(chunks[0].data.data(), init.data(), init.size()), 0);
  size_t mediaBytes = 0;
  int initCount = 0;
  for (const DataChunk& c : chunks) {
    if (c.isInit) {
      ++initCount;
      continue;
    }
    EXPECT_EQ(c.hint, ContentHint::FMP4);
    mediaBytes += c.data.size();
  }
  EXPECT_EQ(initCount, 1);  // same map for both segments -> delivered once
  EXPECT_EQ(mediaBytes, media1.size() + media2.size());
  HlsStats st = src.hlsStats();
  EXPECT_EQ(st.initSegments, 1u);
  EXPECT_EQ(st.segmentsDownloaded, 2u);
  EXPECT_EQ(st.discontinuities, 1u);
  EXPECT_TRUE(st.encrypted);
  EXPECT_EQ(events.countByCode("hls_encrypted"), 1u);
  EXPECT_EQ(events.countByCode("hls_discontinuity"), 1u);
  EXPECT_EQ(server.requests("/fmp4/init.mp4"), 1);
}

// ================================================================ HttpSource

TEST_F(Fixture, HttpSourceProgressiveDownload) {
  TestHttpServer::Route big;
  big.body = pattern(300000, 5);
  server.addRoute("/big.bin", big);
  mats::EventRecorder events;
  SourceOptions o;
  o.eventSink = &events;
  o.chunkSize = 65536;
  HttpSource src(server.url("/big.bin") + "?readtimeout=3000", o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  EXPECT_EQ(src.contentLength(), 300000);
  EXPECT_EQ(src.httpStatus(), 200);
  EXPECT_EQ(src.contentType(), "application/octet-stream");
  std::vector<uint8_t> all;
  int64_t expectedOffset = 0;
  std::vector<DataChunk> chunks = drain(src, 5.0, 2000);
  for (const DataChunk& c : chunks) {
    EXPECT_EQ(c.byteOffset, expectedOffset);
    expectedOffset += int64_t(c.data.size());
    all.insert(all.end(), c.data.begin(), c.data.end());
  }
  EXPECT_TRUE(src.eof());
  ASSERT_EQ(all.size(), 300000u);
  EXPECT_EQ(std::memcmp(all.data(), big.body.data(), all.size()), 0);
  EXPECT_EQ(src.stats().bytes, 300000u);
  EXPECT_FALSE(src.isLive());
  // TS content: 188 aligned chunks with hint TS
  TestHttpServer::Route ts;
  ts.contentType = "video/mp2t";
  ts.body = tsSegment(0, 1500);
  server.addRoute("/stream.ts", ts);
  SourceOptions o2;
  o2.chunkSize = 10000;  // not a multiple of 188
  HttpSource tsrc(server.url("/stream.ts"), o2);
  ASSERT_TRUE(tsrc.open().ok());
  size_t total = 0;
  for (const DataChunk& c : drain(tsrc, 5.0, 2000)) {
    EXPECT_EQ(c.hint, ContentHint::TS);
    EXPECT_EQ(c.data.size() % 188, 0u);
    EXPECT_LE(c.data.size(), 10000u);
    total += c.data.size();
  }
  EXPECT_EQ(total, ts.body.size());
  // 404 -> error + event
  mats::EventRecorder ev2;
  SourceOptions o3;
  o3.eventSink = &ev2;
  HttpSource missing(server.url("/nope.bin"), o3);
  EXPECT_FALSE(missing.open().ok());
  EXPECT_EQ(ev2.countByCode("http_error"), 1u);
  EXPECT_EQ(missing.httpStatus(), 404);
}

TEST_F(Fixture, HttpSourceDelegatesToHlsByContentType) {
  TestHttpServer::Route seg;
  seg.contentType = "video/mp2t";
  seg.body = tsSegment(0, 300);
  server.addRoute("/nohint/s0.ts", seg);
  seg.body = tsSegment(1, 300);
  server.addRoute("/nohint/s1.ts", seg);
  TestHttpServer::Route pl;
  pl.contentType = "application/vnd.apple.mpegurl";
  pl.body = mediaPlaylistTs("", 0, 2, 4.0, true);
  server.addRoute("/nohint/playlist", pl);
  HttpSource src(server.url("/nohint/playlist"));
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  EXPECT_NE(src.description().find("HLS"), std::string::npos);
  size_t total = 0;
  for (const DataChunk& c : drain(src, 5.0)) {
    EXPECT_EQ(c.hint, ContentHint::TS);
    total += c.data.size();
  }
  EXPECT_TRUE(src.eof());
  EXPECT_EQ(total, 600u * 188);
  EXPECT_EQ(src.stats().bytes, total);
  // sniffed from a generic content type as well
  TestHttpServer::Route generic = pl;
  generic.contentType = "text/plain";
  server.addRoute("/nohint/generic", generic);
  HttpSource g(server.url("/nohint/generic"));
  ASSERT_TRUE(g.open().ok()) << g.stats().lastError;
  total = 0;
  for (const DataChunk& c : drain(g, 5.0)) total += c.data.size();
  EXPECT_EQ(total, 600u * 188);
}

TEST(HlsPlaylist, ParseLiveSlidingWindow) {
  const char* text =
      "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:6\n#EXT-X-MEDIA-SEQUENCE:2680\n"
      "#EXTINF:5.005,\nhttps://cdn.example.com/a/2680.ts\n"
      "#EXTINF:5.005,\n2681.ts\n"
      "#EXTINF:4.9,live\n2682.ts\n";
  HlsPlaylist pl;
  std::string err;
  ASSERT_TRUE(HlsPlaylist::parse(text, "http://h/live/index.m3u8?token=1", &pl, &err)) << err;
  EXPECT_FALSE(pl.isMaster);
  EXPECT_FALSE(pl.endList);  // live: no EXT-X-ENDLIST
  EXPECT_EQ(pl.mediaSequence, 2680);
  EXPECT_DOUBLE_EQ(pl.targetDuration, 6.0);
  ASSERT_EQ(pl.segments.size(), 3u);
  EXPECT_EQ(pl.lastMediaSequence(), 2682);
  EXPECT_EQ(pl.segments[0].uri, "https://cdn.example.com/a/2680.ts");
  EXPECT_EQ(pl.segments[1].uri, "http://h/live/2681.ts");
  EXPECT_NEAR(pl.totalDuration(), 14.91, 1e-9);
  ASSERT_NE(pl.findBySequence(2681), nullptr);
  EXPECT_EQ(pl.findBySequence(2679), nullptr);
  EXPECT_FALSE(HlsPlaylist::parse("not a playlist", "http://h/x.m3u8", &pl, &err));
}

TEST_F(Fixture, NetworkMonitorStopInterruptsBlockedHttpSources) {
  // playlist and progressive download that never answer: open() blocks in the HTTP request until interrupted
  TestHttpServer::Route hang;
  hang.noResponse = true;
  hang.delayMs = 6000;
  server.addRoute("/hang/index.m3u8", hang);
  server.addRoute("/hang/file.ts", hang);
  NetworkMonitor mon;
  SourceOptions o;
  o.connectTimeoutMs = 5000;
  o.httpReadTimeoutMs = 10000;
  ASSERT_TRUE(mon.addSource("hls", server.url("/hang/index.m3u8"), o).ok());
  ASSERT_TRUE(mon.addSource("http", server.url("/hang/file.ts"), o).ok());
  ASSERT_TRUE(mon.start().ok());
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  SourceStatus st;
  ASSERT_TRUE(mon.sourceStatus("hls", &st));
  EXPECT_EQ(st.state, SourceState::Connecting);
  mats::Stopwatch sw;
  mon.stop();
  EXPECT_LT(sw.elapsedMs(), 1500.0);
  EXPECT_FALSE(mon.running());
  // the monitor can be restarted afterwards (sources are re-opened, interrupt requests cleared)
  TestHttpServer::Route pl;
  pl.contentType = "application/vnd.apple.mpegurl";
  pl.body = "#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXTINF:1,\nseg.ts\n#EXT-X-ENDLIST\n";
  server.addRoute("/ok/index.m3u8", pl);
  TestHttpServer::Route seg;
  seg.contentType = "video/mp2t";
  seg.body = tsSegment(0, 10);
  server.addRoute("/ok/seg.ts", seg);
  ASSERT_TRUE(mon.removeSource("hls"));
  ASSERT_TRUE(mon.removeSource("http"));
  std::atomic<size_t> bytes{0};
  mon.subscribe("", [&](const std::string&, const DataChunk& c) { bytes += c.data.size(); });
  ASSERT_TRUE(mon.addSource("ok", server.url("/ok/index.m3u8")).ok());
  ASSERT_TRUE(mon.start().ok());
  mats::Stopwatch w;
  while (w.elapsedSec() < 5.0) {
    ASSERT_TRUE(mon.sourceStatus("ok", &st));
    if (st.state == SourceState::Ended) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  EXPECT_EQ(st.state, SourceState::Ended);
  EXPECT_EQ(bytes.load(), 10u * 188u);
  mon.stop();
}
