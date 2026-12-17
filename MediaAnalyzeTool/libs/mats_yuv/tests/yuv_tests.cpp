#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <fstream>

#include "mats/core/FileUtil.h"
#include "mats/yuv/YuvConvert.h"
#include "mats/yuv/YuvDiff.h"
#include "mats/yuv/YuvFormat.h"
#include "mats/yuv/YuvFrameSource.h"
#include "mats/yuv/YuvReader.h"
#include "mats/yuv/YuvWriter.h"

using namespace mats;
using namespace mats::yuv;

namespace {

std::string testFile(const char* name) { return joinPath(MATS_TESTDATA_DIR, name); }

#define SKIP_IF_MISSING(path) \
  if (!fileExists(path)) GTEST_SKIP() << "missing test file " << (path)

double meanPlane(const VideoFrame& f, int plane) {
  double sum = 0;
  int w = plane == 0 ? f.width : (f.width + 1) >> pixelFormatInfo(f.format).chromaShiftX;
  int h = plane == 0 ? f.height : (f.height + 1) >> pixelFormatInfo(f.format).chromaShiftY;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) sum += f.sample(plane, x, y);
  return sum / (double(w) * double(h));
}

VideoFrame grayFrame(int w, int h, PixelFormat fmt, int yv, int uv) {
  VideoFrame f;
  f.allocate(w, h, fmt);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      f.setSample(0, x, y, yv);
      if (pixelFormatInfo(fmt).hasChroma) {
        f.setSample(1, x, y, uv);
        f.setSample(2, x, y, uv);
      }
    }
  return f;
}

}  // namespace

TEST(YuvFormat, GuessFromFileName) {
  YuvFormat f;
  EXPECT_TRUE(guessFormatFromFileName("foreman_352x288_yuv420p_30fps.yuv", &f));
  EXPECT_EQ(f.width, 352);
  EXPECT_EQ(f.height, 288);
  EXPECT_EQ(f.format, PixelFormat::YUV420P);
  EXPECT_DOUBLE_EQ(f.fps, 30.0);

  f = YuvFormat();
  EXPECT_TRUE(guessFormatFromFileName("/tmp/clip-1920x1080p-420p10.yuv", &f));
  EXPECT_EQ(f.width, 1920);
  EXPECT_EQ(f.height, 1080);
  EXPECT_EQ(f.format, PixelFormat::YUV420P10);

  f = YuvFormat();
  EXPECT_TRUE(guessFormatFromFileName("seq_nv12_1280x720_25hz.yuv", &f));
  EXPECT_EQ(f.format, PixelFormat::NV12);
  EXPECT_EQ(f.width, 1280);
  EXPECT_DOUBLE_EQ(f.fps, 25.0);

  f = YuvFormat();
  EXPECT_TRUE(guessFormatFromFileName("yuv_ref_320x240_i420_10le.yuv", &f));
  EXPECT_EQ(f.width, 320);
  EXPECT_EQ(f.height, 240);
  EXPECT_EQ(f.format, PixelFormat::YUV420P10);

  f = YuvFormat();
  EXPECT_TRUE(guessFormatFromFileName("yuv_ref_320x240_yuyv.yuv", &f));
  EXPECT_EQ(f.format, PixelFormat::YUYV422);

  f = YuvFormat();
  EXPECT_TRUE(guessFormatFromFileName("yuv_ref_320x240_i420.yuv", &f));
  EXPECT_EQ(f.format, PixelFormat::YUV420P);

  f = YuvFormat();
  EXPECT_TRUE(guessFormatFromFileName("BasketballDrive_1920x1080_50.yuv", &f));
  EXPECT_EQ(f.width, 1920);

  f = YuvFormat();
  EXPECT_TRUE(guessFormatFromFileName("movie_1080p_yuv422p10le_59.94fps.yuv", &f));
  EXPECT_EQ(f.width, 1920);
  EXPECT_EQ(f.height, 1080);
  EXPECT_EQ(f.format, PixelFormat::YUV422P10);
  EXPECT_NEAR(f.fps, 59.94, 1e-9);

  f = YuvFormat();
  EXPECT_FALSE(guessFormatFromFileName("nothing_here.bin", &f));
}

TEST(YuvReader, ReadI420) {
  std::string path = testFile("yuv_ref_320x240_i420.yuv");
  SKIP_IF_MISSING(path);
  YuvFormat fmt;
  fmt.width = 320;
  fmt.height = 240;
  fmt.format = PixelFormat::YUV420P;
  YuvReader r;
  ASSERT_TRUE(r.open(path, fmt).ok());
  EXPECT_EQ(r.frameCount(), 50);
  VideoFrame f;
  ASSERT_TRUE(r.readFrame(0, &f).ok());
  EXPECT_EQ(f.width, 320);
  EXPECT_EQ(f.height, 240);
  EXPECT_EQ(f.format, PixelFormat::YUV420P);
  EXPECT_EQ(f.frameIndex, 0);
  EXPECT_DOUBLE_EQ(f.timeSec, 0.0);
  double meanY = meanPlane(f, 0);
  EXPECT_GT(meanY, 30.0);
  EXPECT_LT(meanY, 220.0);
  // sequential
  int n = 0;
  while (r.next(&f)) ++n;
  EXPECT_EQ(n, 50);
  EXPECT_FALSE(r.readFrame(50, &f).ok());
  ASSERT_TRUE(r.readFrame(49, &f).ok());
  EXPECT_NEAR(f.timeSec, 49.0 / 25.0, 1e-9);
}

TEST(YuvReader, Read10Bit) {
  std::string path = testFile("yuv_ref_320x240_i420_10le.yuv");
  SKIP_IF_MISSING(path);
  YuvFormat fmt;
  fmt.width = 320;
  fmt.height = 240;
  fmt.format = PixelFormat::YUV420P10;
  YuvReader r;
  ASSERT_TRUE(r.open(path, fmt).ok());
  EXPECT_EQ(r.frameCount(), 25);
  VideoFrame f;
  ASSERT_TRUE(r.readFrame(3, &f).ok());
  int maxv = 0;
  for (int y = 0; y < f.height; ++y)
    for (int x = 0; x < f.width; ++x) maxv = std::max(maxv, f.sample(0, x, y));
  EXPECT_LE(maxv, 1023);
  EXPECT_GT(maxv, 255);  // genuinely 10-bit content
  // compare against the 8-bit reference frame 3: 10-bit >> 2 should be within +-1
  std::string path8 = testFile("yuv_ref_320x240_i420.yuv");
  SKIP_IF_MISSING(path8);
  YuvFormat fmt8 = fmt;
  fmt8.format = PixelFormat::YUV420P;
  YuvReader r8;
  ASSERT_TRUE(r8.open(path8, fmt8).ok());
  VideoFrame f8;
  ASSERT_TRUE(r8.readFrame(3, &f8).ok());
  int bad = 0;
  for (int y = 0; y < f.height; y += 3)
    for (int x = 0; x < f.width; x += 3)
      if (std::abs((f.sample(0, x, y) >> 2) - f8.sample(0, x, y)) > 1) ++bad;
  EXPECT_LT(bad, 100);
}

TEST(YuvReader, Nv12AndYuyvMatchI420) {
  std::string pI420 = testFile("yuv_ref_320x240_i420.yuv");
  std::string pNv12 = testFile("yuv_ref_320x240_nv12.yuv");
  std::string pYuyv = testFile("yuv_ref_320x240_yuyv.yuv");
  SKIP_IF_MISSING(pI420);
  SKIP_IF_MISSING(pNv12);
  SKIP_IF_MISSING(pYuyv);
  YuvFormat fmt;
  fmt.width = 320;
  fmt.height = 240;
  YuvReader ri, rn, ry;
  fmt.format = PixelFormat::YUV420P;
  ASSERT_TRUE(ri.open(pI420, fmt).ok());
  fmt.format = PixelFormat::NV12;
  ASSERT_TRUE(rn.open(pNv12, fmt).ok());
  EXPECT_EQ(rn.frameCount(), 25);
  fmt.format = PixelFormat::YUYV422;
  ASSERT_TRUE(ry.open(pYuyv, fmt).ok());
  EXPECT_EQ(ry.frameCount(), 25);
  VideoFrame fi, fn, fy;
  ASSERT_TRUE(ri.readFrame(5, &fi).ok());
  ASSERT_TRUE(rn.readFrame(5, &fn).ok());
  ASSERT_TRUE(ry.readFrame(5, &fy).ok());
  int lumaDiff = 0, chromaBad = 0, yuyvLumaDiff = 0;
  for (int y = 0; y < 240; ++y)
    for (int x = 0; x < 320; ++x) {
      if (fi.sample(0, x, y) != fn.sample(0, x, y)) ++lumaDiff;
      if (std::abs(fi.sample(1, x, y) - fn.sample(1, x, y)) > 1) ++chromaBad;
      if (std::abs(fi.sample(2, x, y) - fn.sample(2, x, y)) > 1) ++chromaBad;
      if (fi.sample(0, x, y) != fy.sample(0, x, y)) ++yuyvLumaDiff;
    }
  EXPECT_EQ(lumaDiff, 0);
  EXPECT_EQ(chromaBad, 0);
  EXPECT_EQ(yuyvLumaDiff, 0);
  // convertFormat NV12 -> I420 must reproduce the I420 planes
  VideoFrame conv;
  ASSERT_TRUE(convertFormat(fn, PixelFormat::YUV420P, &conv).ok());
  EXPECT_EQ(conv.planes[0], fi.planes[0]);
  EXPECT_EQ(conv.planes[1], fi.planes[1]);
  EXPECT_EQ(conv.planes[2], fi.planes[2]);
  // YUYV -> YUV422P luma equal
  VideoFrame c422;
  ASSERT_TRUE(convertFormat(fy, PixelFormat::YUV422P, &c422).ok());
  EXPECT_EQ(c422.planes[0], fi.planes[0]);
  // 4:2:2 -> 4:2:0 by averaging: chroma close to the I420 chroma
  VideoFrame c420;
  ASSERT_TRUE(convertFormat(c422, PixelFormat::YUV420P, &c420).ok());
  int bad = 0;
  for (int y = 0; y < 120; ++y)
    for (int x = 0; x < 160; ++x)
      if (std::abs(int(c420.planes[1][size_t(y) * 160 + x]) - int(fi.planes[1][size_t(y) * 160 + x])) > 2) ++bad;
  EXPECT_LT(bad, 160 * 120 / 10);  // different chroma filters (ffmpeg RGB->420 vs our 422->420 averaging)
}

TEST(YuvWriter, RoundTripRawAndY4m) {
  std::string tmpRaw = joinPath(tempDirectory(), "mats_yuv_rt_64x48_nv12.yuv");
  std::string tmpY4m = joinPath(tempDirectory(), "mats_yuv_rt.y4m");
  YuvFormat fmt;
  fmt.width = 64;
  fmt.height = 48;
  fmt.format = PixelFormat::NV12;
  fmt.fps = 30;
  {
    YuvWriter w;
    ASSERT_TRUE(w.open(tmpRaw, fmt).ok());
    for (int i = 0; i < 3; ++i) {
      VideoFrame f = grayFrame(64, 48, PixelFormat::NV12, 50 + i * 10, 100 + i);
      ASSERT_TRUE(w.write(f).ok());
    }
    EXPECT_EQ(w.framesWritten(), 3);
  }
  {
    YuvReader r;
    ASSERT_TRUE(r.open(tmpRaw, fmt).ok());
    EXPECT_EQ(r.frameCount(), 3);
    VideoFrame f;
    ASSERT_TRUE(r.readFrame(2, &f).ok());
    EXPECT_EQ(f.sample(0, 10, 10), 70);
    EXPECT_EQ(f.sample(1, 10, 10), 102);
    EXPECT_EQ(f.sample(2, 11, 11), 102);
    // auto open from the file name
    YuvReader ra;
    ASSERT_TRUE(ra.openAuto(tmpRaw).ok());
    EXPECT_EQ(ra.format().format, PixelFormat::NV12);
    EXPECT_EQ(ra.frameCount(), 3);
  }
  // Y4M 10-bit
  fmt.format = PixelFormat::YUV420P10;
  fmt.fps = 29.97;
  {
    YuvWriter w;
    ASSERT_TRUE(w.open(tmpY4m, fmt, true).ok());
    for (int i = 0; i < 2; ++i) ASSERT_TRUE(w.write(grayFrame(64, 48, PixelFormat::YUV420P10, 512 + i, 300)).ok());
  }
  {
    YuvFrameSource src;
    ASSERT_TRUE(src.open(tmpY4m).ok());
    EXPECT_EQ(src.descriptor().container, "yuv4mpegpipe");
    ASSERT_EQ(src.descriptor().streams.size(), 1u);
    EXPECT_EQ(src.descriptor().streams[0].codec, "rawvideo");
    EXPECT_EQ(src.descriptor().streams[0].pixelFormat, PixelFormat::YUV420P10);
    EXPECT_EQ(src.descriptor().streams[0].bitDepth, 10);
    EXPECT_EQ(src.descriptor().streams[0].frameCount, 2);
    EXPECT_NEAR(src.descriptor().streams[0].frameRate, 29.97, 0.001);
    VideoFrame f;
    ASSERT_TRUE(src.nextVideo(&f));
    EXPECT_EQ(f.sample(0, 1, 1), 512);
    ASSERT_TRUE(src.nextVideo(&f));
    EXPECT_EQ(f.sample(0, 1, 1), 513);
    EXPECT_FALSE(src.nextVideo(&f));
    AudioFrame a;
    EXPECT_FALSE(src.nextAudio(&a));
    EXPECT_TRUE(src.seek(0.0));
    EXPECT_EQ(src.next(&f, &a), StreamDescriptor::Kind::Video);
  }
  std::remove(tmpRaw.c_str());
  std::remove(tmpY4m.c_str());
}

TEST(YuvReader, Y4mHeaderParse) {
  YuvFormat f;
  std::string err;
  ASSERT_TRUE(parseY4mHeaderLine("YUV4MPEG2 W352 H288 F30000:1001 It A4:3 C420jpeg XYSCSS=420JPEG", &f, &err)) << err;
  EXPECT_EQ(f.width, 352);
  EXPECT_EQ(f.height, 288);
  EXPECT_NEAR(f.fps, 29.97, 0.001);
  EXPECT_TRUE(f.interlaced);
  EXPECT_TRUE(f.topFieldFirst);
  EXPECT_EQ(f.sarNum, 4);
  EXPECT_EQ(f.format, PixelFormat::YUV420P);
  ASSERT_TRUE(parseY4mHeaderLine("YUV4MPEG2 W16 H16 F25:1 Ip C444", &f, &err));
  EXPECT_EQ(f.format, PixelFormat::YUV444P);
  ASSERT_TRUE(parseY4mHeaderLine("YUV4MPEG2 W16 H16 F25:1 Cmono", &f, &err));
  EXPECT_EQ(f.format, PixelFormat::GRAY8);
  ASSERT_TRUE(parseY4mHeaderLine("YUV4MPEG2 W16 H16 F25:1 C422p10", &f, &err));
  EXPECT_EQ(f.format, PixelFormat::YUV422P10);
  ASSERT_TRUE(parseY4mHeaderLine("YUV4MPEG2 W16 H16 F25:1 C420paldv", &f, &err));
  EXPECT_EQ(f.format, PixelFormat::YUV420P);
  EXPECT_FALSE(parseY4mHeaderLine("YUV4MPEG2 W16 H16 C411", &f, &err));
  EXPECT_FALSE(parseY4mHeaderLine("garbage", &f, &err));

  // hand written y4m file with a FRAME parameter
  std::string tmp = joinPath(tempDirectory(), "mats_hand.y4m");
  {
    std::ofstream o(tmp, std::ios::binary);
    o << "YUV4MPEG2 W4 H2 F25:1 Ip A1:1 C420jpeg\n";
    o << "FRAME\n";
    const char d0[12] = {10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120};
    o.write(d0, 12);
    o << "FRAME Ixyz\n";
    const char d1[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    o.write(d1, 12);
  }
  YuvReader r;
  ASSERT_TRUE(r.openY4m(tmp).ok());
  EXPECT_EQ(r.frameCount(), 2);
  EXPECT_EQ(r.format().width, 4);
  VideoFrame fr;
  ASSERT_TRUE(r.readFrame(1, &fr).ok());
  EXPECT_EQ(fr.sample(0, 0, 0), 1);
  EXPECT_EQ(fr.sample(0, 3, 1), 8);
  EXPECT_EQ(fr.sample(1, 0, 0), 9);
  EXPECT_EQ(fr.sample(2, 2, 0), 12);
  ASSERT_TRUE(r.readFrame(0, &fr).ok());
  EXPECT_EQ(fr.sample(0, 0, 0), 10);
  std::remove(tmp.c_str());
}

TEST(YuvConvert, MidGrayToBgra) {
  VideoFrame f = grayFrame(32, 16, PixelFormat::YUV420P, 128, 128);
  std::vector<uint8_t> bgra;
  int stride = 0;
  ASSERT_TRUE(toBgra8(f, &bgra, &stride).ok());
  EXPECT_EQ(stride, 32 * 4);
  ASSERT_EQ(bgra.size(), size_t(32 * 16 * 4));
  // limited range 128 -> (128-16)*255/219 = 130.4
  for (size_t i = 0; i < bgra.size(); i += 4) {
    EXPECT_NEAR(bgra[i], 130, 1);
    EXPECT_EQ(bgra[i], bgra[i + 1]);
    EXPECT_EQ(bgra[i + 1], bgra[i + 2]);
    EXPECT_EQ(bgra[i + 3], 255);
  }
  ConvertOptions full;
  full.range = ColorRange::Full;
  ASSERT_TRUE(toBgra8(f, &bgra, &stride, full).ok());
  EXPECT_EQ(bgra[0], 128);
  // Y only view shows the raw value
  ConvertOptions yonly;
  yonly.view = ComponentView::YOnly;
  ASSERT_TRUE(toBgra8(f, &bgra, &stride, yonly).ok());
  EXPECT_EQ(bgra[0], 128);
  // 10-bit frame, bilinear chroma, every format converts
  for (PixelFormat pf : allPixelFormats()) {
    VideoFrame g;
    g.allocate(16, 8, pf);
    const PixelFormatInfo& info = pixelFormatInfo(pf);
    int mid = 1 << (info.bitDepth - 1);
    if (!info.packed) {
      for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 16; ++x) {
          g.setSample(0, x, y, mid);
          if (info.hasChroma) {
            g.setSample(1, x, y, mid);
            g.setSample(2, x, y, mid);
          }
        }
    } else {
      std::fill(g.planes[0].begin(), g.planes[0].end(), uint8_t(128));
    }
    ConvertOptions o;
    o.chroma = ChromaUpsampling::Bilinear;
    o.range = ColorRange::Full;
    ASSERT_TRUE(toBgra8(g, &bgra, &stride, o).ok()) << info.name;
    EXPECT_NEAR(bgra[0], 128, 1) << info.name;
    EXPECT_NEAR(bgra[1], 128, 1) << info.name;
    EXPECT_NEAR(bgra[2], 128, 1) << info.name;
  }
}

TEST(YuvConvert, ColorMatrixRedPixel) {
  // BT.601 limited: Y=81 U=90 V=240 is pure red
  VideoFrame f = grayFrame(8, 8, PixelFormat::YUV444P, 81, 128);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x) {
      f.setSample(1, x, y, 90);
      f.setSample(2, x, y, 240);
    }
  ConvertOptions o;
  o.matrix = ColorMatrix::BT601;
  std::vector<uint8_t> bgra;
  int stride = 0;
  ASSERT_TRUE(toBgra8(f, &bgra, &stride, o).ok());
  EXPECT_NEAR(bgra[2], 255, 2);  // R
  EXPECT_NEAR(bgra[1], 0, 3);    // G
  EXPECT_NEAR(bgra[0], 0, 3);    // B
  PixelValues pv = pixelValues(f, 3, 3, o);
  EXPECT_EQ(pv.yv, 81);
  EXPECT_EQ(pv.u, 90);
  EXPECT_EQ(pv.v, 240);
  EXPECT_GT(pv.r, 250);
  EXPECT_EQ(pv.hex.size(), 7u);
  // RGB -> YUV -> RGB round trip
  VideoFrame rgb;
  ASSERT_TRUE(convertFormat(f, PixelFormat::RGB24, &rgb, o).ok());
  EXPECT_NEAR(rgb.planes[0][0], 255, 2);
  VideoFrame back;
  ASSERT_TRUE(convertFormat(rgb, PixelFormat::YUV444P, &back, o).ok());
  EXPECT_NEAR(back.sample(0, 0, 0), 81, 2);
  EXPECT_NEAR(back.sample(1, 0, 0), 90, 2);
  EXPECT_NEAR(back.sample(2, 0, 0), 240, 2);
}

TEST(YuvConvert, DepthAndChromaConversions) {
  VideoFrame f10 = grayFrame(16, 8, PixelFormat::YUV420P10, 600, 300);
  VideoFrame f8;
  ASSERT_TRUE(convertFormat(f10, PixelFormat::YUV420P, &f8).ok());
  EXPECT_EQ(f8.sample(0, 0, 0), 150);
  EXPECT_EQ(f8.sample(1, 0, 0), 75);
  VideoFrame f444;
  ASSERT_TRUE(convertFormat(f10, PixelFormat::YUV444P10, &f444).ok());
  EXPECT_EQ(f444.planeWidth(1), 16);
  EXPECT_EQ(f444.sample(1, 15, 7), 300);
  VideoFrame p010;
  ASSERT_TRUE(convertFormat(f10, PixelFormat::P010, &p010).ok());
  EXPECT_EQ(p010.sample(0, 3, 3), 600);
  EXPECT_EQ(p010.sample(2, 3, 3), 300);
  VideoFrame gray;
  ASSERT_TRUE(convertFormat(f8, PixelFormat::GRAY8, &gray).ok());
  EXPECT_EQ(gray.sample(0, 1, 1), 150);
  VideoFrame yuyv;
  ASSERT_TRUE(convertFormat(f8, PixelFormat::YUYV422, &yuyv).ok());
  EXPECT_EQ(yuyv.sample(0, 5, 5), 150);
  EXPECT_EQ(yuyv.sample(1, 5, 5), 75);
  VideoFrame nv21;
  ASSERT_TRUE(convertFormat(yuyv, PixelFormat::NV21, &nv21).ok());
  EXPECT_EQ(nv21.sample(0, 5, 5), 150);
  EXPECT_EQ(nv21.sample(1, 5, 5), 75);
  // crop & scale
  VideoFrame crop;
  ASSERT_TRUE(cropFrame(f8, 3, 1, 8, 4, &crop).ok());
  EXPECT_EQ(crop.width, 8);
  EXPECT_EQ(crop.height, 4);
  EXPECT_EQ(crop.sample(0, 0, 0), 150);
  VideoFrame sc;
  ASSERT_TRUE(scaleFrameBilinear(f8, 7, 5, &sc).ok());
  EXPECT_EQ(sc.width, 7);
  EXPECT_EQ(sc.sample(0, 6, 4), 150);
  EXPECT_EQ(sc.sample(1, 6, 4), 75);
  ASSERT_TRUE(scaleFrameNearest(yuyv, 32, 16, &sc).ok());
  EXPECT_EQ(sc.format, PixelFormat::YUYV422);
  EXPECT_EQ(sc.sample(0, 31, 15), 150);
}

TEST(YuvDiff, StatsAndImages) {
  VideoFrame a = grayFrame(16, 8, PixelFormat::YUV420P, 100, 128);
  VideoFrame b = a;
  b.setSample(0, 5, 3, 110);
  b.setSample(1, 0, 0, 120);
  DiffStats st;
  ASSERT_TRUE(computeDiffStats(a, b, &st).ok());
  EXPECT_FALSE(st.identical);
  EXPECT_EQ(st.planes, 3);
  EXPECT_EQ(st.plane[0].maxAbs, 10);
  EXPECT_EQ(st.plane[0].maxX, 5);
  EXPECT_EQ(st.plane[0].maxY, 3);
  EXPECT_EQ(st.plane[0].differingSamples, 1);
  EXPECT_EQ(st.plane[0].totalSamples, 16 * 8);
  EXPECT_NEAR(st.plane[0].meanAbs, 10.0 / 128.0, 1e-9);
  EXPECT_EQ(st.plane[1].maxAbs, 8);
  EXPECT_EQ(st.plane[2].differingSamples, 0);
  EXPECT_EQ(st.plane[0].histogram.counts()[10], 1u);
  DiffStats same;
  ASSERT_TRUE(computeDiffStats(a, a, &same).ok());
  EXPECT_TRUE(same.identical);

  DiffOptions o;
  o.amplification = 4.0;
  VideoFrame d;
  ASSERT_TRUE(diffFrames(a, b, o, &d).ok());
  EXPECT_EQ(d.sample(0, 5, 3), 40);
  EXPECT_EQ(d.sample(0, 0, 0), 0);
  o.mode = DiffMode::SignedCentered;
  o.amplification = 1.0;
  ASSERT_TRUE(diffFrames(a, b, o, &d).ok());
  EXPECT_EQ(d.sample(0, 5, 3), 118);
  EXPECT_EQ(d.sample(0, 0, 0), 128);
  std::vector<uint8_t> bgra;
  int stride = 0;
  o.mode = DiffMode::Heatmap;
  o.amplification = 25.0;
  ASSERT_TRUE(diffToBgra8(a, b, o, &bgra, &stride).ok());
  EXPECT_EQ(stride, 64);
  const uint8_t* px = bgra.data() + 3 * 64 + 5 * 4;
  EXPECT_GT(px[2], 200);  // red-ish for a big difference
  const uint8_t* px0 = bgra.data();
  EXPECT_GT(px0[0], 200);  // blue for zero difference
  // mismatching formats are rejected
  VideoFrame c = grayFrame(16, 8, PixelFormat::YUV422P, 100, 128);
  EXPECT_FALSE(computeDiffStats(a, c, &st).ok());
}

TEST(YuvFrameSource, DescriptorAndProgress) {
  std::string path = testFile("yuv_ref_320x240_i420.yuv");
  SKIP_IF_MISSING(path);
  YuvFrameSource src;
  ASSERT_TRUE(src.open(path).ok());  // format guessed from the name
  const MediaDescriptor& d = src.descriptor();
  EXPECT_EQ(d.container, "rawvideo");
  ASSERT_EQ(d.streams.size(), 1u);
  EXPECT_EQ(d.streams[0].codec, "rawvideo");
  EXPECT_EQ(d.streams[0].width, 320);
  EXPECT_EQ(d.streams[0].frameCount, 50);
  EXPECT_EQ(d.streams[0].chromaFormat, "4:2:0");
  EXPECT_NEAR(d.durationSec, 2.0, 1e-9);
  EXPECT_DOUBLE_EQ(src.progress(), 0.0);
  VideoFrame f;
  int n = 0;
  while (src.nextVideo(&f)) ++n;
  EXPECT_EQ(n, 50);
  EXPECT_DOUBLE_EQ(src.progress(), 1.0);
  EXPECT_TRUE(src.seek(1.0));
  ASSERT_TRUE(src.nextVideo(&f));
  EXPECT_EQ(f.frameIndex, 25);
}
