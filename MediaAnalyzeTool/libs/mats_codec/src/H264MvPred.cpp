// H.264 motion vector prediction (8.4.1.3), P_Skip (8.4.1.1), spatial / temporal direct (8.4.1.2) and intra
// 4x4 / 8x8 prediction mode derivation (8.3.1.1 / 8.3.2.1).
#include <algorithm>
#include <cstdlib>

#include "H264SliceData.h"

namespace mats {
namespace codec {
namespace h264 {

namespace {
inline int median3(int a, int b, int c) { return std::max(std::min(a, b), std::min(std::max(a, b), c)); }
inline int16_t wrap16(int v) { return int16_t(uint16_t(uint32_t(v) & 0xFFFFu)); }
inline int b8Of(int blk) { return ((blk >> 3) << 1) | ((blk & 3) >> 1); }
inline int minPositive(int x, int y) { return (x >= 0 && y >= 0) ? std::min(x, y) : std::max(x, y); }
}  // namespace

NbMotion SliceDecoder::nbMotion(int list, int xN, int yN) const {
  NbMotion r;
  const MbState* m = nullptr;
  int xW = 0, yW = 0;
  if (xN >= 0 && xN < 16 && yN >= 0 && yN < 16) {
    const int blk = (yN >> 2) * 4 + (xN >> 2);
    if (!(doneMask_[list] & (1u << blk))) return r;
    r.avail = true;
    r.ref = cur_->ref[list][b8Of(blk)];
    if (r.ref >= 0) {
      r.mv[0] = cur_->mv[list][blk][0];
      r.mv[1] = cur_->mv[list][blk][1];
    }
    return r;
  }
  if (xN < 0 && yN >= 0 && yN < 16) {
    if (leftL_[yN].mb < 0) return r;
    m = &pic_->mb[size_t(leftL_[yN].mb)];
    xW = 15;
    yW = leftL_[yN].y;
  } else if (yN < 0 && xN >= 0 && xN < 16) {
    if (topL_.mb < 0) return r;
    m = &pic_->mb[size_t(topL_.mb)];
    xW = xN;
    yW = topL_.y;
  } else if (xN < 0 && yN < 0) {
    if (diagD_.mb < 0) return r;
    m = &pic_->mb[size_t(diagD_.mb)];
    xW = 15;
    yW = diagD_.y;
  } else if (xN >= 16 && yN < 0) {
    if (diagC_.mb < 0) return r;
    m = &pic_->mb[size_t(diagC_.mb)];
    xW = xN - 16;
    yW = diagC_.y;
  } else {
    return r;
  }
  r.avail = true;
  if (m->has(MbState::kIntra)) return r;
  const int blk = (yW >> 2) * 4 + (xW >> 2);
  r.ref = m->ref[list][b8Of(blk)];
  if (r.ref < 0) {
    r.ref = -1;
    return r;
  }
  r.mv[0] = m->mv[list][blk][0];
  r.mv[1] = m->mv[list][blk][1];
  if (pic_->mbaff) {
    const bool nf = m->has(MbState::kField);
    if (curField_ && !nf) {
      r.mv[1] = int16_t(r.mv[1] / 2);
      r.ref *= 2;
    } else if (!curField_ && nf) {
      r.mv[1] = wrap16(r.mv[1] * 2);
      r.ref >>= 1;
    }
  }
  return r;
}

void SliceDecoder::predictMv(int list, int x, int y, int w, int h, int ref, int shape, int16_t mvp[2]) const {
  (void)h;
  NbMotion a = nbMotion(list, x - 1, y);
  NbMotion b = nbMotion(list, x, y - 1);
  NbMotion c = nbMotion(list, x + w, y - 1);
  if (!c.avail) c = nbMotion(list, x - 1, y - 1);
  // directional prediction of 16x8 / 8x16 partitions
  if (shape == 1 && b.ref == ref) {
    mvp[0] = b.mv[0];
    mvp[1] = b.mv[1];
    return;
  }
  if (shape == 2 && a.ref == ref) {
    mvp[0] = a.mv[0];
    mvp[1] = a.mv[1];
    return;
  }
  if (shape == 3 && a.ref == ref) {
    mvp[0] = a.mv[0];
    mvp[1] = a.mv[1];
    return;
  }
  if (shape == 4 && c.ref == ref) {
    mvp[0] = c.mv[0];
    mvp[1] = c.mv[1];
    return;
  }
  // median (8.4.1.3.1)
  if (!b.avail && !c.avail && a.avail) {
    b = a;
    c = a;
  }
  const int matches = (a.ref == ref ? 1 : 0) + (b.ref == ref ? 1 : 0) + (c.ref == ref ? 1 : 0);
  if (matches == 1) {
    const NbMotion& s = a.ref == ref ? a : (b.ref == ref ? b : c);
    mvp[0] = s.mv[0];
    mvp[1] = s.mv[1];
    return;
  }
  mvp[0] = int16_t(median3(a.mv[0], b.mv[0], c.mv[0]));
  mvp[1] = int16_t(median3(a.mv[1], b.mv[1], c.mv[1]));
}

void SliceDecoder::predictPSkip(int16_t mv[2]) {
  const NbMotion a = nbMotion(0, -1, 0);
  const NbMotion b = nbMotion(0, 0, -1);
  mv[0] = mv[1] = 0;
  if (!a.avail || !b.avail) return;
  if (a.ref == 0 && a.mv[0] == 0 && a.mv[1] == 0) return;
  if (b.ref == 0 && b.mv[0] == 0 && b.mv[1] == 0) return;
  predictMv(0, 0, 0, 16, 16, 0, 0, mv);
}

bool SliceDecoder::predictDirect(int mask) {
  if (sh_->directSpatialMvPred) return directSpatial(mask);
  return directTemporal(mask);
}

SliceDecoder::ColBlock SliceDecoder::colocated(int x4, int y4) const {
  ColBlock cb;
  const RefPic& l1 = setup_->list[1][0];
  if (!l1.fs || !l1.fs->motion) return cb;
  MotionField& col = *l1.fs->motion;
  const MotionMb* same = col.at(mbX_, storageRow_);
  if (!same) return cb;
  const bool curIsField = pic_->field || curField_;
  const int x8 = x4 >> 1;
  if (same->flags & MotionMb::kField) {
    if (!curIsField) {
      // frame MB, field co-located: field of the pair selected by POC distance
      const int row = (storageRow_ & ~1) + setup_->colParity;
      cb.mb = col.at(mbX_, row);
      const int y8 = y4 >> 1;
      cb.blk8 = x8 + 2 * (storageRow_ & 1);
      cb.blk4 = (2 * (storageRow_ & 1) + y8) * 4 + x4;
      cb.vertScale = 2;
    } else {
      cb.mb = col.at(mbX_, storageRow_ + setup_->colFieldOff);
      cb.blk8 = x8 + 2 * (y4 >> 1);
      cb.blk4 = y4 * 4 + x4;
      cb.vertScale = 0;
    }
  } else {
    if (curIsField) {
      // field MB, frame co-located: top / bottom frame MB of the pair
      const int y8 = y4 >> 1;
      cb.mb = col.at(mbX_, (storageRow_ & ~1) + y8);
      cb.blk8 = x8 + 2 * y8;
      cb.blk4 = (2 * y8) * 4 + x4;
      cb.vertScale = 1;
    } else {
      cb.mb = same;
      cb.blk8 = x8 + 2 * (y4 >> 1);
      cb.blk4 = y4 * 4 + x4;
      cb.vertScale = 0;
    }
  }
  if (cb.mb && !(cb.mb->flags & MotionMb::kDecoded)) cb.mb = nullptr;
  return cb;
}

bool SliceDecoder::directSpatial(int mask) {
  MbState& m = *cur_;
  int refIdx[2];
  int16_t mvp[2][2] = {{0, 0}, {0, 0}};
  for (int l = 0; l < 2; ++l) {
    const NbMotion a = nbMotion(l, -1, 0);
    const NbMotion b = nbMotion(l, 0, -1);
    NbMotion c = nbMotion(l, 16, -1);
    if (!c.avail) c = nbMotion(l, -1, -1);
    refIdx[l] = minPositive(a.ref, minPositive(b.ref, c.ref));
  }
  bool directZero = false;
  if (refIdx[0] < 0 && refIdx[1] < 0) {
    refIdx[0] = refIdx[1] = 0;
    directZero = true;
  }
  if (!directZero) {
    // the neighbours are all outside the current MB: doneMask is irrelevant here
    for (int l = 0; l < 2; ++l)
      if (refIdx[l] >= 0) predictMv(l, 0, 0, 16, 16, refIdx[l], 0, mvp[l]);
  }
  const RefPic& l1 = setup_->list[1][0];
  const bool l1ShortTerm = l1.fs && !l1.longTerm;
  const bool inference = sps_->direct8x8Inference;
  for (int b8 = 0; b8 < 4; ++b8) {
    if (!(mask & (1 << b8))) continue;
    m.ref[0][b8] = int8_t(refIdx[0]);
    m.ref[1][b8] = int8_t(refIdx[1]);
    const int bx = (b8 & 1) * 2, by = (b8 >> 1) * 2;
    for (int j = 0; j < 4; ++j) {
      const int x4 = bx + (j & 1), y4 = by + (j >> 1);
      bool colZero = false;
      if (l1ShortTerm && !directZero) {
        const ColBlock cb = inference ? colocated(bx ? 3 : 0, by ? 3 : 0) : colocated(x4, y4);
        if (cb.mb && !(cb.mb->flags & MotionMb::kIntra)) {
          const int r0 = cb.mb->ref[0][cb.blk8];
          const int r1 = cb.mb->ref[1][cb.blk8];
          const int16_t* mvCol = nullptr;
          if (r0 == 0) mvCol = cb.mb->mv[0][cb.blk4];
          else if (r0 < 0 && r1 == 0) mvCol = cb.mb->mv[1][cb.blk4];
          if (mvCol && std::abs(mvCol[0]) <= 1 && std::abs(mvCol[1]) <= 1) colZero = true;
        }
      }
      const int blk = y4 * 4 + x4;
      for (int l = 0; l < 2; ++l) {
        if (refIdx[l] < 0 || directZero || (refIdx[l] == 0 && colZero)) {
          m.mv[l][blk][0] = m.mv[l][blk][1] = 0;
        } else {
          m.mv[l][blk][0] = mvp[l][0];
          m.mv[l][blk][1] = mvp[l][1];
        }
      }
    }
  }
  return true;
}

int SliceDecoder::mapColToList0(int32_t refIdCol, bool colRefIsField) const {
  (void)colRefIsField;
  if (refIdCol < 0) return 0;
  const int structure = refIdCol & 3;
  const int32_t base = refIdCol & ~3;
  const bool fieldMbInFrame = pic_->mbaff && curField_;
  if (pic_->field || fieldMbInFrame) {
    const int parity = pic_->field ? (pic_->bottom ? 2 : 1) : ((curAddr_ & 1) ? 2 : 1);
    const int32_t target = structure == 3 ? (base | parity) : refIdCol;
    if (pic_->field) {
      for (int i = 0; i < setup_->listSize[0]; ++i)
        if (setup_->list[0][i].fs && setup_->list[0][i].id() == target) return i;
    } else {
      const int p = curAddr_ & 1;
      for (int i = 0; i < 2 * setup_->listSize[0]; ++i)
        if (setup_->fieldList[p][0][i].fs && setup_->fieldList[p][0][i].id() == target) return i;
    }
    return 0;
  }
  const int32_t target = base | 3;
  for (int i = 0; i < setup_->listSize[0]; ++i)
    if (setup_->list[0][i].fs && setup_->list[0][i].id() == target) return i;
  return 0;
}

bool SliceDecoder::directTemporal(int mask) {
  MbState& m = *cur_;
  const bool inference = sps_->direct8x8Inference;
  const bool fieldMbInFrame = pic_->mbaff && curField_;
  for (int b8 = 0; b8 < 4; ++b8) {
    if (!(mask & (1 << b8))) continue;
    const int bx = (b8 & 1) * 2, by = (b8 >> 1) * 2;
    m.ref[1][b8] = 0;
    int refL0 = 0;
    for (int j = 0; j < 4; ++j) {
      const int x4 = bx + (j & 1), y4 = by + (j >> 1);
      const ColBlock cb = inference ? colocated(bx ? 3 : 0, by ? 3 : 0) : colocated(x4, y4);
      const int blk = y4 * 4 + x4;
      if (!cb.mb || (cb.mb->flags & MotionMb::kIntra)) {
        refL0 = 0;
        m.mv[0][blk][0] = m.mv[0][blk][1] = 0;
        m.mv[1][blk][0] = m.mv[1][blk][1] = 0;
        continue;
      }
      const int l = cb.mb->ref[0][cb.blk8] >= 0 ? 0 : 1;
      const int32_t refIdCol = cb.mb->refId[l][cb.blk8];
      const int16_t* mvColRaw = cb.mb->mv[l][cb.blk4];
      const int mvColX = mvColRaw[0];
      int mvColY = mvColRaw[1];
      if (cb.vertScale == 1) mvColY = mvColY / 2;
      else if (cb.vertScale == 2) mvColY = mvColY * 2;
      refL0 = mapColToList0(refIdCol, (refIdCol & 3) != 3);
      const int dsf = fieldMbInFrame ? setup_->dsfField[curAddr_ & 1][std::min(refL0, 2 * kMaxRefIdx - 1)]
                                     : setup_->dsf[std::min(refL0, kMaxRefIdx - 1)];
      const int mx = (dsf * mvColX + 128) >> 8;
      const int my = (dsf * mvColY + 128) >> 8;
      m.mv[0][blk][0] = wrap16(mx);
      m.mv[0][blk][1] = wrap16(my);
      m.mv[1][blk][0] = wrap16(mx - mvColX);
      m.mv[1][blk][1] = wrap16(my - mvColY);
    }
    m.ref[0][b8] = int8_t(refL0);
  }
  return true;
}

int SliceDecoder::predIntra4x4Mode(int bx, int by, bool is8x8) const {
  int blkA = 0, blkB = 0;
  const MbState* a = nb4x4(bx * 4 - 1, by * 4, true, &blkA);
  const MbState* b = nb4x4(bx * 4, by * 4 - 1, true, &blkB);
  if (!a || !b) return 2;
  const bool cip = pps_->constrainedIntraPred;
  if (cip && ((a != cur_ && !a->has(MbState::kIntra)) || (b != cur_ && !b->has(MbState::kIntra)))) return 2;
  const int b8 = (by >> 1) * 2 + (bx >> 1);
  auto modeOf = [&](const MbState* m, int blk, bool isA) -> int {
    if (m != cur_ && !m->has(MbState::kINxN)) return 2;
    int v;
    if (is8x8 && m != cur_ && !m->has(MbState::kT8x8)) {
      const int x8 = (blk & 3) >> 1, y8 = blk >> 3;
      const int n = isA ? ((pic_->mbaff && !curField_ && m->has(MbState::kField) && b8 == 2) ? 3 : 1) : 2;
      v = m->intraPred[(y8 * 2 + (n >> 1)) * 4 + x8 * 2 + (n & 1)];
    } else {
      v = m->intraPred[blk];
    }
    return v < 0 ? 2 : v;
  };
  return std::min(modeOf(a, blkA, true), modeOf(b, blkB, false));
}

}  // namespace h264
}  // namespace codec
}  // namespace mats
