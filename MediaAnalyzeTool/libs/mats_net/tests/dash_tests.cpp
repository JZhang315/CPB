// DASH MPD parsing / segment generation and DashSource tests (local HTTP server on 127.0.0.1 only).
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "TestHttpServer.h"
#include "mats/core/Event.h"
#include "mats/core/Time.h"
#include "mats/net/DashMpd.h"
#include "mats/net/DashSource.h"
#include "mats/net/InputSource.h"

using namespace mats::net;
using mats::net::test::TestHttpServer;

namespace {

const char* kVodTemplateMpd = R"(<?xml version="1.0" encoding="UTF-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" mediaPresentationDuration="PT10S" minBufferTime="PT2S"
     profiles="urn:mpeg:dash:profile:isoff-live:2011">
  <BaseURL>media/</BaseURL>
  <Period id="p0">
    <AdaptationSet mimeType="video/mp4" contentType="video" segmentAlignment="true">
      <SegmentTemplate timescale="1000" duration="4000" startNumber="1" initialization="$RepresentationID$/init.mp4"
                       media="$RepresentationID$/seg-$Number%03d$.m4s"/>
      <Representation id="v-low" bandwidth="500000" width="640" height="360" codecs="avc1.4d401e" frameRate="25"/>
      <Representation id="v-high" bandwidth="3000000" width="1920" height="1080" codecs="avc1.640028"
                      frameRate="30000/1001"/>
    </AdaptationSet>
    <AdaptationSet mimeType="audio/mp4" lang="en">
      <Representation id="a1" bandwidth="128000" audioSamplingRate="48000" codecs="mp4a.40.2">
        <SegmentTemplate timescale="48000" duration="192000" initialization="a1/init.mp4" media="a1/$Number$.m4s"/>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>
)";

const char* kTimelineMpd = R"(<?xml version="1.0"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" mediaPresentationDuration="PT12S">
  <Period start="PT0S">
    <AdaptationSet mimeType="video/mp4">
      <SegmentTemplate timescale="90000" presentationTimeOffset="900000" media="v_$Time$.m4s" initialization="v_init.mp4">
        <SegmentTimeline>
          <S t="900000" d="180000" r="2"/>
          <S d="270000"/>
          <S d="90000" r="-1"/>
        </SegmentTimeline>
      </SegmentTemplate>
      <Representation id="v" bandwidth="1000000"/>
    </AdaptationSet>
  </Period>
</MPD>
)";

const char* kListAndBaseMpd = R"(<MPD type="static" mediaPresentationDuration="PT6S">
  <Period>
    <AdaptationSet mimeType="video/mp2t">
      <Representation id="ts" bandwidth="2000000">
        <BaseURL>http://other.example.com/ts/</BaseURL>
        <SegmentList timescale="1000" duration="2000" startNumber="5">
          <Initialization sourceURL="init.ts" range="0-187"/>
          <SegmentURL media="a.ts"/>
          <SegmentURL media="b.ts" mediaRange="100-199"/>
          <SegmentURL media="c.ts"/>
        </SegmentList>
      </Representation>
    </AdaptationSet>
    <AdaptationSet mimeType="audio/mp4">
      <Representation id="single" bandwidth="64000">
        <BaseURL>audio.mp4</BaseURL>
        <SegmentBase indexRange="800-1000"><Initialization range="0-799"/></SegmentBase>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>
)";

std::string bodyFor(const std::string& path) {
  // deterministic, path dependent payload (a few KiB)
  std::string b = "BODY:" + path + ":";
  while (b.size() < 3000) b += char('a' + (b.size() % 26));
  return b;
}

std::string tsBodyFor(const std::string& path, int packets) {
  std::string out(size_t(packets) * 188, char(0xFF));
  for (int i = 0; i < packets; ++i) {
    char* p = &out[size_t(i) * 188];
    p[0] = 0x47;
    p[1] = 0x01;
    p[2] = 0x00;
    p[3] = char(0x10 | (i & 0x0F));
    for (size_t k = 0; k < path.size() && k < 100; ++k) p[4 + k] = path[k];
  }
  return out;
}

std::vector<DataChunk> drainSource(InputSource& src, double maxSec, size_t maxChunks = 100000) {
  std::vector<DataChunk> out;
  mats::Stopwatch sw;
  while (!src.eof() && sw.elapsedSec() < maxSec && out.size() < maxChunks) {
    DataChunk c;
    mats::Status s = src.read(&c, 200);
    if (!s.ok()) break;
    if (!c.data.empty()) out.push_back(std::move(c));
  }
  return out;
}

struct DashFixture : public ::testing::Test {
  TestHttpServer server;
  void SetUp() override { ASSERT_TRUE(server.start()); }
  void TearDown() override { server.stop(); }
};

}  // namespace

// ================================================================ ISO 8601 / templates

TEST(DashMpd, Iso8601DurationAndDateTime) {
  double s = 0;
  ASSERT_TRUE(parseIso8601Duration("PT1H2M3.5S", &s));
  EXPECT_DOUBLE_EQ(s, 3723.5);
  ASSERT_TRUE(parseIso8601Duration("P1DT2H", &s));
  EXPECT_DOUBLE_EQ(s, 93600.0);
  ASSERT_TRUE(parseIso8601Duration("PT0S", &s));
  EXPECT_DOUBLE_EQ(s, 0.0);
  ASSERT_TRUE(parseIso8601Duration("PT0,5S", &s));
  EXPECT_DOUBLE_EQ(s, 0.5);
  EXPECT_FALSE(parseIso8601Duration("1H", &s));
  EXPECT_FALSE(parseIso8601Duration("PT", &s));
  EXPECT_FALSE(parseIso8601Duration("P1H", &s));  // hours need the T separator
  EXPECT_FALSE(parseIso8601Duration("PT5", &s));

  int64_t ns = -1;
  ASSERT_TRUE(parseIso8601DateTime("1970-01-01T00:00:00Z", &ns));
  EXPECT_EQ(ns, 0);
  ASSERT_TRUE(parseIso8601DateTime("2024-01-01T00:00:00Z", &ns));
  EXPECT_EQ(ns, 1704067200LL * 1000000000LL);
  int64_t ns2 = 0;
  ASSERT_TRUE(parseIso8601DateTime("2024-01-01T01:00:00+01:00", &ns2));
  EXPECT_EQ(ns2, ns);
  ASSERT_TRUE(parseIso8601DateTime("2024-01-01T00:00:00.5Z", &ns2));
  EXPECT_EQ(ns2, ns + 500000000LL);
  ASSERT_TRUE(parseIso8601DateTime("2024-01-01", &ns2));
  EXPECT_EQ(ns2, ns);
  EXPECT_FALSE(parseIso8601DateTime("2024-13-01T00:00:00Z", &ns2));
  EXPECT_FALSE(parseIso8601DateTime("2024-01-01T00:00:00Q", &ns2));
  // round trip with the core formatter
  int64_t now = (mats::nowWallNs() / 1000000) * 1000000;  // ms precision
  ASSERT_TRUE(parseIso8601DateTime(mats::formatIso8601(now, true, true), &ns2));
  EXPECT_EQ(ns2, now);
}

TEST(DashMpd, TemplateExpansion) {
  EXPECT_EQ(expandDashTemplate("$RepresentationID$/seg-$Number%05d$.m4s", "v1", 42, 0, 0), "v1/seg-00042.m4s");
  EXPECT_EQ(expandDashTemplate("t_$Time$.m4s", "v", 1, 900000, 0), "t_900000.m4s");
  EXPECT_EQ(expandDashTemplate("$Bandwidth$_$Number$", "v", 7, 0, 3000000), "3000000_7");
  EXPECT_EQ(expandDashTemplate("a$$b", "v", 0, 0, 0), "a$b");
  EXPECT_EQ(expandDashTemplate("$Unknown$x", "v", 0, 0, 0), "$Unknown$x");
  EXPECT_EQ(expandDashTemplate("$Number%x$", "v", 255, 0, 0), "ff");
  EXPECT_EQ(expandDashTemplate("$Time%010d$", "v", 0, 123, 0), "0000000123");
  EXPECT_EQ(expandDashTemplate("unterminated$Number", "v", 1, 0, 0), "unterminated$Number");
}

// ================================================================ MPD parsing / segment generation

TEST(DashMpd, ParseVodSegmentTemplateNumber) {
  DashMpd m;
  std::string err;
  ASSERT_TRUE(DashMpd::parse(kVodTemplateMpd, "http://cdn.example.com/content/manifest.mpd?token=1", &m, &err)) << err;
  EXPECT_FALSE(m.dynamic);
  EXPECT_DOUBLE_EQ(m.mediaPresentationDurationSec, 10.0);
  EXPECT_DOUBLE_EQ(m.minBufferTimeSec, 2.0);
  EXPECT_EQ(m.baseUrl, "http://cdn.example.com/content/media/");
  ASSERT_EQ(m.periods.size(), 1u);
  const DashPeriod& p = m.periods[0];
  EXPECT_EQ(p.id, "p0");
  EXPECT_DOUBLE_EQ(p.durationSec, 10.0);  // derived from mediaPresentationDuration
  ASSERT_EQ(p.adaptationSets.size(), 2u);
  const DashAdaptationSet* video = p.firstVideo();
  const DashAdaptationSet* audio = p.firstAudio();
  ASSERT_NE(video, nullptr);
  ASSERT_NE(audio, nullptr);
  EXPECT_EQ(audio->lang, "en");
  EXPECT_EQ(audio->contentType, "audio");
  EXPECT_FALSE(video->isTs());
  ASSERT_EQ(video->representations.size(), 2u);
  EXPECT_EQ(video->highestBandwidthIndex(), 1);
  EXPECT_EQ(video->highestBandwidthIndex(1000000), 0);
  EXPECT_EQ(video->highestBandwidthIndex(100), 0);  // nothing fits: lowest bandwidth
  EXPECT_EQ(video->findRepresentation("v-high"), 1);
  EXPECT_EQ(video->findRepresentation("nope"), -1);

  const DashRepresentation& hi = video->representations[1];
  EXPECT_EQ(hi.width, 1920);
  EXPECT_EQ(hi.codecs, "avc1.640028");
  EXPECT_NEAR(hi.frameRateValue(), 29.97, 0.01);
  EXPECT_EQ(hi.mimeType, "video/mp4");  // inherited from the AdaptationSet
  EXPECT_TRUE(hi.segmentTemplate.present);  // inherited from the AdaptationSet
  EXPECT_EQ(hi.segmentTemplate.timescale, 1000);
  EXPECT_FALSE(hi.isSingleFile());
  EXPECT_DOUBLE_EQ(DashMpd::segmentDurationSec(hi), 4.0);
  EXPECT_EQ(DashMpd::initUrl(hi), "http://cdn.example.com/content/media/v-high/init.mp4");

  std::vector<DashSegmentRef> segs = DashMpd::segments(p, hi, 0, 0);
  ASSERT_EQ(segs.size(), 3u);  // 4 + 4 + 2 seconds
  EXPECT_EQ(segs[0].number, 1);
  EXPECT_EQ(segs[2].number, 3);
  EXPECT_EQ(segs[0].url, "http://cdn.example.com/content/media/v-high/seg-001.m4s");
  EXPECT_EQ(segs[2].url, "http://cdn.example.com/content/media/v-high/seg-003.m4s");
  EXPECT_DOUBLE_EQ(segs[1].startSec, 4.0);
  EXPECT_DOUBLE_EQ(segs[1].durationSec, 4.0);
  EXPECT_DOUBLE_EQ(segs[2].durationSec, 2.0);  // truncated by the period end
  EXPECT_EQ(segs[1].time, 4000);

  const DashRepresentation& a1 = audio->representations[0];
  EXPECT_EQ(a1.audioSamplingRate, 48000);
  EXPECT_EQ(DashMpd::initUrl(a1), "http://cdn.example.com/content/media/a1/init.mp4");
  std::vector<DashSegmentRef> window = DashMpd::segments(p, a1, 4.0, 8.0);
  ASSERT_EQ(window.size(), 1u);
  EXPECT_EQ(window[0].number, 2);
  EXPECT_EQ(window[0].url, "http://cdn.example.com/content/media/a1/2.m4s");
  EXPECT_EQ(window[0].time, 192000);
}

TEST(DashMpd, ParseSegmentTimelineTime) {
  DashMpd m;
  std::string err;
  ASSERT_TRUE(DashMpd::parse(kTimelineMpd, "https://h/x/live.mpd", &m, &err)) << err;
  const DashRepresentation& r = m.periods[0].adaptationSets[0].representations[0];
  ASSERT_EQ(r.segmentTemplate.timeline.size(), 3u);
  EXPECT_EQ(r.segmentTemplate.presentationTimeOffset, 900000);
  std::vector<DashSegmentRef> segs = DashMpd::segments(m.periods[0], r, 0, 0);
  // 3 x 2 s (r=2), 1 x 3 s, then 1 s repeated until the period end (r=-1): 9, 10, 11
  ASSERT_EQ(segs.size(), 7u);
  const int64_t times[] = {900000, 1080000, 1260000, 1440000, 1710000, 1800000, 1890000};
  const double starts[] = {0, 2, 4, 6, 9, 10, 11};
  for (size_t i = 0; i < segs.size(); ++i) {
    EXPECT_EQ(segs[i].time, times[i]) << i;
    EXPECT_DOUBLE_EQ(segs[i].startSec, starts[i]) << i;
    EXPECT_EQ(segs[i].url, "https://h/x/v_" + std::to_string(times[i]) + ".m4s");
  }
  EXPECT_DOUBLE_EQ(segs[3].durationSec, 3.0);
  EXPECT_EQ(DashMpd::initUrl(r), "https://h/x/v_init.mp4");
  // window
  std::vector<DashSegmentRef> w = DashMpd::segments(m.periods[0], r, 3.0, 9.5);
  ASSERT_EQ(w.size(), 3u);  // 4, 6, 9
  EXPECT_DOUBLE_EQ(w[0].startSec, 4.0);
  EXPECT_DOUBLE_EQ(w[2].startSec, 9.0);
  // open ended last S -> no defined timeline end
  EXPECT_LT(DashMpd::timelineEndSec(r), 0.0);
  // same timeline without the open ended entry ends at 9 s
  DashRepresentation closed = r;
  closed.segmentTemplate.timeline.pop_back();
  EXPECT_DOUBLE_EQ(DashMpd::timelineEndSec(closed), 9.0);
}

TEST(DashMpd, ParseSegmentListAndSegmentBase) {
  DashMpd m;
  std::string err;
  ASSERT_TRUE(DashMpd::parse(kListAndBaseMpd, "http://h/dash/m.mpd", &m, &err)) << err;
  const DashPeriod& p = m.periods[0];
  ASSERT_EQ(p.adaptationSets.size(), 2u);
  const DashAdaptationSet& tsSet = p.adaptationSets[0];
  EXPECT_TRUE(tsSet.isTs());
  EXPECT_TRUE(tsSet.isVideo());
  const DashRepresentation& ts = tsSet.representations[0];
  EXPECT_TRUE(ts.segmentList.present);
  int64_t rs = 0, re = 0;
  EXPECT_EQ(DashMpd::initUrl(ts, &rs, &re), "http://other.example.com/ts/init.ts");
  EXPECT_EQ(rs, 0);
  EXPECT_EQ(re, 187);
  std::vector<DashSegmentRef> segs = DashMpd::segments(p, ts, 0, 0);
  ASSERT_EQ(segs.size(), 3u);
  EXPECT_EQ(segs[0].url, "http://other.example.com/ts/a.ts");
  EXPECT_EQ(segs[1].url, "http://other.example.com/ts/b.ts");
  EXPECT_EQ(segs[1].rangeStart, 100);
  EXPECT_EQ(segs[1].rangeEnd, 199);
  EXPECT_EQ(segs[0].rangeStart, -1);
  EXPECT_EQ(segs[2].number, 7);  // startNumber 5
  EXPECT_DOUBLE_EQ(segs[2].startSec, 4.0);

  const DashRepresentation& single = p.adaptationSets[1].representations[0];
  EXPECT_TRUE(single.isSingleFile());
  EXPECT_EQ(single.baseUrl, "http://h/dash/audio.mp4");
  EXPECT_EQ(DashMpd::initUrl(single, &rs, &re), "http://h/dash/audio.mp4");
  EXPECT_EQ(rs, 0);
  EXPECT_EQ(re, 799);
  std::vector<DashSegmentRef> whole = DashMpd::segments(p, single, 0, 0);
  ASSERT_EQ(whole.size(), 1u);
  EXPECT_EQ(whole[0].url, "http://h/dash/audio.mp4");
}

TEST(DashMpd, MultiPeriodDynamicAndLiveEdge) {
  const char* mpd = R"(<MPD type="dynamic" availabilityStartTime="2024-01-01T00:00:00Z" minimumUpdatePeriod="PT2S"
      suggestedPresentationDelay="PT6S" timeShiftBufferDepth="PT30S" publishTime="2024-01-01T00:10:00Z">
    <Location>http://redirect.example.com/live.mpd</Location>
    <Period id="a" start="PT0S" duration="PT60S">
      <AdaptationSet mimeType="video/mp4"><SegmentTemplate duration="2" media="$Number$.m4s"/>
        <Representation id="v" bandwidth="1"/></AdaptationSet>
    </Period>
    <Period id="b">
      <AdaptationSet mimeType="video/mp4"><SegmentTemplate duration="2" media="$Number$.m4s"/>
        <Representation id="v" bandwidth="1"/></AdaptationSet>
    </Period>
  </MPD>)";
  DashMpd m;
  std::string err;
  ASSERT_TRUE(DashMpd::parse(mpd, "http://h/live.mpd", &m, &err)) << err;
  EXPECT_TRUE(m.dynamic);
  EXPECT_DOUBLE_EQ(m.minimumUpdatePeriodSec, 2.0);
  EXPECT_DOUBLE_EQ(m.suggestedPresentationDelaySec, 6.0);
  EXPECT_DOUBLE_EQ(m.timeShiftBufferDepthSec, 30.0);
  EXPECT_EQ(m.location, "http://redirect.example.com/live.mpd");
  ASSERT_EQ(m.periods.size(), 2u);
  EXPECT_DOUBLE_EQ(m.periods[1].startSec, 60.0);  // previous start + duration
  EXPECT_DOUBLE_EQ(m.periodDurationSec(0), 60.0);
  EXPECT_DOUBLE_EQ(m.periodDurationSec(1), 0.0);  // open ended live period
  const DashRepresentation& r = m.periods[1].adaptationSets[0].representations[0];
  int64_t now = m.availabilityStartTimeNs + 160LL * 1000000000LL;  // 100 s into period b
  EXPECT_NEAR(m.liveEdgeSec(1, r, now, 0), 94.0, 1e-6);   // suggestedPresentationDelay
  EXPECT_NEAR(m.liveEdgeSec(1, r, now, 10), 90.0, 1e-6);  // explicit delay
  // open ended dynamic template: "one segment past fromSec" when toSec <= 0
  std::vector<DashSegmentRef> one = DashMpd::segments(m.periods[1], r, 94.0, 0);
  ASSERT_EQ(one.size(), 1u);
  EXPECT_EQ(one[0].number, 1 + 47);
  std::vector<DashSegmentRef> win = DashMpd::segments(m.periods[1], r, 90.0, 94.0);
  ASSERT_EQ(win.size(), 2u);
  EXPECT_EQ(win[0].url, "http://h/46.m4s");
  // static MPD: no live edge
  DashMpd s;
  ASSERT_TRUE(DashMpd::parse(kVodTemplateMpd, "http://h/x.mpd", &s, &err));
  EXPECT_DOUBLE_EQ(s.liveEdgeSec(0, s.periods[0].adaptationSets[0].representations[0], now, 0), 0.0);
}

TEST(DashMpd, LiveEdgeCappedByTimelineEnd) {
  // timeline covers 0..20 s; availabilityStartTime long ago (stale MPD) -> the edge follows the timeline
  const char* mpd = R"(<MPD type="dynamic" availabilityStartTime="2020-01-01T00:00:00Z">
    <Period start="PT0S"><AdaptationSet mimeType="video/mp4">
      <SegmentTemplate timescale="1" media="s_$Time$.m4s"><SegmentTimeline><S t="0" d="2" r="9"/></SegmentTimeline>
      </SegmentTemplate><Representation id="v" bandwidth="1"/></AdaptationSet></Period></MPD>)";
  DashMpd m;
  std::string err;
  ASSERT_TRUE(DashMpd::parse(mpd, "http://h/l.mpd", &m, &err)) << err;
  const DashRepresentation& r = m.periods[0].adaptationSets[0].representations[0];
  EXPECT_DOUBLE_EQ(DashMpd::timelineEndSec(r), 20.0);
  EXPECT_NEAR(m.liveEdgeSec(0, r, mats::nowWallNs(), 4.0), 16.0, 1e-9);
  // without availabilityStartTime the timeline end alone defines the edge
  m.availabilityStartTimeNs = 0;
  EXPECT_NEAR(m.liveEdgeSec(0, r, mats::nowWallNs(), 4.0), 16.0, 1e-9);
  // default delay: 3 segment durations
  EXPECT_NEAR(m.liveEdgeSec(0, r, mats::nowWallNs(), 0), 14.0, 1e-9);
}

TEST(DashMpd, RejectsInvalidDocuments) {
  DashMpd m;
  std::string err;
  EXPECT_FALSE(DashMpd::parse("<NotMpd/>", "http://h/x.mpd", &m, &err));
  EXPECT_FALSE(err.empty());
  EXPECT_FALSE(DashMpd::parse("<MPD><Period>", "http://h/x.mpd", &m, &err));
  EXPECT_FALSE(DashMpd::parse("<MPD availabilityStartTime=\"yesterday\"/>", "http://h/x.mpd", &m, &err));
}

// ================================================================ DashSource against the local server

TEST_F(DashFixture, VodVideoAudioInitThenInterleavedSegments) {
  const char* mpd = R"(<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" mediaPresentationDuration="PT6S">
    <Period id="0">
      <AdaptationSet contentType="video" mimeType="video/mp4">
        <SegmentTemplate timescale="1000" duration="2000" initialization="$RepresentationID$/init.mp4"
                         media="$RepresentationID$/$Number$.m4s"/>
        <Representation id="v1" bandwidth="1000000"/>
        <Representation id="v2" bandwidth="2000000"/>
      </AdaptationSet>
      <AdaptationSet contentType="audio" mimeType="audio/mp4">
        <SegmentTemplate timescale="1000" duration="2000" initialization="$RepresentationID$/init.mp4"
                         media="$RepresentationID$/$Number$.m4s"/>
        <Representation id="a1" bandwidth="96000"/>
      </AdaptationSet>
    </Period></MPD>)";
  TestHttpServer::Route manifest;
  manifest.contentType = "application/dash+xml";
  manifest.body = mpd;
  server.addRoute("/dash/manifest.mpd", manifest);
  TestHttpServer::Route segs;
  segs.contentType = "video/mp4";
  segs.pathBody = bodyFor;
  server.addPrefixRoute("/dash/", segs);

  mats::EventRecorder events;
  SourceOptions o;
  o.eventSink = &events;
  o.chunkSize = 1024;  // several chunks per segment
  // MATS options in the query (video=) must be consumed, not sent to the server
  mats::Status st;
  std::unique_ptr<InputSource> src =
      SourceFactory::create(server.url("/dash/manifest.mpd") + "?video=v1&token=abc", o, &st);
  ASSERT_TRUE(src) << st.message();
  DashSource* dash = dynamic_cast<DashSource*>(src.get());
  ASSERT_NE(dash, nullptr);
  ASSERT_TRUE(src->open().ok()) << src->stats().lastError;
  EXPECT_FALSE(src->isLive());
  std::vector<DataChunk> chunks = drainSource(*src, 10.0);
  EXPECT_TRUE(src->eof());

  // reassemble per URI in delivery order
  std::vector<std::string> order;
  std::map<std::string, std::string> data;
  std::map<std::string, bool> init;
  std::map<std::string, std::string> track;
  for (const DataChunk& c : chunks) {
    if (order.empty() || order.back() != c.uri) order.push_back(c.uri);
    data[c.uri].append(reinterpret_cast<const char*>(c.data.data()), c.data.size());
    init[c.uri] = c.isInit;
    track[c.uri] = c.track;
    EXPECT_EQ(c.hint, ContentHint::FMP4);
  }
  const std::vector<std::string> expected = {"/dash/v1/init.mp4", "/dash/a1/init.mp4", "/dash/v1/1.m4s",
                                             "/dash/a1/1.m4s",    "/dash/v1/2.m4s",    "/dash/a1/2.m4s",
                                             "/dash/v1/3.m4s",    "/dash/a1/3.m4s"};
  ASSERT_EQ(order.size(), expected.size());
  for (size_t i = 0; i < expected.size(); ++i) {
    EXPECT_EQ(order[i], server.url(expected[i])) << i;
    EXPECT_EQ(data[order[i]], bodyFor(expected[i])) << i;
    EXPECT_EQ(init[order[i]], i < 2) << i;
    EXPECT_EQ(track[order[i]], expected[i].find("/v1/") != std::string::npos ? "video:v1" : "audio:a1");
  }
  // media time of the 2nd video segment
  for (const DataChunk& c : chunks) {
    if (c.uri == server.url("/dash/v1/2.m4s")) {
      EXPECT_DOUBLE_EQ(c.mediaTimeSec, 2.0);
    }
  }
  DashStats ds = dash->dashStats();
  EXPECT_EQ(ds.segmentsDownloaded, 6u);
  EXPECT_EQ(ds.videoRepresentation, "v1");
  EXPECT_EQ(ds.audioRepresentation, "a1");
  EXPECT_EQ(ds.segmentErrors, 0u);
  EXPECT_EQ(ds.lastSegmentNumber, 3);
  EXPECT_EQ(events.countByCode("dash_segment_error"), 0u);
  EXPECT_NE(src->description().find("video=v1"), std::string::npos);
  src->close();

  // automatic selection: highest video bandwidth, audio disabled
  SourceOptions o2;
  o2.dashAudioRepresentation = "none";
  DashSource auto2(server.url("/dash/manifest.mpd"), o2);
  ASSERT_TRUE(auto2.open().ok());
  std::vector<DataChunk> c2 = drainSource(auto2, 10.0);
  EXPECT_TRUE(auto2.eof());
  EXPECT_EQ(auto2.dashStats().videoRepresentation, "v2");
  EXPECT_EQ(auto2.dashStats().audioRepresentation, "");
  EXPECT_EQ(auto2.dashStats().segmentsDownloaded, 3u);
  // unknown representation id -> open fails
  SourceOptions o3;
  o3.dashVideoRepresentation = "missing";
  DashSource bad(server.url("/dash/manifest.mpd"), o3);
  EXPECT_FALSE(bad.open().ok());
}

TEST_F(DashFixture, TsRepresentationIsAlignedAndMissingSegmentIsSkipped) {
  const char* mpd = R"(<MPD type="static" mediaPresentationDuration="PT6S"><Period>
      <AdaptationSet mimeType="video/mp2t"><SegmentTemplate duration="2" media="ts/seg$Number$.ts"/>
      <Representation id="t" bandwidth="1000000"/></AdaptationSet></Period></MPD>)";
  TestHttpServer::Route manifest;
  manifest.contentType = "application/dash+xml";
  manifest.body = mpd;
  server.addRoute("/tsdash/m.mpd", manifest);
  for (int i : {1, 3}) {  // seg2 missing -> 404
    TestHttpServer::Route r;
    r.contentType = "video/mp2t";
    r.body = tsBodyFor("seg" + std::to_string(i), 40);
    server.addRoute("/tsdash/ts/seg" + std::to_string(i) + ".ts", r);
  }
  mats::EventRecorder events;
  SourceOptions o;
  o.eventSink = &events;
  o.chunkSize = 1000;  // not a multiple of 188: must be aligned by the source
  DashSource src(server.url("/tsdash/m.mpd"), o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  std::vector<DataChunk> chunks = drainSource(src, 10.0);
  EXPECT_TRUE(src.eof());
  size_t total = 0;
  for (const DataChunk& c : chunks) {
    EXPECT_EQ(c.hint, ContentHint::TS);
    EXPECT_EQ(c.data.size() % 188, 0u);
    EXPECT_EQ(c.data[0], 0x47);
    total += c.data.size();
  }
  EXPECT_EQ(total, 2u * 40u * 188u);
  EXPECT_GE(events.countByCode("dash_segment_error"), 1u);
  EXPECT_GE(src.dashStats().segmentErrors, 1u);
  EXPECT_EQ(src.dashStats().segmentsDownloaded, 2u);
}

TEST_F(DashFixture, MultiPeriodVodPlaysPeriodsInOrder) {
  const char* mpd = R"(<MPD type="static" mediaPresentationDuration="PT4S">
    <Period id="one" duration="PT2S"><AdaptationSet mimeType="video/mp4">
      <SegmentTemplate duration="2" initialization="p1/init.mp4" media="p1/$Number$.m4s"/>
      <Representation id="v" bandwidth="1"/></AdaptationSet></Period>
    <Period id="two"><AdaptationSet mimeType="video/mp4">
      <SegmentTemplate duration="2" initialization="p2/init.mp4" media="p2/$Number$.m4s"/>
      <Representation id="v" bandwidth="1"/></AdaptationSet></Period></MPD>)";
  TestHttpServer::Route manifest;
  manifest.contentType = "application/dash+xml";
  manifest.body = mpd;
  server.addRoute("/mp/m.mpd", manifest);
  TestHttpServer::Route segs;
  segs.pathBody = bodyFor;
  server.addPrefixRoute("/mp/", segs);
  mats::EventRecorder events;
  SourceOptions o;
  o.eventSink = &events;
  DashSource src(server.url("/mp/m.mpd"), o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  std::vector<DataChunk> chunks = drainSource(src, 10.0);
  EXPECT_TRUE(src.eof());
  std::vector<std::string> order;
  for (const DataChunk& c : chunks)
    if (order.empty() || order.back() != c.uri) order.push_back(c.uri);
  const std::vector<std::string> expected = {"/mp/p1/init.mp4", "/mp/p1/1.m4s", "/mp/p2/init.mp4", "/mp/p2/1.m4s"};
  ASSERT_EQ(order.size(), expected.size());
  for (size_t i = 0; i < expected.size(); ++i) EXPECT_EQ(order[i], server.url(expected[i]));
  EXPECT_EQ(events.countByCode("dash_period_change"), 1u);
  EXPECT_EQ(src.dashStats().periodIndex, 1);
  // media time of the second period's segment is presentation time (period start + segment start)
  for (const DataChunk& c : chunks) {
    if (c.uri == server.url("/mp/p2/1.m4s")) {
      EXPECT_DOUBLE_EQ(c.mediaTimeSec, 2.0);
    }
  }
}

TEST_F(DashFixture, LiveNumberTemplateStartsAtLiveEdge) {
  int64_t ast = mats::nowWallNs() - 100LL * 1000000000LL;
  std::string mpd = "<MPD type=\"dynamic\" availabilityStartTime=\"" + mats::formatIso8601(ast, true, true) +
                    "\" minimumUpdatePeriod=\"PT1S\"><Period start=\"PT0S\"><AdaptationSet mimeType=\"video/mp4\">"
                    "<SegmentTemplate timescale=\"1\" duration=\"2\" startNumber=\"1\" initialization=\"init.mp4\" "
                    "media=\"$Number$.m4s\"/><Representation id=\"v\" bandwidth=\"1\"/></AdaptationSet></Period></MPD>";
  TestHttpServer::Route manifest;
  manifest.contentType = "application/dash+xml";
  manifest.body = mpd;
  server.addRoute("/live/m.mpd", manifest);
  TestHttpServer::Route segs;
  segs.pathBody = bodyFor;
  server.addPrefixRoute("/live/", segs);

  SourceOptions o;
  o.dashPresentationDelaySec = 4.0;  // edge = 96 s -> first segment starts at 94 s = number 48
  DashSource src(server.url("/live/m.mpd"), o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  EXPECT_TRUE(src.isLive());
  std::vector<int> numbers;
  bool sawInit = false;
  mats::Stopwatch sw;
  while (numbers.size() < 3 && sw.elapsedSec() < 8.0) {
    DataChunk c;
    ASSERT_TRUE(src.read(&c, 200).ok());
    if (c.data.empty()) continue;
    if (c.isInit) {
      sawInit = true;
      continue;
    }
    size_t slash = c.uri.rfind('/');
    int n = std::atoi(c.uri.c_str() + slash + 1);
    if (numbers.empty() || numbers.back() != n) numbers.push_back(n);
  }
  EXPECT_TRUE(sawInit);
  ASSERT_GE(numbers.size(), 2u);
  EXPECT_GE(numbers[0], 47);
  EXPECT_LE(numbers[0], 49);
  for (size_t i = 1; i < numbers.size(); ++i) EXPECT_EQ(numbers[i], numbers[i - 1] + 1);
  EXPECT_FALSE(src.eof());
  EXPECT_GE(src.dashStats().mpdReloads, 1u);
  EXPECT_GT(src.dashStats().liveEdgeSec, 90.0);
}

TEST_F(DashFixture, LiveTimelineWithoutAvailabilityStartTimeFollowsMpdUpdates) {
  auto mpdWith = [](int repeats) {
    return "<MPD type=\"dynamic\" minimumUpdatePeriod=\"PT1S\"><Period start=\"PT0S\"><AdaptationSet mimeType=\"video/mp4\">"
           "<SegmentTemplate timescale=\"1\" media=\"s_$Time$.m4s\"><SegmentTimeline><S t=\"0\" d=\"2\" r=\"" +
           std::to_string(repeats) +
           "\"/></SegmentTimeline></SegmentTemplate><Representation id=\"v\" bandwidth=\"1\"/></AdaptationSet>"
           "</Period></MPD>";
  };
  TestHttpServer::Route manifest;
  manifest.contentType = "application/dash+xml";
  manifest.dynamicBody = [&](int idx) { return mpdWith(idx == 1 ? 9 : 10); };  // 0..20 s, then 0..22 s
  server.addRoute("/tl/m.mpd", manifest);
  TestHttpServer::Route segs;
  segs.pathBody = bodyFor;
  server.addPrefixRoute("/tl/", segs);

  SourceOptions o;
  o.dashPresentationDelaySec = 4.0;  // edge 16 -> start at 14; after the update edge 18 -> 16
  DashSource src(server.url("/tl/m.mpd"), o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  std::vector<std::string> uris;
  mats::Stopwatch sw;
  while (uris.size() < 2 && sw.elapsedSec() < 6.0) {
    DataChunk c;
    ASSERT_TRUE(src.read(&c, 200).ok());
    if (!c.data.empty() && (uris.empty() || uris.back() != c.uri)) uris.push_back(c.uri);
  }
  ASSERT_EQ(uris.size(), 2u);
  EXPECT_EQ(uris[0], server.url("/tl/s_14.m4s"));
  EXPECT_EQ(uris[1], server.url("/tl/s_16.m4s"));
}

TEST_F(DashFixture, InterruptAbortsBlockingSegmentDownload) {
  const char* mpd = R"(<MPD type="static" mediaPresentationDuration="PT2S"><Period>
      <AdaptationSet mimeType="video/mp4"><SegmentTemplate duration="2" media="slow/$Number$.m4s"/>
      <Representation id="v" bandwidth="1"/></AdaptationSet></Period></MPD>)";
  TestHttpServer::Route manifest;
  manifest.contentType = "application/dash+xml";
  manifest.body = mpd;
  server.addRoute("/int/m.mpd", manifest);
  TestHttpServer::Route slow;
  slow.noResponse = true;
  slow.delayMs = 4000;
  server.addPrefixRoute("/int/slow/", slow);
  SourceOptions o;
  o.httpReadTimeoutMs = 10000;
  DashSource src(server.url("/int/m.mpd"), o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  std::atomic<bool> returned{false};
  mats::Stopwatch sw;
  std::thread reader([&] {
    DataChunk c;
    while (!src.interruptRequested() && sw.elapsedSec() < 8.0) src.read(&c, 5000);
    returned = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  mats::Stopwatch stopTime;
  src.interrupt();
  reader.join();
  EXPECT_TRUE(returned.load());
  EXPECT_LT(stopTime.elapsedMs(), 1500.0);
  src.close();
  EXPECT_FALSE(src.isOpen());
  EXPECT_FALSE(src.interruptRequested());  // close() clears the request
}

TEST(DashSourceFactory, MpdUrlsCreateDashSource) {
  mats::Status st;
  std::unique_ptr<InputSource> a = SourceFactory::create("https://cdn.example.com/x/manifest.mpd?token=1", SourceOptions(), &st);
  ASSERT_TRUE(a);
  EXPECT_NE(dynamic_cast<DashSource*>(a.get()), nullptr);
  EXPECT_TRUE(a->isNetwork());
  std::unique_ptr<InputSource> b = SourceFactory::create("http://h/stream?type=dash", SourceOptions(), &st);
  ASSERT_TRUE(b);
  EXPECT_NE(dynamic_cast<DashSource*>(b.get()), nullptr);
}
