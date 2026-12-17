#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/qc/AspectDetector.h"
#include "mats/qc/QcEngine.h"
#include "mats/qc/QcProfile.h"
#include "test_util.h"

using namespace mats;
using namespace mats::qc;
using namespace qctest;

namespace {

constexpr double kFps = 25.0;
constexpr double k16x9 = 16.0 / 9.0;
constexpr double k4x3 = 4.0 / 3.0;

struct Box {
  int top = 0, bottom = 0, left = 0, right = 0;
};

// Noise picture inside the active rectangle, (slightly noisy) limited-range black bars outside.
// Luma values are given in 8-bit units and scaled to the bit depth of `fmt`.
VideoFrame boxedFrame(int w, int h, const Box& box, double t, uint32_t seed, PixelFormat fmt = PixelFormat::YUV420P, int sarNum = 1, int sarDen = 1,
                      int lo = 40, int hi = 220) {
  VideoFrame f;
  f.allocate(w, h, fmt);
  const int scale = 1 << (f.bitDepth() - 8);
  uint32_t s = seed * 2654435761u + 12345u;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      s = s * 1664525u + 1013904223u;
      const bool active = y >= box.top && y < h - box.bottom && x >= box.left && x < w - box.right;
      const int v = active ? lo * scale + int((s >> 16) % uint32_t((hi - lo) * scale + 1)) : 15 * scale + int((s >> 16) % uint32_t(3 * scale));
      f.setSample(0, x, y, v);
    }
  const int mid = 1 << (f.bitDepth() - 1);
  for (int y = 0; y < h; y += 2)
    for (int x = 0; x < w; x += 2) {
      f.setSample(1, x, y, mid);
      f.setSample(2, x, y, mid);
    }
  f.timeSec = t;
  f.sarNum = sarNum;
  f.sarDen = sarDen;
  return f;
}

void fillRect(VideoFrame& f, int x0, int y0, int x1, int y1, int luma8) {
  const int scale = 1 << (f.bitDepth() - 8);
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x) f.setSample(0, x, y, luma8 * scale);
}

// Feeds `seconds` of frames produced by `make(t, index)` starting at `startSec`.
void feed(AspectDetector& det, double startSec, double seconds, const std::function<VideoFrame(double, int)>& make) {
  const int n = int(std::lround(seconds * kFps));
  const int first = int(std::lround(startSec * kFps));
  for (int i = 0; i < n; ++i) {
    const double t = double(first + i) / kFps;
    det.process(make(t, first + i));
  }
}

std::vector<Event> eventsWithCode(const EventRecorder& rec, const std::string& code) {
  std::vector<Event> out;
  for (const auto& e : rec.events())
    if (e.code == code) out.push_back(e);
  return out;
}

const Box kLetterbox576{72, 72, 0, 0};   // 16:9 in 720x576 4:3 (SAR 16:15)
const Box kLetterbox480{60, 60, 0, 0};   // 16:9 in 640x480 (square pixels)
const Box kPillarbox360{0, 0, 80, 80};   // 4:3 in 640x360
const Box kWindowbox360{45, 45, 80, 80}; // 16:9 postage stamp in 640x360

}  // namespace

TEST(AspectDetector, NamesAndAfdTable) {
  EXPECT_EQ(aspectRatioName(4.0 / 3.0), "4:3");
  EXPECT_EQ(aspectRatioName(16.0 / 9.0), "16:9");
  EXPECT_EQ(aspectRatioName(14.0 / 9.0), "14:9");
  EXPECT_EQ(aspectRatioName(2.40), "2.39:1");
  EXPECT_EQ(aspectRatioName(1.6), "1.60:1");
  EXPECT_DOUBLE_EQ(afdActiveAspect(8, 1.5), 1.5);
  EXPECT_NEAR(afdActiveAspect(9, k16x9), k4x3, 1e-9);
  EXPECT_NEAR(afdActiveAspect(10, k4x3), k16x9, 1e-9);
  EXPECT_LT(afdActiveAspect(4, k4x3), 0.0);
  EXPECT_EQ(afdActiveAspect(0, k4x3), 0.0);
  EXPECT_EQ(afdActiveAspect(12, k4x3), 0.0);
  EXPECT_STREQ(aspectErrorReasonName(AspectErrorReason::AfdMismatch), "afd_mismatch");
  EXPECT_STREQ(aspectClassName(AspectClass::Letterboxed), "letterboxed");
}

TEST(AspectDetector, FullFrameIsOk) {
  AspectDetector det;
  EventRecorder rec;
  det.setEventSink(&rec, "test");
  feed(det, 0.0, 3.0, [](double t, int i) { return boxedFrame(640, 360, Box(), t, uint32_t(i + 1)); });
  det.finish();
  const auto& r = det.lastResult();
  ASSERT_TRUE(r.valid);
  EXPECT_EQ(r.layout, ActiveLayout::FullFrame);
  EXPECT_EQ(r.classification, AspectClass::Ok);
  EXPECT_EQ(r.bars, AspectDetector::Bars());
  EXPECT_NEAR(r.codedDar, k16x9, 1e-6);
  EXPECT_NEAR(r.activeAspect, k16x9, 1e-6);
  EXPECT_EQ(rec.count(), 0u);
  EXPECT_TRUE(det.segments().empty());
  EXPECT_EQ(det.framesProcessed(), 75);
}

TEST(AspectDetector, LetterboxInFourByThree) {
  AspectDetector det;
  EventRecorder rec;
  det.setEventSink(&rec, "test");
  feed(det, 0.0, 3.0, [](double t, int i) { return boxedFrame(720, 576, kLetterbox576, t, uint32_t(i + 1), PixelFormat::YUV420P, 16, 15); });
  det.finish();
  const auto& r = det.lastResult();
  EXPECT_EQ(r.layout, ActiveLayout::Letterbox);
  EXPECT_EQ(r.classification, AspectClass::Letterboxed);
  EXPECT_NEAR(r.bars.top, 72, 2);
  EXPECT_NEAR(r.bars.bottom, 72, 2);
  EXPECT_EQ(r.bars.left, 0);
  EXPECT_EQ(r.bars.right, 0);
  EXPECT_NEAR(r.codedDar, k4x3, 1e-6);
  EXPECT_NEAR(r.activeAspect, k16x9, 0.03);
  EXPECT_EQ(aspectRatioName(r.activeAspect), "16:9");
  EXPECT_EQ(eventsWithCode(rec, "aspect_error_start").size(), 0u);
  EXPECT_EQ(eventsWithCode(rec, "active_area_change").size(), 0u);
}

TEST(AspectDetector, PillarboxInSixteenByNine) {
  AspectDetector det;
  feed(det, 0.0, 2.0, [](double t, int i) { return boxedFrame(640, 360, kPillarbox360, t, uint32_t(i + 1)); });
  const auto& r = det.lastResult();
  EXPECT_EQ(r.layout, ActiveLayout::Pillarbox);
  EXPECT_EQ(r.classification, AspectClass::Pillarboxed);
  EXPECT_NEAR(r.bars.left, 80, 2);
  EXPECT_NEAR(r.bars.right, 80, 2);
  EXPECT_EQ(r.bars.top, 0);
  EXPECT_NEAR(r.activeAspect, k4x3, 0.03);
  EXPECT_EQ(r.activeWidth, 640 - r.bars.left - r.bars.right);
}

TEST(AspectDetector, WindowboxIsAnErrorUnlessAllowed) {
  {
    AspectDetector det;
    EventRecorder rec;
    det.setEventSink(&rec, "test");
    feed(det, 0.0, 4.0, [](double t, int i) { return boxedFrame(640, 360, kWindowbox360, t, uint32_t(i + 1)); });
    det.finish();
    const auto& r = det.lastResult();
    EXPECT_EQ(r.layout, ActiveLayout::Windowbox);
    EXPECT_EQ(r.classification, AspectClass::AspectError);
    EXPECT_EQ(r.reason, AspectErrorReason::UnexpectedWindowbox);
    EXPECT_NEAR(r.activeAspect, k16x9, 0.04);
    EXPECT_EQ(eventsWithCode(rec, "aspect_error_start").size(), 1u);
    EXPECT_EQ(eventsWithCode(rec, "aspect_error_end").size(), 1u);
    ASSERT_EQ(det.errorSegments().size(), 1u);
    EXPECT_EQ(det.errorSegments()[0].reason, AspectErrorReason::UnexpectedWindowbox);
    EXPECT_NEAR(det.segments()[0].startSec, 0.0, 1e-6);
    EXPECT_NEAR(det.segments()[0].endSec, 4.0, 0.05);
  }
  {
    AspectDetector::Options o;
    o.allowWindowbox = true;
    AspectDetector det(o);
    feed(det, 0.0, 2.0, [](double t, int i) { return boxedFrame(640, 360, kWindowbox360, t, uint32_t(i + 1)); });
    EXPECT_EQ(det.lastResult().classification, AspectClass::Windowboxed);
  }
}

TEST(AspectDetector, DarkScenesDoNotTrigger) {
  AspectDetector::Options o;
  o.allowLetterbox = false;  // any (false) bar would become an error
  o.allowPillarbox = false;
  AspectDetector det(o);
  EventRecorder rec;
  det.setEventSink(&rec, "test");
  // 1) dark, low contrast scene over the whole frame (not black)
  feed(det, 0.0, 3.0, [](double t, int i) { return boxedFrame(640, 360, Box(), t, uint32_t(i + 1), PixelFormat::YUV420P, 1, 1, 10, 60); });
  EXPECT_EQ(det.lastResult().layout, ActiveLayout::FullFrame);
  // 2) night sky: top 35 % dark, no matching dark area at the bottom
  feed(det, 3.0, 3.0, [](double t, int i) {
    VideoFrame f = boxedFrame(640, 360, Box(), t, uint32_t(i + 1));
    fillRect(f, 0, 0, 640, 126, 17);
    return f;
  });
  EXPECT_EQ(det.lastResult().layout, ActiveLayout::FullFrame);
  // 3) short symmetric dark bands (1 s) - shorter than minDurationSec
  feed(det, 6.0, 1.0, [](double t, int i) { return boxedFrame(640, 360, Box{50, 50, 0, 0}, t, uint32_t(i + 1)); });
  // 4) fully black frames are skipped
  feed(det, 7.0, 1.0, [](double t, int) { return flatFrame(640, 360, 16, t); });
  feed(det, 8.0, 2.0, [](double t, int i) { return boxedFrame(640, 360, Box(), t, uint32_t(i + 1)); });
  det.finish();
  EXPECT_EQ(det.blackFramesSkipped(), 25);
  EXPECT_EQ(eventsWithCode(rec, "aspect_error_start").size(), 0u);
  EXPECT_TRUE(det.segments().empty());
  EXPECT_EQ(det.lastResult().classification, AspectClass::Ok);
}

TEST(AspectDetector, SubtitlesAndLogoInBarsStillLetterbox) {
  AspectDetector det;
  feed(det, 0.0, 2.0, [](double t, int i) {
    VideoFrame f = boxedFrame(720, 576, kLetterbox576, t, uint32_t(i + 1), PixelFormat::YUV420P, 16, 15);
    // two-line subtitle in the bottom bar: glyph-like blocks over the central 320 px
    for (int line = 0; line < 2; ++line) {
      const int y0 = 512 + line * 26;
      for (int x = 200; x < 520; x += 16) fillRect(f, x, y0, x + 9, y0 + 18, 235);
    }
    // station logo in the top-right corner of the top bar
    fillRect(f, 640, 16, 690, 56, 200);
    return f;
  });
  const auto& r = det.lastResult();
  EXPECT_EQ(r.layout, ActiveLayout::Letterbox);
  EXPECT_EQ(r.classification, AspectClass::Letterboxed);
  EXPECT_NEAR(r.bars.top, 72, 2);
  EXPECT_NEAR(r.bars.bottom, 72, 2);
  EXPECT_NEAR(r.activeAspect, k16x9, 0.03);
}

TEST(AspectDetector, TenBitFrames) {
  {
    AspectDetector det;
    feed(det, 0.0, 1.0, [](double t, int i) { return boxedFrame(720, 576, kLetterbox576, t, uint32_t(i + 1), PixelFormat::YUV420P10, 16, 15); });
    const auto& r = det.lastResult();
    EXPECT_EQ(r.classification, AspectClass::Letterboxed);
    EXPECT_NEAR(r.bars.top, 72, 2);
    EXPECT_NEAR(r.activeAspect, k16x9, 0.03);
  }
  {
    AspectDetector det;
    feed(det, 0.0, 1.0, [](double t, int i) { return boxedFrame(640, 360, kPillarbox360, t, uint32_t(i + 1), PixelFormat::P010); });
    EXPECT_EQ(det.lastResult().classification, AspectClass::Pillarboxed);
    EXPECT_NEAR(det.lastResult().bars.left, 80, 2);
  }
  {
    // 10-bit black (64) must be treated as black: fully black frames are skipped
    AspectDetector det;
    feed(det, 0.0, 0.4, [](double t, int) { return flatFrame(640, 360, 64, t, PixelFormat::YUV420P10); });
    EXPECT_EQ(det.blackFramesSkipped(), 10);
    EXPECT_FALSE(det.lastResult().valid);
  }
}

TEST(AspectDetector, EventStartEndTiming) {
  AspectDetector::Options o;
  o.allowLetterbox = false;
  AspectDetector det(o);
  EventRecorder rec;
  det.setEventSink(&rec, "test");
  auto full = [](double t, int i) { return boxedFrame(640, 480, Box(), t, uint32_t(i + 1)); };
  auto lb = [](double t, int i) { return boxedFrame(640, 480, kLetterbox480, t, uint32_t(i + 1)); };
  feed(det, 0.0, 3.0, full);
  feed(det, 3.0, 1.8, lb);  // up to 4.8 s: run is only 1.8 s long (minus the smoothing delay) - not reported yet
  EXPECT_EQ(eventsWithCode(rec, "aspect_error_start").size(), 0u);
  EXPECT_TRUE(det.inError());
  feed(det, 4.8, 0.8, lb);
  auto starts = eventsWithCode(rec, "aspect_error_start");
  ASSERT_EQ(starts.size(), 1u);
  EXPECT_NEAR(starts[0].details["start"].asDouble(), 3.0, 0.05);
  EXPECT_NEAR(double(starts[0].streamTimeNs) / 1e9, 3.0, 0.05);
  EXPECT_EQ(starts[0].category, "Video");
  EXPECT_EQ(starts[0].severity, Severity::Warning);
  EXPECT_EQ(starts[0].details["reason"].asString(), "letterbox_not_allowed");
  EXPECT_NEAR(starts[0].details["top"].asDouble(), 60, 2);
  EXPECT_NEAR(starts[0].details["bottom"].asDouble(), 60, 2);
  EXPECT_NEAR(starts[0].details["codedDar"].asDouble(), k4x3, 1e-6);
  EXPECT_NEAR(starts[0].details["activeAspect"].asDouble(), k16x9, 0.03);
  EXPECT_EQ(starts[0].details["afd"].asInt(), -1);
  feed(det, 5.6, 3.4, lb);
  feed(det, 9.0, 3.0, full);
  // short letterbox (1 s) - below minDurationSec
  feed(det, 12.0, 1.0, lb);
  feed(det, 13.0, 2.0, full);
  det.finish();
  auto ends = eventsWithCode(rec, "aspect_error_end");
  ASSERT_EQ(ends.size(), 1u);
  EXPECT_NEAR(ends[0].details["start"].asDouble(), 3.0, 0.05);
  EXPECT_NEAR(ends[0].details["end"].asDouble(), 9.0, 0.05);
  EXPECT_EQ(eventsWithCode(rec, "aspect_error_start").size(), 1u);
  ASSERT_EQ(det.segments().size(), 1u);
  EXPECT_NEAR(det.segments()[0].durationSec(), 6.0, 0.1);
  EXPECT_NEAR(det.totalErrorSec(), 6.0, 0.1);
  // full -> letterbox -> full -> letterbox -> full
  EXPECT_EQ(eventsWithCode(rec, "active_area_change").size(), 4u);
  EXPECT_EQ(det.activeAreaChanges(), 4);
  const auto changes = eventsWithCode(rec, "active_area_change");
  EXPECT_NEAR(double(changes[0].streamTimeNs) / 1e9, 3.0, 0.05);
  EXPECT_EQ(changes[0].details["layout"].asString(), "letterbox");
  EXPECT_EQ(changes[0].details["previousLayout"].asString(), "full_frame");

  Json j = det.toJson();
  EXPECT_EQ(j["segments"].size(), 1u);
  EXPECT_EQ(j["segments"][0]["reason"].asString(), "letterbox_not_allowed");
  EXPECT_EQ(j["last"]["layout"].asString(), "full_frame");
}

TEST(AspectDetector, OpenRunClosedByFinish) {
  AspectDetector::Options o;
  o.allowPillarbox = false;
  o.minDurationSec = 1.0;
  AspectDetector det(o);
  EventRecorder rec;
  det.setEventSink(&rec, "test");
  feed(det, 0.0, 3.0, [](double t, int i) { return boxedFrame(640, 360, kPillarbox360, t, uint32_t(i + 1)); });
  EXPECT_TRUE(det.inError());
  EXPECT_TRUE(det.toJson()["current"]["open"].asBool());
  det.finish();
  ASSERT_EQ(det.segments().size(), 1u);
  EXPECT_NEAR(det.segments()[0].startSec, 0.0, 1e-6);
  EXPECT_NEAR(det.segments()[0].endSec, 3.0, 0.05);
  EXPECT_EQ(det.errorSegments()[0].reason, AspectErrorReason::PillarboxNotAllowed);
  EXPECT_EQ(rec.countByCode("aspect_error_start"), 1u);
  EXPECT_EQ(rec.countByCode("aspect_error_end"), 1u);
}

TEST(AspectDetector, AfdMismatches) {
  using SF = AspectDetector::SignalledFormat;
  auto run = [](const AspectDetector::Options& o, const SF& sf, int w, int h, const Box& box, int sarN = 1, int sarD = 1) {
    AspectDetector det(o);
    det.setSignalledFormat(sf);
    feed(det, 0.0, 1.0, [&](double t, int i) { return boxedFrame(w, h, box, t, uint32_t(i + 1), PixelFormat::YUV420P, sarN, sarD); });
    return det.lastResult();
  };
  AspectDetector::Options o;
  // 16:9 letterbox in a 4:3 frame
  auto r = run(o, SF{0.0, 8}, 640, 480, kLetterbox480);  // AFD full frame -> error
  EXPECT_EQ(r.classification, AspectClass::AspectError);
  EXPECT_EQ(r.reason, AspectErrorReason::AfdFullFrameButBars);
  r = run(o, SF{0.0, 10}, 640, 480, kLetterbox480);  // AFD 16:9 (centre) -> correct
  EXPECT_EQ(r.classification, AspectClass::Letterboxed);
  EXPECT_EQ(r.afd, 10);
  r = run(o, SF{0.0, 9}, 640, 480, kLetterbox480);  // AFD 4:3 in 4:3 frame = full frame, but bars
  EXPECT_EQ(r.reason, AspectErrorReason::AfdFullFrameButBars);
  r = run(o, SF{0.0, 11}, 640, 480, kLetterbox480);  // AFD 14:9 but 16:9 measured
  EXPECT_EQ(r.reason, AspectErrorReason::AfdMismatch);
  // no AFD: fine by default, error when AFD is required ("signalled 4:3 but 16:9 letterbox without AFD")
  r = run(o, SF{0.0, -1}, 640, 480, kLetterbox480);
  EXPECT_EQ(r.classification, AspectClass::Letterboxed);
  AspectDetector::Options req;
  req.requireAfd = true;
  r = run(req, SF{0.0, -1}, 640, 480, kLetterbox480);
  EXPECT_EQ(r.reason, AspectErrorReason::LetterboxNotSignalled);
  r = run(req, SF{0.0, 0}, 640, 480, kLetterbox480);  // AFD 0 is undefined: same as none
  EXPECT_EQ(r.reason, AspectErrorReason::LetterboxNotSignalled);
  r = run(req, SF{0.0, 10}, 640, 480, kLetterbox480);
  EXPECT_EQ(r.classification, AspectClass::Letterboxed);

  // 16:9 frame
  r = run(o, SF{0.0, 9}, 640, 360, kPillarbox360);  // AFD 4:3 (centre) with pillarbox -> correct
  EXPECT_EQ(r.classification, AspectClass::Pillarboxed);
  r = run(o, SF{0.0, 8}, 640, 360, kPillarbox360);  // AFD full frame but pillarbox
  EXPECT_EQ(r.reason, AspectErrorReason::AfdFullFrameButBars);
  r = run(o, SF{0.0, 9}, 640, 360, Box());  // AFD 4:3 but picture uses the full width
  EXPECT_EQ(r.reason, AspectErrorReason::AfdMismatch);
  r = run(o, SF{0.0, 10}, 640, 360, Box());
  EXPECT_EQ(r.classification, AspectClass::Ok);
  r = run(req, SF{0.0, -1}, 640, 360, kPillarbox360);
  EXPECT_EQ(r.reason, AspectErrorReason::PillarboxNotSignalled);
  // 2.39:1 film letterboxed in a 16:9 frame: accepted with AFD 10 / without AFD, AFD 4 describes it exactly
  const Box scope{46, 46, 0, 0};  // 640x268 active ~ 2.39:1
  r = run(o, SF{0.0, 10}, 640, 360, scope);
  EXPECT_EQ(r.classification, AspectClass::Letterboxed);
  EXPECT_EQ(aspectRatioName(r.activeAspect), "2.39:1");
  r = run(req, SF{0.0, -1}, 640, 360, scope);
  EXPECT_EQ(r.classification, AspectClass::Letterboxed);
  r = run(o, SF{0.0, 4}, 640, 360, scope);
  EXPECT_EQ(r.classification, AspectClass::Letterboxed);
  r = run(o, SF{0.0, 4}, 640, 360, Box());
  EXPECT_EQ(r.reason, AspectErrorReason::AfdMismatch);

  // signalled DAR overrides width/height*SAR: 720x576 with SAR 1:1 but signalled 16:9, 4:3 pillarbox (90 px)
  r = run(o, SF{k16x9, 9}, 720, 576, Box{0, 0, 90, 90});
  EXPECT_NEAR(r.codedDar, k16x9, 1e-9);
  EXPECT_NEAR(r.activeAspect, k4x3, 0.03);
  EXPECT_EQ(r.classification, AspectClass::Pillarboxed);
  // SD 16:9 anamorphic (SAR 64:45) full frame + AFD 10
  r = run(o, SF{0.0, 10}, 720, 576, Box(), 64, 45);
  EXPECT_NEAR(r.codedDar, k16x9, 1e-6);
  EXPECT_EQ(r.classification, AspectClass::Ok);
}

TEST(AspectDetector, AfdErrorEventDetails) {
  AspectDetector det;
  EventRecorder rec;
  det.setEventSink(&rec, "src");
  det.setSignalledFormat({0.0, 8});
  feed(det, 0.0, 3.0, [](double t, int i) { return boxedFrame(640, 480, kLetterbox480, t, uint32_t(i + 1)); });
  det.setSignalledFormat({0.0, 10});  // signalling fixed
  feed(det, 3.0, 2.0, [](double t, int i) { return boxedFrame(640, 480, kLetterbox480, t, uint32_t(i + 1)); });
  det.finish();
  const auto starts = eventsWithCode(rec, "aspect_error_start");
  ASSERT_EQ(starts.size(), 1u);
  EXPECT_EQ(starts[0].source, "src");
  EXPECT_EQ(starts[0].details["afd"].asInt(), 8);
  EXPECT_EQ(starts[0].details["reason"].asString(), "afd_full_frame_but_bars");
  EXPECT_EQ(starts[0].details["layout"].asString(), "letterbox");
  const auto ends = eventsWithCode(rec, "aspect_error_end");
  ASSERT_EQ(ends.size(), 1u);
  EXPECT_NEAR(ends[0].details["end"].asDouble(), 3.0, 0.05);
  EXPECT_EQ(det.lastResult().classification, AspectClass::Letterboxed);
}

TEST(AspectDetector, ProfileParsingAndEngine) {
  std::string err;
  // parse / round trip
  {
    QcProfile p;
    ASSERT_TRUE(p.fromJson(Json::parse(R"({"name": "a", "detectors": {"aspect": {"enabled": true, "minDurationSec": 1.0, "allowLetterbox": false}}})", &err)).ok());
    EXPECT_TRUE(p.detectors.aspect.enabled);
    EXPECT_DOUBLE_EQ(*p.detectors.aspect.minDurationSec, 1.0);
    EXPECT_FALSE(p.detectors.aspect.allowLetterbox);
    EXPECT_TRUE(p.detectors.aspect.allowPillarbox);
    QcProfile q;
    ASSERT_TRUE(q.fromJson(p.toJson()).ok());
    EXPECT_EQ(q.toJson(), p.toJson());
    EXPECT_FALSE(p.fromJson(Json::parse(R"({"name": "a", "detectors": {"aspect": {"enable": true}}})", &err)).ok());
    EXPECT_FALSE(p.fromJson(Json::parse(R"({"name": "a", "detectors": {"aspect": {"enabled": 1}}})", &err)).ok());
    QcProfile none;
    ASSERT_TRUE(none.fromJson(Json::parse(R"({"name": "b"})", &err)).ok());
    EXPECT_FALSE(none.toJson()["detectors"].contains("aspect"));  // existing profiles serialise unchanged
  }
  auto runEngine = [&](const char* profileJson) {
    QcProfile p;
    EXPECT_TRUE(p.fromJson(Json::parse(profileJson, &err)).ok()) << err;
    QcOptions opt;
    opt.enableAudio = false;
    auto eng = std::make_unique<QcEngine>(p, opt);
    for (int i = 0; i < 100; ++i) eng->pushVideo(boxedFrame(640, 480, kLetterbox480, double(i) / kFps, uint32_t(i + 1)));
    eng->finish();
    return eng;
  };
  auto findItem = [](const QcReport& rep, const std::string& id) -> const QcItem* {
    for (const auto& it : rep.items)
      if (it.id == id) return &it;
    return nullptr;
  };
  {
    auto eng = runEngine(R"({"name": "strict", "detectors": {"aspect": {"enabled": true, "minDurationSec": 1.0, "allowLetterbox": false}}})");
    ASSERT_NE(eng->aspectDetector(), nullptr);
    const QcItem* it = findItem(eng->report(), "aspect");
    ASSERT_NE(it, nullptr);
    EXPECT_EQ(it->severity, QcSeverity::Fail);
    EXPECT_EQ(it->timeRanges.size(), 1u);
    EXPECT_TRUE(eng->report().measurements["video"].contains("aspect"));
    size_t starts = 0;
    for (const auto& e : eng->report().events)
      if (e.code == "aspect_error_start") ++starts;
    EXPECT_EQ(starts, 1u);
  }
  {
    auto eng = runEngine(R"({"name": "lenient", "detectors": {"aspect": {"enabled": true}}})");
    const QcItem* it = findItem(eng->report(), "aspect");
    ASSERT_NE(it, nullptr);
    EXPECT_EQ(it->severity, QcSeverity::Pass);
  }
  {
    auto eng = runEngine(R"({"name": "off"})");
    EXPECT_EQ(eng->aspectDetector(), nullptr);
    EXPECT_EQ(findItem(eng->report(), "aspect"), nullptr);
  }
}

TEST(AspectDetector, BlackGapEndsErrorRun) {
  AspectDetector::Options o;
  o.allowLetterbox = false;
  AspectDetector det(o);
  EventRecorder rec;
  det.setEventSink(&rec, "test");
  feed(det, 0.0, 4.0, [](double t, int i) { return boxedFrame(640, 480, kLetterbox480, t, uint32_t(i + 1)); });
  feed(det, 4.0, 1.0, [](double t, int) { return flatFrame(640, 480, 16, t); });
  feed(det, 5.0, 2.0, [](double t, int i) { return boxedFrame(640, 480, Box(), t, uint32_t(i + 1)); });
  det.finish();
  ASSERT_EQ(det.segments().size(), 1u);
  EXPECT_NEAR(det.segments()[0].startSec, 0.0, 1e-6);
  EXPECT_NEAR(det.segments()[0].endSec, 4.0, 1e-6);  // the black gap is not counted as aspect error
  EXPECT_EQ(rec.countByCode("aspect_error_end"), 1u);
  EXPECT_EQ(det.lastResult().layout, ActiveLayout::FullFrame);
}
