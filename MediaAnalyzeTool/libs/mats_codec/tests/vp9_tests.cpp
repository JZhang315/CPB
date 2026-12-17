// VP9 parser tests. Fixtures in tests/data were produced by libvpx-vp9 (ffmpeg) and the *.ref.txt tables by
// ffmpeg's independent CBS VP9 implementation (-bsf:v trace_headers), see tools/gen_testdata.sh.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "mats/codec/CodecId.h"
#include "mats/codec/VideoEsAnalyzer.h"
#include "mats/codec/Vp9Parser.h"
#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

std::string dataFile(const char* name) { return std::string(MATS_CODEC_TEST_DATA_DIR) + "/" + name; }

std::vector<uint8_t> loadData(const char* name) {
  std::vector<uint8_t> d;
  if (!readFile(dataFile(name), &d).ok()) d.clear();
  return d;
}

using RefFrame = std::map<std::string, int>;
std::vector<RefFrame> loadReference(const char* name) {
  std::vector<RefFrame> out;
  std::ifstream f(dataFile(name));
  std::string line;
  while (std::getline(f, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::istringstream ss(line);
    std::string tok;
    RefFrame r;
    while (ss >> tok) {
      size_t eq = tok.find('=');
      if (eq == std::string::npos) continue;
      r[tok.substr(0, eq)] = std::stoi(tok.substr(eq + 1));
    }
    out.push_back(r);
  }
  return out;
}

std::vector<Vp9Picture> parseAll(const std::vector<uint8_t>& data, size_t chunk, Vp9Parser* parserOut = nullptr) {
  Vp9Parser local;
  Vp9Parser& p = parserOut ? *parserOut : local;
  std::vector<Vp9Picture> pics;
  if (chunk == 0) chunk = data.size();
  for (size_t pos = 0; pos < data.size(); pos += chunk) {
    p.feed(data.data() + pos, std::min(chunk, data.size() - pos));
    Vp9Picture pic;
    while (p.popPicture(&pic)) pics.push_back(pic);
  }
  p.flush();
  Vp9Picture pic;
  while (p.popPicture(&pic)) pics.push_back(pic);
  return pics;
}

struct IvfPacket {
  std::vector<uint8_t> data;
  int64_t pts;
};
std::vector<IvfPacket> splitIvf(const std::vector<uint8_t>& d) {
  std::vector<IvfPacket> out;
  if (d.size() < 32) return out;
  size_t pos = rd16le(d.data() + 6);
  while (pos + 12 <= d.size()) {
    uint32_t sz = rd32le(d.data() + pos);
    int64_t pts = int64_t(rd64le(d.data() + pos + 4));
    if (pos + 12 + sz > d.size()) break;
    out.push_back(IvfPacket{std::vector<uint8_t>(d.begin() + long(pos + 12), d.begin() + long(pos + 12 + sz)), pts});
    pos += 12 + sz;
  }
  return out;
}

int get(const RefFrame& r, const char* key, int def = -999) {
  auto it = r.find(key);
  return it == r.end() ? def : it->second;
}

// Compares every parsed frame with the CBS reference table.
void compareWithReference(const char* ivfName, const char* refName, size_t chunk) {
  std::vector<uint8_t> data = loadData(ivfName);
  ASSERT_FALSE(data.empty()) << ivfName;
  std::vector<RefFrame> ref = loadReference(refName);
  ASSERT_FALSE(ref.empty()) << refName;
  Vp9Parser parser;
  std::vector<Vp9Picture> pics = parseAll(data, chunk, &parser);
  ASSERT_EQ(pics.size(), ref.size()) << ivfName;
  EXPECT_EQ(parser.parseErrorCount(), 0) << parser.lastError();
  for (size_t i = 0; i < ref.size(); ++i) {
    SCOPED_TRACE(std::string(ivfName) + " frame " + std::to_string(i));
    const RefFrame& r = ref[i];
    const Vp9FrameHeader& h = pics[i].header;
    ASSERT_TRUE(h.valid) << h.error;
    EXPECT_TRUE(h.warnings.empty());
    EXPECT_EQ(pics[i].chunkIndex, get(r, "packet"));
    EXPECT_EQ(int(h.showExistingFrame), get(r, "show_existing_frame"));
    if (h.showExistingFrame) continue;
    EXPECT_EQ(h.frameType, get(r, "frame_type"));
    EXPECT_EQ(int(h.showFrame), get(r, "show_frame"));
    EXPECT_EQ(int(h.errorResilientMode), get(r, "error_resilient_mode"));
    if (r.count("intra_only")) {
      EXPECT_EQ(int(h.intraOnly), get(r, "intra_only"));
    }
    if (r.count("refresh_frame_flags")) {
      EXPECT_EQ(h.refreshFrameFlags, get(r, "refresh_frame_flags"));
    } else if (h.frameType == kVp9KeyFrame) {
      EXPECT_EQ(h.refreshFrameFlags, 0xFF);
    }
    for (int k = 0; k < 3; ++k) {
      std::string key = "ref_frame_idx[" + std::to_string(k) + "]";
      if (r.count(key)) {
        EXPECT_EQ(h.refFrameIdx[k], r.at(key));
      }
    }
    if (r.count("frame_width_minus_1")) {
      EXPECT_EQ(h.frameWidth, get(r, "frame_width_minus_1") + 1);
      EXPECT_EQ(h.frameHeight, get(r, "frame_height_minus_1") + 1);
    }
    if (r.count("color_space")) {
      EXPECT_EQ(h.color.colorSpace, get(r, "color_space"));
    }
    if (r.count("ten_or_twelve_bit")) {
      EXPECT_EQ(int(h.color.tenOrTwelveBit), get(r, "ten_or_twelve_bit"));
    }
    if (r.count("subsampling_x")) {
      EXPECT_EQ(h.color.subsamplingX, get(r, "subsampling_x"));
      EXPECT_EQ(h.color.subsamplingY, get(r, "subsampling_y"));
    }
    if (r.count("is_filter_switchable")) {
      if (get(r, "is_filter_switchable")) {
        EXPECT_EQ(h.interpFilter, kVp9Switchable);
      } else {
        EXPECT_EQ(h.interpFilter, get(r, "interp_filter_raw"));  // literal_to_type is the identity with the spec's constants
      }
    }
    if (r.count("reset_frame_context")) {
      EXPECT_EQ(h.resetFrameContext, get(r, "reset_frame_context"));
    }
    if (r.count("refresh_frame_context")) {
      EXPECT_EQ(int(h.refreshFrameContext), get(r, "refresh_frame_context"));
    }
    if (r.count("frame_parallel_decoding_mode")) {
      EXPECT_EQ(int(h.frameParallelDecodingMode), get(r, "frame_parallel_decoding_mode"));
    }
    EXPECT_EQ(h.frameContextIdx, get(r, "frame_context_idx"));
    EXPECT_EQ(h.loopFilter.level, get(r, "loop_filter_level"));
    EXPECT_EQ(h.loopFilter.sharpness, get(r, "loop_filter_sharpness"));
    EXPECT_EQ(h.quant.baseQIdx, get(r, "base_q_idx"));
    EXPECT_EQ(int(h.segmentation.enabled), get(r, "segmentation_enabled"));
    EXPECT_EQ(h.tileInfo.tileColsLog2, get(r, "tile_cols_log2"));
    EXPECT_EQ(h.tileInfo.tileRowsLog2, get(r, "tile_rows_log2"));
    EXPECT_EQ(h.headerSizeInBytes, get(r, "header_size_in_bytes"));
    // PictureInfo mapping
    const PictureInfo& info = pics[i].info;
    EXPECT_EQ(info.qpMin, h.quant.baseQIdx);
    EXPECT_EQ(info.isShown, h.showFrame);
    EXPECT_EQ(info.type, h.frameIsIntra() ? mats::PictureType::I : mats::PictureType::P);
    EXPECT_EQ(info.isKeyFrame, h.frameType == kVp9KeyFrame);
    EXPECT_EQ((info.flags & kPicHidden) != 0, !h.showFrame);
    EXPECT_EQ(info.width, h.frameWidth);
    // uncompressed + compressed header + tile data == frame size
    EXPECT_EQ(int64_t(h.uncompressedHeaderBytes) + h.headerSizeInBytes + h.tileDataBytes, h.frameSizeBytes);
    int64_t tileSum = 0;
    for (uint32_t t : h.tileSizes) tileSum += t;
    EXPECT_EQ(size_t(h.tileInfo.tileCols() * h.tileInfo.tileRows()), h.tileSizes.size());
    EXPECT_EQ(tileSum + 4 * int64_t(h.tileSizes.size() - 1), h.tileDataBytes);
  }
  // every byte of the file is attributed to exactly one frame
  int64_t total = 0, expectOffset = 0;
  for (const auto& p : pics) {
    EXPECT_EQ(p.info.byteOffset, expectOffset);
    expectOffset = p.info.byteOffset + p.info.sizeBytes;
    total += p.info.sizeBytes;
  }
  EXPECT_EQ(total, int64_t(data.size()));
}

// ---- synthetic bitstream builder (independent of the parser's code paths: written straight from the spec)
struct FrameSpec {
  int profile = 0;
  bool showExisting = false;
  int showIdx = 0;
  int frameType = 0;      // 0 key, 1 non-key
  bool showFrame = true;
  bool errorRes = false;
  bool intraOnly = false;
  int refresh = 0;
  int refIdx[3] = {0, 1, 2};
  int foundRef = -1;      // index of the first found_ref (-1 = explicit size)
  int width = 64, height = 48;
  bool renderDiff = false;
  int renderW = 0, renderH = 0;
  int interpRaw = -1;     // -1 switchable
  int colorSpace = 1;
  int lfLevel = 10;
  int baseQ = 100;
  int deltaQYDc = 0;
  bool segmentation = false;
  int headerSize = 1;
};

void putSu(BitWriter& w, int v, int n) {
  w.u(n, uint64_t(v < 0 ? -v : v));
  w.u(1, v < 0 ? 1u : 0u);
}

std::vector<uint8_t> buildFrame(const FrameSpec& s) {
  BitWriter w;
  w.u(2, 2);
  w.u(1, s.profile & 1);
  w.u(1, (s.profile >> 1) & 1);
  if (s.profile == 3) w.u(1, 0);
  w.u(1, s.showExisting ? 1 : 0);
  if (s.showExisting) {
    w.u(3, uint64_t(s.showIdx));
    w.byteAlign();
    return w.take();
  }
  w.u(1, uint64_t(s.frameType));
  w.u(1, s.showFrame ? 1 : 0);
  w.u(1, s.errorRes ? 1 : 0);
  auto sync = [&]() {
    w.u(8, 0x49);
    w.u(8, 0x83);
    w.u(8, 0x42);
  };
  auto color = [&]() {
    if (s.profile >= 2) w.u(1, 0);
    w.u(3, uint64_t(s.colorSpace));
    w.u(1, 0);  // color_range
    if (s.profile == 1 || s.profile == 3) {
      w.u(1, 0);
      w.u(1, 0);
      w.u(1, 0);
    }
  };
  auto size = [&]() {
    w.u(16, uint64_t(s.width - 1));
    w.u(16, uint64_t(s.height - 1));
  };
  auto render = [&]() {
    w.u(1, s.renderDiff ? 1 : 0);
    if (s.renderDiff) {
      w.u(16, uint64_t(s.renderW - 1));
      w.u(16, uint64_t(s.renderH - 1));
    }
  };
  if (s.frameType == 0) {
    sync();
    color();
    size();
    render();
  } else {
    if (!s.showFrame) w.u(1, s.intraOnly ? 1 : 0);
    if (!s.errorRes) w.u(2, 0);
    if (s.intraOnly) {
      sync();
      if (s.profile > 0) color();
      w.u(8, uint64_t(s.refresh));
      size();
      render();
    } else {
      w.u(8, uint64_t(s.refresh));
      for (int i = 0; i < 3; ++i) {
        w.u(3, uint64_t(s.refIdx[i]));
        w.u(1, 0);
      }
      for (int i = 0; i < 3; ++i) {
        bool found = (i == s.foundRef);
        w.u(1, found ? 1 : 0);
        if (found) break;
      }
      if (s.foundRef < 0) size();
      render();
      w.u(1, 1);  // allow_high_precision_mv
      if (s.interpRaw < 0) {
        w.u(1, 1);
      } else {
        w.u(1, 0);
        w.u(2, uint64_t(s.interpRaw));
      }
    }
  }
  if (!s.errorRes) {
    w.u(1, 1);
    w.u(1, 1);
  }
  w.u(2, 0);  // frame_context_idx
  // loop filter: level, sharpness, delta_enabled=1, delta_update=1, update ref delta 3 to -2
  w.u(6, uint64_t(s.lfLevel));
  w.u(3, 2);
  w.u(1, 1);
  w.u(1, 1);
  for (int i = 0; i < 4; ++i) {
    w.u(1, i == 3 ? 1 : 0);
    if (i == 3) putSu(w, -2, 6);
  }
  w.u(1, 0);
  w.u(1, 0);
  // quantization
  w.u(8, uint64_t(s.baseQ));
  if (s.deltaQYDc) {
    w.u(1, 1);
    putSu(w, s.deltaQYDc, 4);
  } else {
    w.u(1, 0);
  }
  w.u(1, 0);
  w.u(1, 0);
  // segmentation
  w.u(1, s.segmentation ? 1 : 0);
  if (s.segmentation) {
    w.u(1, 1);                                 // update_map
    for (int i = 0; i < 7; ++i) {
      w.u(1, i == 0 ? 1 : 0);                  // tree prob 0 coded = 128
      if (i == 0) w.u(8, 128);
    }
    w.u(1, 0);                                 // temporal_update
    w.u(1, 1);                                 // update_data
    w.u(1, 1);                                 // abs_or_delta
    for (int i = 0; i < 8; ++i) {
      for (int j = 0; j < 4; ++j) {
        bool en = (i == 1 && j == 0) || (i == 2 && j == 3);
        w.u(1, en ? 1 : 0);
        if (!en) continue;
        if (j == 0) {
          w.u(8, 20);
          w.u(1, 1);  // negative
        }
      }
    }
  }
  // tile info (widths < 256 -> no tile column bits), tile_rows_log2 = 0
  int sb64Cols = (((s.width + 7) >> 3) + 7) >> 3;
  int maxLog2 = 1;
  while ((sb64Cols >> maxLog2) >= 4) ++maxLog2;
  --maxLog2;
  for (int i = 0; i < maxLog2; ++i) w.u(1, 0);
  w.u(1, 0);
  w.u(16, uint64_t(s.headerSize));
  w.byteAlign();
  std::vector<uint8_t> out = w.take();
  for (int i = 0; i < s.headerSize; ++i) out.push_back(0x55);  // compressed header (not parsed)
  out.push_back(0xAA);                                         // tile data
  out.push_back(0xBB);
  return out;
}

std::vector<uint8_t> superframe(const std::vector<std::vector<uint8_t>>& frames) {
  std::vector<uint8_t> out;
  uint32_t maxSize = 0;
  for (const auto& f : frames) {
    out.insert(out.end(), f.begin(), f.end());
    maxSize = std::max(maxSize, uint32_t(f.size()));
  }
  int mag = maxSize < 256 ? 0 : (maxSize < 65536 ? 1 : 3);
  uint8_t marker = uint8_t(0xC0 | (mag << 3) | int(frames.size() - 1));
  out.push_back(marker);
  for (const auto& f : frames) {
    for (int b = 0; b <= mag; ++b) out.push_back(uint8_t(f.size() >> (8 * b)));
  }
  out.push_back(marker);
  return out;
}

std::vector<Vp9Picture> parseChunks(Vp9Parser& p, const std::vector<std::vector<uint8_t>>& chunks) {
  std::vector<Vp9Picture> pics;
  int64_t pts = 0;
  for (const auto& c : chunks) p.feedChunk(c.data(), c.size(), pts++);
  p.flush();
  Vp9Picture pic;
  while (p.popPicture(&pic)) pics.push_back(pic);
  return pics;
}

}  // namespace

// ---------------------------------------------------------------- real libvpx streams vs. ffmpeg CBS reference

TEST(Vp9Parser, Profile0MatchesCbsReference) { compareWithReference("vp9_320x240_p0.ivf", "vp9_320x240_p0.ref.txt", 0); }
TEST(Vp9Parser, Profile2TenBitMatchesCbsReference) {
  compareWithReference("vp9_160x120_p2_10bit.ivf", "vp9_160x120_p2_10bit.ref.txt", 0);
}
TEST(Vp9Parser, Profile1Yuv444TilesMatchesCbsReference) {
  compareWithReference("vp9_640x360_p1_444_tiles.ivf", "vp9_640x360_p1_444_tiles.ref.txt", 0);
}
TEST(Vp9Parser, ByteByByteFeedingIsIdentical) {
  compareWithReference("vp9_320x240_p0.ivf", "vp9_320x240_p0.ref.txt", 1);
  compareWithReference("vp9_640x360_p1_444_tiles.ivf", "vp9_640x360_p1_444_tiles.ref.txt", 7);
}

TEST(Vp9Parser, Profile0StreamStructure) {
  std::vector<uint8_t> data = loadData("vp9_320x240_p0.ivf");
  ASSERT_FALSE(data.empty());
  Vp9Parser p;
  std::vector<Vp9Picture> pics = parseAll(data, 4096, &p);
  ASSERT_EQ(pics.size(), 53u);
  EXPECT_EQ(p.format(), StreamFormat::Ivf);
  EXPECT_TRUE(p.ivfHeader().valid);
  EXPECT_EQ(p.ivfHeader().codecFourcc, "VP90");
  EXPECT_EQ(p.chunkCount(), 50);
  EXPECT_EQ(p.superframeCount(), 3);
  EXPECT_EQ(p.hiddenFrameCount(), 3);
  EXPECT_EQ(p.shownFrameCount(), 50);
  EXPECT_DOUBLE_EQ(p.frameRate(), 25.0);
  EXPECT_EQ(p.width(), 320);
  EXPECT_EQ(p.height(), 240);
  ASSERT_NE(p.lastKeyFrameHeader(), nullptr);
  EXPECT_EQ(p.lastKeyFrameHeader()->profile, 0);
  EXPECT_EQ(p.lastKeyFrameHeader()->color.bitDepth, 8);
  EXPECT_STREQ(p.lastKeyFrameHeader()->color.chromaFormatName(), "4:2:0");
  // key frame refreshes all 8 slots
  for (int i = 0; i < kVp9NumRefFrames; ++i) {
    EXPECT_TRUE(pics[0].refSlots[i].valid);
    EXPECT_EQ(pics[0].refSlots[i].decodeIndex, 0);
    EXPECT_EQ(pics[0].refSlots[i].width, 320);
  }
  // frame 1 is the hidden alt-ref of superframe 1 (refresh_frame_flags 4 -> slot 2), frame 2 the shown frame
  EXPECT_TRUE(pics[1].inSuperframe);
  EXPECT_EQ(pics[1].framesInChunk, 2);
  EXPECT_FALSE(pics[1].info.isShown);
  EXPECT_EQ(pics[1].info.displayIndex, -1);
  EXPECT_EQ(pics[1].info.pts, INT64_MIN);
  EXPECT_EQ(pics[1].refSlots[2].decodeIndex, 1);
  EXPECT_FALSE(pics[1].refSlots[2].shown);
  EXPECT_EQ(pics[1].refSlots[0].decodeIndex, 0);
  EXPECT_TRUE(pics[2].info.isShown);
  EXPECT_EQ(pics[2].info.pts, 1);
  EXPECT_EQ(pics[2].info.displayIndex, 1);
  EXPECT_EQ(pics[2].frameInChunk, 1);
  int keys = 0;
  for (const auto& pic : pics) keys += pic.info.isKeyFrame ? 1 : 0;
  EXPECT_EQ(keys, 2);
  Json h = p.headersJson();
  EXPECT_TRUE(h.contains("reference_slots"));
  EXPECT_TRUE(h.contains("last_key_frame_header"));
  NameValueList params;
  p.encoderParameters(&params);
  bool foundProfile = false;
  for (const auto& kv : params) foundProfile |= kv.first == "Profile" && kv.second.find("Profile 0") == 0;
  EXPECT_TRUE(foundProfile);
}

TEST(Vp9Parser, Profile1TilesAndErrorResilient) {
  std::vector<uint8_t> data = loadData("vp9_640x360_p1_444_tiles.ivf");
  ASSERT_FALSE(data.empty());
  std::vector<Vp9Picture> pics = parseAll(data, 0);
  ASSERT_EQ(pics.size(), 4u);
  const Vp9FrameHeader& k = pics[0].header;
  EXPECT_EQ(k.profile, 1);
  EXPECT_STREQ(k.color.chromaFormatName(), "4:4:4");
  EXPECT_EQ(k.tileInfo.tileCols(), 2);
  EXPECT_EQ(k.tileSizes.size(), 2u);
  EXPECT_TRUE(k.errorResilientMode);
  EXPECT_TRUE(pics[0].info.flags & kPicErrorResilient);
  EXPECT_EQ(pics[0].info.tileCount, 2);
  // inter frames inherit 4:4:4 from the reference state
  EXPECT_EQ(pics[1].header.color.subsamplingX, 0);
  EXPECT_EQ(pics[1].refSlots[0].subsamplingX, 0);
}

TEST(Vp9Parser, Profile2TenBit) {
  std::vector<uint8_t> data = loadData("vp9_160x120_p2_10bit.ivf");
  ASSERT_FALSE(data.empty());
  Vp9Parser p;
  std::vector<Vp9Picture> pics = parseAll(data, 0, &p);
  ASSERT_EQ(pics.size(), 6u);
  EXPECT_EQ(pics[0].header.profile, 2);
  EXPECT_EQ(pics[0].header.color.bitDepth, 10);
  EXPECT_EQ(pics[3].refSlots[0].bitDepth, 10);
  EXPECT_DOUBLE_EQ(p.frameRate(), 30.0);
}

// ---------------------------------------------------------------- raw packets (WebM/MKV/MP4 style)

TEST(Vp9Parser, RawPacketsMatchIvf) {
  std::vector<uint8_t> data = loadData("vp9_320x240_p0.ivf");
  ASSERT_FALSE(data.empty());
  std::vector<IvfPacket> packets = splitIvf(data);
  ASSERT_EQ(packets.size(), 50u);
  StreamFormat fmt = StreamFormat::Unknown;
  EXPECT_EQ(detectVideoCodec(packets[0].data.data(), packets[0].data.size(), &fmt), CodecId::VP9);
  EXPECT_EQ(fmt, StreamFormat::Vp9Raw);
  // a packet with a superframe index is recognised too (consistent index, frame markers)
  EXPECT_EQ(detectVideoCodec(packets[1].data.data(), packets[1].data.size(), &fmt), CodecId::VP9);

  std::vector<Vp9Picture> ivfPics = parseAll(data, 0);
  Vp9Parser raw;
  std::vector<Vp9Picture> rawPics;
  for (const auto& pk : packets) {
    raw.feedChunk(pk.data.data(), pk.data.size(), pk.pts);
    Vp9Picture pic;
    while (raw.popPicture(&pic)) rawPics.push_back(pic);
  }
  raw.flush();
  EXPECT_EQ(raw.format(), StreamFormat::Vp9Raw);
  EXPECT_EQ(raw.parseErrorCount(), 0) << raw.lastError();
  ASSERT_EQ(rawPics.size(), ivfPics.size());
  for (size_t i = 0; i < rawPics.size(); ++i) {
    EXPECT_EQ(rawPics[i].header.quant.baseQIdx, ivfPics[i].header.quant.baseQIdx);
    EXPECT_EQ(rawPics[i].header.refreshFrameFlags, ivfPics[i].header.refreshFrameFlags);
    EXPECT_EQ(rawPics[i].info.type, ivfPics[i].info.type);
    EXPECT_EQ(rawPics[i].info.pts, ivfPics[i].info.pts);
  }
}

TEST(Vp9Parser, AnalyzerAutoDetectsIvfAndRaw) {
  std::vector<uint8_t> data = loadData("vp9_320x240_p0.ivf");
  ASSERT_FALSE(data.empty());
  {
    VideoEsAnalyzer a;
    for (size_t pos = 0; pos < data.size(); pos += 1000) a.feed(data.data() + pos, std::min<size_t>(1000, data.size() - pos));
    a.flush();
    EXPECT_EQ(a.codec(), CodecId::VP9);
    EXPECT_EQ(a.streamFormat(), StreamFormat::Ivf);
    ASSERT_NE(a.vp9(), nullptr);
    EXPECT_EQ(a.pictureCount(), 53);
    GopStats g = a.gopStats();
    EXPECT_EQ(g.hiddenCount, 3);
    EXPECT_EQ(g.keyFrameCount, 2);
    EXPECT_EQ(g.iStats.count, 2);
    EXPECT_EQ(g.pStats.count, 51);
    EXPECT_EQ(g.totalBytes, int64_t(data.size()));
    EXPECT_DOUBLE_EQ(a.frameRate(), 25.0);
    EXPECT_EQ(a.width(), 320);
    EXPECT_EQ(g.pattern.substr(0, 3), "IpP");
    Json s = a.summary();
    EXPECT_EQ(s.get("codec", ""), "vp9");
    EXPECT_EQ(s.get("format", ""), "ivf");
  }
  {
    // container packets fed with timestamps (FFmpeg demuxer / WebM path)
    VideoEsAnalyzer a;
    for (const auto& pk : splitIvf(data)) a.feedAccessUnit(pk.data.data(), pk.data.size(), pk.pts * 3600, INT64_MIN);
    a.flush();
    EXPECT_EQ(a.codec(), CodecId::VP9);
    EXPECT_EQ(a.streamFormat(), StreamFormat::Vp9Raw);
    EXPECT_EQ(a.pictureCount(), 53);
    EXPECT_EQ(a.width(), 320);
    EXPECT_EQ(a.parseErrorCount(), 0);
  }
}

TEST(Vp9Parser, DetectIvfFourcc) {
  std::vector<uint8_t> data = loadData("vp9_160x120_p2_10bit.ivf");
  ASSERT_FALSE(data.empty());
  StreamFormat fmt = StreamFormat::Unknown;
  EXPECT_EQ(detectVideoCodec(data.data(), data.size(), &fmt), CodecId::VP9);
  EXPECT_EQ(fmt, StreamFormat::Ivf);
  EXPECT_EQ(codecIdFromName("vp9"), CodecId::VP9);
  EXPECT_EQ(codecIdFromName("V_VP9"), CodecId::VP9);
  EXPECT_STREQ(codecIdName(CodecId::VP9), "vp9");
  EXPECT_TRUE(isVideoCodec(CodecId::VP9));
  EXPECT_STREQ(streamFormatName(StreamFormat::Vp9Raw), "vp9_raw");
}

// ---------------------------------------------------------------- synthetic streams

TEST(Vp9Parser, SyntheticIntraOnlyShowExistingAndRefSize) {
  FrameSpec key;
  key.width = 64;
  key.height = 48;
  FrameSpec intra;
  intra.frameType = 1;
  intra.showFrame = false;
  intra.intraOnly = true;
  intra.refresh = 0x02;
  intra.width = 32;
  intra.height = 24;
  intra.baseQ = 40;
  FrameSpec show;
  show.showExisting = true;
  show.showIdx = 1;
  FrameSpec inter;
  inter.frameType = 1;
  inter.refresh = 0x01;
  inter.refIdx[0] = 1;
  inter.refIdx[1] = 0;
  inter.refIdx[2] = 2;
  inter.foundRef = 0;   // size from slot 1 (the intra-only frame: 32x24)
  inter.interpRaw = 2;  // EIGHTTAP_SHARP
  inter.renderDiff = true;
  inter.renderW = 30;
  inter.renderH = 20;
  inter.segmentation = true;
  inter.deltaQYDc = -3;

  Vp9Parser p;
  std::vector<Vp9Picture> pics = parseChunks(p, {buildFrame(key), superframe({buildFrame(intra), buildFrame(show)}), buildFrame(inter)});
  ASSERT_EQ(pics.size(), 4u);
  for (const auto& pic : pics) EXPECT_TRUE(pic.header.valid) << pic.header.error;
  EXPECT_EQ(p.parseErrorCount(), 0) << p.lastError();
  // key frame
  EXPECT_EQ(pics[0].info.type, mats::PictureType::I);
  EXPECT_EQ(pics[0].header.color.colorSpace, kVp9CsBt601);
  EXPECT_EQ(pics[0].header.loopFilter.refDeltas[3], -2);
  EXPECT_EQ(pics[0].header.loopFilter.sharpness, 2);
  // intra-only, hidden
  EXPECT_EQ(pics[1].info.type, mats::PictureType::I);
  EXPECT_TRUE(pics[1].info.flags & kPicIntraOnly);
  EXPECT_TRUE(pics[1].info.flags & kPicHidden);
  EXPECT_FALSE(pics[1].info.isKeyFrame);
  EXPECT_EQ(pics[1].header.refreshFrameFlags, 2);
  EXPECT_EQ(pics[1].refSlots[1].width, 32);
  EXPECT_EQ(pics[1].refSlots[0].width, 64);
  EXPECT_EQ(pics[1].info.qpAvg, 40.0);
  // show existing frame of slot 1
  EXPECT_TRUE(pics[2].header.showExistingFrame);
  EXPECT_TRUE(pics[2].info.flags & kPicShowExisting);
  EXPECT_TRUE(pics[2].info.isShown);
  EXPECT_FALSE(pics[2].info.isReference);
  EXPECT_EQ(pics[2].info.width, 32);
  EXPECT_EQ(pics[2].info.pts, 1);
  EXPECT_EQ(pics[2].info.displayIndex, 1);
  EXPECT_EQ(p.showExistingCount(), 1);
  // inter frame with size from ref, render size, fixed filter, segmentation, delta q
  const Vp9FrameHeader& h = pics[3].header;
  EXPECT_EQ(h.sizeFromRef, 0);
  EXPECT_EQ(h.frameWidth, 32);
  EXPECT_EQ(h.frameHeight, 24);
  EXPECT_TRUE(h.renderAndFrameSizeDifferent);
  EXPECT_EQ(h.renderWidth, 30);
  EXPECT_EQ(h.renderHeight, 20);
  EXPECT_EQ(h.interpFilter, kVp9EightTapSharp);
  EXPECT_EQ(h.quant.deltaQYDc, -3);
  EXPECT_TRUE(h.segmentation.enabled);
  EXPECT_EQ(h.segmentation.treeProbs[0], 128);
  EXPECT_EQ(h.segmentation.treeProbs[1], 255);
  EXPECT_TRUE(h.segmentation.featureEnabled[1][0]);
  EXPECT_EQ(h.segmentation.featureData[1][0], -20);
  EXPECT_TRUE(h.segmentation.featureEnabled[2][3]);
  EXPECT_FALSE(h.segmentation.featureEnabled[0][0]);
  EXPECT_EQ(pics[3].info.type, mats::PictureType::P);
  // the ref slot reference scaling check (64x48 slot 0 vs 32x24 frame) is within limits: no warning
  EXPECT_TRUE(h.warnings.empty());
}

TEST(Vp9Parser, SuperframeIndex) {
  std::vector<uint8_t> f1(10, 0x82), f2(300, 0x83);
  std::vector<uint8_t> sf = superframe({f1, f2});
  Vp9SuperframeIndex sfi;
  ASSERT_TRUE(parseVp9SuperframeIndex(sf.data(), sf.size(), &sfi));
  EXPECT_TRUE(sfi.valid);
  EXPECT_EQ(sfi.framesInSuperframe, 2);
  EXPECT_EQ(sfi.bytesPerFrameSize, 2);
  EXPECT_EQ(sfi.indexBytes, 6u);
  ASSERT_EQ(sfi.frameSizes.size(), 2u);
  EXPECT_EQ(sfi.frameSizes[1], 300u);
  // inconsistent sizes
  std::vector<uint8_t> bad = sf;
  bad.erase(bad.begin());
  ASSERT_TRUE(parseVp9SuperframeIndex(bad.data(), bad.size(), &sfi));
  EXPECT_FALSE(sfi.valid);
  EXPECT_FALSE(sfi.error.empty());
  // marker mismatch at the start of the index -> not an index
  bad = sf;
  bad[bad.size() - 6] = 0x00;
  EXPECT_FALSE(parseVp9SuperframeIndex(bad.data(), bad.size(), &sfi));
  // plain frame
  EXPECT_FALSE(parseVp9SuperframeIndex(f1.data(), f1.size(), &sfi));
}

TEST(Vp9Parser, SyntaxErrorsAreReported) {
  FrameSpec key;
  std::vector<uint8_t> frame = buildFrame(key);
  // bad frame marker
  std::vector<uint8_t> badMarker = frame;
  badMarker[0] = uint8_t(badMarker[0] & 0x3F);
  // bad sync code
  std::vector<uint8_t> badSync = frame;
  badSync[1] ^= 0xFF;
  // inter frame whose frame size comes from an empty slot (no key frame yet)
  FrameSpec inter;
  inter.frameType = 1;
  inter.refresh = 1;
  inter.foundRef = 0;
  // truncated key frame
  std::vector<uint8_t> trunc(frame.begin(), frame.begin() + 6);
  {
    Vp9Parser p;
    std::vector<Vp9Picture> pics = parseChunks(p, {buildFrame(inter), badMarker, badSync, trunc});
    ASSERT_EQ(pics.size(), 4u);
    for (const auto& pic : pics) {
      EXPECT_FALSE(pic.header.valid);
      EXPECT_GT(pic.info.parseErrors, 0);
      EXPECT_TRUE(pic.info.flags & kPicParseError);
      EXPECT_FALSE(pic.info.isReference);
    }
    EXPECT_NE(pics[0].header.error.find("empty reference slot"), std::string::npos);
    EXPECT_NE(pics[1].header.error.find("frame_marker"), std::string::npos);
    EXPECT_NE(pics[2].header.error.find("frame_sync_code"), std::string::npos);
    EXPECT_NE(pics[3].header.error.find("truncated"), std::string::npos);
    EXPECT_GE(p.parseErrorCount(), 4);
    for (int i = 0; i < kVp9NumRefFrames; ++i) EXPECT_FALSE(p.refSlot(i).valid);
  }
  {
    // header_size_in_bytes larger than the frame
    FrameSpec big;
    big.headerSize = 500;
    std::vector<uint8_t> f = buildFrame(big);
    f.resize(f.size() - 400);
    Vp9Parser p;
    std::vector<Vp9Picture> pics = parseChunks(p, {f});
    ASSERT_EQ(pics.size(), 1u);
    EXPECT_FALSE(pics[0].header.valid);
    EXPECT_NE(pics[0].header.error.find("compressed header"), std::string::npos);
  }
}

TEST(Vp9Parser, RobustAgainstGarbageAndCorruption) {
  std::mt19937 rng(1234);
  // random raw chunks
  for (int iter = 0; iter < 200; ++iter) {
    std::vector<uint8_t> chunk(1 + rng() % 300);
    for (auto& b : chunk) b = uint8_t(rng());
    if (iter % 2) chunk[0] = uint8_t(0x80 | (chunk[0] & 0x3F));  // valid frame marker
    Vp9Parser p;
    p.setFormat(StreamFormat::Vp9Raw);
    p.feed(chunk.data(), chunk.size());
    p.flush();
    Vp9Picture pic;
    int n = 0;
    while (p.popPicture(&pic)) ++n;
    EXPECT_LE(n, 8);
    (void)p.headersJson();
    NameValueList params;
    p.encoderParameters(&params);
  }
  // corrupted / truncated real stream
  std::vector<uint8_t> data = loadData("vp9_320x240_p0.ivf");
  ASSERT_FALSE(data.empty());
  for (int iter = 0; iter < 60; ++iter) {
    std::vector<uint8_t> d = data;
    for (int k = 0; k < 20; ++k) d[32 + rng() % (d.size() - 32)] ^= uint8_t(1u << (rng() % 8));
    if (iter % 3 == 0) d.resize(rng() % d.size());
    Vp9Parser p;
    std::vector<Vp9Picture> pics = parseAll(d, 1 + rng() % 5000, &p);
    EXPECT_LE(pics.size(), 400u);
    (void)p.headersJson();
  }
  // IVF with a wrong fourcc and a truncated header
  std::vector<uint8_t> d = data;
  std::memcpy(d.data() + 8, "XXXX", 4);
  Vp9Parser p;
  p.setFormat(StreamFormat::Ivf);
  parseAll(d, 0, &p);
  EXPECT_GE(p.parseErrorCount(), 1);
  Vp9Parser p2;
  parseAll(std::vector<uint8_t>(data.begin(), data.begin() + 20), 0, &p2);
  EXPECT_EQ(p2.frameCount(), 0);
  EXPECT_GE(p2.parseErrorCount(), 1);
  // garbage is not detected as VP9
  std::vector<uint8_t> garbage(4096);
  for (auto& b : garbage) b = uint8_t(rng());
  garbage[0] = 0x00;
  EXPECT_NE(detectVideoCodec(garbage.data(), garbage.size()), CodecId::VP9);
}
