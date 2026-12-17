#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <set>
#include <thread>

#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/media/AudioDecoder.h"
#include "mats/media/Demuxer.h"
#include "mats/media/FfmpegLog.h"
#include "mats/media/ImageWriter.h"
#include "mats/media/MediaProbe.h"
#include "mats/media/MediaReader.h"
#include "mats/media/QualityRunner.h"
#include "mats/media/Scaler.h"
#include "mats/media/VideoDecoder.h"
#include "mats/quality/Metrics.h"
#include "mats/yuv/YuvReader.h"

using namespace mats;
using namespace mats::media;

namespace {
std::string testFile(const char* name) { return joinPath(MATS_TESTDATA_DIR, name); }
#define SKIP_IF_MISSING(path) \
  if (!fileExists(path)) GTEST_SKIP() << "missing test file " << (path)

struct Env : ::testing::Environment {
  void SetUp() override { installFfmpegLogRouting(LogLevel::Error); }
};
const ::testing::Environment* const kEnv = ::testing::AddGlobalTestEnvironment(new Env);
}  // namespace

TEST(FfmpegLog, VersionAndDecoders) {
  std::string v = ffmpegVersionString();
  EXPECT_NE(v.find("libavcodec"), std::string::npos);
  std::printf("[ info     ] %s\n", v.c_str());
  EXPECT_TRUE(supportsDecoder("h264"));
  EXPECT_TRUE(supportsDecoder("hevc"));
  EXPECT_TRUE(supportsDecoder("mpeg2video"));
  EXPECT_FALSE(supportsDecoder("no_such_codec_xyz"));
  EXPECT_GT(listDecoders(true).size(), 50u);
  EXPECT_GT(listDemuxers().size(), 50u);
  EXPECT_EQ(canonicalCodecName("h265"), "hevc");
  EXPECT_EQ(canonicalCodecName("libdav1d"), "av1");
  EXPECT_EQ(canonicalCodecName("aac"), "aac");
}

TEST(MediaProbe, AllTestFiles) {
  const char* files[] = {"mp4_h264.mp4", "mp4_hevc_frag.mp4", "mov_h264.mov", "mkv_hevc.mkv", "webm_av1.webm", "avi_mpeg4.avi",
                         "ts_multi.ts", "ts_hevc.ts", "ps_mpeg2.mpg", "es_h264.264", "es_hevc.265", "es_mpeg2.m2v", "es_av1.obu",
                         "es_av1.ivf", "qc_black_freeze.mp4", "es_aac.aac", "es_ac3.ac3", "es_mp2.mp2"};
  int probed = 0;
  for (const char* f : files) {
    std::string p = testFile(f);
    if (!fileExists(p)) continue;
    MediaDescriptor d;
    Status s = probe(p, &d);
    EXPECT_TRUE(s.ok()) << f << ": " << s.message();
    if (!s.ok()) continue;
    EXPECT_FALSE(d.container.empty()) << f;
    EXPECT_GE(d.streams.size(), 1u) << f;
    EXPECT_GT(d.sizeBytes, 0) << f;
    ++probed;
  }
  if (probed == 0) GTEST_SKIP() << "no test media";
}

TEST(MediaProbe, Mp4Details) {
  std::string p = testFile("mp4_h264.mp4");
  SKIP_IF_MISSING(p);
  MediaDescriptor d;
  ASSERT_TRUE(probe(p, &d).ok());
  EXPECT_NE(d.container.find("mp4"), std::string::npos);
  EXPECT_NEAR(d.durationSec, 8.0, 0.1);
  EXPECT_GT(d.bitrate, 1000000);
  ASSERT_EQ(d.streams.size(), 2u);
  const StreamDescriptor* v = d.firstVideo();
  const StreamDescriptor* a = d.firstAudio();
  ASSERT_TRUE(v && a);
  EXPECT_EQ(v->codec, "h264");
  EXPECT_EQ(v->profile, "High");
  EXPECT_EQ(v->level, 30);
  EXPECT_EQ(v->width, 640);
  EXPECT_EQ(v->height, 360);
  EXPECT_GE(v->codedWidth, 640);
  EXPECT_GE(v->codedHeight, 360);
  EXPECT_NEAR(v->frameRate, 25.0, 1e-6);
  EXPECT_EQ(v->frameCount, 200);
  EXPECT_EQ(v->pixelFormat, PixelFormat::YUV420P);
  EXPECT_EQ(v->bitDepth, 8);
  EXPECT_EQ(v->chromaFormat, "4:2:0");
  EXPECT_TRUE(v->hasBFrames);
  EXPECT_FALSE(v->interlaced);
  EXPECT_EQ(v->sarNum, 1);
  EXPECT_EQ(v->extra["codecTag"].asString(), "avc1");
  EXPECT_EQ(a->codec, "aac");
  EXPECT_EQ(a->sampleRate, 48000);
  EXPECT_EQ(a->channels, 1);
  EXPECT_EQ(a->channelLayout, "mono");
  EXPECT_EQ(a->profile, "LC");
  Json j = probeJson(p);
  EXPECT_EQ(j["streams"].size(), 2u);
  EXPECT_TRUE(probeJson("/nonexistent/file.mp4").contains("error"));
}

TEST(MediaProbe, TsProgramsHevc10AndOthers) {
  std::string ts = testFile("ts_multi.ts");
  SKIP_IF_MISSING(ts);
  MediaDescriptor d;
  ASSERT_TRUE(probe(ts, &d).ok());
  EXPECT_EQ(d.container, "mpegts");
  ASSERT_EQ(d.streams.size(), 4u);
  EXPECT_EQ(d.metadata["programs"].size(), 2u);
  EXPECT_EQ(d.metadata["programs"][0]["name"].asString(), "MATS Service One");
  EXPECT_EQ(d.metadata["programs"][1]["number"].asInt(), 2);
  EXPECT_EQ(d.metadata["programs"][0]["pids"].size(), 2u);
  std::multiset<std::string> codecs;
  for (const StreamDescriptor& s : d.streams) codecs.insert(s.codec);
  EXPECT_EQ(codecs.count("h264"), 1u);
  EXPECT_EQ(codecs.count("aac"), 1u);
  EXPECT_EQ(codecs.count("mpeg2video"), 1u);
  EXPECT_EQ(codecs.count("mp2"), 1u);
  EXPECT_EQ(d.streams[0].id, 0x100);  // PID
  EXPECT_EQ(d.streams[0].extra["programs"][0].asInt(), 1);
  EXPECT_EQ(d.streams[2].extra["programs"][0].asInt(), 2);
  EXPECT_NEAR(d.startTimeSec, 1.4587, 0.01);

  std::string hevc = testFile("ts_hevc.ts");
  if (fileExists(hevc)) {
    MediaDescriptor h;
    ASSERT_TRUE(probe(hevc, &h).ok());
    const StreamDescriptor* v = h.firstVideo();
    ASSERT_TRUE(v);
    EXPECT_EQ(v->codec, "hevc");
    EXPECT_EQ(v->bitDepth, 10);
    EXPECT_EQ(v->pixelFormat, PixelFormat::YUV420P10);
    EXPECT_EQ(v->profile, "Main 10");
    const StreamDescriptor* a = h.firstAudio();
    ASSERT_TRUE(a);
    EXPECT_EQ(a->codec, "ac3");
  }
  std::string webm = testFile("webm_av1.webm");
  if (fileExists(webm)) {
    MediaDescriptor w;
    ASSERT_TRUE(probe(webm, &w).ok());
    ASSERT_TRUE(w.firstVideo() && w.firstAudio());
    EXPECT_EQ(w.firstVideo()->codec, "av1");
    EXPECT_EQ(w.firstAudio()->codec, "opus");
  }
  std::string avi = testFile("avi_mpeg4.avi");
  if (fileExists(avi)) {
    MediaDescriptor w;
    ASSERT_TRUE(probe(avi, &w).ok());
    ASSERT_TRUE(w.firstVideo() && w.firstAudio());
    EXPECT_EQ(w.firstVideo()->codec, "mpeg4");
    EXPECT_EQ(w.firstAudio()->codec, "mp3");
    EXPECT_EQ(w.container, "avi");
  }
  // program selection + countFrames on a raw ES
  std::string es = testFile("es_h264.264");
  if (fileExists(es)) {
    ProbeOptions o;
    o.countFrames = true;
    MediaDescriptor e;
    ASSERT_TRUE(probe(es, &e, o).ok());
    EXPECT_EQ(e.container, "h264");
    ASSERT_EQ(e.streams.size(), 1u);
    EXPECT_EQ(e.streams[0].frameCount, 100);
  }
}

TEST(VideoDecoder, DecodeMp4Fully) {
  std::string p = testFile("mp4_h264.mp4");
  SKIP_IF_MISSING(p);
  Demuxer dmx;
  ASSERT_TRUE(dmx.open(p).ok());
  int vs = dmx.descriptor().firstVideo()->index;
  VideoDecoder dec;
  VideoDecoderOptions o;
  o.exportMotionVectors = true;
  o.exportQp = true;
  ASSERT_TRUE(dec.open(dmx, vs, o).ok());
  EXPECT_EQ(dec.codecName(), "h264");
  std::vector<VideoFrame> frames;
  MediaPacket pkt;
  auto drain = [&] {
    VideoFrame f;
    DecodeResult r;
    while ((r = dec.receive(&f)) == DecodeResult::Frame) frames.push_back(std::move(f));
    return r;
  };
  int videoPackets = 0;
  while (dmx.readPacket(&pkt)) {
    if (pkt.streamIndex != vs) continue;
    ++videoPackets;
    EXPECT_TRUE(pkt.hasPts());
    EXPECT_EQ(pkt.timeBaseDen, 12800);
    if (videoPackets == 1) {
      EXPECT_TRUE(pkt.keyFrame);
      EXPECT_NEAR(pkt.ptsSec, 0.0, 1e-9);
    }
    ASSERT_TRUE(dec.send(pkt).ok());
    drain();
  }
  EXPECT_TRUE(dmx.eof());
  EXPECT_EQ(videoPackets, 200);
  ASSERT_TRUE(dec.flush().ok());
  EXPECT_EQ(drain(), DecodeResult::Eof);
  ASSERT_EQ(frames.size(), 200u);
  EXPECT_EQ(dec.decodeErrors(), 0);
  EXPECT_EQ(dec.framesDecoded(), 200);
  std::set<char> types;
  bool mvSeen = false, qpSeen = false;
  int64_t lastPts = INT64_MIN;
  for (size_t i = 0; i < frames.size(); ++i) {
    const VideoFrame& f = frames[i];
    EXPECT_EQ(f.width, 640);
    EXPECT_EQ(f.height, 360);
    EXPECT_EQ(f.format, PixelFormat::YUV420P);
    EXPECT_GT(f.pts, lastPts);
    lastPts = f.pts;
    EXPECT_NEAR(f.timeSec, double(i) / 25.0, 1e-6);
    EXPECT_EQ(f.displayIndex, int64_t(i));
    EXPECT_GT(f.pktSize, 0);
    EXPECT_GE(f.pktPos, 0);
    types.insert(char(f.pictType));
    ASSERT_TRUE(f.analysis != nullptr);
    EXPECT_EQ(f.analysis->blockGridW, 16);
    if (!f.analysis->motionVectors.empty()) {
      mvSeen = true;
      EXPECT_NE(f.pictType, PictureType::I);
      const MotionVector& mv = f.analysis->motionVectors.front();
      EXPECT_TRUE(mv.source == -1 || mv.source == 1);
      EXPECT_GT(mv.w, 0);
    }
    if (!f.analysis->blocks.empty()) {
      qpSeen = true;
      EXPECT_EQ(f.analysis->blocks.size(), size_t(40 * 23));  // 640/16 x ceil(360/16)
      for (const BlockParams& b : f.analysis->blocks) {
        EXPECT_GE(b.qp, 0);
        EXPECT_LE(b.qp, 51);
        EXPECT_EQ(b.w, 16);
      }
      EXPECT_GE(f.analysis->qpMin, 0);
      EXPECT_LE(f.analysis->qpMax, 51);
      EXPECT_GE(f.analysis->qpAvg, double(f.analysis->qpMin));
    }
  }
  EXPECT_TRUE(frames[0].keyFrame);
  EXPECT_EQ(frames[0].pictType, PictureType::I);
  EXPECT_EQ(frames[0].frameIndex, 0);
  EXPECT_TRUE(types.count('I'));
  EXPECT_TRUE(types.count('P'));
  EXPECT_TRUE(types.count('B'));
  EXPECT_TRUE(mvSeen);
  EXPECT_TRUE(qpSeen);
  // decode order index differs from display order for B frames
  bool reordered = false;
  for (const VideoFrame& f : frames)
    if (f.frameIndex != f.displayIndex) reordered = true;
  EXPECT_TRUE(reordered);
  // ffprobe: frame 1 (display) is a B frame with coded_picture_number 2
  EXPECT_EQ(frames[1].pictType, PictureType::B);
  EXPECT_EQ(frames[1].frameIndex, 2);
}

TEST(VideoDecoder, Mpeg2QpExportAndRawEs) {
  std::string ps = testFile("ps_mpeg2.mpg");
  if (fileExists(ps)) {
    Demuxer dmx;
    ASSERT_TRUE(dmx.open(ps).ok());
    int vs = dmx.descriptor().firstVideo()->index;
    VideoDecoder dec;
    VideoDecoderOptions o;
    o.exportQp = true;
    o.exportMotionVectors = true;
    ASSERT_TRUE(dec.open(dmx, vs, o).ok());
    MediaPacket pkt;
    int frames = 0;
    bool qpSeen = false, mvSeen = false;
    while (dmx.readPacket(&pkt) && frames < 30) {
      if (pkt.streamIndex != vs) continue;
      dec.send(pkt);
      VideoFrame f;
      while (dec.receive(&f) == DecodeResult::Frame) {
        ++frames;
        ASSERT_TRUE(f.analysis != nullptr);
        EXPECT_EQ(f.analysis->blockGridW, 16);
        if (!f.analysis->blocks.empty()) {
          qpSeen = true;
          for (const BlockParams& b : f.analysis->blocks) {
            EXPECT_GE(b.qp, 1);
            EXPECT_LE(b.qp, 31);
          }
        }
        if (!f.analysis->motionVectors.empty()) mvSeen = true;
      }
    }
    EXPECT_GT(frames, 10);
    EXPECT_TRUE(qpSeen);
    EXPECT_TRUE(mvSeen);
    EXPECT_EQ(dec.decodeErrors(), 0);
  }
  // raw Annex-B H.264 through openRaw/sendRaw in arbitrary chunks
  std::string es = testFile("es_h264.264");
  SKIP_IF_MISSING(es);
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(readFile(es, &bytes).ok());
  VideoDecoder raw;
  ASSERT_TRUE(raw.openRaw("h264").ok());
  int frames = 0;
  size_t off = 0;
  const size_t chunk = 4096;
  while (off < bytes.size()) {
    size_t n = std::min(chunk, bytes.size() - off);
    ASSERT_TRUE(raw.sendRaw(bytes.data() + off, n).ok());
    off += n;
    VideoFrame f;
    while (raw.receive(&f) == DecodeResult::Frame) {
      ++frames;
      EXPECT_EQ(f.width, 640);
    }
  }
  ASSERT_TRUE(raw.flush().ok());
  VideoFrame f;
  while (raw.receive(&f) == DecodeResult::Frame) ++frames;
  EXPECT_EQ(frames, 100);
  EXPECT_EQ(raw.decodeErrors(), 0);
  EXPECT_EQ(raw.stream().width, 640);
  EXPECT_EQ(raw.stream().codec, "h264");
  // unknown codec
  VideoDecoder bad;
  EXPECT_FALSE(bad.openRaw("nonsense").ok());
}

TEST(MediaReader, EsFilesAndInterleaved) {
  struct Case { const char* file; int frames; const char* codec; };
  const Case cases[] = {{"es_av1.ivf", 50, "av1"}, {"es_hevc.265", 100, "hevc"}, {"es_mpeg2.m2v", 100, "mpeg2video"}, {"es_av1.obu", 50, "av1"}, {"webm_av1.webm", 50, "av1"}};
  int ran = 0;
  for (const Case& c : cases) {
    std::string p = testFile(c.file);
    if (!fileExists(p)) continue;
    MediaReader r;
    ReaderOptions o;
    o.decodeAudio = false;
    Status s = r.open(p, o);
    if (!s.ok() && std::string(c.codec) == "av1" && !supportsDecoder("av1")) continue;
    ASSERT_TRUE(s.ok()) << c.file << ": " << s.message();
    EXPECT_EQ(r.descriptor().firstVideo()->codec, c.codec) << c.file;
    VideoFrame f;
    int n = 0;
    while (r.nextVideo(&f)) {
      ++n;
      EXPECT_EQ(f.width, 640);
      if (std::string(c.codec) == "hevc" || std::string(c.codec) == "av1") {
        EXPECT_EQ(f.analysis->blockGridW, 64);
      }
    }
    EXPECT_EQ(n, c.frames) << c.file;
    EXPECT_EQ(r.decodeErrors(), 0) << c.file;
    EXPECT_TRUE(r.endOfStream());
    ++ran;
  }
  if (ran == 0) GTEST_SKIP();
  // interleaved reading of mp4 (video + audio)
  std::string mp4 = testFile("mp4_h264.mp4");
  SKIP_IF_MISSING(mp4);
  MediaReader r;
  ASSERT_TRUE(r.open(mp4).ok());
  EXPECT_EQ(r.selectedVideoStream(), 0);
  EXPECT_EQ(r.selectedAudioStream(), 1);
  VideoFrame v;
  AudioFrame a;
  int nv = 0, na = 0;
  int64_t samples = 0;
  double lastT = -1;
  int outOfOrder = 0;
  StreamDescriptor::Kind k;
  while ((k = r.next(&v, &a)) != StreamDescriptor::Kind::Unknown) {
    double t;
    if (k == StreamDescriptor::Kind::Video) {
      ++nv;
      t = v.timeSec;
    } else {
      ++na;
      samples += a.nbSamples;
      EXPECT_EQ(a.sampleRate, 48000);
      EXPECT_EQ(a.channels, 1);
      EXPECT_EQ(a.samples.size(), size_t(a.nbSamples));
      t = a.timeSec;
    }
    if (t < lastT - 0.1) ++outOfOrder;
    lastT = std::max(lastT, t);
  }
  EXPECT_EQ(nv, 200);
  EXPECT_GT(na, 300);
  EXPECT_NEAR(double(samples), 8.0 * 48000, 2048);
  EXPECT_EQ(outOfOrder, 0);
  EXPECT_EQ(r.decodeErrors(), 0);
  EXPECT_NEAR(r.progress(), 1.0, 0.01);
  // seek + precise
  ASSERT_TRUE(r.seek(4.0));
  ASSERT_TRUE(r.nextVideo(&v));
  EXPECT_NEAR(v.timeSec, 4.0, 0.021);
  // audio only
  MediaReader ar;
  ReaderOptions ao;
  ao.decodeVideo = false;
  ASSERT_TRUE(ar.open(mp4, ao).ok());
  int64_t total = 0;
  while (ar.nextAudio(&a)) total += a.nbSamples;
  EXPECT_NEAR(double(total), 8.0 * 48000, 2048);
  float peak = 0;
  for (float s : a.samples) peak = std::max(peak, std::fabs(s));
  EXPECT_LE(peak, 1.01f);
}

TEST(MediaReader, ProgramSelectionTs) {
  std::string ts = testFile("ts_multi.ts");
  SKIP_IF_MISSING(ts);
  MediaReader r;
  ReaderOptions o;
  o.program = 2;
  ASSERT_TRUE(r.open(ts, o).ok());
  EXPECT_EQ(r.demuxer().selectedProgram(), 2);
  EXPECT_EQ(r.selectedVideoStream(), 2);
  EXPECT_EQ(r.selectedAudioStream(), 3);
  VideoFrame v;
  ASSERT_TRUE(r.nextVideo(&v));
  EXPECT_EQ(r.videoDecoder()->codecName(), "mpeg2video");
  EXPECT_GT(v.timeSec, 1.0);  // TS start time ~1.46 s
  // grabFrame at 1.0 s relative to start
  VideoFrame g;
  Status s = FrameGrabber::grabFrame(testFile("mp4_h264.mp4"), 1.0, &g);
  if (fileExists(testFile("mp4_h264.mp4"))) {
    ASSERT_TRUE(s.ok()) << s.message();
    EXPECT_NEAR(g.timeSec, 1.0, 0.021);
    EXPECT_EQ(g.width, 640);
    std::vector<uint8_t> bgra;
    int stride = 0, ow = 0, oh = 0;
    ASSERT_TRUE(FrameGrabber::thumbnail(testFile("mp4_h264.mp4"), 1.0, 160, 0, &bgra, &stride, &ow, &oh).ok());
    EXPECT_EQ(ow, 160);
    EXPECT_EQ(oh, 90);
    EXPECT_EQ(bgra.size(), size_t(160 * 90 * 4));
  }
}

TEST(PushSource, LiveTsThroughOpenPush) {
  std::string ts = testFile("ts_multi.ts");
  SKIP_IF_MISSING(ts);
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(readFile(ts, &bytes).ok());
  auto src = std::make_shared<PushSource>(size_t(8) << 20);
  std::atomic<bool> stop(false);
  std::thread producer([&] {
    size_t off = 0;
    while (off < bytes.size() && !stop.load()) {
      size_t n = std::min<size_t>(1316, bytes.size() - off);
      size_t accepted = src->write(bytes.data() + off, n);
      if (accepted < n) std::this_thread::sleep_for(std::chrono::milliseconds(1));  // back pressure
      off += accepted;
    }
    src->close();
  });
  MediaReader r;
  ReaderOptions o;
  o.program = 1;
  o.demuxer.readTimeoutMs = 5000;
  Status s = r.openPush(src, "mpegts", o);
  ASSERT_TRUE(s.ok()) << s.message();
  EXPECT_EQ(r.descriptor().container, "mpegts");
  EXPECT_EQ(r.selectedVideoStream(), 0);
  VideoFrame v;
  AudioFrame a;
  int nv = 0, na = 0;
  StreamDescriptor::Kind k;
  while ((k = r.next(&v, &a)) != StreamDescriptor::Kind::Unknown) {
    if (k == StreamDescriptor::Kind::Video) ++nv;
    else ++na;
  }
  producer.join();
  EXPECT_GT(nv, 150);
  EXPECT_GT(na, 100);
  EXPECT_EQ(src->droppedBytes(), 0u);
  EXPECT_EQ(r.decodeErrors(), 0);
  EXPECT_FALSE(r.demuxer().seek(1.0));  // push streams are not seekable

  // a demuxer blocked on an empty source stops cleanly on close()
  auto src2 = std::make_shared<PushSource>();
  src2->write(bytes.data(), 2 * 1024 * 1024);
  MediaReader r2;
  ReaderOptions o2;
  o2.demuxer.readTimeoutMs = 20000;
  ASSERT_TRUE(r2.openPush(src2, "mpegts", o2).ok());
  std::thread closer([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    src2->close();
  });
  int n2 = 0;
  while (r2.nextVideo(&v)) ++n2;
  closer.join();
  EXPECT_GT(n2, 0);
  EXPECT_TRUE(r2.endOfStream());
  // timeout path: nothing arrives, readTimeoutMs small -> read ends with an error status
  auto src3 = std::make_shared<PushSource>();
  src3->write(bytes.data(), 1024 * 1024);
  MediaReader r3;
  ReaderOptions o3;
  o3.demuxer.readTimeoutMs = 300;
  ASSERT_TRUE(r3.openPush(src3, "mpegts", o3).ok());
  int n3 = 0;
  while (r3.nextVideo(&v)) ++n3;
  EXPECT_FALSE(r3.lastError().ok());
}

TEST(Scaler, ToBgraAndFormats) {
  std::string mp4 = testFile("mp4_h264.mp4");
  SKIP_IF_MISSING(mp4);
  VideoFrame f;
  ASSERT_TRUE(FrameGrabber::grabFrame(mp4, 0.0, &f).ok());
  Scaler sc;
  std::vector<uint8_t> bgra;
  int stride = 0;
  ASSERT_TRUE(sc.toBgra8(f, 160, 90, &bgra, &stride).ok());
  EXPECT_EQ(stride, 640);
  EXPECT_EQ(bgra.size(), size_t(160 * 90 * 4));
  bool nonGray = false;
  for (size_t i = 0; i < bgra.size(); i += 4) {
    EXPECT_EQ(bgra[i + 3], 255);
    if (bgra[i] != bgra[i + 1] || bgra[i + 1] != bgra[i + 2]) nonGray = true;
  }
  EXPECT_TRUE(nonGray);  // testsrc2 is colourful
  VideoFrame small;
  ASSERT_TRUE(sc.convert(f, PixelFormat::YUV420P10, 320, 180, &small, ScaleAlgo::Lanczos).ok());
  EXPECT_EQ(small.width, 320);
  EXPECT_EQ(small.format, PixelFormat::YUV420P10);
  EXPECT_EQ(small.timeSec, f.timeSec);
  VideoFrame nv12;
  ASSERT_TRUE(scaleFrame(f, PixelFormat::NV12, 0, 0, &nv12).ok());
  EXPECT_EQ(nv12.width, 640);
  EXPECT_EQ(nv12.sample(0, 100, 100), f.sample(0, 100, 100));
  VideoFrame rgb;
  ASSERT_TRUE(scaleFrame(f, PixelFormat::RGB24, 64, 36, &rgb).ok());
  EXPECT_EQ(rgb.planes[0].size(), size_t(64 * 36 * 3));
  // PNG / JPEG
  std::string png = joinPath(tempDirectory(), "mats_media_test.png");
  std::string jpg = joinPath(tempDirectory(), "mats_media_test.jpg");
  ASSERT_TRUE(savePng(f, png).ok());
  EXPECT_GT(fileSize(png), 100u);
  std::vector<uint8_t> pngBytes;
  ASSERT_TRUE(readFile(png, &pngBytes).ok());
  ASSERT_GE(pngBytes.size(), 8u);
  EXPECT_EQ(pngBytes[1], 'P');
  EXPECT_EQ(pngBytes[2], 'N');
  EXPECT_EQ(pngBytes[3], 'G');
  Status js = saveJpeg(f, jpg, 80);
  EXPECT_TRUE(js.ok()) << js.message();
  if (js.ok()) {
    EXPECT_GT(fileSize(jpg), 100u);
  }
  ASSERT_TRUE(saveBgra8Png(bgra.data(), 160, 90, stride, png).ok());
  EXPECT_GT(fileSize(png), 100u);
  ASSERT_TRUE(savePng(small, png).ok());  // 10-bit -> RGB48
  EXPECT_GT(fileSize(png), 100u);
  std::remove(png.c_str());
  std::remove(jpg.c_str());
}

TEST(QualityRunner, YuvPairMatchesDirectMetrics) {
  std::string ref = testFile("yuv_ref_320x240_i420.yuv");
  std::string dist = testFile("yuv_dist_320x240_i420.yuv");
  SKIP_IF_MISSING(ref);
  SKIP_IF_MISSING(dist);
  QualityRunner runner;
  QualityRunnerOptions o;
  o.comparer.metrics = quality::MetricSet::Psnr | quality::MetricSet::Ssim | quality::MetricSet::Mse;
  int calls = 0;
  Status s = runner.run(ref, dist, o, [&](int64_t, int64_t total, const quality::FrameMetrics&) {
    ++calls;
    EXPECT_EQ(total, 50);
  });
  ASSERT_TRUE(s.ok()) << s.message();
  EXPECT_EQ(calls, 50);
  EXPECT_EQ(runner.results().size(), 50u);
  EXPECT_FALSE(runner.distortedWasScaled());
  // direct computation
  yuv::YuvReader rr, rd;
  yuv::YuvFormat fmt;
  fmt.width = 320;
  fmt.height = 240;
  fmt.format = PixelFormat::YUV420P;
  ASSERT_TRUE(rr.open(ref, fmt).ok());
  ASSERT_TRUE(rd.open(dist, fmt).ok());
  double mseSum = 0;
  for (int64_t i = 0; i < 50; ++i) {
    VideoFrame a, b;
    ASSERT_TRUE(rr.readFrame(i, &a).ok());
    ASSERT_TRUE(rd.readFrame(i, &b).ok());
    mseSum += quality::mse(a, b, 0);
    EXPECT_NEAR(runner.results()[size_t(i)].psnr[0], quality::psnr(a, b, 0), 1e-9);
  }
  EXPECT_NEAR(runner.sequence().sequencePsnr[0], quality::psnrFromMse(mseSum / 50.0, 8), 1e-9);
  EXPECT_NEAR(runner.sequence().sequencePsnr[0], 32.519166, 0.01);  // ffmpeg psnr filter
  // compressed input vs. itself through MediaReader + scaling path (mp4 at 640x360 vs the same file scaled)
  std::string mp4 = testFile("mp4_h264.mp4");
  if (fileExists(mp4)) {
    QualityRunner r2;
    QualityRunnerOptions o2;
    o2.comparer.metrics = quality::MetricSet::Psnr;
    o2.comparer.maxFrames = 5;
    ASSERT_TRUE(r2.run(mp4, mp4, o2).ok());
    EXPECT_EQ(r2.results().size(), 5u);
    for (const auto& fm : r2.results()) EXPECT_TRUE(fm.identical);
    // reference yuv 320x240 vs mp4 640x360: distorted is scaled to 320x240
    QualityRunner r3;
    QualityRunnerOptions o3;
    o3.comparer.metrics = quality::MetricSet::Psnr;
    o3.comparer.maxFrames = 3;
    Status s3 = r3.run(ref, mp4, o3);
    ASSERT_TRUE(s3.ok()) << s3.message();
    EXPECT_TRUE(r3.distortedWasScaled());
    EXPECT_EQ(r3.results().size(), 3u);
    EXPECT_GT(r3.results()[0].psnrAvg, 10.0);
  }
}
