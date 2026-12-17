// Cross-check of H264BlockParser motion vectors and QP against libavcodec's h264 decoder exports
// (AV_FRAME_DATA_MOTION_VECTORS via flags2 +export_mvs, AV_FRAME_DATA_VIDEO_ENC_PARAMS) through mats_media.
//
// Mapping notes (FFmpeg 4.x .. 7.x behaviour):
//  * frames are output in display order -> our pictures are grouped into frames (field pairs merged) and sorted by
//    (IDR epoch, POC);
//  * MVs are exported per macroblock of the frame MB grid in FFmpeg "storage" rows (MBAFF pair rows 2k / 2k+1, field
//    picture MB rows interleaved by parity), one vector per 16x16 / 16x8 / 8x16 partition or per 8x8 block (top-left
//    4x4 MV of the 8x8), source = -1 for list 0 and +1 for list 1 (not the temporal direction);
//  * motion_x / motion_y are in quarter samples (motion_scale 4); for interlaced MBs FFmpeg doubles motion_y of
//    16x8 / 8x16 partitions only;
//  * the exported QP is qscale = QP'_Y (QP_Y + QpBdOffsetY), 0 for I_PCM.
//
// Streams: the committed fixtures in MATS_H264BLK_TEST_DATA_DIR, plus every *.264 / *.h264 / *.jsv / *.avc / *.26l
// file of the directory in the environment variable MATS_H264BLK_STREAMS (extended local validation).
#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "mats/codec/H264BlockInfo.h"
#include "mats/core/FileUtil.h"
#include "mats/core/Frame.h"
#include "mats/media/VideoDecoder.h"

using namespace mats;
using namespace mats::codec;

namespace {

struct StorageMb {
  bool valid = false;
  bool intra = false;
  bool interlaced = false;
  int qp = 0;
  int mbType = kH264MbUnknown;
  int8_t ref[2][4] = {{-1, -1, -1, -1}, {-1, -1, -1, -1}};
  int16_t mv[2][16][2] = {};
  bool direct = false;
  bool spatial = false;
};

struct FrameGrid {
  int w = 0, h = 0;
  int epoch = 0;
  int32_t poc = 0;
  int64_t decodeIndex = 0;
  std::vector<int64_t> decodeIndexes;   // decode indexes of the pictures (fields) of this frame
  char type = '?';
  uint32_t frameNum = 0;
  int fieldsPresent = 0;   // bit0 top, bit1 bottom (field pictures)
  bool fieldCoded = false;
  bool complete = true;
  std::vector<StorageMb> mbs;
  StorageMb* at(int x, int y) {
    if (x < 0 || y < 0 || x >= w || y >= h) return nullptr;
    return &mbs[size_t(y) * size_t(w) + size_t(x)];
  }
};

void fillGrid(FrameGrid* g, const H264PictureBlocks& pic) {
  const int bottom = pic.structure == H264PicStructure::BottomField ? 1 : 0;
  const int qpOff = 6 * (pic.bitDepthLuma - 8);
  bool spatial = false;
  for (const auto& s : pic.slices)
    if (s.sliceType == 1) spatial = s.directSpatial;
  if (!pic.complete()) g->complete = false;
  for (const H264MbInfo& mb : pic.mbs) {
    const int row = pic.isField() ? 2 * mb.mbY + bottom : mb.mbY;
    StorageMb* s = g->at(mb.mbX, row);
    if (!s) continue;
    if (!mb.decoded) continue;
    s->valid = true;
    s->intra = mb.isIntra();
    s->interlaced = mb.fieldMb;
    s->qp = mb.isPcm() ? 0 : mb.qpY + qpOff;
    s->mbType = mb.mbType;
    s->spatial = spatial;
    for (uint32_t i = 0; i < mb.numPartitions; ++i) {
      const H264Partition& p = pic.partitions[mb.firstPartition + i];
      if (p.direct) s->direct = true;
      for (int y = p.y / 4; y < (p.y + p.h) / 4; ++y)
        for (int x = p.x / 4; x < (p.x + p.w) / 4; ++x) {
          for (int l = 0; l < 2; ++l) {
            s->ref[l][(y / 2) * 2 + x / 2] = p.refIdx[l];
            s->mv[l][y * 4 + x][0] = p.mv[l][0];
            s->mv[l][y * 4 + x][1] = p.mv[l][1];
          }
        }
    }
  }
}

std::vector<FrameGrid> buildFrames(const std::vector<H264PictureBlocks>& pics) {
  std::vector<FrameGrid> frames;
  int epoch = -1;
  for (const H264PictureBlocks& pic : pics) {
    if (pic.idr && (frames.empty() || !(frames.back().fieldCoded && frames.back().fieldsPresent != 3 &&
                                         frames.back().frameNum == pic.frameNum)))
      ++epoch;
    if (epoch < 0) epoch = 0;
    if (pic.isField()) {
      const int bit = pic.structure == H264PicStructure::BottomField ? 2 : 1;
      if (!frames.empty() && frames.back().fieldCoded && frames.back().fieldsPresent != 3 &&
          !(frames.back().fieldsPresent & bit) && frames.back().frameNum == pic.frameNum) {
        FrameGrid& g = frames.back();
        g.fieldsPresent |= bit;
        g.poc = std::min(g.poc, pic.poc);
        if (pic.pictureType == 'B' || (pic.pictureType == 'P' && g.type == 'I')) g.type = pic.pictureType;
        g.decodeIndexes.push_back(pic.decodeIndex);
        fillGrid(&g, pic);
        continue;
      }
      FrameGrid g;
      g.w = pic.widthMbs;
      g.h = pic.heightMbs * 2;
      g.epoch = epoch;
      g.poc = pic.poc;
      g.decodeIndex = pic.decodeIndex;
      g.type = pic.pictureType;
      g.frameNum = pic.frameNum;
      g.fieldCoded = true;
      g.fieldsPresent = bit;
      g.decodeIndexes.push_back(pic.decodeIndex);
      g.mbs.assign(size_t(g.w) * size_t(g.h), StorageMb());
      fillGrid(&g, pic);
      frames.push_back(std::move(g));
      continue;
    }
    FrameGrid g;
    g.w = pic.widthMbs;
    g.h = pic.heightMbs;
    g.epoch = epoch;
    g.poc = pic.poc;
    g.decodeIndex = pic.decodeIndex;
    g.type = pic.pictureType;
    g.frameNum = pic.frameNum;
    g.decodeIndexes.push_back(pic.decodeIndex);
    g.mbs.assign(size_t(g.w) * size_t(g.h), StorageMb());
    fillGrid(&g, pic);
    frames.push_back(std::move(g));
  }
  std::stable_sort(frames.begin(), frames.end(), [](const FrameGrid& a, const FrameGrid& b) {
    if (a.epoch != b.epoch) return a.epoch < b.epoch;
    return a.poc < b.poc;
  });
  return frames;
}

struct CompareResult {
  std::string name;
  int64_t framesOurs = 0, framesFfmpeg = 0, framesCompared = 0, framesByIndex = 0;
  int64_t mvCompared = 0, mvMatched = 0, mvUnusedList = 0;
  int64_t missingInFfmpeg = 0, ffmpegOnIntra = 0, ffmpegOnUndecoded = 0;
  int64_t qpCompared = 0, qpMatched = 0;
  int64_t slices = 0, slicesSynced = 0;
  std::map<std::string, int64_t> mismatches;
  std::string firstMismatch;
  double mvMatchPct() const { return mvCompared ? 100.0 * double(mvMatched) / double(mvCompared) : 100.0; }
  double qpMatchPct() const { return qpCompared ? 100.0 * double(qpMatched) / double(qpCompared) : 100.0; }
  bool perfect() const {
    return mvCompared == mvMatched && qpCompared == qpMatched && missingInFfmpeg == 0 &&
           ffmpegOnIntra == 0 && ffmpegOnUndecoded == 0;
  }
};

std::string mbLabel(const StorageMb& s) {
  std::string l = h264MbTypeName(s.mbType);
  if (s.direct) l += s.spatial ? "(spatial)" : "(temporal)";
  if (s.interlaced) l += "/field";
  return l;
}

CompareResult compareStream(const std::string& path) {
  CompareResult r;
  r.name = std::filesystem::path(path).filename().string();
  std::vector<uint8_t> data;
  if (!readFile(path, &data).ok() || data.empty()) {
    r.mismatches["file read error"] = 1;
    return r;
  }
  // ours
  H264BlockParser parser;
  std::vector<H264PictureBlocks> pics;
  parser.setPictureCallback([&](const H264PictureBlocks& p) { pics.push_back(p); });
  parser.feedAnnexB(data.data(), data.size());
  parser.flush();
  r.slices = parser.counters().slices;
  r.slicesSynced = parser.counters().slicesSynced;
  std::vector<FrameGrid> frames = buildFrames(pics);
  r.framesOurs = int64_t(frames.size());
  // FFmpeg
  media::VideoDecoder dec;
  media::VideoDecoderOptions o;
  o.threads = 1;
  o.exportMotionVectors = true;
  o.exportQp = true;
  if (!dec.openRaw("h264", o).ok()) {
    r.mismatches["ffmpeg open error"] = 1;
    return r;
  }
  std::vector<std::shared_ptr<const FrameAnalysis>> ff;
  std::vector<int64_t> ffIndex;   // decode order access unit (packet) index of the output frame
  auto drain = [&] {
    VideoFrame f;
    while (dec.receive(&f) == media::DecodeResult::Frame) {
      ff.push_back(f.analysis);
      ffIndex.push_back(f.frameIndex);
    }
  };
  const size_t chunk = 1 << 16;
  for (size_t pos = 0; pos < data.size(); pos += chunk) {
    dec.sendRaw(data.data() + pos, std::min(chunk, data.size() - pos));
    drain();
  }
  dec.flush();
  drain();
  r.framesFfmpeg = int64_t(ff.size());
  // FFmpeg may drop frames while it grows its reorder delay (streams without max_num_reorder_frames), so pair the
  // output frames with our pictures through the decode order access unit index propagated by mats_media
  // (AV_CODEC_FLAG_COPY_OPAQUE); fall back to display order when the index is not usable.
  std::map<int64_t, size_t> byDecodeIndex;
  for (size_t k = 0; k < frames.size(); ++k)
    for (int64_t d : frames[k].decodeIndexes) byDecodeIndex[d] = k;
  bool useIndex = !ff.empty();
  {
    std::vector<uint8_t> used(frames.size(), 0);
    for (size_t i = 0; i < ff.size() && useIndex; ++i) {
      auto it = byDecodeIndex.find(ffIndex[i]);
      if (it == byDecodeIndex.end() || used[it->second]) useIndex = false;
      else used[it->second] = 1;
    }
  }
  const size_t n = useIndex ? ff.size() : std::min(frames.size(), ff.size());
  for (size_t i = 0; i < n; ++i) {
    FrameGrid& g = useIndex ? frames[byDecodeIndex[ffIndex[i]]] : frames[i];
    if (useIndex) ++r.framesByIndex;
    const FrameAnalysis* a = ff[i].get();
    if (!a) continue;
    ++r.framesCompared;
    std::vector<uint8_t> seen(g.mbs.size() * 2, 0);
    for (const MotionVector& v : a->motionVectors) {
      const int mbx = v.dstX / 16, mby = v.dstY / 16;
      StorageMb* s = g.at(mbx, mby);
      const int l = v.source < 0 ? 0 : 1;
      if (!s || !s->valid) {
        ++r.ffmpegOnUndecoded;
        continue;
      }
      if (s->intra) {
        ++r.ffmpegOnIntra;
        r.mismatches["ffmpeg mv on intra mb " + mbLabel(*s)]++;
        continue;
      }
      const int bx = ((v.dstX % 16) - (v.w == 16 ? 8 : 4)) / 4;
      const int by = ((v.dstY % 16) - (v.h == 16 ? 8 : 4)) / 4;
      if (bx < 0 || by < 0 || bx > 3 || by > 3) continue;
      const int blk = by * 4 + bx, b8 = (by / 2) * 2 + bx / 2;
      seen[size_t(mby * g.w + mbx) * 2 + size_t(l)] = 1;
      if (s->ref[l][b8] < 0) {
        ++r.mvUnusedList;
        continue;
      }
      ++r.mvCompared;
      const bool rect = (v.w == 16 && v.h == 8) || (v.w == 8 && v.h == 16);
      const int ex = s->mv[l][blk][0];
      const int ey = s->mv[l][blk][1] * ((s->interlaced && rect) ? 2 : 1);
      if (v.motionScale == 4 && v.motionX == ex && v.motionY == ey) {
        ++r.mvMatched;
      } else {
        r.mismatches[mbLabel(*s) + " L" + std::to_string(l)]++;
        if (r.firstMismatch.empty()) {
          char buf[256];
          std::snprintf(buf, sizeof(buf), "frame %zu (decode %lld poc %d %c) mb %d,%d blk %d L%d: ffmpeg %d,%d ours %d,%d (%s)",
                        i, (long long)g.decodeIndex, g.poc, g.type, mbx, mby, blk, l, v.motionX, v.motionY, ex, ey,
                        mbLabel(*s).c_str());
          r.firstMismatch = buf;
        }
      }
    }
    for (int y = 0; y < g.h; ++y)
      for (int x = 0; x < g.w; ++x) {
        const StorageMb* s = g.at(x, y);
        if (!s->valid || s->intra) continue;
        for (int l = 0; l < 2; ++l) {
          bool uses = false;
          for (int b = 0; b < 4; ++b) uses = uses || s->ref[l][b] >= 0;
          if (uses && !seen[size_t(y * g.w + x) * 2 + size_t(l)]) {
            ++r.missingInFfmpeg;
            r.mismatches["no ffmpeg mv for " + mbLabel(*s) + " L" + std::to_string(l)]++;
          }
        }
      }
    for (const BlockParams& b : a->blocks) {
      StorageMb* s = g.at(b.x / 16, b.y / 16);
      if (!s || !s->valid) continue;
      ++r.qpCompared;
      if (b.qp == s->qp) {
        ++r.qpMatched;
      } else {
        r.mismatches["qp " + mbLabel(*s)]++;
        if (r.firstMismatch.empty()) {
          char buf[200];
          std::snprintf(buf, sizeof(buf), "frame %zu poc %d mb %d,%d qp ffmpeg %d ours %d", i, g.poc, b.x / 16, b.y / 16,
                        b.qp, s->qp);
          r.firstMismatch = buf;
        }
      }
    }
  }
  if (frames.size() != ff.size()) r.mismatches["frame count (ffmpeg dropped / added)"] = int64_t(std::abs(int(frames.size()) - int(ff.size())));
  if (!useIndex && !ff.empty()) r.mismatches["paired by display order (no usable decode index)"] = 1;
  return r;
}

void printResult(const CompareResult& r) {
  std::printf("%-32s frames %4lld/%4lld slices %5lld synced %5lld | MV %8lld/%8lld (%.3f%%) unused-list %lld | QP %7lld/%7lld (%.3f%%)%s\n",
              r.name.c_str(), (long long)r.framesOurs, (long long)r.framesFfmpeg, (long long)r.slices,
              (long long)r.slicesSynced, (long long)r.mvMatched, (long long)r.mvCompared, r.mvMatchPct(),
              (long long)r.mvUnusedList, (long long)r.qpMatched, (long long)r.qpCompared, r.qpMatchPct(),
              r.perfect() ? "" : "  MISMATCH");
  int shown = 0;
  for (const auto& kv : r.mismatches) {
    if (shown++ >= 12) break;
    std::printf("      %-48s %lld\n", kv.first.c_str(), (long long)kv.second);
  }
  if (!r.firstMismatch.empty()) std::printf("      first: %s\n", r.firstMismatch.c_str());
}

std::vector<std::string> listStreams(const std::string& dir) {
  std::vector<std::string> out;
  std::error_code ec;
  if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return out;
  for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
    if (!e.is_regular_file()) continue;
    std::string ext = e.path().extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (ext == ".264" || ext == ".h264" || ext == ".jsv" || ext == ".avc" || ext == ".26l" || ext == ".jvt")
      out.push_back(e.path().string());
  }
  std::sort(out.begin(), out.end());
  return out;
}

}  // namespace

TEST(H264BlockFfmpeg, FixturesMatchExactly) {
  const std::vector<std::string> files = listStreams(MATS_H264BLK_TEST_DATA_DIR);
  if (files.empty()) GTEST_SKIP() << "no fixtures in " << MATS_H264BLK_TEST_DATA_DIR;
  for (const std::string& f : files) {
    const CompareResult r = compareStream(f);
    printResult(r);
    EXPECT_EQ(r.framesOurs, r.framesFfmpeg) << r.name;
    EXPECT_EQ(r.slices, r.slicesSynced) << r.name;
    EXPECT_GT(r.qpCompared, 0) << r.name;
    EXPECT_EQ(r.mvCompared, r.mvMatched) << r.name << " " << r.firstMismatch;
    EXPECT_EQ(r.qpCompared, r.qpMatched) << r.name << " " << r.firstMismatch;
    EXPECT_EQ(r.missingInFfmpeg, 0) << r.name;
    EXPECT_EQ(r.ffmpegOnIntra, 0) << r.name;
  }
}

TEST(H264BlockFfmpeg, ExtendedStreamDirectory) {
  const char* dir = std::getenv("MATS_H264BLK_STREAMS");
  if (!dir || !*dir) GTEST_SKIP() << "set MATS_H264BLK_STREAMS to a directory of H.264 elementary streams";
  const std::vector<std::string> files = listStreams(dir);
  if (files.empty()) GTEST_SKIP() << "no streams in " << dir;
  int64_t mvC = 0, mvM = 0, qpC = 0, qpM = 0, sl = 0, sy = 0;
  int perfect = 0;
  for (const std::string& f : files) {
    const CompareResult r = compareStream(f);
    printResult(r);
    mvC += r.mvCompared;
    mvM += r.mvMatched;
    qpC += r.qpCompared;
    qpM += r.qpMatched;
    sl += r.slices;
    sy += r.slicesSynced;
    if (r.perfect() && r.slices == r.slicesSynced) ++perfect;
  }
  std::printf("TOTAL streams %zu perfect %d | slices %lld synced %lld (%.3f%%) | MV %lld/%lld (%.4f%%) | QP %lld/%lld (%.4f%%)\n",
              files.size(), perfect, (long long)sl, (long long)sy, sl ? 100.0 * double(sy) / double(sl) : 0.0,
              (long long)mvM, (long long)mvC, mvC ? 100.0 * double(mvM) / double(mvC) : 100.0, (long long)qpM,
              (long long)qpC, qpC ? 100.0 * double(qpM) / double(qpC) : 100.0);
}
