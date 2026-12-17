// HEVC motion vector derivation (ITU-T H.265 8.5.3.2) and reference list construction (8.3.2 / 8.3.4).
#include "HevcMvDerivation.h"

#include <algorithm>
#include <cstdlib>

namespace mats {
namespace codec {
namespace hevc {

namespace {

int clip3(int lo, int hi, int v) { return v < lo ? lo : (v > hi ? hi : v); }

bool sameMotion(const MvField& a, const MvField& b) {
  if (a.predFlags != b.predFlags) return false;
  for (int l = 0; l < 2; ++l) {
    if (!(a.predFlags & (1 << l))) continue;
    if (a.refIdx[l] != b.refIdx[l] || a.mv[l] != b.mv[l]) return false;
  }
  return true;
}

// 6.4.2 prediction block availability.
bool predBlockAvailable(const PicContext& pic, const PuGeom& pu, int xN, int yN) {
  bool sameCb = xN >= pu.xCb && yN >= pu.yCb && xN < pu.xCb + pu.nCbS && yN < pu.yCb + pu.nCbS;
  bool avail;
  if (!sameCb) {
    avail = pic.available(pu.xPb, pu.yPb, xN, yN);
  } else if ((pu.nPbW << 1) == pu.nCbS && (pu.nPbH << 1) == pu.nCbS && pu.partIdx == 1 && pu.yCb + pu.nPbH <= yN &&
             pu.xCb + pu.nPbW > xN) {
    avail = false;
  } else {
    avail = true;
  }
  if (avail && pic.blkAt(xN, yN).predMode == int8_t(HevcCuPredMode::Intra)) avail = false;
  return avail;
}

bool sameMergeRegion(const PicContext& pic, int xPb, int yPb, int xN, int yN) {
  int lvl = pic.pps.log2ParallelMergeLevel;
  return (xPb >> lvl) == (xN >> lvl) && (yPb >> lvl) == (yN >> lvl);
}

HevcMvCandidate toCand(const MvField& f, HevcCandType type) {
  HevcMvCandidate c;
  c.type = type;
  c.list = 2;
  c.predFlags = f.predFlags;
  for (int l = 0; l < 2; ++l) {
    if (f.predFlags & (1 << l)) {
      c.refIdx[l] = f.refIdx[l];
      c.mv[l] = f.mv[l];
    }
  }
  return c;
}

// 8.5.3.2.9 collocated motion vectors.
bool colocatedMv(const PicContext& pic, const SliceContext& slice, const ColMv& col, int refIdxLX, int X, HevcMv* out) {
  if (col.predFlags == 0) return false;
  int listCol;
  if (!(col.predFlags & 1)) {
    listCol = 1;
  } else if (col.predFlags == 1) {
    listCol = 0;
  } else {
    listCol = slice.noBackwardPred ? X : (slice.sh.collocatedFromL0 ? 1 : 0);
  }
  bool curLt = slice.refs.isLongTerm[X][refIdxLX];
  bool colLt = (col.isLongTerm >> listCol) & 1;
  if (curLt != colLt) return false;
  HevcMv mvCol = col.mv[listCol];
  int colPocDiff = slice.colPoc - col.refPoc[listCol];
  int currPocDiff = pic.poc - slice.refs.poc[X][refIdxLX];
  if (curLt || colPocDiff == currPocDiff || colPocDiff == 0) {
    *out = mvCol;
  } else {
    *out = scaleMv(mvCol, colPocDiff, currPocDiff);
  }
  return true;
}

}  // namespace

HevcMv scaleMv(HevcMv mv, int td, int tb) {
  td = clip3(-128, 127, td);
  tb = clip3(-128, 127, tb);
  if (td == 0) return mv;
  int tx = (16384 + (std::abs(td) >> 1)) / td;
  int distScaleFactor = clip3(-4096, 4095, (tb * tx + 32) >> 6);
  auto scale = [distScaleFactor](int v) {
    int p = distScaleFactor * v;
    int s = p < 0 ? -1 : 1;
    return clip3(-32768, 32767, s * ((std::abs(p) + 127) >> 8));
  };
  HevcMv r;
  r.x = int16_t(scale(mv.x));
  r.y = int16_t(scale(mv.y));
  return r;
}

bool temporalMv(const PicContext& pic, const SliceContext& slice, int xPb, int yPb, int nPbW, int nPbH, int refIdxLX,
                int X, HevcMv* mv) {
  *mv = HevcMv();
  if (!slice.sh.sliceTemporalMvpEnabled || !slice.colPic) return false;
  if (refIdxLX < 0 || refIdxLX >= slice.refs.num[X]) return false;
  const MotionField& colPic = *slice.colPic;
  // bottom right
  int xColBr = xPb + nPbW;
  int yColBr = yPb + nPbH;
  if ((yPb >> pic.ctbLog2) == (yColBr >> pic.ctbLog2) && yColBr < pic.height && xColBr < pic.width) {
    const ColMv* c = colPic.at((xColBr >> 4) << 4, (yColBr >> 4) << 4);
    if (c && colocatedMv(pic, slice, *c, refIdxLX, X, mv)) return true;
  }
  int xColCtr = xPb + (nPbW >> 1);
  int yColCtr = yPb + (nPbH >> 1);
  const ColMv* c = colPic.at((xColCtr >> 4) << 4, (yColCtr >> 4) << 4);
  if (c && colocatedMv(pic, slice, *c, refIdxLX, X, mv)) return true;
  *mv = HevcMv();
  return false;
}

void deriveMergeList(const PicContext& pic, const SliceContext& slice, const PuGeom& pu, HevcMvCandidate list[5],
                     int* count) {
  const int maxCand = std::min(std::max(slice.sh.maxNumMergeCand(), 1), 5);
  const bool isB = slice.sh.sliceType == 0;
  int n = 0;
  const int xPb = pu.xPb, yPb = pu.yPb, nPbW = pu.nPbW, nPbH = pu.nPbH;
  const HevcPartMode pm = pu.partMode;

  // Spatial candidates (8.5.3.2.3). availX: availability of the neighbour (6.4.2 + merge restrictions),
  // flagX: candidate added (after pruning). Pruning compares with the *available* neighbour, not the added one.
  // A1
  const int xA1 = xPb - 1, yA1 = yPb + nPbH - 1;
  bool availA1 = false;
  if (!sameMergeRegion(pic, xPb, yPb, xA1, yA1) &&
      !(pu.partIdx == 1 && (pm == HevcPartMode::PartNx2N || pm == HevcPartMode::PartnLx2N || pm == HevcPartMode::PartnRx2N)))
    availA1 = predBlockAvailable(pic, pu, xA1, yA1);
  const bool flagA1 = availA1;
  if (flagA1) list[n++] = toCand(pic.mvAt(xA1, yA1), HevcCandType::A1);
  // B1
  const int xB1 = xPb + nPbW - 1, yB1 = yPb - 1;
  bool availB1 = false;
  if (!sameMergeRegion(pic, xPb, yPb, xB1, yB1) &&
      !(pu.partIdx == 1 && (pm == HevcPartMode::Part2NxN || pm == HevcPartMode::Part2NxnU || pm == HevcPartMode::Part2NxnD)))
    availB1 = predBlockAvailable(pic, pu, xB1, yB1);
  const bool flagB1 = availB1 && !(availA1 && sameMotion(pic.mvAt(xB1, yB1), pic.mvAt(xA1, yA1)));
  if (flagB1) list[n++] = toCand(pic.mvAt(xB1, yB1), HevcCandType::B1);
  // B0
  const int xB0 = xPb + nPbW, yB0 = yPb - 1;
  bool availB0 = false;
  if (!sameMergeRegion(pic, xPb, yPb, xB0, yB0)) availB0 = predBlockAvailable(pic, pu, xB0, yB0);
  const bool flagB0 = availB0 && !(availB1 && sameMotion(pic.mvAt(xB0, yB0), pic.mvAt(xB1, yB1)));
  if (flagB0) list[n++] = toCand(pic.mvAt(xB0, yB0), HevcCandType::B0);
  // A0
  const int xA0 = xPb - 1, yA0 = yPb + nPbH;
  bool availA0 = false;
  if (!sameMergeRegion(pic, xPb, yPb, xA0, yA0)) availA0 = predBlockAvailable(pic, pu, xA0, yA0);
  const bool flagA0 = availA0 && !(availA1 && sameMotion(pic.mvAt(xA0, yA0), pic.mvAt(xA1, yA1)));
  if (flagA0) list[n++] = toCand(pic.mvAt(xA0, yA0), HevcCandType::A0);
  // B2
  const int xB2 = xPb - 1, yB2 = yPb - 1;
  bool availB2 = false;
  if (!sameMergeRegion(pic, xPb, yPb, xB2, yB2)) availB2 = predBlockAvailable(pic, pu, xB2, yB2);
  const bool flagB2 = availB2 && !(availA1 && sameMotion(pic.mvAt(xB2, yB2), pic.mvAt(xA1, yA1))) &&
                      !(availB1 && sameMotion(pic.mvAt(xB2, yB2), pic.mvAt(xB1, yB1))) &&
                      int(flagA0) + int(flagA1) + int(flagB0) + int(flagB1) != 4;
  if (flagB2) list[n++] = toCand(pic.mvAt(xB2, yB2), HevcCandType::B2);

  // temporal (refIdxLXCol = 0)
  if (n < maxCand && slice.sh.sliceTemporalMvpEnabled) {
    HevcMv mv0, mv1;
    bool a0 = slice.refs.num[0] > 0 && temporalMv(pic, slice, xPb, yPb, nPbW, nPbH, 0, 0, &mv0);
    bool a1 = isB && slice.refs.num[1] > 0 && temporalMv(pic, slice, xPb, yPb, nPbW, nPbH, 0, 1, &mv1);
    if (a0 || a1) {
      HevcMvCandidate c;
      c.type = HevcCandType::Col;
      c.list = 2;
      c.predFlags = uint8_t((a0 ? 1 : 0) | (a1 ? 2 : 0));
      if (a0) {
        c.refIdx[0] = 0;
        c.mv[0] = mv0;
      }
      if (a1) {
        c.refIdx[1] = 0;
        c.mv[1] = mv1;
      }
      list[n++] = c;
    }
  }
  if (n > maxCand) n = maxCand;

  // combined bi-predictive (B slices)
  const int numOrig = n;
  if (isB && numOrig > 1 && numOrig < maxCand) {
    static const int kL0[12] = {0, 1, 0, 2, 1, 2, 0, 3, 1, 3, 2, 3};
    static const int kL1[12] = {1, 0, 2, 0, 2, 1, 3, 0, 3, 1, 3, 2};
    for (int combIdx = 0; combIdx < numOrig * (numOrig - 1) && n < maxCand; ++combIdx) {
      const HevcMvCandidate& l0 = list[kL0[combIdx]];
      const HevcMvCandidate& l1 = list[kL1[combIdx]];
      if (!(l0.predFlags & 1) || !(l1.predFlags & 2)) continue;
      int r0 = l0.refIdx[0], r1 = l1.refIdx[1];
      if (r0 < 0 || r1 < 0 || r0 >= slice.refs.num[0] || r1 >= slice.refs.num[1]) continue;
      if (slice.refs.poc[0][r0] == slice.refs.poc[1][r1] && l0.mv[0] == l1.mv[1]) continue;
      HevcMvCandidate c;
      c.type = HevcCandType::Combined;
      c.list = 2;
      c.predFlags = 3;
      c.refIdx[0] = int8_t(r0);
      c.refIdx[1] = int8_t(r1);
      c.mv[0] = l0.mv[0];
      c.mv[1] = l1.mv[1];
      list[n++] = c;
    }
  }
  // zero candidates
  int numRefIdx = isB ? std::min(slice.refs.num[0], slice.refs.num[1]) : slice.refs.num[0];
  int zeroIdx = 0;
  while (n < maxCand) {
    HevcMvCandidate c;
    c.type = HevcCandType::Zero;
    c.list = 2;
    c.predFlags = isB ? 3 : 1;
    int r = zeroIdx < numRefIdx ? zeroIdx : 0;
    c.refIdx[0] = int8_t(r);
    if (isB) c.refIdx[1] = int8_t(r);
    list[n++] = c;
    ++zeroIdx;
  }
  *count = n;
}

void deriveAmvpList(const PicContext& pic, const SliceContext& slice, const PuGeom& pu, int X, int refIdxLX,
                    HevcMvCandidate list[2]) {
  const int Y = 1 - X;
  const RefLists& refs = slice.refs;
  const int xPb = pu.xPb, yPb = pu.yPb, nPbW = pu.nPbW, nPbH = pu.nPbH;
  const bool refOk = refIdxLX >= 0 && refIdxLX < refs.num[X];
  const int32_t targetPoc = refOk ? refs.poc[X][refIdxLX] : 0;
  const bool targetLt = refOk ? refs.isLongTerm[X][refIdxLX] : false;

  auto refPoc = [&](int l, int idx) { return (idx >= 0 && idx < refs.num[l]) ? refs.poc[l][idx] : INT32_MIN; };
  auto refLt = [&](int l, int idx) { return (idx >= 0 && idx < refs.num[l]) ? refs.isLongTerm[l][idx] : false; };
  // same reference picture (no scaling)
  auto tryNoScale = [&](const MvField& f, HevcMv* mv) {
    if ((f.predFlags & (1 << X)) && refPoc(X, f.refIdx[X]) == targetPoc && refLt(X, f.refIdx[X]) == targetLt) {
      *mv = f.mv[X];
      return true;
    }
    if ((f.predFlags & (1 << Y)) && refPoc(Y, f.refIdx[Y]) == targetPoc && refLt(Y, f.refIdx[Y]) == targetLt) {
      *mv = f.mv[Y];
      return true;
    }
    return false;
  };
  // long term status match, scaled when both short term
  auto tryScale = [&](const MvField& f, HevcMv* mv) {
    for (int k = 0; k < 2; ++k) {
      int l = k == 0 ? X : Y;
      if (!(f.predFlags & (1 << l))) continue;
      bool lt = refLt(l, f.refIdx[l]);
      if (lt != targetLt) continue;
      *mv = f.mv[l];
      if (!lt && !targetLt) {
        int32_t candPoc = refPoc(l, f.refIdx[l]);
        if (candPoc != targetPoc) {
          int td = pic.poc - candPoc;
          int tb = pic.poc - targetPoc;
          *mv = scaleMv(*mv, td == 0 ? 1 : td, tb);
        }
      }
      return true;
    }
    return false;
  };

  const int xA0 = xPb - 1, yA0 = yPb + nPbH;
  const int xA1 = xPb - 1, yA1 = yPb + nPbH - 1;
  bool availA0 = predBlockAvailable(pic, pu, xA0, yA0);
  bool availA1 = predBlockAvailable(pic, pu, xA1, yA1);
  bool isScaled = availA0 || availA1;
  bool availFlagA = false;
  HevcMv mvA;
  if (availA0 && tryNoScale(pic.mvAt(xA0, yA0), &mvA)) availFlagA = true;
  if (!availFlagA && availA1 && tryNoScale(pic.mvAt(xA1, yA1), &mvA)) availFlagA = true;
  if (!availFlagA && availA0 && tryScale(pic.mvAt(xA0, yA0), &mvA)) availFlagA = true;
  if (!availFlagA && availA1 && tryScale(pic.mvAt(xA1, yA1), &mvA)) availFlagA = true;

  const int xB0 = xPb + nPbW, yB0 = yPb - 1;
  const int xB1 = xPb + nPbW - 1, yB1 = yPb - 1;
  const int xB2 = xPb - 1, yB2 = yPb - 1;
  bool availB[3] = {predBlockAvailable(pic, pu, xB0, yB0), predBlockAvailable(pic, pu, xB1, yB1),
                    predBlockAvailable(pic, pu, xB2, yB2)};
  const int bx[3] = {xB0, xB1, xB2}, by[3] = {yB0, yB1, yB2};
  bool availFlagB = false;
  HevcMv mvB;
  for (int k = 0; k < 3 && !availFlagB; ++k)
    if (availB[k] && tryNoScale(pic.mvAt(bx[k], by[k]), &mvB)) availFlagB = true;
  if (!isScaled && availFlagB) {
    availFlagA = true;
    mvA = mvB;
  }
  if (!isScaled) {
    availFlagB = false;
    for (int k = 0; k < 3 && !availFlagB; ++k)
      if (availB[k] && tryScale(pic.mvAt(bx[k], by[k]), &mvB)) availFlagB = true;
  }

  int n = 0;
  if (availFlagA) {
    list[n].type = HevcCandType::AmvpA;
    list[n].mv[X] = mvA;
    ++n;
  }
  if (availFlagB && !(availFlagA && mvA == mvB)) {
    list[n].type = HevcCandType::AmvpB;
    list[n].mv[X] = mvB;
    ++n;
  }
  if (n < 2) {
    HevcMv mvCol;
    if (refOk && temporalMv(pic, slice, xPb, yPb, nPbW, nPbH, refIdxLX, X, &mvCol)) {
      list[n].type = HevcCandType::Col;
      list[n].mv[X] = mvCol;
      ++n;
    }
  }
  while (n < 2) {
    list[n].type = HevcCandType::Zero;
    list[n].mv[X] = HevcMv();
    ++n;
  }
  for (int i = 0; i < 2; ++i) {
    list[i].list = uint8_t(X);
    list[i].predFlags = uint8_t(1 << X);
    list[i].refIdx[X] = int8_t(refIdxLX);
    list[i].refIdx[Y] = -1;
    list[i].mv[Y] = HevcMv();
  }
}

void deriveRps(const HevcSps& sps, const HevcSliceHeader& sh, int32_t poc, const std::vector<int32_t>& storedPocs,
               RpsResult* out) {
  *out = RpsResult();
  const HevcShortTermRps& st = sh.shortTermRps;
  for (size_t i = 0; i < st.deltaPocS0.size(); ++i) {
    int32_t p = poc + st.deltaPocS0[i];
    bool used = i < st.usedByCurrPicS0.size() && st.usedByCurrPicS0[i];
    (used ? out->stCurrBefore : out->stFoll).push_back(p);
  }
  for (size_t i = 0; i < st.deltaPocS1.size(); ++i) {
    int32_t p = poc + st.deltaPocS1[i];
    bool used = i < st.usedByCurrPicS1.size() && st.usedByCurrPicS1[i];
    (used ? out->stCurrAfter : out->stFoll).push_back(p);
  }
  const int32_t maxLsb = int32_t(1) << sps.log2MaxPicOrderCntLsb;
  int32_t msbCycle = 0;
  for (size_t i = 0; i < sh.longTerm.size(); ++i) {
    const HevcSliceHeader::LongTerm& lt = sh.longTerm[i];
    if (i == 0 || int(i) == sh.numLongTermSps)
      msbCycle = int32_t(lt.deltaPocMsbCycleLt);
    else
      msbCycle += int32_t(lt.deltaPocMsbCycleLt);
    int32_t p = int32_t(lt.pocLsbLt);
    if (lt.deltaPocMsbPresent) {
      p += poc - msbCycle * maxLsb - (poc & (maxLsb - 1));
    } else {
      // match by LSB against the stored pictures
      for (int32_t s : storedPocs)
        if ((s & (maxLsb - 1)) == p) {
          p = s;
          break;
        }
    }
    (lt.usedByCurrPicLt ? out->ltCurr : out->ltFoll).push_back(p);
  }
  auto check = [&](const std::vector<int32_t>& v) {
    for (int32_t p : v)
      if (std::find(storedPocs.begin(), storedPocs.end(), p) == storedPocs.end()) out->missing.push_back(p);
  };
  check(out->stCurrBefore);
  check(out->stCurrAfter);
  check(out->ltCurr);
}

void buildRefLists(const HevcSliceHeader& sh, const RpsResult& rps, RefLists* out) {
  *out = RefLists();
  if (sh.sliceType == 2) return;
  const int total = int(rps.stCurrBefore.size() + rps.stCurrAfter.size() + rps.ltCurr.size());
  if (total == 0) return;
  for (int X = 0; X < (sh.sliceType == 0 ? 2 : 1); ++X) {
    int numActive = std::min(X == 0 ? sh.numRefIdxL0Active : sh.numRefIdxL1Active, kMaxRefs);
    int numTemp = std::max(numActive, total);
    std::vector<int32_t> tmpPoc;
    std::vector<bool> tmpLt;
    tmpPoc.reserve(size_t(numTemp));
    const std::vector<int32_t>& first = X == 0 ? rps.stCurrBefore : rps.stCurrAfter;
    const std::vector<int32_t>& second = X == 0 ? rps.stCurrAfter : rps.stCurrBefore;
    while (int(tmpPoc.size()) < numTemp) {
      for (size_t i = 0; i < first.size() && int(tmpPoc.size()) < numTemp; ++i) {
        tmpPoc.push_back(first[i]);
        tmpLt.push_back(false);
      }
      for (size_t i = 0; i < second.size() && int(tmpPoc.size()) < numTemp; ++i) {
        tmpPoc.push_back(second[i]);
        tmpLt.push_back(false);
      }
      for (size_t i = 0; i < rps.ltCurr.size() && int(tmpPoc.size()) < numTemp; ++i) {
        tmpPoc.push_back(rps.ltCurr[i]);
        tmpLt.push_back(true);
      }
    }
    const bool mod = X == 0 ? sh.refPicListModificationL0 : sh.refPicListModificationL1;
    const std::vector<uint32_t>& entries = X == 0 ? sh.listEntryL0 : sh.listEntryL1;
    out->num[X] = numActive;
    for (int i = 0; i < numActive; ++i) {
      size_t idx = size_t(i);
      if (mod && idx < entries.size()) idx = entries[idx];
      if (idx >= tmpPoc.size()) idx = 0;
      out->poc[X][i] = tmpPoc[idx];
      out->isLongTerm[X][i] = tmpLt[idx];
    }
  }
}

}  // namespace hevc
}  // namespace codec
}  // namespace mats
