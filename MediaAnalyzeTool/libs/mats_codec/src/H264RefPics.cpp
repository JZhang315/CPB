// Minimal H.264 DPB bookkeeping for the block parser: POC, marking, reference picture lists.
#include "H264RefPics.h"

#include <algorithm>
#include <climits>
#include <cstdlib>

namespace mats {
namespace codec {
namespace h264 {

int32_t FrameStore::framePoc() const {
  if (hasField[0] && hasField[1]) return std::min(poc[0], poc[1]);
  if (hasField[0]) return poc[0];
  return poc[1];
}

void Dpb::reset() {
  frames_.clear();
  nextUid_ = 1;
  firstField_ = nullptr;
  maxLongTermFrameIdx_ = -1;
  prevPocMsb_ = prevPocLsb_ = 0;
  prevFrameNumOffset_ = 0;
  prevFrameNum_ = prevRefFrameNum_ = 0;
  havePrev_ = false;
  curPocMsb_ = curFrameNumOffset_ = 0;
}

FrameStore* Dpb::newFrameStore() {
  frames_.push_back(std::unique_ptr<FrameStore>(new FrameStore()));
  FrameStore* fs = frames_.back().get();
  fs->uid = nextUid_++;
  if (nextUid_ > (INT32_MAX >> 3)) nextUid_ = 1;
  return fs;
}

void Dpb::removeUnused(const FrameStore* keep) {
  frames_.erase(std::remove_if(frames_.begin(), frames_.end(),
                               [&](const std::unique_ptr<FrameStore>& f) { return !f->anyRef() && f.get() != keep; }),
                frames_.end());
  // robustness: never let a broken stream grow the DPB without bound
  while (frames_.size() > 40) {
    auto it = std::find_if(frames_.begin(), frames_.end(),
                           [&](const std::unique_ptr<FrameStore>& f) { return f.get() != keep; });
    if (it == frames_.end()) break;
    frames_.erase(it);
  }
}

void Dpb::computeFrameNumWrap(uint32_t frameNum, int maxFrameNum) {
  for (auto& f : frames_) {
    f->frameNumWrap = f->frameNum > frameNum ? int32_t(f->frameNum) - maxFrameNum : int32_t(f->frameNum);
  }
}

void Dpb::slidingWindow(const H264Sps& sps, const FrameStore* cur) {
  int numShort = 0, numLong = 0;
  for (auto& f : frames_) {
    if (f.get() == cur) continue;
    if (f->anyShort()) ++numShort;
    else if (f->anyLong()) ++numLong;
  }
  const int maxRef = std::max(sps.maxNumRefFrames, 1);
  while (numShort > 0 && numShort + numLong >= maxRef) {
    FrameStore* oldest = nullptr;
    for (auto& f : frames_) {
      if (f.get() == cur || !f->anyShort()) continue;
      if (!oldest || f->frameNumWrap < oldest->frameNumWrap) oldest = f.get();
    }
    if (!oldest) break;
    for (int k = 0; k < 2; ++k)
      if (oldest->ref[k] == 1) oldest->ref[k] = 0;
    --numShort;
  }
}

void Dpb::fillFrameGap(const H264SliceHeader& sh, const H264Sps& sps) {
  const uint32_t maxFrameNum = uint32_t(sps.maxFrameNum());
  uint32_t unused = (prevRefFrameNum_ + 1) % maxFrameNum;
  const uint32_t gap = (sh.frameNum + maxFrameNum - unused) % maxFrameNum;
  const uint32_t limit = uint32_t(std::max(sps.maxNumRefFrames, 1)) + 1;
  if (gap > limit) unused = (sh.frameNum + maxFrameNum - limit) % maxFrameNum;
  int guard = 0;
  while (unused != sh.frameNum && guard++ < 64) {
    computeFrameNumWrap(unused, int(maxFrameNum));
    slidingWindow(sps, nullptr);
    FrameStore* fs = newFrameStore();
    fs->frameNum = unused;
    fs->frameNumWrap = int32_t(unused);
    fs->nonExisting = true;
    fs->codedFrame = true;
    fs->hasField[0] = fs->hasField[1] = true;
    fs->ref[0] = fs->ref[1] = 1;
    prevRefFrameNum_ = unused;
    unused = (unused + 1) % maxFrameNum;
    removeUnused(firstField_);
  }
}

FrameStore* Dpb::startPicture(const H264SliceHeader& sh, const H264Sps& sps, int32_t* topPoc, int32_t* bottomPoc,
                              bool* secondField, std::string* err) {
  const bool field = sh.fieldPic;
  const int parity = sh.bottomField ? 1 : 0;
  const bool isRef = sh.nalRefIdc != 0;
  *secondField = false;
  FrameStore* fs = nullptr;
  if (field && firstField_ && firstFieldParity_ != parity && firstField_->frameNum == sh.frameNum &&
      firstFieldRef_ == isRef) {
    fs = firstField_;
    *secondField = true;
  }
  if (!*secondField) {
    firstField_ = nullptr;
    removeUnused(nullptr);
    if (sh.idr) {
      prevRefFrameNum_ = 0;
    } else if (havePrev_ && sh.frameNum != prevRefFrameNum_ &&
               sh.frameNum != (prevRefFrameNum_ + 1) % uint32_t(sps.maxFrameNum())) {
      fillFrameGap(sh, sps);
      if (err && !sps.gapsInFrameNumValueAllowed)
        *err = "frame_num gap (" + std::to_string(sh.frameNum) + ") without gaps_in_frame_num_value_allowed_flag";
    }
    fs = newFrameStore();
    fs->frameNum = sh.frameNum;
    fs->codedFrame = !field;
    fs->mbaff = sh.mbaffFrame;
    fs->motion = std::make_shared<MotionField>();
    fs->motion->init(sps.picWidthInMbs, sps.frameHeightInMbs());
  }
  // POC (8.2.1)
  int32_t top = 0, bottom = 0;
  const int maxFrameNum = sps.maxFrameNum();
  if (sps.picOrderCntType == 0) {
    int32_t prevMsb = sh.idr ? 0 : prevPocMsb_;
    int32_t prevLsb = sh.idr ? 0 : prevPocLsb_;
    const int32_t maxLsb = sps.maxPicOrderCntLsb();
    const int32_t lsb = int32_t(sh.picOrderCntLsb);
    int32_t msb;
    if (lsb < prevLsb && (prevLsb - lsb) >= maxLsb / 2) msb = prevMsb + maxLsb;
    else if (lsb > prevLsb && (lsb - prevLsb) > maxLsb / 2) msb = prevMsb - maxLsb;
    else msb = prevMsb;
    curPocMsb_ = msb;
    if (!field) {
      top = msb + lsb;
      bottom = top + sh.deltaPicOrderCntBottom;
    } else if (!sh.bottomField) {
      top = msb + lsb;
    } else {
      bottom = msb + lsb;
    }
  } else {
    int32_t frameNumOffset;
    if (sh.idr) frameNumOffset = 0;
    else if (prevFrameNum_ > sh.frameNum) frameNumOffset = prevFrameNumOffset_ + maxFrameNum;
    else frameNumOffset = prevFrameNumOffset_;
    curFrameNumOffset_ = frameNumOffset;
    if (sps.picOrderCntType == 1) {
      const int n = int(sps.offsetForRefFrame.size());
      int32_t absFrameNum = n != 0 ? frameNumOffset + int32_t(sh.frameNum) : 0;
      if (!isRef && absFrameNum > 0) --absFrameNum;
      int32_t expected = 0;
      if (absFrameNum > 0) {
        int32_t deltaPerCycle = 0;
        for (int v : sps.offsetForRefFrame) deltaPerCycle += v;
        const int32_t cycleCnt = (absFrameNum - 1) / n;
        const int32_t inCycle = (absFrameNum - 1) % n;
        expected = cycleCnt * deltaPerCycle;
        for (int i = 0; i <= inCycle; ++i) expected += sps.offsetForRefFrame[size_t(i)];
      }
      if (!isRef) expected += sps.offsetForNonRefPic;
      if (!field) {
        top = expected + sh.deltaPicOrderCnt[0];
        bottom = top + sps.offsetForTopToBottomField + sh.deltaPicOrderCnt[1];
      } else if (!sh.bottomField) {
        top = expected + sh.deltaPicOrderCnt[0];
      } else {
        bottom = expected + sps.offsetForTopToBottomField + sh.deltaPicOrderCnt[0];
      }
    } else {
      int32_t temp;
      if (sh.idr) temp = 0;
      else if (!isRef) temp = 2 * (frameNumOffset + int32_t(sh.frameNum)) - 1;
      else temp = 2 * (frameNumOffset + int32_t(sh.frameNum));
      top = bottom = temp;
    }
  }
  if (!field) {
    fs->poc[0] = top;
    fs->poc[1] = bottom;
    fs->hasField[0] = fs->hasField[1] = true;
  } else {
    fs->poc[parity] = parity ? bottom : top;
    fs->hasField[parity] = true;
  }
  *topPoc = field ? (parity ? fs->poc[0] : top) : top;
  *bottomPoc = field ? (parity ? bottom : fs->poc[1]) : bottom;
  if (field && !*secondField) {
    firstField_ = fs;
    firstFieldParity_ = parity;
    firstFieldRef_ = isRef;
    fs->firstFieldOnly = true;
  } else {
    fs->firstFieldOnly = false;
    if (*secondField) firstField_ = nullptr;
  }
  return fs;
}

namespace {

RefPic makeRef(FrameStore* fs, int structure) {
  RefPic r;
  r.fs = fs;
  r.structure = uint8_t(structure);
  if (structure == 3) {
    r.poc = fs->framePoc();
    r.longTerm = fs->frameLong();
  } else {
    r.poc = fs->poc[structure - 1];
    r.longTerm = fs->ref[structure - 1] == 2;
  }
  return r;
}

// 8.2.4.2.5: alternate fields starting with the parity of the current field.
void alternateFields(const std::vector<FrameStore*>& frames, int parity, uint8_t want, std::vector<RefPic>* out) {
  const size_t n = frames.size();
  size_t i = 0, j = 0;
  const int same = parity, opp = 1 - parity;
  while (i < n || j < n) {
    while (i < n && !(frames[i]->ref[same] == want && frames[i]->hasField[same])) ++i;
    if (i < n) out->push_back(makeRef(frames[i++], same + 1));
    while (j < n && !(frames[j]->ref[opp] == want && frames[j]->hasField[opp])) ++j;
    if (j < n) out->push_back(makeRef(frames[j++], opp + 1));
  }
}

int32_t shortTermEntryPoc(const FrameStore* f) {
  // POC of a reference entry when decoding fields: fields marked as short-term reference only
  const bool t = f->ref[0] == 1 && f->hasField[0];
  const bool b = f->ref[1] == 1 && f->hasField[1];
  if (t && b) return std::min(f->poc[0], f->poc[1]);
  if (t) return f->poc[0];
  return f->poc[1];
}

int scaleFactor(int32_t curPoc, const RefPic& r0, const RefPic& r1) {
  if (!r0.fs || !r1.fs) return 256;
  const int td = std::min(127, std::max(-128, r1.poc - r0.poc));
  if (td == 0 || r0.longTerm) return 256;
  const int tb = std::min(127, std::max(-128, curPoc - r0.poc));
  const int tx = (16384 + std::abs(td / 2)) / td;
  return std::min(1023, std::max(-1024, (tb * tx + 32) >> 6));
}

}  // namespace

bool Dpb::buildLists(const H264SliceHeader& sh, const H264Sps& sps, const PictureState& pic, SliceSetup* setup,
                     std::string* err) {
  for (int l = 0; l < 2; ++l) {
    setup->listSize[l] = 0;
    for (int i = 0; i < kMaxRefIdx; ++i) setup->list[l][i] = RefPic();
    for (int p = 0; p < 2; ++p)
      for (int i = 0; i < 2 * kMaxRefIdx; ++i) setup->fieldList[p][l][i] = RefPic();
  }
  for (int i = 0; i < kMaxRefIdx; ++i) setup->dsf[i] = 256;
  for (int p = 0; p < 2; ++p)
    for (int i = 0; i < 2 * kMaxRefIdx; ++i) setup->dsfField[p][i] = 256;
  setup->colParity = 0;
  setup->colFieldOff = 0;
  const int t = sh.sliceTypeMod5();
  if (t == 2 || t == 4) return true;
  const bool isB = t == 1;
  const int maxFrameNum = sps.maxFrameNum();
  computeFrameNumWrap(sh.frameNum, maxFrameNum);
  const bool field = pic.field;
  const int parity = pic.bottom ? 1 : 0;
  const int32_t curPoc = pic.poc;
  const FrameStore* cur = pic.cur;
  std::vector<RefPic> init[2];

  std::vector<FrameStore*> shortFrames, longFrames;
  for (auto& f : frames_) {
    if (!field) {
      if (f.get() == cur) continue;
      if (f->frameShort() && f->hasField[0] && f->hasField[1]) shortFrames.push_back(f.get());
      else if (f->frameLong()) longFrames.push_back(f.get());
    } else {
      if (f->anyShort()) shortFrames.push_back(f.get());
      if (f->anyLong()) longFrames.push_back(f.get());
    }
  }
  std::sort(longFrames.begin(), longFrames.end(),
            [](const FrameStore* a, const FrameStore* b) { return a->longTermFrameIdx < b->longTermFrameIdx; });
  if (!isB) {
    std::sort(shortFrames.begin(), shortFrames.end(),
              [](const FrameStore* a, const FrameStore* b) { return a->frameNumWrap > b->frameNumWrap; });
    if (!field) {
      for (FrameStore* f : shortFrames) init[0].push_back(makeRef(f, 3));
      for (FrameStore* f : longFrames) init[0].push_back(makeRef(f, 3));
    } else {
      alternateFields(shortFrames, parity, 1, &init[0]);
      alternateFields(longFrames, parity, 2, &init[0]);
    }
  } else {
    auto entryPoc = [&](const FrameStore* f) { return field ? shortTermEntryPoc(f) : f->framePoc(); };
    std::vector<FrameStore*> before, after;
    for (FrameStore* f : shortFrames) {
      if (field ? entryPoc(f) <= curPoc : entryPoc(f) < curPoc) before.push_back(f);
      else after.push_back(f);
    }
    std::sort(before.begin(), before.end(),
              [&](const FrameStore* a, const FrameStore* b) { return entryPoc(a) > entryPoc(b); });
    std::sort(after.begin(), after.end(),
              [&](const FrameStore* a, const FrameStore* b) { return entryPoc(a) < entryPoc(b); });
    std::vector<FrameStore*> l0 = before, l1 = after;
    l0.insert(l0.end(), after.begin(), after.end());
    l1.insert(l1.end(), before.begin(), before.end());
    if (!field) {
      for (FrameStore* f : l0) init[0].push_back(makeRef(f, 3));
      for (FrameStore* f : l1) init[1].push_back(makeRef(f, 3));
      for (FrameStore* f : longFrames) {
        init[0].push_back(makeRef(f, 3));
        init[1].push_back(makeRef(f, 3));
      }
    } else {
      alternateFields(l0, parity, 1, &init[0]);
      alternateFields(l1, parity, 1, &init[1]);
      alternateFields(longFrames, parity, 2, &init[0]);
      alternateFields(longFrames, parity, 2, &init[1]);
    }
    if (init[1].size() > 1 && init[0].size() == init[1].size()) {
      bool same = true;
      for (size_t i = 0; i < init[0].size() && same; ++i) same = init[0][i].id() == init[1][i].id();
      if (same) std::swap(init[1][0], init[1][1]);
    }
  }

  bool ok = true;
  const int numLists = isB ? 2 : 1;
  const int currPicNum = field ? 2 * int(sh.frameNum) + 1 : int(sh.frameNum);
  const int maxPicNum = field ? 2 * maxFrameNum : maxFrameNum;
  auto picNumOf = [&](const RefPic& r) -> int {
    if (!r.fs || r.longTerm) return INT_MIN;
    if (!field) return r.fs->frameNumWrap;
    return 2 * r.fs->frameNumWrap + ((r.structure - 1) == parity ? 1 : 0);
  };
  auto longPicNumOf = [&](const RefPic& r) -> int {
    if (!r.fs || !r.longTerm) return INT_MIN;
    if (!field) return r.fs->longTermFrameIdx;
    return 2 * r.fs->longTermFrameIdx + ((r.structure - 1) == parity ? 1 : 0);
  };
  for (int l = 0; l < numLists; ++l) {
    const int n = std::min(l == 0 ? sh.numRefIdxL0Active : sh.numRefIdxL1Active, kMaxRefIdx);
    setup->listSize[l] = n;
    std::vector<RefPic> tmp(size_t(n) + 1);
    for (int i = 0; i < n && i < int(init[l].size()); ++i) tmp[size_t(i)] = init[l][size_t(i)];
    const auto& mods = l == 0 ? sh.rplmL0 : sh.rplmL1;
    int pred = currPicNum;
    int refIdx = 0;
    for (const H264RefPicListModification& m : mods) {
      if (refIdx > n) break;
      RefPic found;
      bool isLong = false;
      int target = 0;
      if (m.modificationOfPicNumsIdc == 0 || m.modificationOfPicNumsIdc == 1) {
        const int absDiff = int(m.value) + 1;
        int noWrap;
        if (m.modificationOfPicNumsIdc == 0) {
          noWrap = pred - absDiff;
          if (noWrap < 0) noWrap += maxPicNum;
        } else {
          noWrap = pred + absDiff;
          if (noWrap >= maxPicNum) noWrap -= maxPicNum;
        }
        pred = noWrap;
        target = noWrap > currPicNum ? noWrap - maxPicNum : noWrap;
        for (auto& f : frames_) {
          if (!field) {
            if (f->frameShort() && f->frameNumWrap == target) found = makeRef(f.get(), 3);
          } else {
            for (int p = 0; p < 2; ++p) {
              if (f->ref[p] != 1 || !f->hasField[p]) continue;
              const int pn = 2 * f->frameNumWrap + (p == parity ? 1 : 0);
              if (pn == target) found = makeRef(f.get(), p + 1);
            }
          }
          if (found.fs) break;
        }
      } else if (m.modificationOfPicNumsIdc == 2) {
        isLong = true;
        target = int(m.value);
        for (auto& f : frames_) {
          if (!field) {
            if (f->frameLong() && f->longTermFrameIdx == target) found = makeRef(f.get(), 3);
          } else {
            for (int p = 0; p < 2; ++p) {
              if (f->ref[p] != 2 || !f->hasField[p]) continue;
              const int pn = 2 * f->longTermFrameIdx + (p == parity ? 1 : 0);
              if (pn == target) found = makeRef(f.get(), p + 1);
            }
          }
          if (found.fs) break;
        }
      } else {
        continue;   // MVC view modifications (4, 5) are not supported
      }
      if (!found.fs) {
        ok = false;
        if (err) *err = "ref_pic_list_modification: missing reference picture";
      }
      for (int c = n; c > refIdx; --c) tmp[size_t(c)] = tmp[size_t(c - 1)];
      tmp[size_t(refIdx++)] = found;
      int nIdx = refIdx;
      for (int c = refIdx; c <= n; ++c) {
        const int v = isLong ? longPicNumOf(tmp[size_t(c)]) : picNumOf(tmp[size_t(c)]);
        if (v != target || !tmp[size_t(c)].fs) tmp[size_t(nIdx++)] = tmp[size_t(c)];
      }
    }
    for (int i = 0; i < n; ++i) setup->list[l][i] = tmp[size_t(i)];
    for (int i = 0; i < n; ++i) {
      if (!setup->list[l][i].fs) {
        ok = false;
        if (err && err->empty()) *err = "reference picture list shorter than num_ref_idx_active";
        break;
      }
    }
  }
  // MBAFF field macroblock lists
  if (pic.mbaff) {
    for (int l = 0; l < numLists; ++l) {
      for (int i = 0; i < setup->listSize[l]; ++i) {
        const RefPic& fr = setup->list[l][i];
        for (int p = 0; p < 2; ++p) {
          if (!fr.fs) continue;
          setup->fieldList[p][l][2 * i] = makeRef(fr.fs, p + 1);
          setup->fieldList[p][l][2 * i + 1] = makeRef(fr.fs, (1 - p) + 1);
          setup->fieldList[p][l][2 * i].longTerm = fr.longTerm;
          setup->fieldList[p][l][2 * i + 1].longTerm = fr.longTerm;
        }
      }
    }
  }
  // temporal direct / co-located parameters
  if (isB) {
    const RefPic& r1 = setup->list[1][0];
    for (int i = 0; i < setup->listSize[0]; ++i) setup->dsf[i] = scaleFactor(curPoc, setup->list[0][i], r1);
    if (pic.mbaff && r1.fs) {
      for (int p = 0; p < 2; ++p) {
        const int32_t fieldPoc = p ? pic.bottomPoc : pic.topPoc;
        RefPic f1 = makeRef(r1.fs, p + 1);
        for (int i = 0; i < 2 * setup->listSize[0]; ++i)
          setup->dsfField[p][i] = scaleFactor(fieldPoc, setup->fieldList[p][0][i], f1);
      }
    }
    if (r1.fs) {
      if (!field) {
        const int64_t dt = std::llabs(int64_t(r1.fs->poc[0]) - curPoc);
        const int64_t db = std::llabs(int64_t(r1.fs->poc[1]) - curPoc);
        setup->colParity = dt >= db ? 1 : 0;
      } else if (r1.structure != 3 && (r1.structure - 1) != parity && !r1.fs->mbaff) {
        setup->colFieldOff = r1.structure == 2 ? 1 : -1;
      }
    }
  }
  return ok;
}

void Dpb::applyMmco(const H264SliceHeader& sh, const H264Sps& sps, const PictureState& pic, bool* currentLongTerm) {
  const bool field = pic.field;
  const int parity = pic.bottom ? 1 : 0;
  const int maxFrameNum = sps.maxFrameNum();
  const int currPicNum = field ? 2 * int(sh.frameNum) + 1 : int(sh.frameNum);
  FrameStore* cur = pic.cur;
  computeFrameNumWrap(sh.frameNum, maxFrameNum);
  auto unmarkShortPicNum = [&](int picNumX, uint8_t newRef) -> FrameStore* {
    for (auto& f : frames_) {
      if (!field) {
        if (f.get() != cur && f->frameShort() && f->frameNumWrap == picNumX) {
          f->ref[0] = f->ref[1] = newRef;
          return f.get();
        }
      } else {
        for (int p = 0; p < 2; ++p) {
          if (f->ref[p] != 1) continue;
          if (f.get() == cur && p == parity) continue;
          if (2 * f->frameNumWrap + (p == parity ? 1 : 0) == picNumX) {
            f->ref[p] = newRef;
            return f.get();
          }
        }
      }
    }
    return nullptr;
  };
  for (const H264Mmco& m : sh.decRefPicMarking.mmco) {
    switch (m.op) {
      case 1:
        unmarkShortPicNum(currPicNum - int(m.differenceOfPicNumsMinus1 + 1), 0);
        break;
      case 2:
        for (auto& f : frames_) {
          if (!field) {
            if (f->frameLong() && f->longTermFrameIdx == int(m.longTermPicNum)) f->ref[0] = f->ref[1] = 0;
          } else {
            for (int p = 0; p < 2; ++p)
              if (f->ref[p] == 2 && 2 * f->longTermFrameIdx + (p == parity ? 1 : 0) == int(m.longTermPicNum))
                f->ref[p] = 0;
          }
        }
        break;
      case 3: {
        const int picNumX = currPicNum - int(m.differenceOfPicNumsMinus1 + 1);
        // find the target first (to keep its sibling field)
        FrameStore* target = nullptr;
        for (auto& f : frames_) {
          if (!field) {
            if (f->frameShort() && f->frameNumWrap == picNumX) target = f.get();
          } else {
            for (int p = 0; p < 2; ++p)
              if (f->ref[p] == 1 && 2 * f->frameNumWrap + (p == parity ? 1 : 0) == picNumX) target = f.get();
          }
        }
        for (auto& f : frames_) {
          if (f.get() == target) continue;
          if (f->anyLong() && f->longTermFrameIdx == int(m.longTermFrameIdx)) {
            for (int p = 0; p < 2; ++p)
              if (f->ref[p] == 2) f->ref[p] = 0;
          }
        }
        if (target && target->anyLong() && target->longTermFrameIdx != int(m.longTermFrameIdx)) {
          for (int p = 0; p < 2; ++p)
            if (target->ref[p] == 2) target->ref[p] = 0;
        }
        FrameStore* f = unmarkShortPicNum(picNumX, 2);
        if (f) f->longTermFrameIdx = int(m.longTermFrameIdx);
        break;
      }
      case 4:
        maxLongTermFrameIdx_ = int(m.maxLongTermFrameIdxPlus1) - 1;
        for (auto& f : frames_) {
          if (f->anyLong() && f->longTermFrameIdx > maxLongTermFrameIdx_) {
            for (int p = 0; p < 2; ++p)
              if (f->ref[p] == 2) f->ref[p] = 0;
          }
        }
        break;
      case 5:
        for (auto& f : frames_) {
          if (f.get() == cur) continue;
          f->ref[0] = f->ref[1] = 0;
        }
        if (cur && field) cur->ref[1 - parity] = 0;
        maxLongTermFrameIdx_ = -1;
        break;
      case 6:
        for (auto& f : frames_) {
          if (f.get() == cur) continue;
          if (f->anyLong() && f->longTermFrameIdx == int(m.longTermFrameIdx)) {
            for (int p = 0; p < 2; ++p)
              if (f->ref[p] == 2) f->ref[p] = 0;
          }
        }
        if (cur) {
          if (field && cur->ref[1 - parity] == 2 && cur->longTermFrameIdx != int(m.longTermFrameIdx))
            cur->ref[1 - parity] = 0;
          cur->longTermFrameIdx = int(m.longTermFrameIdx);
        }
        *currentLongTerm = true;
        break;
      default:
        break;
    }
  }
}

void Dpb::finishPicture(const H264SliceHeader& sh, const H264Sps& sps, const PictureState& pic) {
  FrameStore* fs = pic.cur;
  if (!fs) return;
  const bool field = pic.field;
  const int parity = pic.bottom ? 1 : 0;
  const bool isRef = sh.nalRefIdc != 0;
  bool mmco5 = false;
  if (isRef) {
    bool curLong = false;
    if (sh.idr) {
      for (auto& f : frames_)
        if (f.get() != fs) f->ref[0] = f->ref[1] = 0;
      if (sh.decRefPicMarking.longTermReference) {
        curLong = true;
        fs->longTermFrameIdx = 0;
        maxLongTermFrameIdx_ = 0;
      } else {
        maxLongTermFrameIdx_ = -1;
      }
    } else {
      computeFrameNumWrap(sh.frameNum, sps.maxFrameNum());
      if (sh.decRefPicMarking.adaptiveRefPicMarkingMode) {
        applyMmco(sh, sps, pic, &curLong);
        mmco5 = sh.decRefPicMarking.hasMmco5();
      } else {
        const bool secondOfShortPair = field && fs->ref[1 - parity] == 1;
        if (!secondOfShortPair) slidingWindow(sps, fs);
      }
    }
    const uint8_t mark = curLong ? 2 : 1;
    if (field) fs->ref[parity] = mark;
    else fs->ref[0] = fs->ref[1] = mark;
    if (mmco5) {
      if (!field) {
        const int32_t temp = std::min(fs->poc[0], fs->poc[1]);
        fs->poc[0] -= temp;
        fs->poc[1] -= temp;
      } else {
        fs->poc[parity] = 0;
      }
      fs->frameNum = 0;
    }
    if (sps.picOrderCntType == 0) {
      if (mmco5) {
        prevPocMsb_ = 0;
        prevPocLsb_ = (field && parity == 1) ? 0 : fs->poc[0];
      } else {
        prevPocMsb_ = curPocMsb_;
        prevPocLsb_ = int32_t(sh.picOrderCntLsb);
      }
    }
    prevRefFrameNum_ = mmco5 ? 0 : sh.frameNum;
  }
  prevFrameNumOffset_ = mmco5 ? 0 : curFrameNumOffset_;
  prevFrameNum_ = mmco5 ? 0 : sh.frameNum;
  havePrev_ = true;
  removeUnused(firstField_);
}

}  // namespace h264
}  // namespace codec
}  // namespace mats
