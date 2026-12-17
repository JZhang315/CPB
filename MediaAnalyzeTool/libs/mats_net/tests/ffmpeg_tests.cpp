// FfmpegSource: libavformat demux -> MPEG-TS remux of local files (no network). Skipped without FFmpeg / test data.
#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/FileUtil.h"
#include "mats/core/Time.h"
#include "mats/net/FfmpegSource.h"
#include "mats/net/NetworkMonitor.h"

using namespace mats::net;

namespace {
const std::string kMp4 = std::string(MATS_TESTDATA_DIR) + "/mp4_h264.mp4";
const std::string kMkv = std::string(MATS_TESTDATA_DIR) + "/mkv_hevc.mkv";
}  // namespace

TEST(FfmpegSource, RemuxesLocalMp4ToAlignedTransportStream) {
  if (!FfmpegSource::available()) GTEST_SKIP() << "built without FFmpeg";
  if (!mats::fileExists(kMp4)) GTEST_SKIP() << "missing " << kMp4;
  mats::Status st;
  std::unique_ptr<InputSource> src = SourceFactory::create("file://" + kMp4 + "?type=ffmpeg&chunk=10000", SourceOptions(), &st);
  ASSERT_TRUE(src) << st.message();
  FfmpegSource* ff = dynamic_cast<FfmpegSource*>(src.get());
  ASSERT_NE(ff, nullptr);
  EXPECT_FALSE(src->isNetwork());
  ASSERT_TRUE(src->open().ok()) << src->stats().lastError;
  const mats::Json info = ff->streamInfo();
  EXPECT_EQ(info.get("remuxedTo", ""), "mpegts");
  const mats::Json& streams = info["streams"];
  ASSERT_TRUE(streams.isArray());
  bool sawH264 = false;
  for (size_t i = 0; i < streams.size(); ++i)
    if (streams.at(i).get("codec", "") == "h264") sawH264 = true;
  EXPECT_TRUE(sawH264);
  size_t total = 0;
  size_t chunks = 0;
  mats::Stopwatch sw;
  while (!src->eof() && sw.elapsedSec() < 30.0) {
    DataChunk c;
    mats::Status s = src->read(&c, 200);
    ASSERT_TRUE(s.ok()) << s.message();
    if (c.data.empty()) continue;
    ++chunks;
    EXPECT_EQ(c.hint, ContentHint::TS);
    EXPECT_EQ(c.data.size() % 188, 0u);
    EXPECT_EQ(c.data[0], 0x47);
    EXPECT_LE(c.data.size(), 10000u);
    total += c.data.size();
  }
  EXPECT_TRUE(src->eof());
  EXPECT_GT(chunks, 10u);
  EXPECT_GT(total, 100000u);
  EXPECT_EQ(src->stats().bytes, total);
  EXPECT_NE(src->description().find("mov"), std::string::npos);  // libavformat "mov,mp4,m4a,3gp,3g2,mj2" demuxer
  src->close();
  EXPECT_FALSE(src->isOpen());
}

TEST(FfmpegSource, MissingFileFailsAndInterruptStopsDemuxThread) {
  if (!FfmpegSource::available()) GTEST_SKIP() << "built without FFmpeg";
  FfmpegSource missing("ffmpeg:///nonexistent/dir/clip.mkv");
  EXPECT_FALSE(missing.open().ok());
  EXPECT_FALSE(missing.stats().lastError.empty());
  if (!mats::fileExists(kMkv)) GTEST_SKIP() << "missing " << kMkv;
  // run through NetworkMonitor: stop() must interrupt and join promptly
  NetworkMonitor mon;
  mon.setReadTimeoutMs(5000);  // long reads: stop() relies on interrupt()
  ASSERT_TRUE(mon.addSource("mkv", "ffmpeg://" + kMkv).ok());
  ASSERT_TRUE(mon.start().ok());
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  mats::Stopwatch sw;
  mon.stop();
  EXPECT_LT(sw.elapsedMs(), 2000.0);
  SourceStatus s;
  ASSERT_TRUE(mon.sourceStatus("mkv", &s));
  EXPECT_FALSE(s.state == SourceState::Connecting);
}
