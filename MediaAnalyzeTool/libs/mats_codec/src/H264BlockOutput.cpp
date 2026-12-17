// H.264 block info output helpers: names, statistics, JSON, overlays.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "H264SliceData.h"
#include "mats/codec/H264BlockInfo.h"

namespace mats {
namespace codec {

namespace {
struct MbTypeNames {
  std::string names[kH264MbTypeCount];
  MbTypeNames() {
    names[0] = "I_NxN";
    for (int t = 1; t <= 24; ++t) {
      const int v = t - 1;
      names[t] = "I_16x16_" + std::to_string(v % 4) + "_" + std::to_string((v / 4) % 3) + "_" + std::to_string(v >= 12 ? 1 : 0);
    }
    names[25] = "I_PCM";
    names[26] = "SI";
    const char* p[] = {"P_L0_16x16", "P_L0_L0_16x8", "P_L0_L0_8x16", "P_8x8", "P_8x8ref0", "P_Skip"};
    for (int i = 0; i < 6; ++i) names[27 + i] = p[i];
    const char* b[] = {"B_Direct_16x16", "B_L0_16x16",   "B_L1_16x16",   "B_Bi_16x16",   "B_L0_L0_16x8", "B_L0_L0_8x16",
                       "B_L1_L1_16x8",   "B_L1_L1_8x16", "B_L0_L1_16x8", "B_L0_L1_8x16", "B_L1_L0_16x8", "B_L1_L0_8x16",
                       "B_L0_Bi_16x8",   "B_L0_Bi_8x16", "B_L1_Bi_16x8", "B_L1_Bi_8x16", "B_Bi_L0_16x8", "B_Bi_L0_8x16",
                       "B_Bi_L1_16x8",   "B_Bi_L1_8x16", "B_Bi_Bi_16x8", "B_Bi_Bi_8x16", "B_8x8",        "B_Skip"};
    for (int i = 0; i < 24; ++i) names[33 + i] = b[i];
  }
};
const MbTypeNames& mbTypeNames() {
  static const MbTypeNames n;
  return n;
}

Json countAreaJson(const H264CountArea& v, const H264CountArea& total) {
  Json j = Json::object();
  j.set("count", Json(v.count));
  j.set("area", Json(v.area));
  j.set("percent", total.count ? 100.0 * double(v.count) / double(total.count) : 0.0);
  j.set("area_percent", total.area ? 100.0 * double(v.area) / double(total.area) : 0.0);
  return j;
}

int partSizeClass(int w, int h) {
  if (w == 16 && h == 16) return kH264Part16x16;
  if (w == 16 && h == 8) return kH264Part16x8;
  if (w == 8 && h == 16) return kH264Part8x16;
  if (w == 8 && h == 8) return kH264Part8x8;
  if (w == 8 && h == 4) return kH264Part8x4;
  if (w == 4 && h == 8) return kH264Part4x8;
  return kH264Part4x4;
}

Json mvStatsJson(const H264BlockStats::Mv& m) {
  Json j = Json::object();
  j.set("count", Json(m.count));
  j.set("zero", Json(m.zero));
  j.set("zero_percent", m.count ? 100.0 * double(m.zero) / double(m.count) : 0.0);
  j.set("max_abs_x", m.maxAbsX);
  j.set("max_abs_y", m.maxAbsY);
  j.set("avg_abs_x", m.avgAbsX());
  j.set("avg_abs_y", m.avgAbsY());
  j.set("units", "quarter sample");
  return j;
}
}  // namespace

const char* h264MbTypeName(int t) {
  if (t < 0 || t >= kH264MbTypeCount) return "unknown";
  return mbTypeNames().names[t].c_str();
}

const char* h264SubMbTypeName(bool isB, int s) {
  static const char* p[] = {"P_L0_8x8", "P_L0_8x4", "P_L0_4x8", "P_L0_4x4"};
  static const char* b[] = {"B_Direct_8x8", "B_L0_8x8", "B_L1_8x8", "B_Bi_8x8", "B_L0_8x4", "B_L0_4x8", "B_L1_8x4",
                            "B_L1_4x8",     "B_Bi_8x4", "B_Bi_4x8", "B_L0_4x4", "B_L1_4x4", "B_Bi_4x4"};
  if (isB) return (s >= 0 && s < 13) ? b[s] : "unknown";
  return (s >= 0 && s < 4) ? p[s] : "unknown";
}

const char* h264Intra4x4ModeName(int m) {
  static const char* n[] = {"Vertical",           "Horizontal",     "DC",            "Diagonal_Down_Left",
                            "Diagonal_Down_Right", "Vertical_Right", "Horizontal_Down", "Vertical_Left",
                            "Horizontal_Up"};
  return (m >= 0 && m < 9) ? n[m] : "-";
}
const char* h264Intra16x16ModeName(int m) {
  static const char* n[] = {"Vertical", "Horizontal", "DC", "Plane"};
  return (m >= 0 && m < 4) ? n[m] : "-";
}
const char* h264IntraChromaModeName(int m) {
  static const char* n[] = {"DC", "Horizontal", "Vertical", "Plane"};
  return (m >= 0 && m < 4) ? n[m] : "-";
}

const char* h264SyntaxClassName(H264SyntaxClass c) {
  static const char* n[] = {"mb_skip",          "mb_field_decoding_flag", "mb_type",        "sub_mb_type",
                            "transform_size_8x8_flag", "intra_pred_mode", "intra_chroma_pred_mode", "ref_idx",
                            "mvd",              "coded_block_pattern",    "mb_qp_delta",    "coeff_token/coded_block_flag",
                            "coeff_map",        "coeff_level",            "pcm",            "end_of_slice_flag"};
  const int i = int(c);
  return (i >= 0 && i < kH264SyntaxClassCount) ? n[i] : "unknown";
}

const char* h264PartSizeName(int s) {
  static const char* n[] = {"16x16", "16x8", "8x16", "8x8", "8x4", "4x8", "4x4"};
  return (s >= 0 && s < kH264PartSizeCount) ? n[s] : "unknown";
}

BlockCategory H264Partition::category(bool skipMb) const {
  if (skipMb) return BlockCategory::Skip;
  if (direct) return BlockCategory::Direct;
  const bool l0 = refIdx[0] >= 0, l1 = refIdx[1] >= 0;
  if (l0 && l1) return BlockCategory::InterBi;
  if (l1) return BlockCategory::InterL1;
  return BlockCategory::InterL0;
}

// ------------------------------------------------------------------------------------------------ stats

void H264BlockStats::Mv::add(const Mv& o) {
  count += o.count;
  zero += o.zero;
  area += o.area;
  zeroArea += o.zeroArea;
  maxAbsX = std::max(maxAbsX, o.maxAbsX);
  maxAbsY = std::max(maxAbsY, o.maxAbsY);
  sumAbsX += o.sumAbsX;
  sumAbsY += o.sumAbsY;
}

double H264BlockStats::classBitsTotal() const {
  double s = 0;
  for (double v : classBits) s += v;
  return s;
}

double H264BlockStats::percent(const H264CountArea& v, bool byArea) const {
  if (byArea) return mbTotal.area ? 100.0 * double(v.area) / double(mbTotal.area) : 0.0;
  return mbTotal.count ? 100.0 * double(v.count) / double(mbTotal.count) : 0.0;
}

void H264BlockStats::add(const H264BlockStats& o) {
  if (o.mbTotal.count) {
    if (!mbTotal.count) {
      qpMin = o.qpMin;
      qpMax = o.qpMax;
    } else {
      qpMin = std::min(qpMin, o.qpMin);
      qpMax = std::max(qpMax, o.qpMax);
    }
  }
  pictures += o.pictures;
  for (int i = 0; i < 3; ++i) pictureType[i] += o.pictureType[i];
  mbTotal.add(o.mbTotal);
  for (size_t i = 0; i < mbType.size(); ++i) mbType[i].add(o.mbType[i]);
  for (size_t i = 0; i < mbCategory.size(); ++i) mbCategory[i].add(o.mbCategory[i]);
  for (size_t i = 0; i < partCategory.size(); ++i) partCategory[i].add(o.partCategory[i]);
  for (size_t i = 0; i < partSize.size(); ++i) partSize[i].add(o.partSize[i]);
  transform8x8.add(o.transform8x8);
  intra4x4.add(o.intra4x4);
  intra8x8.add(o.intra8x8);
  intra16x16.add(o.intra16x16);
  pcm.add(o.pcm);
  for (int l = 0; l < 2; ++l) {
    mv[l].add(o.mv[l]);
    for (size_t i = 0; i < refIdx[size_t(l)].size(); ++i) refIdx[size_t(l)][i].add(o.refIdx[size_t(l)][i]);
  }
  mvAll.add(o.mvAll);
  for (size_t i = 0; i < qpHist.size(); ++i) qpHist[i].add(o.qpHist[i]);
  qpSum += o.qpSum;
  mbBits += o.mbBits;
  predBits += o.predBits;
  residualBits += o.residualBits;
  sliceDataBits += o.sliceDataBits;
  for (size_t i = 0; i < classBits.size(); ++i) {
    classBits[i] += o.classBits[i];
    classBins[i] += o.classBins[i];
  }
  slices += o.slices;
  slicesSynced += o.slicesSynced;
}

Json H264BlockStats::toJson() const {
  Json j = Json::object();
  j.set("pictures", Json(pictures));
  Json pt = Json::object();
  pt.set("I", Json(pictureType[0]));
  pt.set("P", Json(pictureType[1]));
  pt.set("B", Json(pictureType[2]));
  j.set("picture_types", pt);
  j.set("mbs", Json(mbTotal.count));
  Json types = Json::object();
  for (int t = 0; t < kH264MbTypeCount; ++t)
    if (mbType[size_t(t)].count) types.set(h264MbTypeName(t), countAreaJson(mbType[size_t(t)], mbTotal));
  j.set("mb_types", types);
  Json cats = Json::object();
  for (int c = 0; c < int(BlockCategory::Unknown); ++c) {
    Json e = Json::object();
    const H264CountArea& m = mbCategory[size_t(c)];
    const H264CountArea& p = partCategory[size_t(c)];
    e.set("mbs", Json(m.count));
    e.set("mb_percent", percent(m, false));
    e.set("blocks", Json(p.count));
    e.set("area", Json(p.area));
    e.set("area_percent", percent(p, true));
    cats.set(blockCategoryName(BlockCategory(c)), e);
  }
  j.set("categories", cats);
  H264CountArea partTotal;
  for (const auto& p : partSize) partTotal.add(p);
  Json parts = Json::object();
  for (int s = 0; s < kH264PartSizeCount; ++s) parts.set(h264PartSizeName(s), countAreaJson(partSize[size_t(s)], partTotal));
  j.set("partition_sizes", parts);
  Json intra = Json::object();
  intra.set("intra4x4", countAreaJson(intra4x4, mbTotal));
  intra.set("intra8x8", countAreaJson(intra8x8, mbTotal));
  intra.set("intra16x16", countAreaJson(intra16x16, mbTotal));
  intra.set("pcm", countAreaJson(pcm, mbTotal));
  j.set("intra", intra);
  j.set("transform_8x8", countAreaJson(transform8x8, mbTotal));
  Json mvj = Json::object();
  mvj.set("l0", mvStatsJson(mv[0]));
  mvj.set("l1", mvStatsJson(mv[1]));
  mvj.set("all", mvStatsJson(mvAll));
  j.set("mv", mvj);
  Json refs = Json::object();
  for (int l = 0; l < 2; ++l) {
    Json arr = Json::array();
    size_t last = 0;
    for (size_t i = 0; i < refIdx[size_t(l)].size(); ++i)
      if (refIdx[size_t(l)][i].count) last = i + 1;
    for (size_t i = 0; i < last; ++i) {
      Json e = Json::object();
      e.set("ref_idx", int(i));
      e.set("count", Json(refIdx[size_t(l)][i].count));
      e.set("area", Json(refIdx[size_t(l)][i].area));
      arr.push_back(e);
    }
    refs.set(l == 0 ? "l0" : "l1", arr);
  }
  j.set("ref_idx", refs);
  Json qp = Json::object();
  qp.set("min", mbTotal.count ? qpMin : 0);
  qp.set("max", mbTotal.count ? qpMax : 0);
  qp.set("avg", qpAvg());
  Json hist = Json::object();
  for (size_t i = 0; i < qpHist.size(); ++i)
    if (qpHist[i].count) hist.set(std::to_string(int(i) - 64), Json(qpHist[i].count));
  qp.set("histogram", hist);
  j.set("qp", qp);
  Json bits = Json::object();
  bits.set("mb_bits", Json(mbBits));
  bits.set("pred_bits", Json(predBits));
  bits.set("residual_bits", Json(residualBits));
  bits.set("slice_data_bits", Json(sliceDataBits));
  const double est = classBitsTotal();
  bits.set("estimated_total", est);
  bits.set("estimate_residual", double(sliceDataBits) - est);
  Json el = Json::array();
  for (int c = 0; c < kH264SyntaxClassCount; ++c) {
    Json e = Json::object();
    e.set("name", h264SyntaxClassName(H264SyntaxClass(c)));
    e.set("bits", classBits[size_t(c)]);
    e.set("bins", Json(classBins[size_t(c)]));
    e.set("percent", est > 0 ? 100.0 * classBits[size_t(c)] / est : 0.0);
    el.push_back(e);
  }
  bits.set("elements", el);
  j.set("bits", bits);
  j.set("slices", Json(slices));
  j.set("slices_synced", Json(slicesSynced));
  return j;
}

namespace h264 {

void computePictureStats(H264PictureBlocks* pic) {
  H264BlockStats& s = pic->stats;
  s.pictures = 1;
  const char t = pic->pictureType;
  if (t == 'I' || t == 'i') s.pictureType[0] = 1;
  else if (t == 'P' || t == 'p') s.pictureType[1] = 1;
  else if (t == 'B') s.pictureType[2] = 1;
  bool firstQp = true;
  for (const H264MbInfo& mb : pic->mbs) {
    if (!mb.decoded) continue;
    s.mbTotal.add(256);
    if (mb.mbType < kH264MbTypeCount) s.mbType[mb.mbType].add(256);
    s.mbCategory[size_t(mb.category)].add(256);
    if (mb.transform8x8) s.transform8x8.add(256);
    if (mb.isPcm()) s.pcm.add(256);
    else if (mb.mbType == kH264MbINxN || mb.mbType == kH264MbSI) (mb.transform8x8 ? s.intra8x8 : s.intra4x4).add(256);
    else if (mb.isIntra()) s.intra16x16.add(256);
    const int qi = std::min(127, std::max(0, mb.qpY + 64));
    s.qpHist[size_t(qi)].add(256);
    if (firstQp) {
      s.qpMin = s.qpMax = mb.qpY;
      firstQp = false;
    } else {
      s.qpMin = std::min(s.qpMin, int(mb.qpY));
      s.qpMax = std::max(s.qpMax, int(mb.qpY));
    }
    s.qpSum += mb.qpY;
    s.mbBits += mb.bits;
    s.predBits += mb.bitsPred;
    s.residualBits += mb.bitsResidual;
    if (mb.isIntra()) {
      s.partCategory[size_t(mb.category)].add(256);
      continue;
    }
    const bool skip = mb.isSkip();
    for (uint32_t i = 0; i < mb.numPartitions; ++i) {
      const H264Partition& p = pic->partitions[mb.firstPartition + i];
      const uint64_t area = uint64_t(p.w) * p.h;
      s.partCategory[size_t(p.category(skip))].add(area);
      s.partSize[size_t(partSizeClass(p.w, p.h))].add(area);
      for (int l = 0; l < 2; ++l) {
        if (p.refIdx[l] < 0) continue;
        if (p.refIdx[l] < 32) s.refIdx[size_t(l)][size_t(p.refIdx[l])].add(area);
        H264BlockStats::Mv m;
        m.count = 1;
        m.area = area;
        const int ax = std::abs(int(p.mv[l][0])), ay = std::abs(int(p.mv[l][1]));
        if (ax == 0 && ay == 0) {
          m.zero = 1;
          m.zeroArea = area;
        }
        m.maxAbsX = ax;
        m.maxAbsY = ay;
        m.sumAbsX = ax;
        m.sumAbsY = ay;
        s.mv[l].add(m);
        s.mvAll.add(m);
      }
    }
  }
  s.slices = pic->slices.size();
  s.slicesSynced = 0;
  for (const auto& sl : pic->slices)
    if (sl.synced) ++s.slicesSynced;
}

}  // namespace h264

// ------------------------------------------------------------------------------------------------ accumulator

void H264BlockStatsAccumulator::add(const H264PictureBlocks& pic) {
  total_.add(pic.stats);
  const char t = pic.pictureType;
  const int i = (t == 'I' || t == 'i') ? 0 : ((t == 'P' || t == 'p') ? 1 : (t == 'B' ? 2 : -1));
  if (i >= 0) perType_[i].add(pic.stats);
}

void H264BlockStatsAccumulator::reset() {
  total_ = H264BlockStats();
  for (auto& p : perType_) p = H264BlockStats();
}

const H264BlockStats& H264BlockStatsAccumulator::byType(char pictureType) const {
  if (pictureType == 'P' || pictureType == 'p') return perType_[1];
  if (pictureType == 'B') return perType_[2];
  return perType_[0];
}

Json H264BlockStatsAccumulator::toJson() const {
  Json j = Json::object();
  j.set("total", total_.toJson());
  j.set("I", perType_[0].toJson());
  j.set("P", perType_[1].toJson());
  j.set("B", perType_[2].toJson());
  return j;
}

// ------------------------------------------------------------------------------------------------ picture helpers

int H264PictureBlocks::mbsDecoded() const {
  int n = 0;
  for (const auto& m : mbs)
    if (m.decoded) ++n;
  return n;
}

bool H264PictureBlocks::complete() const {
  if (mbs.empty() || unsupported) return false;
  for (const auto& s : slices)
    if (!s.synced) return false;
  return mbsDecoded() == int(mbs.size());
}

const H264MbInfo* H264PictureBlocks::mbAt(int px, int py) const {
  if (px < 0 || py < 0 || px >= widthMbs * 16 || py >= heightMbs * 16) return nullptr;
  const int mx = px / 16;
  int addr;
  if (mbaff) {
    const int pairRow = py / 32;
    const int pair = pairRow * widthMbs + mx;
    if (size_t(2 * pair + 1) >= mbs.size()) return nullptr;
    const H264MbInfo& topMb = mbs[size_t(2 * pair)];
    const bool field = topMb.decoded ? topMb.fieldMb : false;
    addr = 2 * pair + (field ? (py & 1) : ((py % 32) >= 16 ? 1 : 0));
  } else {
    addr = (py / 16) * widthMbs + mx;
  }
  if (addr < 0 || size_t(addr) >= mbs.size()) return nullptr;
  return mbs[size_t(addr)].decoded ? &mbs[size_t(addr)] : nullptr;
}

const H264Partition* H264PictureBlocks::partitionAt(int px, int py, const H264MbInfo** mbOut) const {
  const H264MbInfo* mb = mbAt(px, py);
  if (mbOut) *mbOut = mb;
  if (!mb) return nullptr;
  const int lx = px - mb->mbX * 16;
  int ly;
  if (mbaff && mb->fieldMb) ly = (py % 32) / 2;
  else ly = py % 16;
  for (uint32_t i = 0; i < mb->numPartitions; ++i) {
    const H264Partition& p = partitions[mb->firstPartition + i];
    if (lx >= p.x && lx < p.x + p.w && ly >= p.y && ly < p.y + p.h) return &p;
  }
  return nullptr;
}

void H264PictureBlocks::toOverlay(BlockOverlay* out, bool frameCoordinates) const {
  if (!out) return;
  out->clear();
  out->codec = "H.264";
  const int yScale = (frameCoordinates && isField()) ? 2 : 1;
  out->width = widthMbs * 16;
  out->height = heightMbs * 16 * yScale;
  bool firstQp = true;
  for (const H264MbInfo& mb : mbs) {
    OverlayBlock b;
    b.x = mb.x;
    b.y = mb.y * yScale;
    b.w = 16;
    b.h = 16 * yScale;
    b.index = mb.mbAddr;
    b.category = mb.decoded ? mb.category : BlockCategory::Unknown;
    b.qp = mb.qpY;
    if (mb.fieldMb) b.flags |= kOverlayFieldBlock;
    if (mb.transform8x8) b.flags |= kOverlayTransform8x8;
    if (mb.lossless) b.flags |= kOverlayLossless;
    if (mb.totalCoeffs) b.flags |= kOverlayHasResidual;
    if (structure == H264PicStructure::BottomField || (mbaff && mb.fieldMb && (mb.mbAddr & 1)))
      b.flags |= kOverlayBottomField;
    out->codingBlocks.push_back(b);
    if (!mb.decoded) continue;
    if (firstQp) {
      out->qpMin = out->qpMax = mb.qpY;
      firstQp = false;
    } else {
      out->qpMin = std::min(out->qpMin, int(mb.qpY));
      out->qpMax = std::max(out->qpMax, int(mb.qpY));
    }
    if (mb.transform8x8) {
      for (int b8 = 0; b8 < 4; ++b8) {
        OverlayTransform t;
        t.x = mb.x + (b8 & 1) * 8;
        t.y = (mb.y + (b8 >> 1) * 8) * yScale;
        t.w = 8;
        t.h = 8 * yScale;
        t.nonZero = mb.coefY[((b8 >> 1) * 2) * 4 + (b8 & 1) * 2];
        out->transforms.push_back(t);
      }
    }
    if (mb.isIntra()) {
      OverlayBlock p = b;
      p.depth = 1;
      out->predictionBlocks.push_back(p);
      continue;
    }
    // vertical vector scale to displayed frame lines: field MBs in MBAFF frames, field pictures (frame coords)
    const float vScale = (mbaff && mb.fieldMb) ? 2.0f : float(yScale);
    for (uint32_t i = 0; i < mb.numPartitions; ++i) {
      const H264Partition& part = partitions[mb.firstPartition + i];
      OverlayBlock p = b;
      p.x = mb.x + part.x;
      p.y = (mb.y + part.y) * yScale;
      p.w = part.w;
      p.h = part.h * yScale;
      p.depth = uint8_t(part.subMbType != 0xFF ? 2 : 1);
      p.category = part.category(mb.isSkip());
      const uint32_t idx = uint32_t(out->predictionBlocks.size());
      out->predictionBlocks.push_back(p);
      for (int l = 0; l < 2; ++l) {
        if (part.refIdx[l] < 0) continue;
        OverlayVector v;
        v.x = float(p.x) + float(p.w) / 2.0f;
        v.y = float(p.y) + float(p.h) / 2.0f;
        v.dx = float(part.mv[l][0]) / 4.0f;
        v.dy = float(part.mv[l][1]) / 4.0f * vScale;
        v.w = uint16_t(p.w);
        v.h = uint16_t(p.h);
        v.list = uint8_t(l);
        v.refIdx = part.refIdx[l];
        v.refPoc = part.refPoc[l];
        v.blockIndex = idx;
        out->vectors.push_back(v);
      }
    }
  }
}

Json H264PictureBlocks::mbJson(const H264MbInfo& mb) const {
  Json j = Json::object();
  j.set("location", std::to_string(mb.x) + "x" + std::to_string(mb.y) + " / " + std::to_string(mb.mbAddr));
  j.set("mb_addr", Json(mb.mbAddr));
  j.set("mb_x", int(mb.mbX));
  j.set("mb_y", int(mb.mbY));
  j.set("decoded", mb.decoded);
  if (!mb.decoded) return j;
  j.set("slice", int(mb.sliceIndex));
  j.set("mb_type", mb.typeName());
  j.set("category", blockCategoryName(mb.category));
  j.set("field", mb.fieldMb);
  j.set("transform_8x8", mb.transform8x8);
  if (mb.lossless) j.set("lossless", true);
  j.set("qp_y", int(mb.qpY));
  j.set("qp_cb", int(mb.qpCb));
  j.set("qp_cr", int(mb.qpCr));
  j.set("mb_qp_delta", int(mb.qpDelta));
  j.set("cbp", int(mb.cbp));
  j.set("cbp_luma", int(mb.cbp & 15));
  j.set("cbp_chroma", int(mb.cbp >> 4));
  if (mb.isIntra() && !mb.isPcm()) {
    if (mb.intra16x16Mode >= 0) j.set("intra16x16_pred_mode", h264Intra16x16ModeName(mb.intra16x16Mode));
    if (mb.intraModes[0] >= 0) {
      Json m = Json::array();
      for (int i = 0; i < 16; ++i) m.push_back(int(mb.intraModes[i]));
      j.set(mb.transform8x8 ? "intra8x8_pred_modes" : "intra4x4_pred_modes", m);
    }
    if (mb.intraChromaMode >= 0) j.set("intra_chroma_pred_mode", h264IntraChromaModeName(mb.intraChromaMode));
  }
  const bool isB = mb.mbType >= kH264MbBFirst;
  if (mb.subMbType[0] != 0xFF) {
    Json s = Json::array();
    for (int i = 0; i < 4; ++i) s.push_back(h264SubMbTypeName(isB, mb.subMbType[i]));
    j.set("sub_mb_types", s);
  }
  if (mb.numPartitions) {
    Json parts = Json::array();
    for (uint32_t i = 0; i < mb.numPartitions; ++i) {
      const H264Partition& p = partitions[mb.firstPartition + i];
      Json e = Json::object();
      e.set("x", int(p.x));
      e.set("y", int(p.y));
      e.set("w", int(p.w));
      e.set("h", int(p.h));
      e.set("category", blockCategoryName(p.category(mb.isSkip())));
      if (p.direct) e.set("direct", true);
      for (int l = 0; l < 2; ++l) {
        if (p.refIdx[l] < 0) continue;
        const std::string sfx = l == 0 ? "l0" : "l1";
        e.set("ref_idx_" + sfx, int(p.refIdx[l]));
        e.set("ref_poc_" + sfx, int(p.refPoc[l]));
        e.set("mvd_" + sfx, Json::array({Json(int(p.mvd[l][0])), Json(int(p.mvd[l][1]))}));
        e.set("mv_" + sfx, Json::array({Json(int(p.mv[l][0])), Json(int(p.mv[l][1]))}));
      }
      parts.push_back(e);
    }
    j.set("partitions", parts);
  }
  Json c = Json::object();
  auto arr = [](const uint8_t* v, int n) {
    Json a = Json::array();
    for (int i = 0; i < n; ++i) a.push_back(int(v[i]));
    return a;
  };
  c.set("y", arr(mb.coefY, 16));
  const int nC = chromaFormatIdc == 3 ? 16 : (chromaFormatIdc == 2 ? 8 : (chromaFormatIdc == 1 ? 4 : 0));
  if (nC) {
    c.set("cb", arr(mb.coefCb, nC));
    c.set("cr", arr(mb.coefCr, nC));
  }
  c.set("dc", arr(mb.coefDc, 3));
  c.set("total", int(mb.totalCoeffs));
  j.set("coefficients", c);
  Json b = Json::object();
  b.set("total", Json(mb.bits));
  b.set("pred", Json(mb.bitsPred));
  b.set("residual", Json(mb.bitsResidual));
  b.set("rbsp_bit_pos", Json(mb.bitPos));
  if (mb.streamBitPos >= 0) b.set("stream_bit_pos", Json(static_cast<long long>(mb.streamBitPos)));
  b.set("exact", !cabac);
  j.set("bits", b);
  return j;
}

Json H264PictureBlocks::toJson(bool includeMbs) const {
  Json j = Json::object();
  j.set("decode_index", Json(static_cast<long long>(decodeIndex)));
  const char* st = structure == H264PicStructure::Frame ? "frame" : (structure == H264PicStructure::TopField ? "top" : "bottom");
  j.set("structure", st);
  j.set("type", std::string(1, pictureType));
  j.set("poc", int(poc));
  j.set("top_poc", int(topPoc));
  j.set("bottom_poc", int(bottomPoc));
  j.set("frame_num", Json(frameNum));
  j.set("idr", idr);
  j.set("nal_ref_idc", nalRefIdc);
  j.set("mbaff", mbaff);
  j.set("cabac", cabac);
  j.set("width_mbs", widthMbs);
  j.set("height_mbs", heightMbs);
  j.set("chroma_format_idc", chromaFormatIdc);
  j.set("bit_depth_luma", bitDepthLuma);
  j.set("bit_depth_chroma", bitDepthChroma);
  j.set("mbs_decoded", mbsDecoded());
  j.set("mbs_total", int(mbs.size()));
  j.set("complete", complete());
  if (unsupported) j.set("unsupported", true);
  if (streamOffset >= 0) j.set("stream_offset", Json(static_cast<long long>(streamOffset)));
  Json sl = Json::array();
  for (const auto& s : slices) {
    Json e = Json::object();
    e.set("index", s.index);
    static const char* tn[] = {"P", "B", "I", "SP", "SI"};
    e.set("slice_type", tn[std::min(std::max(s.sliceType, 0), 4)]);
    e.set("first_mb", Json(s.firstMb));
    e.set("num_mbs", Json(s.numMbs));
    e.set("slice_qp", s.sliceQp);
    e.set("cabac", s.cabac);
    if (s.sliceType == 1) e.set("direct_spatial_mv_pred", s.directSpatial);
    e.set("data_bits", Json(s.dataBits));
    e.set("parsed", s.parsed);
    e.set("synced", s.synced);
    if (s.unsupported) e.set("unsupported", true);
    if (!s.error.empty()) e.set("error", s.error);
    for (int l = 0; l < 2; ++l) {
      if (s.refPoc[l].empty()) continue;
      Json r = Json::array();
      for (size_t i = 0; i < s.refPoc[l].size(); ++i) r.push_back(int(s.refPoc[l][i]));
      e.set(l == 0 ? "ref_poc_l0" : "ref_poc_l1", r);
    }
    sl.push_back(e);
  }
  j.set("slices", sl);
  if (!errors.empty()) {
    Json e = Json::array();
    for (const auto& s : errors) e.push_back(s);
    j.set("errors", e);
  }
  j.set("stats", stats.toJson());
  if (includeMbs) {
    Json m = Json::array();
    for (const auto& mb : mbs) m.push_back(mbJson(mb));
    j.set("mbs", m);
  }
  return j;
}

}  // namespace codec
}  // namespace mats
