#include <gtest/gtest.h>

#include <atomic>
#include <cmath>

#include "mats/core/Event.h"
#include "mats/core/FileUtil.h"
#include "mats/qc/QcEngine.h"
#include "mats/qc/QcProfile.h"
#include "test_util.h"

using namespace mats;
using namespace mats::qc;
using namespace qctest;

namespace {
const char* kBundled[] = {"broadcast_hd_ebu_r128.json", "broadcast_atsc_a85.json", "ott_vod_h264_1080p.json", "ott_premium_vod_hevc_uhd.json",
                          "web_social_m16.json"};

QcProfile syntheticProfile() {
  std::string err;
  Json j = Json::parse(R"({
    "name": "synthetic", "version": "1",
    "container": {"allowed": ["mp4", "mpegts"]},
    "video": {"codecs": ["h264"], "resolutions": [{"width": 320, "height": 240}], "frameRates": [25], "scanType": "progressive",
              "bitDepths": [8], "chromaFormats": ["4:2:0"], "bitrateMin": 100, "bitrateMax": 50000, "durationMin": 1},
    "audio": {"codecs": ["aac"], "channels": [2], "sampleRates": [48000],
              "loudness": {"targetLufs": -20.0, "toleranceLu": 1.0, "maxTruePeakDbtp": -1.0, "maxLra": 20},
              "silence": {"maxDurationSec": 2.0, "startMaxSec": 1.0, "endMaxSec": 1.0}, "clipping": {"maxCount": 0}},
    "detectors": {"black": {"maxDurationSec": 2.0, "startMaxSec": 1.0, "endMaxSec": 1.0}, "freeze": {"maxDurationSec": 2.0},
                  "levels": {"maxIllegalFraction": 0.01}, "letterbox": {"allowed": true}},
    "timing": {"avSyncMaxMs": 40, "durationMatchMs": 500}
  })", &err);
  EXPECT_TRUE(err.empty()) << err;
  QcProfile p;
  Status st = p.fromJson(j);
  EXPECT_TRUE(st.ok()) << st.message();
  return p;
}
}  // namespace

TEST(QcProfile, LoadsAllBundledProfiles) {
  for (const char* name : kBundled) {
    const std::string path = joinPath(profilesDir(), name);
    QCTEST_REQUIRE_FILE(path);
    QcProfile p;
    Status st = p.load(path);
    ASSERT_TRUE(st.ok()) << name << ": " << st.message();
    EXPECT_FALSE(p.name.empty());
    EXPECT_FALSE(p.description.empty());
    EXPECT_TRUE(p.hasVideoSection);
    EXPECT_TRUE(p.hasAudioSection);
    EXPECT_TRUE(p.audio.loudness.targetLufs.has_value());
    EXPECT_TRUE(p.audio.loudness.maxTruePeakDbtp.has_value());
    // round trip through JSON
    QcProfile q;
    Status st2 = q.fromJson(p.toJson());
    ASSERT_TRUE(st2.ok()) << name << ": " << st2.message();
    EXPECT_EQ(q.name, p.name);
    EXPECT_EQ(q.video.codecs, p.video.codecs);
    EXPECT_EQ(q.audio.loudness.targetLufs, p.audio.loudness.targetLufs);
    EXPECT_EQ(q.toJson(), p.toJson());
  }
  QcProfile ebu;
  const std::string ebuPath = joinPath(profilesDir(), kBundled[0]);
  QCTEST_REQUIRE_FILE(ebuPath);
  ASSERT_TRUE(ebu.load(ebuPath).ok());
  EXPECT_DOUBLE_EQ(*ebu.audio.loudness.targetLufs, -23.0);
  EXPECT_DOUBLE_EQ(*ebu.audio.loudness.maxTruePeakDbtp, -1.0);
  EXPECT_DOUBLE_EQ(*ebu.audio.loudness.maxLra, 20.0);
  EXPECT_EQ(ebu.video.resolutions.size(), 2u);
  EXPECT_EQ(ebu.video.frameRates.size(), 2u);
}

TEST(QcProfile, RejectsBadProfiles) {
  std::string err;
  auto parse = [&](const char* text) { return Json::parse(text, &err); };
  QcProfile p;
  EXPECT_FALSE(p.fromJson(parse(R"({"description": "no name"})")).ok());
  EXPECT_FALSE(p.fromJson(parse(R"({"name": "x", "video": {"codec": ["h264"]}})")).ok());  // unknown key (typo)
  EXPECT_FALSE(p.fromJson(parse(R"({"name": "x", "video": {"codecs": "h264"}})")).ok());   // wrong type
  EXPECT_FALSE(p.fromJson(parse(R"({"name": "x", "video": {"scanType": "sometimes"}})")).ok());
  EXPECT_FALSE(p.fromJson(parse(R"({"name": "x", "audio": {"loudness": {"targetLufs": "-23"}}})")).ok());
  EXPECT_FALSE(p.fromJson(parse(R"({"name": "x", "audio": {"loudness": {"toleranceLu": 1}}})")).ok());  // tolerance without target
  EXPECT_FALSE(p.fromJson(parse(R"({"name": "x", "video": {"bitrateMin": 5000, "bitrateMax": 100}})")).ok());
  EXPECT_FALSE(p.fromJson(parse(R"({"name": "x", "video": {"resolutions": [{"width": 1920}]}})")).ok());
  EXPECT_FALSE(p.fromJson(parse(R"([1,2,3])")).ok());
  EXPECT_FALSE(QcProfile::validateSchema(parse(R"({"name": "x", "bogus": 1})")).ok());
  EXPECT_TRUE(QcProfile::validateSchema(parse(R"({"name": "x"})")).ok());
  EXPECT_FALSE(p.load("/nonexistent/profile.json").ok());
  // a minimal profile is fine and leaves everything unconstrained
  ASSERT_TRUE(p.fromJson(parse(R"({"name": "minimal", "version": 2})")).ok());
  EXPECT_EQ(p.name, "minimal");
  EXPECT_EQ(p.version, "2");
  EXPECT_FALSE(p.hasVideoSection);
  EXPECT_TRUE(p.video.codecs.empty());
}

TEST(QcEngine, SyntheticSourceFailsBlackAndLoudness) {
  const std::string ebuPath = joinPath(profilesDir(), kBundled[0]);
  QCTEST_REQUIRE_FILE(ebuPath);
  QcProfile profile;
  ASSERT_TRUE(profile.load(ebuPath).ok());

  SyntheticSource::Config cfg;
  cfg.durationSec = 8.0;
  cfg.blackRanges = {{2.0, 5.0}};         // 3 s black > 2 s allowed
  cfg.toneAmplitude = dbToLin(-38.06);    // stereo 1 kHz sine at L dBFS peak = L LUFS (EBU Tech 3341 #1) -> -38.06 LUFS
  SyntheticSource src(cfg);

  EventRecorder rec;
  QcOptions opt;
  opt.eventSink = &rec;
  QcEngine engine(profile, opt);
  int progressCalls = 0;
  double lastPos = 0.0;
  Status st = engine.run(src, [&](double frac, double pos) {
    ++progressCalls;
    lastPos = pos;
    EXPECT_GE(frac, 0.0);
    EXPECT_LE(frac, 1.0);
  });
  ASSERT_TRUE(st.ok()) << st.message();
  const QcReport& r = engine.report();
  EXPECT_GT(progressCalls, 2);
  EXPECT_NEAR(lastPos, 8.0, 0.1);
  EXPECT_EQ(r.fileName, "synthetic_test.mp4");
  EXPECT_EQ(r.profileName, profile.name);
  EXPECT_EQ(r.overall, QcSeverity::Fail);
  EXPECT_NEAR(r.durationSec, 8.0, 0.01);

  const QcItem* black = r.find("black.max");
  ASSERT_NE(black, nullptr);
  EXPECT_EQ(black->severity, QcSeverity::Fail);
  ASSERT_EQ(black->timeRanges.size(), 1u);
  EXPECT_NEAR(black->timeRanges[0].startSec, 2.0, 0.01);
  EXPECT_NEAR(black->timeRanges[0].endSec, 5.0, 0.01);

  const QcItem* loud = r.find("loudness.integrated");
  ASSERT_NE(loud, nullptr);
  EXPECT_EQ(loud->severity, QcSeverity::Fail);
  EXPECT_NE(loud->message.find("below target"), std::string::npos);

  const QcItem* res = r.find("video.resolution");
  ASSERT_NE(res, nullptr);
  EXPECT_EQ(res->severity, QcSeverity::Fail);  // 320x240 is not HD

  // pass items
  const QcItem* container = r.find("container.format");
  ASSERT_NE(container, nullptr);
  EXPECT_EQ(container->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("video.codec")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("video.frameRate")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("audio.codec")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("audio.sampleRate")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("loudness.truePeak")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("freeze.max")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("silence.max")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("clipping")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("decode.errors")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("timing.avSync")->severity, QcSeverity::Pass);
  EXPECT_GT(r.count(QcSeverity::Pass), 8u);

  // events were forwarded live and recorded
  EXPECT_EQ(rec.countByCode("black_frame_start"), 1u);
  EXPECT_EQ(rec.countByCode("black_frame_end"), 1u);
  EXPECT_FALSE(r.events.empty());

  // measurements and outputs
  EXPECT_NEAR(r.measurements["loudness"]["integratedLufs"].asDouble(), -38.06, 0.2);
  EXPECT_EQ(r.measurements["video"]["black"]["segments"].size(), 1u);
  Json j = r.toJson();
  EXPECT_EQ(j["overall"].asString(), "fail");
  EXPECT_EQ(j["items"].size(), r.items.size());
  EXPECT_EQ(j["fileName"].asString(), "synthetic_test.mp4");
  std::string html = r.toHtml();
  EXPECT_NE(html.find("synthetic_test.mp4"), std::string::npos);
  EXPECT_NE(html.find("black.max"), std::string::npos);
  EXPECT_NE(html.find("loudness.integrated"), std::string::npos);
  EXPECT_NE(html.find("<html"), std::string::npos);
  std::string csv = r.toCsv();
  EXPECT_NE(csv.find("id,category,severity"), std::string::npos);
  EXPECT_NE(csv.find("black.max"), std::string::npos);
  // live detector access
  EXPECT_EQ(engine.blackDetector().segments().size(), 1u);
  ASSERT_NE(engine.loudness(), nullptr);
  EXPECT_NEAR(engine.loudness()->integrated(), -38.06, 0.2);
  EXPECT_EQ(engine.audioStreamIndices().size(), 1u);
}

TEST(QcEngine, SyntheticSourcePassesMatchingProfile) {
  QcProfile profile = syntheticProfile();
  SyntheticSource::Config cfg;
  cfg.durationSec = 6.0;
  cfg.toneAmplitude = dbToLin(-20.0);  // stereo 1 kHz at -20 dBFS peak = -20 LUFS (EBU Tech 3341 #1), the profile target
  SyntheticSource src(cfg);
  QcEngine engine(profile);
  ASSERT_TRUE(engine.run(src).ok());
  const QcReport& r = engine.report();
  for (const auto& i : r.items) EXPECT_NE(i.severity, QcSeverity::Fail) << i.id << ": " << i.message << " (" << i.measured << ")";
  EXPECT_NE(r.overall, QcSeverity::Fail);
  EXPECT_EQ(r.find("loudness.integrated")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("black.max")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("video.resolution")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("timing.durationMatch")->severity, QcSeverity::Pass);
  EXPECT_EQ(r.find("levels.illegal")->severity, QcSeverity::Pass);
}

TEST(QcEngine, DetectsSilenceFreezeAvSyncAndDecodeErrors) {
  QcProfile profile = syntheticProfile();
  SyntheticSource::Config cfg;
  cfg.durationSec = 8.0;
  cfg.toneAmplitude = dbToLin(-20.0);
  cfg.silenceRanges = {{3.0, 6.0}};  // 3 s > 2 s allowed
  cfg.freezeRanges = {{1.0, 4.0}};   // 3 s > 2 s allowed
  cfg.audioOffsetSec = 0.1;          // 100 ms A/V offset > 40 ms
  cfg.decodeErrors = 2;
  SyntheticSource src(cfg);
  QcEngine engine(profile);
  ASSERT_TRUE(engine.run(src).ok());
  const QcReport& r = engine.report();
  EXPECT_EQ(r.find("silence.max")->severity, QcSeverity::Fail);
  EXPECT_EQ(r.find("freeze.max")->severity, QcSeverity::Fail);
  ASSERT_EQ(r.find("freeze.max")->timeRanges.size(), 1u);
  EXPECT_NEAR(r.find("freeze.max")->timeRanges[0].startSec, 1.0, 0.05);
  EXPECT_NEAR(r.find("freeze.max")->timeRanges[0].endSec, 4.0, 0.05);
  EXPECT_EQ(r.find("timing.avSync")->severity, QcSeverity::Fail);
  EXPECT_NE(r.find("timing.avSync")->measured.find("+100.0 ms"), std::string::npos);
  EXPECT_EQ(r.find("decode.errors")->severity, QcSeverity::Fail);
  EXPECT_EQ(r.overall, QcSeverity::Fail);
}

TEST(QcEngine, PushModeAndCancel) {
  QcProfile profile = syntheticProfile();
  SyntheticSource::Config cfg;
  cfg.durationSec = 4.0;
  cfg.toneAmplitude = dbToLin(-20.0);
  cfg.blackRanges = {{0.0, 0.5}};  // short black at start within the 1 s allowance
  SyntheticSource src(cfg);
  {
    QcEngine engine(profile);
    engine.setDescriptor(src.descriptor());
    VideoFrame vf;
    AudioFrame af;
    while (true) {
      StreamDescriptor::Kind k = src.next(&vf, &af);
      if (k == StreamDescriptor::Kind::Video) engine.pushVideo(vf);
      else if (k == StreamDescriptor::Kind::Audio) engine.pushAudio(af);
      else break;
    }
    engine.noteDecodeErrors(0);
    const QcReport& r = engine.finish();
    EXPECT_TRUE(engine.finished());
    EXPECT_EQ(r.find("black.start")->severity, QcSeverity::Pass);
    EXPECT_NEAR(r.find("black.start")->timeRanges.at(0).endSec, 0.5, 0.05);
    EXPECT_EQ(r.find("black.max")->severity, QcSeverity::Pass);
    for (const auto& i : r.items) EXPECT_NE(i.severity, QcSeverity::Fail) << i.id << ": " << i.message << " (" << i.measured << ")";
    EXPECT_NE(r.overall, QcSeverity::Fail);
    EXPECT_NEAR(r.durationSec, 4.0, 0.05);
  }
  {
    SyntheticSource src2(cfg);
    QcEngine engine(profile);
    std::atomic<bool> cancel{true};
    Status st = engine.run(src2, nullptr, &cancel);
    EXPECT_FALSE(st.ok());
    EXPECT_TRUE(engine.report().cancelled);
    EXPECT_TRUE(engine.finished());
  }
}

TEST(QcEngine, MissingStreamsAreReported) {
  QcProfile profile = syntheticProfile();
  SyntheticSource::Config cfg;
  cfg.durationSec = 2.0;
  cfg.withAudio = false;
  SyntheticSource src(cfg);
  QcEngine engine(profile);
  ASSERT_TRUE(engine.run(src).ok());
  const QcItem* a = engine.report().find("audio.present");
  ASSERT_NE(a, nullptr);
  EXPECT_EQ(a->severity, QcSeverity::Fail);
  EXPECT_EQ(engine.loudness(), nullptr);
}
