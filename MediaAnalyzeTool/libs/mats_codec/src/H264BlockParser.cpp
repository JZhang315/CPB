// H264BlockParser: NAL unit driver for the H.264 macroblock level parser (pictures, DPB, slices, output).
#include <deque>
#include <exception>
#include <map>
#include <memory>
#include <string>

#include "H264RefPics.h"
#include "H264SliceData.h"
#include "mats/codec/H264BlockInfo.h"
#include "mats/codec/H264Parser.h"
#include "mats/core/BitReader.h"

namespace mats {
namespace codec {

using namespace h264;

struct H264BlockParser::Impl {
  H264BlockParserOptions options;
  PictureCallback callback;
  std::deque<H264PictureBlocks> queue;
  std::vector<H264BlockError> errors;
  int64_t errorCount = 0;
  Counters counters;
  H264BlockStatsAccumulator accumulator;
  std::map<int, H264Sps> sps;
  std::map<int, H264Pps> pps;
  Dpb dpb;
  SliceDecoder decoder;
  std::unique_ptr<SliceSetup> setup{new SliceSetup()};
  // current picture
  bool havePicture = false;
  H264Sps curSps;
  H264Pps curPps;
  PictureState pic;
  H264PictureBlocks out;
  H264SliceHeader firstSh;
  H264SliceHeader lastSh;
  int64_t decodeIndex = 0;
  bool warnedPartitioning = false;

  void error(const std::string& msg, int sliceIndex = -1, int64_t offset = -1, int32_t mb = -1) {
    ++errorCount;
    if (errors.size() < options.maxErrors) {
      H264BlockError e;
      e.pictureIndex = havePicture ? out.decodeIndex : -1;
      e.sliceIndex = sliceIndex;
      e.streamOffset = offset;
      e.mbAddr = mb;
      e.message = msg;
      errors.push_back(e);
    }
    if (havePicture && out.errors.size() < 64) out.errors.push_back(msg);
  }

  static bool newPicture(const H264SliceHeader& a, const H264SliceHeader& b, const H264Sps& sps) {
    if (a.frameNum != b.frameNum || a.ppsId != b.ppsId || a.fieldPic != b.fieldPic) return true;
    if (b.fieldPic && a.bottomField != b.bottomField) return true;
    if ((a.nalRefIdc == 0) != (b.nalRefIdc == 0)) return true;
    if (sps.picOrderCntType == 0 &&
        (a.picOrderCntLsb != b.picOrderCntLsb || a.deltaPicOrderCntBottom != b.deltaPicOrderCntBottom))
      return true;
    if (sps.picOrderCntType == 1 &&
        (a.deltaPicOrderCnt[0] != b.deltaPicOrderCnt[0] || a.deltaPicOrderCnt[1] != b.deltaPicOrderCnt[1]))
      return true;
    if (a.idr != b.idr) return true;
    if (a.idr && b.idr && a.idrPicId != b.idrPicId) return true;
    return false;
  }

  void computeSliceGroupMap(const H264SliceHeader& sh) {
    pic.mbToSliceGroup.clear();
    const H264Pps& p = curPps;
    const H264Sps& s = curSps;
    if (p.numSliceGroups <= 1) return;
    const int w = s.picWidthInMbs;
    const int hMap = s.picHeightInMapUnits;
    const int mapSize = w * hMap;
    const int n = p.numSliceGroups;
    std::vector<int32_t> map(size_t(mapSize), 0);
    const int rate = int(p.sliceGroupChangeRateMinus1) + 1;
    const int unitsInGroup0 = std::min(int(sh.sliceGroupChangeCycle) * rate, mapSize);
    const int dir = p.sliceGroupChangeDirection ? 1 : 0;
    switch (p.sliceGroupMapType) {
      case 0: {
        int i = 0;
        int guard = 0;
        do {
          for (int g = 0; g < n && i < mapSize; i += int(p.runLengthMinus1[size_t(g)]) + 1, ++g)
            for (int j = 0; j <= int(p.runLengthMinus1[size_t(g)]) && i + j < mapSize; ++j) map[size_t(i + j)] = g;
        } while (i < mapSize && ++guard < mapSize + 1);
        break;
      }
      case 1:
        for (int i = 0; i < mapSize; ++i) map[size_t(i)] = ((i % w) + (((i / w) * n) / 2)) % n;
        break;
      case 2:
        for (int i = 0; i < mapSize; ++i) map[size_t(i)] = n - 1;
        for (int g = n - 2; g >= 0; --g) {
          if (size_t(g) >= p.topLeft.size() || size_t(g) >= p.bottomRight.size()) continue;
          const int yTl = int(p.topLeft[size_t(g)]) / w, xTl = int(p.topLeft[size_t(g)]) % w;
          const int yBr = int(p.bottomRight[size_t(g)]) / w, xBr = int(p.bottomRight[size_t(g)]) % w;
          for (int y = yTl; y <= yBr; ++y)
            for (int x = xTl; x <= xBr; ++x)
              if (y * w + x < mapSize) map[size_t(y * w + x)] = g;
        }
        break;
      case 3: {
        for (int i = 0; i < mapSize; ++i) map[size_t(i)] = 1;
        int x = (w - dir) / 2, y = (hMap - dir) / 2;
        int left = x, top = y, right = x, bottom = y;
        int xDir = dir - 1, yDir = dir;
        int vacant = 0;
        for (int k = 0; k < unitsInGroup0; k += vacant) {
          vacant = map[size_t(y * w + x)] == 1 ? 1 : 0;
          if (vacant) map[size_t(y * w + x)] = 0;
          if (xDir == -1 && x == left) {
            left = std::max(left - 1, 0);
            x = left;
            xDir = 0;
            yDir = 2 * dir - 1;
          } else if (xDir == 1 && x == right) {
            right = std::min(right + 1, w - 1);
            x = right;
            xDir = 0;
            yDir = 1 - 2 * dir;
          } else if (yDir == -1 && y == top) {
            top = std::max(top - 1, 0);
            y = top;
            xDir = 1 - 2 * dir;
            yDir = 0;
          } else if (yDir == 1 && y == bottom) {
            bottom = std::min(bottom + 1, hMap - 1);
            y = bottom;
            xDir = 2 * dir - 1;
            yDir = 0;
          } else {
            x += xDir;
            y += yDir;
          }
        }
        break;
      }
      case 4: {
        const int sizeOfUpperLeftGroup = dir ? mapSize - unitsInGroup0 : unitsInGroup0;
        for (int i = 0; i < mapSize; ++i) map[size_t(i)] = i < sizeOfUpperLeftGroup ? dir : 1 - dir;
        break;
      }
      case 5: {
        const int sizeOfUpperLeftGroup = dir ? mapSize - unitsInGroup0 : unitsInGroup0;
        int k = 0;
        for (int j = 0; j < w; ++j)
          for (int i = 0; i < hMap; ++i) map[size_t(i * w + j)] = (k++ < sizeOfUpperLeftGroup) ? dir : 1 - dir;
        break;
      }
      case 6:
        for (int i = 0; i < mapSize && size_t(i) < p.sliceGroupId.size(); ++i)
          map[size_t(i)] = int32_t(p.sliceGroupId[size_t(i)]);
        break;
      default:
        break;
    }
    pic.mbToSliceGroup.assign(size_t(pic.picSizeInMbs), 0);
    for (int i = 0; i < pic.picSizeInMbs; ++i) {
      int m;
      if (s.frameMbsOnly || pic.field) m = i;
      else if (pic.mbaff) m = i / 2;
      else m = (i / (2 * w)) * w + (i % w);
      pic.mbToSliceGroup[size_t(i)] = (m >= 0 && m < mapSize) ? map[size_t(m)] : 0;
    }
  }

  void startPicture(const H264SliceHeader& sh, const H264Sps& s, const H264Pps& p, const NalUnit& nal) {
    curSps = s;
    curPps = p;
    pic = PictureState();
    out = H264PictureBlocks();
    havePicture = true;
    pic.sps = &curSps;
    pic.pps = &curPps;
    pic.field = sh.fieldPic;
    pic.bottom = sh.bottomField;
    pic.mbaff = sh.mbaffFrame;
    pic.widthMbs = s.picWidthInMbs;
    pic.heightMbs = s.frameHeightInMbs() / (sh.fieldPic ? 2 : 1);
    pic.picSizeInMbs = pic.widthMbs * pic.heightMbs;
    pic.chromaArrayType = s.chromaArrayType();
    pic.mbWidthC = pic.chromaArrayType == 0 ? 0 : (pic.chromaArrayType == 3 ? 16 : 8);
    pic.mbHeightC = pic.chromaArrayType == 0 ? 0 : (pic.chromaArrayType == 1 ? 8 : 16);
    pic.qpBdOffsetY = 6 * (s.bitDepthLuma - 8);
    pic.qpBdOffsetC = 6 * (s.bitDepthChroma - 8);
    std::string err;
    int32_t top = 0, bottom = 0;
    bool second = false;
    pic.cur = dpb.startPicture(sh, s, &top, &bottom, &second, &err);
    pic.topPoc = top;
    pic.bottomPoc = bottom;
    pic.poc = sh.fieldPic ? (sh.bottomField ? bottom : top) : std::min(top, bottom);
    pic.mb.assign(size_t(pic.picSizeInMbs), MbState());
    pic.out = &out;
    out.decodeIndex = decodeIndex++;
    out.structure = !sh.fieldPic ? H264PicStructure::Frame
                                 : (sh.bottomField ? H264PicStructure::BottomField : H264PicStructure::TopField);
    out.mbaff = pic.mbaff;
    out.idr = sh.idr;
    out.nalRefIdc = sh.nalRefIdc;
    out.frameNum = sh.frameNum;
    out.poc = pic.poc;
    out.topPoc = top;
    out.bottomPoc = bottom;
    out.profileIdc = s.profileIdc;
    out.chromaFormatIdc = s.chromaFormatIdc;
    out.bitDepthLuma = s.bitDepthLuma;
    out.bitDepthChroma = s.bitDepthChroma;
    out.cabac = p.entropyCodingMode;
    out.widthMbs = pic.widthMbs;
    out.heightMbs = pic.heightMbs;
    out.width = pic.widthMbs * 16;
    out.height = pic.heightMbs * 16;
    out.streamOffset = nal.streamOffset;
    out.mbs.assign(size_t(pic.picSizeInMbs), H264MbInfo());
    out.partitions.reserve(size_t(pic.picSizeInMbs) * 2);
    for (int a = 0; a < pic.picSizeInMbs; ++a) {
      H264MbInfo& m = out.mbs[size_t(a)];
      m.mbAddr = uint32_t(a);
      if (pic.mbaff) {
        const int pair = a / 2;
        m.mbX = uint16_t(pair % pic.widthMbs);
        m.mbY = uint16_t((pair / pic.widthMbs) * 2 + (a & 1));
      } else {
        m.mbX = uint16_t(a % pic.widthMbs);
        m.mbY = uint16_t(a / pic.widthMbs);
      }
      m.x = m.mbX * 16;
      m.y = m.mbY * 16;
    }
    firstSh = sh;
    computeSliceGroupMap(sh);
    if (!err.empty()) error(err, -1, nal.streamOffset);
    if (s.separateColourPlane) {
      out.unsupported = true;
      error("separate_colour_plane_flag: only colour plane 0 (luma) is parsed", -1, nal.streamOffset);
    }
  }

  void finishPicture() {
    if (!havePicture) return;
    dpb.finishPicture(firstSh, curSps, pic);
    pic.cur = nullptr;
    // picture type: highest slice type
    bool hasB = false, hasP = false, hasSp = false, hasI = false;
    for (const auto& s : out.slices) {
      if (s.sliceType == 1) hasB = true;
      else if (s.sliceType == 0) hasP = true;
      else if (s.sliceType == 3) hasSp = true;
      else if (s.sliceType == 2) hasI = true;
    }
    out.pictureType = hasB ? 'B' : (hasP ? 'P' : (hasSp ? 'p' : (hasI ? 'I' : (out.slices.empty() ? '?' : 'i'))));
    const int decoded = out.mbsDecoded();
    counters.pictures++;
    counters.mbsParsed += decoded;
    counters.mbsExpected += int64_t(out.mbs.size());
    if (decoded != int(out.mbs.size()))
      error("picture incomplete: " + std::to_string(decoded) + " of " + std::to_string(out.mbs.size()) +
                " macroblocks parsed",
            -1, out.streamOffset);
    if (options.computeStats) {
      computePictureStats(&out);
      accumulator.add(out);
    }
    havePicture = false;
    if (callback) {
      callback(out);
    } else {
      queue.push_back(std::move(out));
      if (options.maxQueuedPictures && queue.size() > options.maxQueuedPictures) queue.pop_front();
    }
    out = H264PictureBlocks();
    pic.out = nullptr;
  }

  void handleSlice(const NalUnit& nal) {
    counters.slices++;
    H264SliceHeader sh;
    auto spsLookup = [this](int id) -> const H264Sps* {
      auto it = sps.find(id);
      return it == sps.end() ? nullptr : &it->second;
    };
    auto ppsLookup = [this](int id) -> const H264Pps* {
      auto it = pps.find(id);
      return it == pps.end() ? nullptr : &it->second;
    };
    if (!H264Parser::parseSliceHeader(nal, spsLookup, ppsLookup, &sh)) {
      counters.slicesSkipped++;
      error("slice header parse error or missing parameter set", -1, nal.streamOffset);
      return;
    }
    if (sh.redundantPicCnt > 0) {
      counters.slicesSkipped++;
      return;
    }
    const H264Pps& p = pps[sh.ppsId];
    const H264Sps& s = sps[p.spsId];
    if (s.picWidthInMbs <= 0 || s.picHeightInMapUnits <= 0 || s.picWidthInMbs > 1024 || s.frameHeightInMbs() > 1024) {
      counters.slicesSkipped++;
      error("unsupported picture size", -1, nal.streamOffset);
      return;
    }
    if (s.separateColourPlane && sh.colourPlaneId != 0) {
      counters.slicesUnsupported++;
      if (havePicture) out.unsupported = true;
      return;
    }
    bool start = !havePicture || newPicture(lastSh, sh, curSps);
    if (!start && havePicture) {
      const int firstAddr = int(sh.firstMbInSlice) * (sh.mbaffFrame ? 2 : 1);
      if (firstAddr >= 0 && firstAddr < pic.picSizeInMbs && pic.mb[size_t(firstAddr)].slice >= 0) start = true;
      if (sh.spsId != curSps.spsId) start = true;
    }
    if (start) {
      finishPicture();
      startPicture(sh, s, p, nal);
    }
    lastSh = sh;
    SliceSetup& st = *setup;
    st.sh = &sh;
    st.rbsp = nal.rbsp.data();
    st.rbspSize = nal.rbsp.size();
    st.nalStreamOffset = nal.streamOffset;
    st.nalHeaderBytes = 1;
    st.sliceIndex = pic.sliceCount++;
    st.estimateBits = options.estimateCabacBits;
    st.epPositions.clear();
    if (nal.raw && nal.rawSize > 1) {
      int zeros = 0;
      uint32_t removed = 0;
      for (size_t i = 1; i < nal.rawSize; ++i) {
        const uint8_t b = nal.raw[i];
        if (zeros >= 2 && b == 0x03 && (i + 1 >= nal.rawSize || nal.raw[i + 1] <= 0x03)) {
          st.epPositions.push_back(uint32_t(i - 1) - removed);
          ++removed;
          zeros = 0;
          continue;
        }
        zeros = b == 0 ? zeros + 1 : 0;
      }
    }
    H264SliceBlockInfo info;
    info.index = st.sliceIndex;
    info.sliceType = sh.sliceTypeMod5();
    info.nalType = sh.nalType;
    info.nalRefIdc = sh.nalRefIdc;
    info.firstMb = sh.firstMbInSlice * (sh.mbaffFrame ? 2u : 1u);
    info.cabac = curPps.entropyCodingMode;
    info.cabacInitIdc = sh.cabacInitIdc;
    info.sliceQp = sh.sliceQp;
    info.directSpatial = sh.directSpatialMvPred;
    info.streamOffset = nal.streamOffset;
    if (sh.fieldPic != pic.field || sh.mbaffFrame != pic.mbaff) {
      info.error = "slice structure differs from the picture";
      counters.slicesSkipped++;
      out.slices.push_back(info);
      error(info.error, info.index, nal.streamOffset);
      return;
    }
    std::string err;
    if (!dpb.buildLists(sh, curSps, pic, &st, &err)) {
      error("reference lists: " + (err.empty() ? std::string("incomplete") : err), info.index, nal.streamOffset);
    }
    for (int l = 0; l < 2; ++l) {
      info.numRefIdxActive[l] = st.listSize[l];
      for (int i = 0; i < st.listSize[l]; ++i) {
        info.refPoc[l].push_back(st.list[l][i].fs ? st.list[l][i].poc : INT32_MIN);
        info.refLongTerm[l].push_back(st.list[l][i].longTerm ? 1 : 0);
      }
    }
    const bool ok = decoder.decode(pic, st, &info, &out.stats);
    if (ok) counters.slicesParsed++;
    if (info.synced) counters.slicesSynced++;
    if (!ok || !info.synced) error("slice " + std::to_string(info.index) + ": " + info.error, info.index, nal.streamOffset);
    out.slices.push_back(std::move(info));
  }

  void handleNal(const NalUnit& nal) {
    counters.nalUnits++;
    if (nal.type < 0 || nal.forbiddenZeroBit) {
      error("invalid NAL unit header", -1, nal.streamOffset);
      return;
    }
    switch (nal.type) {
      case kH264NalSps: {
        H264Sps s;
        if (H264Parser::parseSps(nal.rbsp.data(), nal.rbsp.size(), &s) && s.valid) sps[s.spsId] = s;
        else error("SPS parse error", -1, nal.streamOffset);
        break;
      }
      case kH264NalPps: {
        BitReader br(nal.rbsp);
        const uint32_t ppsId = br.ue();
        const uint32_t spsId = br.ue();
        (void)ppsId;
        auto it = sps.find(int(spsId));
        H264Pps p;
        if (H264Parser::parsePps(nal.rbsp.data(), nal.rbsp.size(), it == sps.end() ? nullptr : &it->second, &p) &&
            p.valid)
          pps[p.ppsId] = p;
        else error("PPS parse error", -1, nal.streamOffset);
        break;
      }
      case kH264NalSliceNonIdr:
      case kH264NalSliceIdr:
        handleSlice(nal);
        break;
      case kH264NalSliceDpA:
      case kH264NalSliceDpB:
      case kH264NalSliceDpC:
        counters.slicesUnsupported++;
        if (havePicture) out.unsupported = true;
        if (!warnedPartitioning) {
          warnedPartitioning = true;
          error("slice data partitioning (Extended profile) is not supported", -1, nal.streamOffset);
        }
        break;
      case kH264NalAud:
      case kH264NalEndOfSeq:
      case kH264NalEndOfStream:
        finishPicture();
        break;
      case kH264NalSliceExt:
      case kH264NalSliceExtDepth:
      case kH264NalSliceAux:
        counters.slicesSkipped++;
        break;
      default:
        break;
    }
  }
};

H264BlockParser::H264BlockParser(const H264BlockParserOptions& options) : impl_(new Impl()) { impl_->options = options; }
H264BlockParser::~H264BlockParser() = default;

void H264BlockParser::setPictureCallback(PictureCallback cb) { impl_->callback = std::move(cb); }

Status H264BlockParser::feedNal(const NalUnit& nal) {
  try {
    const int64_t before = impl_->errorCount;
    impl_->handleNal(nal);
    if (impl_->errorCount != before && !impl_->errors.empty()) return Status::Error(impl_->errors.back().message);
    return Status::Ok();
  } catch (const std::exception& e) {
    impl_->havePicture = false;
    return Status::Error(std::string("H264BlockParser: ") + e.what());
  } catch (...) {
    impl_->havePicture = false;
    return Status::Error("H264BlockParser: unknown exception");
  }
}

Status H264BlockParser::feedNal(const uint8_t* data, size_t size, int64_t streamOffset) {
  if (!data || size == 0) return Status::Error("empty NAL unit");
  NalUnit nal;
  if (!parseNalUnit(NalCodec::AVC, data, size, &nal)) return Status::Error("NAL unit too short");
  nal.streamOffset = streamOffset;
  return feedNal(nal);
}

Status H264BlockParser::feedAnnexB(const uint8_t* data, size_t size, int64_t baseOffset) {
  if (!data || size == 0) return Status::Ok();
  std::vector<NalUnitRef> refs;
  try {
    findNalUnits(data, size, &refs);
  } catch (...) {
    return Status::Error("H264BlockParser: out of memory");
  }
  Status result;
  for (const NalUnitRef& r : refs) {
    Status s = feedNal(data + r.offset, r.size, baseOffset + int64_t(r.offset));
    if (!s.ok() && result.ok()) result = s;
  }
  return result;
}

Status H264BlockParser::flush() {
  try {
    impl_->finishPicture();
  } catch (...) {
    impl_->havePicture = false;
    return Status::Error("H264BlockParser: exception while flushing");
  }
  return Status::Ok();
}

bool H264BlockParser::popPicture(H264PictureBlocks* out) {
  if (impl_->queue.empty()) return false;
  if (out) *out = std::move(impl_->queue.front());
  impl_->queue.pop_front();
  return true;
}

void H264BlockParser::reset() {
  H264BlockParserOptions o = impl_->options;
  PictureCallback cb = impl_->callback;
  impl_.reset(new Impl());
  impl_->options = o;
  impl_->callback = cb;
}

const std::vector<H264BlockError>& H264BlockParser::errors() const { return impl_->errors; }
int64_t H264BlockParser::errorCount() const { return impl_->errorCount; }
const H264BlockParser::Counters& H264BlockParser::counters() const { return impl_->counters; }
const H264BlockStatsAccumulator& H264BlockParser::streamStats() const { return impl_->accumulator; }

}  // namespace codec
}  // namespace mats
