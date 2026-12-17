// H.264 decoded picture buffer model: reference marking (8.2.5), reference list initialisation and
// modification (8.2.4), output / bumping (C.4.5).
#include <algorithm>

#include "mats/codec/Dpb.h"
#include "mats/codec/H264Parser.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

namespace {

int floorDiv2(int v) { return v >= 0 ? v / 2 : -((-v + 1) / 2); }

int maxDpbMbs(int levelIdc, bool cs3) {
  switch (levelIdc) {
    case 9: return 396;
    case 10: return 396;
    case 11: return cs3 ? 396 : 900;
    case 12: case 13: case 20: return 2376;
    case 21: return 4752;
    case 22: case 30: return 8100;
    case 31: return 18000;
    case 32: return 20480;
    case 40: case 41: return 32768;
    case 42: return 34816;
    case 50: return 110400;
    case 51: case 52: return 184320;
    case 60: case 61: case 62: return 696320;
    default: return 184320;
  }
}

int dpbFrames(const H264Sps& sps) {
  if (sps.vuiPresent && sps.vui.bitstreamRestriction && sps.vui.maxDecFrameBuffering >= 0)
    return std::max(1, sps.vui.maxDecFrameBuffering);
  int frameMbs = sps.picWidthInMbs * sps.frameHeightInMbs();
  int n = frameMbs > 0 ? maxDpbMbs(sps.levelIdc, sps.constraintSet[3]) / frameMbs : 16;
  n = std::min(n, 16);
  return std::max(std::max(n, sps.maxNumRefFrames), 1);
}

struct Ref {
  int frame = -1;       // index into the DPB (-1 = no reference picture)
  char parity = 0;      // 0 frame, 'T', 'B'
  bool longTerm = false;
  int picNum = 0;       // PicNum or LongTermPicNum
};

}  // namespace

void H264DpbModel::bump(std::vector<int64_t>* out) {
  int best = -1;
  for (size_t i = 0; i < dpb_.size(); ++i)
    if (dpb_[i].neededForOutput && (best < 0 || dpb_[i].poc < dpb_[size_t(best)].poc)) best = int(i);
  if (best < 0) return;
  Frame& f = dpb_[size_t(best)];
  f.neededForOutput = false;
  if (out) out->push_back(f.decodeIndex);
  if (!f.shortRef && !f.longRef) dpb_.erase(dpb_.begin() + best);
}

void H264DpbModel::outputAll(std::vector<int64_t>* out) {
  for (;;) {
    bool any = false;
    for (const auto& f : dpb_) any |= f.neededForOutput;
    if (!any) break;
    bump(out);
  }
  dpb_.clear();
}

void H264DpbModel::slidingWindow(int maxNumRefFrames) {
  int numShort = 0, numLong = 0;
  for (const auto& f : dpb_) {
    if (f.shortRef) ++numShort;
    if (f.longRef) ++numLong;
  }
  if (numShort + numLong >= std::max(maxNumRefFrames, 1) && numShort > 0) {
    int victim = -1;
    for (size_t i = 0; i < dpb_.size(); ++i)
      if (dpb_[i].shortRef && (victim < 0 || dpb_[i].frameNumWrap < dpb_[size_t(victim)].frameNumWrap)) victim = int(i);
    if (victim >= 0) dpb_[size_t(victim)].shortRef = false;
  }
}

std::vector<int64_t> H264DpbModel::flush() {
  std::vector<int64_t> out;
  outputAll(&out);
  return out;
}

DpbSnapshot H264DpbModel::process(const H264Picture& pic, const H264Sps* sps, int64_t decodeIndex) {
  DpbSnapshot snap;
  snap.decodeIndex = decodeIndex;
  snap.displayIndex = pic.info.displayIndex;
  snap.poc = pic.picOrderCnt;
  snap.type = pic.info.type;
  std::vector<int64_t>& outputs = snap.outputDecodeIndices;
  if (!sps || pic.slices.empty()) {
    snap.partial = true;
    snap.note = "SPS or slice header not available";
    return snap;
  }
  const H264SliceHeader& sh0 = pic.slices.front();
  const int maxFrameNum = sps->maxFrameNum();
  const int dpbSize = dpbFrames(*sps);
  const int maxReorder = (sps->vuiPresent && sps->vui.bitstreamRestriction) ? sps->vui.maxNumReorderFrames : -1;
  snap.dpbCapacity = dpbSize;
  snap.maxNumReorder = maxReorder;
  const bool field = sh0.fieldPic;
  const int frameNum = int(pic.frameNum);
  const bool isRef = pic.nalRefIdc != 0;
  if (field) {
    snap.partial = true;
    snap.note = "field picture: lists derived for the first field, frame based marking";
  }

  // ---- IDR / gaps in frame_num
  if (pic.idr) {
    if (sh0.decRefPicMarking.noOutputOfPriorPics) {
      dpb_.clear();
    } else {
      for (auto& f : dpb_) f.shortRef = f.longRef = false;
      outputAll(&outputs);
    }
    maxLongTermFrameIdx_ = -1;
    havePrevRef_ = false;
  } else if (havePrevRef_ && sps->gapsInFrameNumValueAllowed && frameNum != prevRefFrameNum_ &&
             frameNum != (prevRefFrameNum_ + 1) % maxFrameNum) {
    int unused = (prevRefFrameNum_ + 1) % maxFrameNum;
    for (int guard = 0; unused != frameNum && guard < maxFrameNum && guard < 64; ++guard) {
      for (auto& f : dpb_)
        if (f.shortRef) f.frameNumWrap = f.frameNum > unused ? f.frameNum - maxFrameNum : f.frameNum;
      slidingWindow(sps->maxNumRefFrames);
      dpb_.erase(std::remove_if(dpb_.begin(), dpb_.end(),
                                [](const Frame& f) { return !f.neededForOutput && !f.shortRef && !f.longRef; }),
                 dpb_.end());
      while (int(dpb_.size()) >= dpbSize) {
        size_t before = dpb_.size();
        bool any = false;
        for (const auto& f : dpb_) any |= f.neededForOutput;
        if (!any) break;
        bump(&outputs);
        if (dpb_.size() == before && !any) break;
      }
      Frame g;
      g.nonExisting = true;
      g.shortRef = true;
      g.frameNum = unused;
      g.frameNumWrap = unused;
      dpb_.push_back(g);
      unused = (unused + 1) % maxFrameNum;
    }
  }

  // ---- FrameNumWrap
  for (auto& f : dpb_)
    if (f.shortRef) f.frameNumWrap = f.frameNum > frameNum ? f.frameNum - maxFrameNum : f.frameNum;

  // ---- reference lists (first P/B slice; B slices preferred for B pictures)
  const H264SliceHeader* ls = nullptr;
  for (const auto& s : pic.slices) {
    int t = s.sliceTypeMod5();
    if (t == 1) {
      ls = &s;
      break;
    }
    if ((t == 0 || t == 3) && !ls) ls = &s;
  }
  std::vector<Ref> lists[2];
  if (ls) {
    const char curParity = field ? (ls->bottomField ? 'B' : 'T') : 0;
    const char oppParity = curParity == 'T' ? 'B' : 'T';
    const int maxPicNum = field ? 2 * maxFrameNum : maxFrameNum;
    const int currPicNum = field ? 2 * frameNum + 1 : frameNum;
    int t = ls->sliceTypeMod5();
    std::vector<int> shortIdx, longIdx;
    for (size_t i = 0; i < dpb_.size(); ++i) {
      if (dpb_[i].shortRef) shortIdx.push_back(int(i));
      else if (dpb_[i].longRef) longIdx.push_back(int(i));
    }
    std::sort(longIdx.begin(), longIdx.end(),
              [&](int a, int b) { return dpb_[size_t(a)].longTermFrameIdx < dpb_[size_t(b)].longTermFrameIdx; });
    auto toFrameRefs = [&](const std::vector<int>& idxs, bool lt) {
      std::vector<Ref> v;
      for (int i : idxs) {
        Ref r;
        r.frame = i;
        r.longTerm = lt;
        r.picNum = lt ? dpb_[size_t(i)].longTermFrameIdx : dpb_[size_t(i)].frameNumWrap;
        v.push_back(r);
      }
      return v;
    };
    // 8.2.4.2.5 alternation of parities for field decoding
    auto alternate = [&](const std::vector<int>& frames, bool lt) {
      std::vector<Ref> v;
      size_t s = 0, o = 0;
      bool same = true;
      while (s < frames.size() || o < frames.size()) {
        bool takeSame = (same && s < frames.size()) || o >= frames.size();
        int fi = takeSame ? frames[s++] : frames[o++];
        Ref r;
        r.frame = fi;
        r.longTerm = lt;
        r.parity = takeSame ? curParity : oppParity;
        int base = lt ? dpb_[size_t(fi)].longTermFrameIdx : dpb_[size_t(fi)].frameNumWrap;
        r.picNum = 2 * base + (takeSame ? 1 : 0);
        v.push_back(r);
        same = !takeSame;
      }
      return v;
    };
    std::vector<int> init0, init1;
    if (t == 0 || t == 3) {
      std::vector<int> st = shortIdx;
      std::sort(st.begin(), st.end(),
                [&](int a, int b) { return dpb_[size_t(a)].frameNumWrap > dpb_[size_t(b)].frameNumWrap; });
      init0 = st;
    } else {
      std::vector<int> before, after;
      for (int i : shortIdx) {
        if (dpb_[size_t(i)].nonExisting) continue;
        if (dpb_[size_t(i)].poc <= pic.picOrderCnt) before.push_back(i);
        else after.push_back(i);
      }
      std::sort(before.begin(), before.end(), [&](int a, int b) { return dpb_[size_t(a)].poc > dpb_[size_t(b)].poc; });
      std::sort(after.begin(), after.end(), [&](int a, int b) { return dpb_[size_t(a)].poc < dpb_[size_t(b)].poc; });
      init0 = before;
      init0.insert(init0.end(), after.begin(), after.end());
      init1 = after;
      init1.insert(init1.end(), before.begin(), before.end());
    }
    for (int l = 0; l < (t == 1 ? 2 : 1); ++l) {
      const std::vector<int>& st = l == 0 ? init0 : init1;
      std::vector<Ref> v = field ? alternate(st, false) : toFrameRefs(st, false);
      std::vector<Ref> lv = field ? alternate(longIdx, true) : toFrameRefs(longIdx, true);
      v.insert(v.end(), lv.begin(), lv.end());
      lists[l] = v;
    }
    if (t == 1 && lists[1].size() > 1 && lists[0].size() == lists[1].size()) {
      bool equal = true;
      for (size_t i = 0; i < lists[0].size(); ++i)
        equal &= lists[0][i].frame == lists[1][i].frame && lists[0][i].parity == lists[1][i].parity;
      if (equal) std::swap(lists[1][0], lists[1][1]);
    }
    // truncate / pad, then modification (8.2.4.3)
    int numActive[2] = {ls->numRefIdxL0Active, t == 1 ? ls->numRefIdxL1Active : 0};
    snap.numRefIdxActive[0] = numActive[0];
    snap.numRefIdxActive[1] = numActive[1];
    // candidate pictures for modification
    auto findShort = [&](int picNum) -> Ref {
      for (size_t i = 0; i < dpb_.size(); ++i) {
        if (!dpb_[i].shortRef) continue;
        int fnw = dpb_[i].frameNumWrap;
        if (!field) {
          if (fnw == picNum) return Ref{int(i), 0, false, picNum};
        } else if (floorDiv2(picNum) == fnw) {
          bool same = (picNum - 2 * fnw) == 1;
          return Ref{int(i), same ? curParity : oppParity, false, picNum};
        }
      }
      return Ref{-1, 0, false, picNum};
    };
    auto findLong = [&](int ltNum) -> Ref {
      for (size_t i = 0; i < dpb_.size(); ++i) {
        if (!dpb_[i].longRef) continue;
        int idx = dpb_[i].longTermFrameIdx;
        if (!field) {
          if (idx == ltNum) return Ref{int(i), 0, true, ltNum};
        } else if (floorDiv2(ltNum) == idx) {
          bool same = (ltNum - 2 * idx) == 1;
          return Ref{int(i), same ? curParity : oppParity, true, ltNum};
        }
      }
      return Ref{-1, 0, true, ltNum};
    };
    for (int l = 0; l < 2; ++l) {
      int n = numActive[l];
      if (n <= 0) {
        lists[l].clear();
        continue;
      }
      std::vector<Ref>& v = lists[l];
      v.resize(size_t(n));  // pads with "no reference picture" (frame = -1)
      const std::vector<H264RefPicListModification>& mods = l == 0 ? ls->rplmL0 : ls->rplmL1;
      bool flag = l == 0 ? ls->refPicListModificationL0 : ls->refPicListModificationL1;
      if (!flag) continue;
      int picNumPred = currPicNum;
      int refIdx = 0;
      for (const auto& m : mods) {
        if (m.modificationOfPicNumsIdc == 3) break;
        if (refIdx >= n) break;
        Ref target;
        if (m.modificationOfPicNumsIdc == 0 || m.modificationOfPicNumsIdc == 1) {
          int abs = int(m.value) + 1;
          int noWrap;
          if (m.modificationOfPicNumsIdc == 0) {
            noWrap = picNumPred - abs;
            if (noWrap < 0) noWrap += maxPicNum;
          } else {
            noWrap = picNumPred + abs;
            if (noWrap >= maxPicNum) noWrap -= maxPicNum;
          }
          picNumPred = noWrap;
          int picNum = noWrap > currPicNum ? noWrap - maxPicNum : noWrap;
          target = findShort(picNum);
        } else if (m.modificationOfPicNumsIdc == 2) {
          target = findLong(int(m.value));
        } else {
          continue;
        }
        v.insert(v.begin() + refIdx, target);
        ++refIdx;
        size_t nIdx = size_t(refIdx);
        for (size_t c = size_t(refIdx); c < v.size(); ++c) {
          const Ref& r = v[c];
          bool dup = r.frame >= 0 && r.frame == target.frame && r.parity == target.parity && r.longTerm == target.longTerm;
          if (!dup) v[nIdx++] = v[c];
        }
        v.resize(size_t(n));
      }
    }
  }

  // ---- snapshot of the DPB as seen by the current picture
  std::vector<bool> used(dpb_.size(), false);
  for (int l = 0; l < 2; ++l) {
    std::vector<RefListEntry>& out = l == 0 ? snap.refList0 : snap.refList1;
    for (const auto& r : lists[l]) {
      RefListEntry e;
      e.dpbIndex = r.frame;
      e.missing = r.frame < 0;
      e.parity = r.parity;
      e.longTerm = r.longTerm;
      if (r.frame >= 0) {
        const Frame& f = dpb_[size_t(r.frame)];
        e.decodeIndex = f.decodeIndex;
        e.poc = f.poc;
        e.missing = f.nonExisting;
        used[size_t(r.frame)] = true;
      }
      out.push_back(e);
    }
  }
  for (size_t i = 0; i < dpb_.size(); ++i) {
    const Frame& f = dpb_[i];
    DpbEntry e;
    e.decodeIndex = f.decodeIndex;
    e.poc = f.poc;
    e.type = f.type;
    e.frameNum = f.frameNum;
    e.longTermFrameIdx = f.longRef ? f.longTermFrameIdx : -1;
    if (f.shortRef) e.marking |= kDpbShortTerm;
    if (f.longRef) e.marking |= kDpbLongTerm;
    if (f.neededForOutput) e.marking |= kDpbNeededForOutput;
    if (used[i]) e.marking |= kDpbUsedByCurrent;
    if (f.nonExisting) {
      e.marking |= kDpbNonExisting;
      e.label = strf("non-existing frame_num %d", f.frameNum);
    }
    snap.entries.push_back(e);
  }

  // ---- reference marking of the current picture (8.2.5)
  Frame cur;
  cur.decodeIndex = decodeIndex;
  cur.poc = pic.picOrderCnt;
  cur.frameNum = frameNum;
  cur.frameNumWrap = frameNum;
  cur.type = pic.info.type;
  cur.neededForOutput = true;
  bool mmco5 = false;
  if (isRef) {
    const H264DecRefPicMarking& m = sh0.decRefPicMarking;
    if (pic.idr) {
      if (m.longTermReference) {
        cur.longRef = true;
        cur.longTermFrameIdx = 0;
        maxLongTermFrameIdx_ = 0;
      } else {
        cur.shortRef = true;
        maxLongTermFrameIdx_ = -1;
      }
    } else if (m.adaptiveRefPicMarkingMode) {
      const int currPicNum = field ? 2 * frameNum + 1 : frameNum;
      for (const auto& op : m.mmco) {
        switch (op.op) {
          case 1: {
            int picNumX = currPicNum - int(op.differenceOfPicNumsMinus1 + 1);
            int fnw = field ? floorDiv2(picNumX) : picNumX;
            for (auto& f : dpb_)
              if (f.shortRef && f.frameNumWrap == fnw) f.shortRef = false;
            break;
          }
          case 2: {
            int idx = field ? floorDiv2(int(op.longTermPicNum)) : int(op.longTermPicNum);
            for (auto& f : dpb_)
              if (f.longRef && f.longTermFrameIdx == idx) {
                f.longRef = false;
                f.longTermFrameIdx = -1;
              }
            break;
          }
          case 3: {
            int picNumX = currPicNum - int(op.differenceOfPicNumsMinus1 + 1);
            int fnw = field ? floorDiv2(picNumX) : picNumX;
            int lt = int(op.longTermFrameIdx);
            for (auto& f : dpb_)
              if (f.longRef && f.longTermFrameIdx == lt && !(f.shortRef && f.frameNumWrap == fnw)) {
                f.longRef = false;
                f.longTermFrameIdx = -1;
              }
            for (auto& f : dpb_)
              if (f.shortRef && f.frameNumWrap == fnw) {
                f.shortRef = false;
                f.longRef = true;
                f.longTermFrameIdx = lt;
              }
            break;
          }
          case 4: {
            maxLongTermFrameIdx_ = int(op.maxLongTermFrameIdxPlus1) - 1;
            for (auto& f : dpb_)
              if (f.longRef && f.longTermFrameIdx > maxLongTermFrameIdx_) {
                f.longRef = false;
                f.longTermFrameIdx = -1;
              }
            break;
          }
          case 5: {
            for (auto& f : dpb_) {
              f.shortRef = f.longRef = false;
              f.longTermFrameIdx = -1;
            }
            maxLongTermFrameIdx_ = -1;
            mmco5 = true;
            break;
          }
          case 6: {
            int lt = int(op.longTermFrameIdx);
            for (auto& f : dpb_)
              if (f.longRef && f.longTermFrameIdx == lt) {
                f.longRef = false;
                f.longTermFrameIdx = -1;
              }
            cur.longRef = true;
            cur.longTermFrameIdx = lt;
            break;
          }
          default: break;
        }
      }
      if (!cur.longRef) cur.shortRef = true;
    } else {
      slidingWindow(sps->maxNumRefFrames);
      cur.shortRef = true;
    }
    prevRefFrameNum_ = mmco5 ? 0 : frameNum;
    havePrevRef_ = true;
  }
  if (mmco5) {
    // C.4.4: all prior pictures are output, the current picture's POC becomes relative to itself
    outputAll(&outputs);
    cur.poc = 0;
  }

  // ---- storage / output (C.4.5)
  dpb_.erase(std::remove_if(dpb_.begin(), dpb_.end(),
                            [](const Frame& f) { return !f.neededForOutput && !f.shortRef && !f.longRef; }),
             dpb_.end());
  bool store = true;
  for (int guard = 0; int(dpb_.size()) >= dpbSize && guard < 64; ++guard) {
    int minPoc = INT32_MAX;
    bool any = false;
    for (const auto& f : dpb_)
      if (f.neededForOutput) {
        any = true;
        minPoc = std::min(minPoc, f.poc);
      }
    if (!isRef && (!any || cur.poc < minPoc)) {
      outputs.push_back(cur.decodeIndex);  // C.4.5.2: non-reference picture output directly
      store = false;
      break;
    }
    if (!any) break;  // non conforming: DPB full of reference pictures
    bump(&outputs);
  }
  if (store) dpb_.push_back(cur);
  if (maxReorder >= 0) {
    for (int guard = 0; guard < 64; ++guard) {
      int waiting = 0;
      for (const auto& f : dpb_) waiting += f.neededForOutput ? 1 : 0;
      if (waiting <= maxReorder) break;
      bump(&outputs);
    }
  }
  return snap;
}

}  // namespace codec
}  // namespace mats
