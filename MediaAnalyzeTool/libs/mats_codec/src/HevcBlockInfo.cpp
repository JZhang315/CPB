// HEVC block structure helpers: names, lookups, overlays, statistics and JSON output.
#include "mats/codec/HevcBlockInfo.h"

#include "mats/codec/BlockOverlay.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <utility>

namespace mats {
namespace codec {

const char* hevcPartModeName(HevcPartMode m) {
  switch (m) {
    case HevcPartMode::Part2Nx2N: return "PART_2Nx2N";
    case HevcPartMode::Part2NxN: return "PART_2NxN";
    case HevcPartMode::PartNx2N: return "PART_Nx2N";
    case HevcPartMode::PartNxN: return "PART_NxN";
    case HevcPartMode::Part2NxnU: return "PART_2NxnU";
    case HevcPartMode::Part2NxnD: return "PART_2NxnD";
    case HevcPartMode::PartnLx2N: return "PART_nLx2N";
    case HevcPartMode::PartnRx2N: return "PART_nRx2N";
  }
  return "?";
}

const char* hevcPredModeName(HevcCuPredMode m) {
  switch (m) {
    case HevcCuPredMode::Inter: return "MODE_INTER";
    case HevcCuPredMode::Intra: return "MODE_INTRA";
    case HevcCuPredMode::Skip: return "MODE_SKIP";
  }
  return "?";
}

const char* hevcInterDirName(int interDir) {
  switch (interDir) {
    case 1: return "Pred_L0";
    case 2: return "Pred_L1";
    case 3: return "Pred_BI";
    default: return "-";
  }
}

const char* hevcSaoTypeName(HevcSaoType t) {
  switch (t) {
    case HevcSaoType::NotApplied: return "not applied";
    case HevcSaoType::Band: return "Band";
    case HevcSaoType::Edge: return "Edge";
  }
  return "?";
}

const char* hevcSaoEoClassName(int eoClass) {
  switch (eoClass) {
    case 0: return "D0 Edge";
    case 1: return "D90 Edge";
    case 2: return "D135 Edge";
    case 3: return "D45 Edge";
    default: return "?";
  }
}

const char* hevcCandTypeName(HevcCandType t) {
  switch (t) {
    case HevcCandType::A0: return "A0";
    case HevcCandType::A1: return "A1";
    case HevcCandType::B0: return "B0";
    case HevcCandType::B1: return "B1";
    case HevcCandType::B2: return "B2";
    case HevcCandType::Col: return "COL";
    case HevcCandType::Combined: return "COMBINED";
    case HevcCandType::Zero: return "ZERO_MV";
    case HevcCandType::AmvpA: return "SPATIAL_A";
    case HevcCandType::AmvpB: return "SPATIAL_B";
  }
  return "?";
}

const char* hevcBlockCategoryName(HevcBlockCategory c) {
  switch (c) {
    case HevcBlockCategory::Intra: return "intra";
    case HevcBlockCategory::InterL0: return "inter_l0";
    case HevcBlockCategory::InterL1: return "inter_l1";
    case HevcBlockCategory::InterBi: return "inter_bi";
    case HevcBlockCategory::Skip: return "skip";
    case HevcBlockCategory::Merge: return "merge";
    case HevcBlockCategory::Pcm: return "pcm";
  }
  return "?";
}

const char* hevcIntraModeName(int mode) {
  static const char* const kNames[35] = {
      "PLANAR", "DC",     "ANG_2",  "ANG_3",  "ANG_4",  "ANG_5",  "ANG_6",  "ANG_7",  "ANG_8",
      "ANG_9",  "ANG_10", "ANG_11", "ANG_12", "ANG_13", "ANG_14", "ANG_15", "ANG_16", "ANG_17",
      "ANG_18", "ANG_19", "ANG_20", "ANG_21", "ANG_22", "ANG_23", "ANG_24", "ANG_25", "ANG_26",
      "ANG_27", "ANG_28", "ANG_29", "ANG_30", "ANG_31", "ANG_32", "ANG_33", "ANG_34"};
  return (mode >= 0 && mode < 35) ? kNames[mode] : "?";
}

const char* hevcSyntaxElementName(HevcSyntaxElement e) {
  static const char* const kNames[kHevcSyntaxElementCount] = {
      "sao_merge_flag", "sao_type_idx", "sao_offset_abs", "sao_offset_sign", "sao_band_position", "sao_eo_class",
      "split_cu_flag", "cu_transquant_bypass_flag", "cu_skip_flag", "pred_mode_flag", "part_mode", "pcm_flag",
      "pcm_sample", "prev_intra_luma_pred_flag", "mpm_idx", "rem_intra_luma_pred_mode", "intra_chroma_pred_mode",
      "merge_flag", "merge_idx", "inter_pred_idc", "ref_idx_lx", "abs_mvd_greater0_flag", "abs_mvd_greater1_flag",
      "abs_mvd_minus2", "mvd_sign_flag", "mvp_lx_flag", "rqt_root_cbf", "split_transform_flag", "cbf_luma",
      "cbf_cb_cr", "cu_qp_delta_abs", "cu_qp_delta_sign_flag", "cu_chroma_qp_offset_flag", "cu_chroma_qp_offset_idx",
      "log2_res_scale_abs_plus1", "res_scale_sign_flag", "transform_skip_flag", "explicit_rdpcm_flag",
      "explicit_rdpcm_dir_flag", "last_sig_coeff_prefix", "last_sig_coeff_suffix", "coded_sub_block_flag",
      "sig_coeff_flag", "coeff_abs_level_greater1_flag", "coeff_abs_level_greater2_flag",
      "coeff_abs_level_remaining", "coeff_sign_flag", "end_of_slice_segment_flag", "end_of_subset_one_bit",
      "alignment_bits"};
  int i = int(e);
  return (i >= 0 && i < kHevcSyntaxElementCount) ? kNames[i] : "?";
}

// ------------------------------------------------------------------------------------------------ syntax bits

double HevcSyntaxBits::estimatedTotal() const {
  double s = 0;
  for (double b : bits) s += b;
  return s;
}

void HevcSyntaxBits::add(const HevcSyntaxBits& o) {
  for (int i = 0; i < kHevcSyntaxElementCount; ++i) {
    bins[size_t(i)] += o.bins[size_t(i)];
    bits[size_t(i)] += o.bits[size_t(i)];
  }
  measuredBits += o.measuredBits;
}

Json HevcSyntaxBits::toJson() const {
  Json j = Json::object();
  const double est = estimatedTotal();
  j.set("total_measured_bits", Json(double(measuredBits)));
  j.set("total_estimated_bits", Json(std::round(est * 10.0) / 10.0));
  j.set("residual_bits", Json(std::round(residual() * 10.0) / 10.0));
  j.set("residual_percent", Json(measuredBits ? std::round(1000.0 * residual() / double(measuredBits)) / 10.0 : 0.0));
  Json arr = Json::array();
  for (int i = 0; i < kHevcSyntaxElementCount; ++i) {
    if (bins[size_t(i)] == 0) continue;
    Json e = Json::object();
    e.set("name", Json(hevcSyntaxElementName(HevcSyntaxElement(i))));
    e.set("bins", Json(double(bins[size_t(i)])));
    e.set("bits", Json(std::round(bits[size_t(i)] * 10.0) / 10.0));
    e.set("percent", Json(measuredBits ? std::round(10000.0 * bits[size_t(i)] / double(measuredBits)) / 100.0 : 0.0));
    arr.push_back(e);
  }
  j.set("elements", arr);
  return j;
}

std::string HevcSaoParams::offsetsString(int cIdx) const {
  if (cIdx < 0 || cIdx > 2) return std::string();
  std::string s;
  for (int i = 0; i < 4; ++i) {
    if (i) s += ';';
    s += std::to_string(offset[cIdx][i]);
  }
  return s;
}

// ------------------------------------------------------------------------------------------------ lookups

const HevcCtuInfo* HevcPictureBlocks::ctuAt(int x, int y) const {
  if (x < 0 || y < 0 || x >= width || y >= height || picWidthInCtbs <= 0) return nullptr;
  size_t rs = size_t((y >> ctbLog2Size) * picWidthInCtbs + (x >> ctbLog2Size));
  if (rs >= ctuIndexByRs.size()) return nullptr;
  int idx = ctuIndexByRs[rs];
  return (idx >= 0 && size_t(idx) < ctus.size()) ? &ctus[size_t(idx)] : nullptr;
}

int HevcPictureBlocks::cuIndexAt(int x, int y) const {
  const HevcCtuInfo* ctu = ctuAt(x, y);
  if (!ctu) return -1;
  for (int i = ctu->firstCu; i < ctu->firstCu + ctu->numCu && size_t(i) < cus.size(); ++i) {
    const HevcCuInfo& c = cus[size_t(i)];
    if (x >= c.x && y >= c.y && x < c.x + c.size() && y < c.y + c.size()) return i;
  }
  return -1;
}

int HevcPictureBlocks::puIndexAt(int x, int y) const {
  int ci = cuIndexAt(x, y);
  if (ci < 0) return -1;
  const HevcCuInfo& c = cus[size_t(ci)];
  for (int i = c.firstPu; i < c.firstPu + c.numPu && size_t(i) < pus.size(); ++i) {
    const HevcPuInfo& p = pus[size_t(i)];
    if (x >= p.x && y >= p.y && x < p.x + p.w && y < p.y + p.h) return i;
  }
  return -1;
}

int HevcPictureBlocks::tuIndexAt(int x, int y) const {
  int ci = cuIndexAt(x, y);
  if (ci < 0) return -1;
  const HevcCuInfo& c = cus[size_t(ci)];
  for (int i = c.firstTu; i < c.firstTu + c.numTu && size_t(i) < tus.size(); ++i) {
    const HevcTuInfo& t = tus[size_t(i)];
    if (x >= t.x && y >= t.y && x < t.x + t.size() && y < t.y + t.size()) return i;
  }
  return -1;
}

const HevcCuInfo* HevcPictureBlocks::cuAt(int x, int y) const {
  int i = cuIndexAt(x, y);
  return i < 0 ? nullptr : &cus[size_t(i)];
}
const HevcPuInfo* HevcPictureBlocks::puAt(int x, int y) const {
  int i = puIndexAt(x, y);
  return i < 0 ? nullptr : &pus[size_t(i)];
}
const HevcTuInfo* HevcPictureBlocks::tuAt(int x, int y) const {
  int i = tuIndexAt(x, y);
  return i < 0 ? nullptr : &tus[size_t(i)];
}

// ------------------------------------------------------------------------------------------------ overlays

namespace {

HevcBlockCategory cuCategory(const HevcCuInfo& c) {
  if (c.pcm) return HevcBlockCategory::Pcm;
  if (c.isIntra()) return HevcBlockCategory::Intra;
  if (c.isSkip()) return HevcBlockCategory::Skip;
  return HevcBlockCategory::InterL0;
}

HevcBlockCategory puCategory(const HevcCuInfo& c, const HevcPuInfo& p) {
  if (c.pcm) return HevcBlockCategory::Pcm;
  if (c.isIntra()) return HevcBlockCategory::Intra;
  if (c.isSkip()) return HevcBlockCategory::Skip;
  if (p.merge) return HevcBlockCategory::Merge;
  if (p.interDir == kHevcPredBi) return HevcBlockCategory::InterBi;
  if (p.interDir == kHevcPredL1) return HevcBlockCategory::InterL1;
  return HevcBlockCategory::InterL0;
}

}  // namespace

void HevcPictureBlocks::cuRects(std::vector<HevcOverlayRect>* out) const {
  if (!out) return;
  out->clear();
  out->reserve(cus.size());
  for (size_t i = 0; i < cus.size(); ++i) {
    const HevcCuInfo& c = cus[i];
    HevcOverlayRect r;
    r.x = c.x;
    r.y = c.y;
    r.w = r.h = c.size();
    r.category = cuCategory(c);
    if (!c.isIntra() && !c.isSkip() && c.numPu > 0 && size_t(c.firstPu) < pus.size()) {
      // dominant direction of the CU's PUs
      uint8_t dir = pus[size_t(c.firstPu)].interDir;
      r.interDir = dir;
      r.category = dir == kHevcPredBi ? HevcBlockCategory::InterBi
                                      : (dir == kHevcPredL1 ? HevcBlockCategory::InterL1 : HevcBlockCategory::InterL0);
    }
    r.qp = c.qpY;
    r.depth = c.depth;
    r.index = int(i);
    out->push_back(r);
  }
}

void HevcPictureBlocks::puRects(std::vector<HevcOverlayRect>* out) const {
  if (!out) return;
  out->clear();
  out->reserve(pus.size());
  for (size_t i = 0; i < pus.size(); ++i) {
    const HevcPuInfo& p = pus[i];
    if (size_t(p.cuIdx) >= cus.size()) continue;
    const HevcCuInfo& c = cus[size_t(p.cuIdx)];
    HevcOverlayRect r;
    r.x = p.x;
    r.y = p.y;
    r.w = p.w;
    r.h = p.h;
    r.category = puCategory(c, p);
    r.interDir = p.interDir;
    r.qp = c.qpY;
    r.depth = c.depth;
    r.index = int(i);
    out->push_back(r);
  }
}

void HevcPictureBlocks::tuRects(std::vector<HevcOverlayRect>* out) const {
  if (!out) return;
  out->clear();
  out->reserve(tus.size());
  for (size_t i = 0; i < tus.size(); ++i) {
    const HevcTuInfo& t = tus[i];
    if (size_t(t.cuIdx) >= cus.size()) continue;
    HevcOverlayRect r;
    r.x = t.x;
    r.y = t.y;
    r.w = r.h = t.size();
    r.category = cuCategory(cus[size_t(t.cuIdx)]);
    r.qp = t.qpY;
    r.depth = t.depth;
    r.index = int(i);
    out->push_back(r);
  }
}

void HevcPictureBlocks::mvArrows(std::vector<HevcMvArrow>* out, bool l0, bool l1) const {
  if (!out) return;
  out->clear();
  for (size_t i = 0; i < pus.size(); ++i) {
    const HevcPuInfo& p = pus[i];
    for (int l = 0; l < 2; ++l) {
      if (!p.usesList(l) || (l == 0 && !l0) || (l == 1 && !l1)) continue;
      HevcMvArrow a;
      a.x0 = float(p.x) + float(p.w) * 0.5f;
      a.y0 = float(p.y) + float(p.h) * 0.5f;
      a.x1 = a.x0 + float(p.mv[l].x) * 0.25f;
      a.y1 = a.y0 + float(p.mv[l].y) * 0.25f;
      a.list = uint8_t(l);
      a.refIdx = p.refIdx[l];
      a.refPoc = p.refPoc[l];
      a.puIndex = int(i);
      out->push_back(a);
    }
  }
}

namespace {

BlockCategory toBlockCategory(HevcBlockCategory c) {
  switch (c) {
    case HevcBlockCategory::Intra: return BlockCategory::Intra;
    case HevcBlockCategory::InterL0: return BlockCategory::InterL0;
    case HevcBlockCategory::InterL1: return BlockCategory::InterL1;
    case HevcBlockCategory::InterBi: return BlockCategory::InterBi;
    case HevcBlockCategory::Skip: return BlockCategory::Skip;
    case HevcBlockCategory::Merge: return BlockCategory::Direct;
    case HevcBlockCategory::Pcm: return BlockCategory::Pcm;
  }
  return BlockCategory::Unknown;
}

}  // namespace

void HevcPictureBlocks::toOverlay(BlockOverlay* out) const {
  if (!out) return;
  out->clear();
  out->codec = "HEVC";
  out->width = width;
  out->height = height;
  out->codingBlocks.reserve(cus.size());
  out->predictionBlocks.reserve(pus.size());
  out->transforms.reserve(tus.size());
  bool firstQp = true;
  for (size_t i = 0; i < cus.size(); ++i) {
    const HevcCuInfo& c = cus[i];
    OverlayBlock b;
    b.x = c.x;
    b.y = c.y;
    b.w = b.h = c.size();
    HevcBlockCategory cat = cuCategory(c);
    if (cat == HevcBlockCategory::InterL0 && c.numPu > 0 && size_t(c.firstPu + c.numPu) <= pus.size()) {
      bool allMerge = true;
      uint8_t dirs = 0;
      for (int k = c.firstPu; k < c.firstPu + c.numPu; ++k) {
        allMerge = allMerge && pus[size_t(k)].merge;
        dirs = uint8_t(dirs | pus[size_t(k)].interDir);
      }
      cat = allMerge ? HevcBlockCategory::Merge
                     : (dirs == kHevcPredBi ? HevcBlockCategory::InterBi
                                            : (dirs == kHevcPredL1 ? HevcBlockCategory::InterL1 : HevcBlockCategory::InterL0));
    }
    b.category = toBlockCategory(cat);
    b.qp = c.qpY;
    b.depth = c.depth;
    b.index = uint32_t(i);
    if (c.transquantBypass) b.flags |= kOverlayLossless;
    for (int k = c.firstTu; k < c.firstTu + c.numTu && size_t(k) < tus.size(); ++k)
      if (tus[size_t(k)].nonZero[0] || tus[size_t(k)].nonZero[1] || tus[size_t(k)].nonZero[2]) b.flags |= kOverlayHasResidual;
    if (firstQp) {
      out->qpMin = out->qpMax = c.qpY;
      firstQp = false;
    }
    out->qpMin = std::min(out->qpMin, int(c.qpY));
    out->qpMax = std::max(out->qpMax, int(c.qpY));
    out->codingBlocks.push_back(b);
  }
  for (size_t i = 0; i < pus.size(); ++i) {
    const HevcPuInfo& p = pus[i];
    if (size_t(p.cuIdx) >= cus.size()) continue;
    const HevcCuInfo& c = cus[size_t(p.cuIdx)];
    OverlayBlock b;
    b.x = p.x;
    b.y = p.y;
    b.w = p.w;
    b.h = p.h;
    b.category = toBlockCategory(puCategory(c, p));
    b.qp = c.qpY;
    b.depth = uint8_t(c.depth + 1);
    b.index = uint32_t(i);
    if (c.transquantBypass) b.flags |= kOverlayLossless;
    const uint32_t blockIndex = uint32_t(out->predictionBlocks.size());
    out->predictionBlocks.push_back(b);
    for (int l = 0; l < 2; ++l) {
      if (!p.usesList(l)) continue;
      OverlayVector v;
      v.x = float(p.x) + float(p.w) * 0.5f;
      v.y = float(p.y) + float(p.h) * 0.5f;
      v.dx = float(p.mv[l].x) * 0.25f;
      v.dy = float(p.mv[l].y) * 0.25f;
      v.w = p.w;
      v.h = p.h;
      v.list = uint8_t(l);
      v.refIdx = p.refIdx[l];
      v.refPoc = p.refPoc[l];
      v.blockIndex = blockIndex;
      out->vectors.push_back(v);
    }
  }
  for (const HevcTuInfo& t : tus) {
    OverlayTransform tr;
    tr.x = t.x;
    tr.y = t.y;
    tr.w = tr.h = t.size();
    tr.nonZero = t.nonZero[0];
    out->transforms.push_back(tr);
  }
}

HevcMv HevcPictureBlocks::dominantMv(int list) const {
  std::map<std::pair<int, int>, uint64_t> hist;
  for (const HevcPuInfo& p : pus)
    if (list >= 0 && list < 2 && p.usesList(list)) hist[std::make_pair(int(p.mv[list].x), int(p.mv[list].y))] += uint64_t(p.w) * p.h;
  HevcMv best;
  uint64_t bestArea = 0;
  for (const auto& kv : hist)
    if (kv.second > bestArea) {
      bestArea = kv.second;
      best.x = int16_t(kv.first.first);
      best.y = int16_t(kv.first.second);
    }
  return best;
}

// ------------------------------------------------------------------------------------------------ stats

Json HevcCountArea::toJson(uint64_t totalCount, uint64_t totalArea) const {
  Json j = Json::object();
  j.set("count", Json(double(count)));
  j.set("area", Json(double(area)));
  j.set("percent", Json(totalCount ? std::round(10000.0 * double(count) / double(totalCount)) / 100.0 : 0.0));
  j.set("percent_area", Json(totalArea ? std::round(10000.0 * double(area) / double(totalArea)) / 100.0 : 0.0));
  return j;
}

double HevcBlockStats::intraPercent(bool byArea) const {
  if (byArea) return cuTotal.area ? 100.0 * double(cuIntra.area) / double(cuTotal.area) : 0.0;
  return cuTotal.count ? 100.0 * double(cuIntra.count) / double(cuTotal.count) : 0.0;
}
double HevcBlockStats::interPercent(bool byArea) const {
  if (byArea) return cuTotal.area ? 100.0 * double(cuInter.area) / double(cuTotal.area) : 0.0;
  return cuTotal.count ? 100.0 * double(cuInter.count) / double(cuTotal.count) : 0.0;
}
double HevcBlockStats::skipPercent(bool byArea) const {
  if (byArea) return cuTotal.area ? 100.0 * double(cuSkip.area) / double(cuTotal.area) : 0.0;
  return cuTotal.count ? 100.0 * double(cuSkip.count) / double(cuTotal.count) : 0.0;
}

void HevcBlockStats::addPicture(const HevcPictureBlocks& pic) {
  HevcBlockStats s;
  s.pictures = 1;
  s.pictureArea = uint64_t(pic.width) * uint64_t(pic.height);
  bool firstQp = true;
  for (const HevcCuInfo& c : pic.cus) {
    const uint64_t a = uint64_t(c.size()) * uint64_t(c.size());
    s.cuTotal.add(a);
    int mode = c.isSkip() ? 2 : (c.isIntra() ? 1 : 0);
    (mode == 2 ? s.cuSkip : (mode == 1 ? s.cuIntra : s.cuInter)).add(a);
    if (c.transquantBypass) s.cuTransquantBypass.add(a);
    int si = std::min(std::max(int(c.log2Size) - 3, 0), 3);
    s.cuSize[size_t(si)][size_t(mode)].add(a);
    int qi = std::min(std::max(int(c.qpY) + 64, 0), 127);
    s.qpHist[size_t(qi)].add(a);
    if (firstQp) {
      s.qpMin = s.qpMax = c.qpY;
      firstQp = false;
    }
    s.qpMin = std::min(s.qpMin, int(c.qpY));
    s.qpMax = std::max(s.qpMax, int(c.qpY));
    s.qpSum += c.qpY;
    s.qpAreaSum += double(c.qpY) * double(a);
    if (c.isIntra() && !c.pcm && pic.chromaFormatIdc != 0) {
      int n = (pic.chromaFormatIdc == 3 && c.partMode == HevcPartMode::PartNxN) ? 4 : 1;
      uint64_t ca = n == 4 ? a / 4 : a;
      for (int k = 0; k < n; ++k)
        if (c.intraChroma[k] < 35) s.intraChromaModes[c.intraChroma[k]].add(ca);
    }
  }
  for (const HevcPuInfo& p : pic.pus) {
    if (size_t(p.cuIdx) >= pic.cus.size()) continue;
    const HevcCuInfo& c = pic.cus[size_t(p.cuIdx)];
    const uint64_t a = uint64_t(p.w) * uint64_t(p.h);
    if (c.isIntra()) {
      s.puIntra.add(a);
      if (c.pcm) {
        s.puPcm.add(a);
      } else {
        int m = c.intraLuma[p.partIdx & 3];
        if (m < 35) s.intraLumaModes[size_t(m)].add(a);
      }
      continue;
    }
    s.puInterTotal.add(a);
    if (c.isSkip()) {
      s.puSkip.add(a);
    } else {
      if (p.interDir == kHevcPredBi) s.puBi.add(a);
      else if (p.interDir == kHevcPredL1) s.puL1.add(a);
      else s.puL0.add(a);
      if (p.merge) s.puMerged.add(a);
    }
    if (p.interDir >= 1 && p.interDir <= 3) s.puDirAll[p.interDir - 1].add(a);
    for (int l = 0; l < 2; ++l) {
      if (!p.usesList(l)) continue;
      ++s.mvCount;
      ++s.mvCountList[l];
      s.mvAreaList[l] += a;
      int ax = std::abs(int(p.mv[l].x)), ay = std::abs(int(p.mv[l].y));
      s.mvMaxAbsX = std::max(s.mvMaxAbsX, ax);
      s.mvMaxAbsY = std::max(s.mvMaxAbsY, ay);
      s.mvSumAbsX += ax;
      s.mvSumAbsY += ay;
      if (ax == 0 && ay == 0) {
        ++s.mvZero;
        s.mvZeroArea += a;
      }
      int r = std::min(std::max(int(p.refIdx[l]), 0), 15);
      s.refIdx[size_t(l)][size_t(r)].add(a);
    }
  }
  for (const HevcTuInfo& t : pic.tus) {
    const uint64_t a = uint64_t(t.size()) * uint64_t(t.size());
    s.tuTotal.add(a);
    s.tuSize[size_t(std::min(std::max(int(t.log2Size) - 2, 0), 3))].add(a);
    s.tuDepth[size_t(std::min(int(t.depth), 5))].add(a);
    if (t.cbfLuma()) s.tuCbfLuma.add(a);
    if (t.cbfCb() || t.cbfCr()) s.tuCbfChroma.add(a);
    if (t.transformSkip[0] || t.transformSkip[1] || t.transformSkip[2]) s.tuTransformSkip.add(a);
  }
  bool firstCtu = true;
  for (const HevcCtuInfo& c : pic.ctus) {
    ++s.ctuCount;
    if (firstCtu) {
      s.ctuBitsMin = s.ctuBitsMax = c.bits;
      firstCtu = false;
    }
    s.ctuBitsMin = std::min<uint64_t>(s.ctuBitsMin, c.bits);
    s.ctuBitsMax = std::max<uint64_t>(s.ctuBitsMax, c.bits);
    s.ctuBitsSum += c.bits;
    s.predBits += c.predBits;
    s.transformBits += c.transformBits;
    s.otherBits += c.otherBits;
  }
  s.syntax = pic.syntax;
  s.slices = pic.slices.size();
  for (const HevcSliceBlockInfo& sl : pic.slices) s.slicesInSync += sl.syncOk ? 1 : 0;
  add(s);
}

void HevcBlockStats::add(const HevcBlockStats& o) {
  const bool hadCu = cuTotal.count > 0, oHasCu = o.cuTotal.count > 0;
  const bool hadCtu = ctuCount > 0, oHasCtu = o.ctuCount > 0;
  pictures += o.pictures;
  pictureArea += o.pictureArea;
  puInterTotal.add(o.puInterTotal);
  puL0.add(o.puL0);
  puL1.add(o.puL1);
  puBi.add(o.puBi);
  puSkip.add(o.puSkip);
  puMerged.add(o.puMerged);
  for (int i = 0; i < 3; ++i) puDirAll[i].add(o.puDirAll[i]);
  puIntra.add(o.puIntra);
  puPcm.add(o.puPcm);
  for (size_t i = 0; i < 35; ++i) {
    intraLumaModes[i].add(o.intraLumaModes[i]);
    intraChromaModes[i].add(o.intraChromaModes[i]);
  }
  for (size_t i = 0; i < 4; ++i)
    for (size_t m = 0; m < 3; ++m) cuSize[i][m].add(o.cuSize[i][m]);
  cuTotal.add(o.cuTotal);
  cuIntra.add(o.cuIntra);
  cuInter.add(o.cuInter);
  cuSkip.add(o.cuSkip);
  cuTransquantBypass.add(o.cuTransquantBypass);
  for (size_t i = 0; i < 4; ++i) tuSize[i].add(o.tuSize[i]);
  for (size_t i = 0; i < 6; ++i) tuDepth[i].add(o.tuDepth[i]);
  tuTotal.add(o.tuTotal);
  tuCbfLuma.add(o.tuCbfLuma);
  tuCbfChroma.add(o.tuCbfChroma);
  tuTransformSkip.add(o.tuTransformSkip);
  for (size_t i = 0; i < 128; ++i) qpHist[i].add(o.qpHist[i]);
  if (oHasCu) {
    qpMin = hadCu ? std::min(qpMin, o.qpMin) : o.qpMin;
    qpMax = hadCu ? std::max(qpMax, o.qpMax) : o.qpMax;
  }
  qpSum += o.qpSum;
  qpAreaSum += o.qpAreaSum;
  mvCount += o.mvCount;
  for (int l = 0; l < 2; ++l) {
    mvCountList[l] += o.mvCountList[l];
    mvAreaList[l] += o.mvAreaList[l];
    for (size_t r = 0; r < 16; ++r) refIdx[size_t(l)][r].add(o.refIdx[size_t(l)][r]);
  }
  mvMaxAbsX = std::max(mvMaxAbsX, o.mvMaxAbsX);
  mvMaxAbsY = std::max(mvMaxAbsY, o.mvMaxAbsY);
  mvSumAbsX += o.mvSumAbsX;
  mvSumAbsY += o.mvSumAbsY;
  mvZero += o.mvZero;
  mvZeroArea += o.mvZeroArea;
  if (oHasCtu) {
    ctuBitsMin = hadCtu ? std::min(ctuBitsMin, o.ctuBitsMin) : o.ctuBitsMin;
    ctuBitsMax = hadCtu ? std::max(ctuBitsMax, o.ctuBitsMax) : o.ctuBitsMax;
  }
  ctuCount += o.ctuCount;
  ctuBitsSum += o.ctuBitsSum;
  predBits += o.predBits;
  transformBits += o.transformBits;
  otherBits += o.otherBits;
  syntax.add(o.syntax);
  slices += o.slices;
  slicesInSync += o.slicesInSync;
}

Json HevcBlockStats::toJson() const {
  auto r2 = [](double v) { return Json(std::round(v * 100.0) / 100.0); };
  Json j = Json::object();
  j.set("pictures", Json(double(pictures)));
  j.set("picture_area", Json(double(pictureArea)));
  {
    Json t = Json::object();
    const uint64_t n = puInterTotal.count, a = puInterTotal.area;
    t.set("total", puInterTotal.toJson(n, a));
    t.set("Pred_L0", puL0.toJson(n, a));
    t.set("Pred_L1", puL1.toJson(n, a));
    t.set("Pred_BI", puBi.toJson(n, a));
    t.set("skip", puSkip.toJson(n, a));
    t.set("merged", puMerged.toJson(n, a));
    t.set("all_Pred_L0", puDirAll[0].toJson(n, a));
    t.set("all_Pred_L1", puDirAll[1].toJson(n, a));
    t.set("all_Pred_BI", puDirAll[2].toJson(n, a));
    j.set("pu_type_inter", t);
  }
  {
    Json t = Json::object();
    t.set("total", puIntra.toJson(puIntra.count, puIntra.area));
    t.set("pcm", puPcm.toJson(puIntra.count, puIntra.area));
    Json modes = Json::array();
    for (size_t m = 0; m < 35; ++m) {
      Json e = intraLumaModes[m].toJson(puIntra.count - puPcm.count, puIntra.area - puPcm.area);
      e.set("mode", Json(int(m)));
      e.set("name", Json(hevcIntraModeName(int(m))));
      modes.push_back(e);
    }
    t.set("luma_modes", modes);
    uint64_t cn = 0, ca = 0;
    for (const auto& c : intraChromaModes) {
      cn += c.count;
      ca += c.area;
    }
    Json cm = Json::array();
    for (size_t m = 0; m < 35; ++m) {
      if (!intraChromaModes[m].count) continue;
      Json e = intraChromaModes[m].toJson(cn, ca);
      e.set("mode", Json(int(m)));
      e.set("name", Json(hevcIntraModeName(int(m))));
      cm.push_back(e);
    }
    t.set("chroma_modes", cm);
    j.set("pu_type_intra", t);
  }
  {
    Json t = Json::object();
    t.set("total", cuTotal.toJson(cuTotal.count, cuTotal.area));
    t.set("intra", cuIntra.toJson(cuTotal.count, cuTotal.area));
    t.set("inter", cuInter.toJson(cuTotal.count, cuTotal.area));
    t.set("skip", cuSkip.toJson(cuTotal.count, cuTotal.area));
    t.set("transquant_bypass", cuTransquantBypass.toJson(cuTotal.count, cuTotal.area));
    Json sizes = Json::array();
    static const char* const kModes[3] = {"inter", "intra", "skip"};
    for (size_t i = 0; i < 4; ++i) {
      Json e = Json::object();
      int sz = 8 << i;
      e.set("size", Json(std::to_string(sz) + "x" + std::to_string(sz)));
      HevcCountArea all;
      for (size_t m = 0; m < 3; ++m) {
        e.set(kModes[m], cuSize[i][m].toJson(cuTotal.count, cuTotal.area));
        all.add(cuSize[i][m]);
      }
      e.set("all", all.toJson(cuTotal.count, cuTotal.area));
      sizes.push_back(e);
    }
    t.set("sizes", sizes);
    j.set("cu", t);
  }
  {
    Json t = Json::object();
    t.set("total", tuTotal.toJson(tuTotal.count, tuTotal.area));
    t.set("cbf_luma", tuCbfLuma.toJson(tuTotal.count, tuTotal.area));
    t.set("cbf_chroma", tuCbfChroma.toJson(tuTotal.count, tuTotal.area));
    t.set("transform_skip", tuTransformSkip.toJson(tuTotal.count, tuTotal.area));
    Json sizes = Json::array();
    for (size_t i = 0; i < 4; ++i) {
      Json e = tuSize[i].toJson(tuTotal.count, tuTotal.area);
      int sz = 4 << i;
      e.set("size", Json(std::to_string(sz) + "x" + std::to_string(sz)));
      sizes.push_back(e);
    }
    t.set("sizes", sizes);
    Json depths = Json::array();
    for (size_t i = 0; i < 6; ++i) {
      Json e = tuDepth[i].toJson(tuTotal.count, tuTotal.area);
      e.set("depth", Json(int(i)));
      depths.push_back(e);
    }
    t.set("depths", depths);
    j.set("tu", t);
  }
  {
    Json t = Json::object();
    t.set("min", Json(qpMin));
    t.set("max", Json(qpMax));
    t.set("avg", r2(qpAvg()));
    t.set("avg_by_area", r2(qpAvgByArea()));
    Json h = Json::array();
    for (size_t i = 0; i < 128; ++i) {
      if (!qpHist[i].count) continue;
      Json e = qpHist[i].toJson(cuTotal.count, cuTotal.area);
      e.set("qp", Json(int(i) - 64));
      h.push_back(e);
    }
    t.set("histogram", h);
    j.set("qp", t);
  }
  {
    Json t = Json::object();
    t.set("unit", Json("quarter_pel"));
    t.set("count", Json(double(mvCount)));
    t.set("l0", Json(double(mvCountList[0])));
    t.set("l1", Json(double(mvCountList[1])));
    t.set("max_abs_x", Json(mvMaxAbsX));
    t.set("max_abs_y", Json(mvMaxAbsY));
    t.set("avg_abs_x", r2(mvAvgAbsX()));
    t.set("avg_abs_y", r2(mvAvgAbsY()));
    t.set("zero_vectors", Json(double(mvZero)));
    t.set("zero_vectors_area", Json(double(mvZeroArea)));
    j.set("mv", t);
  }
  {
    Json t = Json::object();
    for (int l = 0; l < 2; ++l) {
      Json arr = Json::array();
      for (size_t r = 0; r < 16; ++r) {
        if (!refIdx[size_t(l)][r].count) continue;
        Json e = refIdx[size_t(l)][r].toJson(mvCountList[l], mvAreaList[l]);
        e.set("ref_idx", Json(int(r)));
        arr.push_back(e);
      }
      t.set(l == 0 ? "l0" : "l1", arr);
    }
    j.set("ref_idx", t);
  }
  {
    Json t = Json::object();
    t.set("count", Json(double(ctuCount)));
    t.set("min", Json(double(ctuBitsMin)));
    t.set("max", Json(double(ctuBitsMax)));
    t.set("avg", r2(ctuBitsAvg()));
    t.set("prediction", Json(double(predBits)));
    t.set("transform", Json(double(transformBits)));
    t.set("other", Json(double(otherBits)));
    j.set("ctu_bits", t);
  }
  j.set("syntax_bits", syntax.toJson());
  Json sl = Json::object();
  sl.set("total", Json(double(slices)));
  sl.set("in_sync", Json(double(slicesInSync)));
  j.set("slices", sl);
  return j;
}

HevcBlockStats HevcPictureBlocks::stats() const {
  HevcBlockStats s;
  s.addPicture(*this);
  return s;
}

// ------------------------------------------------------------------------------------------------ JSON

namespace {

Json mvJson(HevcMv mv) { return Json::array({Json(int(mv.x)), Json(int(mv.y))}); }

Json saoCompJson(const HevcSaoParams& sao, int c) {
  Json j = Json::object();
  j.set("type", Json(hevcSaoTypeName(sao.type[c])));
  if (sao.type[c] == HevcSaoType::Edge) j.set("class", Json(hevcSaoEoClassName(sao.eoClass[c])));
  if (sao.type[c] == HevcSaoType::Band) j.set("band_position", Json(int(sao.bandPosition[c])));
  if (sao.type[c] != HevcSaoType::NotApplied) j.set("offsets", Json(sao.offsetsString(c)));
  return j;
}

Json ctuJson(const HevcCtuInfo& c, int idx) {
  Json j = Json::object();
  j.set("idx", Json(idx));
  j.set("addr_rs", Json(c.addrRs));
  j.set("x", Json(c.x));
  j.set("y", Json(c.y));
  j.set("slice_idx", Json(c.sliceIdx));
  j.set("tile_idx", Json(c.tileIdx));
  j.set("bit_offset", Json(double(c.bitOffset)));
  j.set("bits", Json(double(c.bits)));
  j.set("prediction_bits", Json(double(c.predBits)));
  j.set("transform_bits", Json(double(c.transformBits)));
  j.set("other_bits", Json(double(c.otherBits)));
  j.set("sao_bits", Json(double(c.saoBits)));
  Json sao = Json::object();
  sao.set("merge_left", Json(c.sao.mergeLeft));
  sao.set("merge_up", Json(c.sao.mergeUp));
  sao.set("luma", saoCompJson(c.sao, 0));
  sao.set("cb", saoCompJson(c.sao, 1));
  sao.set("cr", saoCompJson(c.sao, 2));
  j.set("sao", sao);
  return j;
}

Json cuJson(const HevcCuInfo& c, int idx) {
  Json j = Json::object();
  j.set("idx", Json(idx));
  j.set("x", Json(int(c.x)));
  j.set("y", Json(int(c.y)));
  j.set("size", Json(c.size()));
  j.set("depth", Json(int(c.depth)));
  j.set("pred_mode", Json(hevcPredModeName(c.predMode)));
  j.set("part_mode", Json(hevcPartModeName(c.partMode)));
  j.set("skip", Json(c.isSkip()));
  j.set("transquant_bypass", Json(c.transquantBypass));
  j.set("pcm", Json(c.pcm));
  j.set("residual", Json(c.rqtRootCbf));
  j.set("qp", Json(int(c.qpY)));
  j.set("qp_cb", Json(int(c.qpCb)));
  j.set("qp_cr", Json(int(c.qpCr)));
  if (c.cuQpDeltaCoded) j.set("cu_qp_delta", Json(int(c.cuQpDelta)));
  j.set("bits", Json(double(c.bits)));
  j.set("prediction_bits", Json(double(c.predBits)));
  j.set("transform_bits", Json(double(c.transformBits)));
  if (c.isIntra() && !c.pcm) {
    Json l = Json::array(), ch = Json::array();
    for (int i = 0; i < c.numIntraPu(); ++i) {
      l.push_back(Json(int(c.intraLuma[i])));
      ch.push_back(Json(int(c.intraChroma[i])));
    }
    j.set("intra_luma", l);
    j.set("intra_chroma", ch);
    j.set("intra_chroma_pred_mode", Json(int(c.intraChromaSyntax[0])));
  }
  return j;
}

Json tuJson(const HevcTuInfo& t, int idx) {
  Json j = Json::object();
  j.set("idx", Json(idx));
  j.set("x", Json(int(t.x)));
  j.set("y", Json(int(t.y)));
  j.set("size", Json(t.size()));
  j.set("depth", Json(int(t.depth)));
  j.set("qp", Json(int(t.qpY)));
  j.set("cbf_luma", Json(t.cbfLuma()));
  j.set("cbf_cb", Json(t.cbfCb()));
  j.set("cbf_cr", Json(t.cbfCr()));
  j.set("nonzero", Json::array({Json(int(t.nonZero[0])), Json(int(t.nonZero[1])), Json(int(t.nonZero[2]))}));
  j.set("transform_skip",
        Json::array({Json(t.transformSkip[0]), Json(t.transformSkip[1]), Json(t.transformSkip[2])}));
  j.set("bits", Json(double(t.bits)));
  return j;
}

Json puJson(const HevcPictureBlocks& pic, const HevcPuInfo& p, int idx) {
  Json j = Json::object();
  j.set("idx", Json(idx));
  j.set("x", Json(int(p.x)));
  j.set("y", Json(int(p.y)));
  j.set("w", Json(int(p.w)));
  j.set("h", Json(int(p.h)));
  if (p.interDir == 0) {
    j.set("intra", Json(true));
    return j;
  }
  j.set("merge_flag", Json(p.merge ? 1 : 0));
  j.set("merge_idx", Json(int(p.mergeIdx)));
  j.set("mvp_l0_flag", Json(int(p.mvpFlag[0])));
  j.set("mvp_l1_flag", Json(int(p.mvpFlag[1])));
  j.set("inter_dir", Json(int(p.interDir)));
  j.set("inter_type", Json(hevcInterDirName(p.interDir)));
  for (int l = 0; l < 2; ++l) {
    if (!p.usesList(l)) continue;
    Json e = Json::object();
    e.set("mv", mvJson(p.mv[l]));
    e.set("ref_idx", Json(int(p.refIdx[l])));
    e.set("ref_poc", Json(int(p.refPoc[l])));
    if (!p.merge) {
      e.set("mvd", mvJson(p.mvd[l]));
      e.set("mvp", mvJson(p.mvp[l]));
    }
    j.set(l == 0 ? "l0" : "l1", e);
  }
  Json cands = Json::array();
  for (int i = p.firstCand; i < p.firstCand + p.numCand && size_t(i) < pic.candidates.size(); ++i) {
    const HevcMvCandidate& c = pic.candidates[size_t(i)];
    Json e = Json::object();
    e.set("type", Json(hevcCandTypeName(c.type)));
    if (c.list < 2) e.set("list", Json(int(c.list)));
    for (int l = 0; l < 2; ++l) {
      if (!(c.predFlags & (1 << l))) continue;
      e.set(l == 0 ? "mv_l0" : "mv_l1", mvJson(c.mv[l]));
      e.set(l == 0 ? "ref_idx_l0" : "ref_idx_l1", Json(int(c.refIdx[l])));
    }
    cands.push_back(e);
  }
  j.set("candidates", cands);
  return j;
}

}  // namespace

Json HevcPictureBlocks::blockInfoJson(int x, int y) const {
  Json j = Json::object();
  j.set("location", Json(std::to_string(x) + "x" + std::to_string(y)));
  const HevcCtuInfo* ctu = ctuAt(x, y);
  if (!ctu) return j;
  j.set("ctu", ctuJson(*ctu, int(ctu - ctus.data())));
  int ci = cuIndexAt(x, y);
  if (ci >= 0) j.set("cu", cuJson(cus[size_t(ci)], ci));
  int ti = tuIndexAt(x, y);
  if (ti >= 0) j.set("tu", tuJson(tus[size_t(ti)], ti));
  int pi = puIndexAt(x, y);
  if (pi >= 0) j.set("pu", puJson(*this, pus[size_t(pi)], pi));
  return j;
}

Json HevcPictureBlocks::toJson(bool full) const {
  Json j = Json::object();
  j.set("poc", Json(poc));
  j.set("decode_index", Json(double(decodeIndex)));
  j.set("nal_type", Json(nalType));
  j.set("slice_type", Json(sliceType == 0 ? "B" : (sliceType == 1 ? "P" : "I")));
  j.set("width", Json(width));
  j.set("height", Json(height));
  j.set("ctb_size", Json(1 << ctbLog2Size));
  j.set("tiles", Json(std::to_string(numTileColumns) + "x" + std::to_string(numTileRows)));
  j.set("complete", Json(complete));
  j.set("sync_ok", Json(syncOk));
  Json errs = Json::array();
  for (const std::string& e : errors) errs.push_back(Json(e));
  j.set("errors", errs);
  Json sl = Json::array();
  for (const HevcSliceBlockInfo& s : slices) {
    Json e = Json::object();
    e.set("segment_idx", Json(s.segmentIdx));
    e.set("nal_type", Json(s.nalType));
    e.set("slice_type", Json(s.sliceType == 0 ? "B" : (s.sliceType == 1 ? "P" : "I")));
    e.set("dependent", Json(s.dependent));
    e.set("segment_address", Json(double(s.segmentAddress)));
    e.set("slice_qp", Json(s.sliceQpY));
    e.set("ctus", Json(s.numCtu));
    e.set("data_bits", Json(double(s.dataBits)));
    e.set("entry_points", Json(s.numEntryPoints));
    e.set("entry_points_checked", Json(s.entryPointsChecked));
    e.set("parsed", Json(s.parsed));
    e.set("sync_ok", Json(s.syncOk));
    if (!s.error.empty()) e.set("error", Json(s.error));
    for (int l = 0; l < 2; ++l) {
      if (s.refPocList[l].empty()) continue;
      Json r = Json::array();
      for (int32_t p : s.refPocList[l]) r.push_back(Json(int(p)));
      e.set(l == 0 ? "ref_poc_l0" : "ref_poc_l1", r);
    }
    if (s.collocatedPoc >= 0) e.set("collocated_poc", Json(s.collocatedPoc));
    sl.push_back(e);
  }
  j.set("slices", sl);
  Json counts = Json::object();
  counts.set("ctus", Json(double(ctus.size())));
  counts.set("cus", Json(double(cus.size())));
  counts.set("pus", Json(double(pus.size())));
  counts.set("tus", Json(double(tus.size())));
  j.set("counts", counts);
  j.set("stats", stats().toJson());
  if (full) {
    Json a = Json::array();
    for (size_t i = 0; i < ctus.size(); ++i) a.push_back(ctuJson(ctus[i], int(i)));
    j.set("ctus", a);
    Json b = Json::array();
    for (size_t i = 0; i < cus.size(); ++i) b.push_back(cuJson(cus[i], int(i)));
    j.set("cus", b);
    Json c = Json::array();
    for (size_t i = 0; i < pus.size(); ++i) c.push_back(puJson(*this, pus[i], int(i)));
    j.set("pus", c);
    Json d = Json::array();
    for (size_t i = 0; i < tus.size(); ++i) d.push_back(tuJson(tus[i], int(i)));
    j.set("tus", d);
  }
  return j;
}

}  // namespace codec
}  // namespace mats
