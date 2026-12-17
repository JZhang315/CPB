// HEVC decoded picture buffer model: RPS (8.3.2), RefPicList construction (8.3.4), output and bumping (C.5.2).
#include <algorithm>

#include "mats/codec/Dpb.h"
#include "mats/codec/HevcParser.h"
#include "mats/codec/Nal.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

void HevcDpbModel::bump(std::vector<int64_t>* out) {
  int best = -1;
  for (size_t i = 0; i < dpb_.size(); ++i)
    if (dpb_[i].neededForOutput && (best < 0 || dpb_[i].poc < dpb_[size_t(best)].poc)) best = int(i);
  if (best < 0) return;
  Pic& p = dpb_[size_t(best)];
  p.neededForOutput = false;
  if (out) out->push_back(p.decodeIndex);
  if (!p.shortRef && !p.longRef) dpb_.erase(dpb_.begin() + best);
}

std::vector<int64_t> HevcDpbModel::flush() {
  std::vector<int64_t> out;
  for (int guard = 0; guard < 1024; ++guard) {
    bool any = false;
    for (const auto& p : dpb_) any |= p.neededForOutput;
    if (!any) break;
    bump(&out);
  }
  dpb_.clear();
  return out;
}

DpbSnapshot HevcDpbModel::process(const HevcPicture& pic, const HevcSps* sps, int64_t decodeIndex) {
  DpbSnapshot snap;
  snap.decodeIndex = decodeIndex;
  snap.displayIndex = pic.info.displayIndex;
  snap.poc = pic.poc;
  snap.type = pic.info.type;
  std::vector<int64_t>& outputs = snap.outputDecodeIndices;
  // first independent slice segment carries the RPS
  const HevcSliceHeader* sh = nullptr;
  for (const auto& s : pic.slices)
    if (!s.dependentSliceSegment) {
      sh = &s;
      break;
    }
  if (!sps || !sh) {
    snap.partial = true;
    snap.note = "SPS or slice header not available";
    return snap;
  }
  int highestTid = std::max(0, sps->maxSubLayers - 1);
  const HevcSubLayerOrderingInfo* ord =
      sps->ordering.empty() ? nullptr : &sps->ordering[size_t(std::min<int>(highestTid, int(sps->ordering.size()) - 1))];
  int maxDec = ord ? ord->maxDecPicBufferingMinus1 + 1 : 16;
  int maxReorder = ord ? ord->maxNumReorderPics : 0;
  int latencyPlus1 = ord ? ord->maxLatencyIncreasePlus1 : 0;
  int maxLatency = maxReorder + latencyPlus1 - 1;
  snap.dpbCapacity = maxDec;
  snap.maxNumReorder = maxReorder;

  const int nalType = pic.nalType;
  const bool idr = nalType == kHevcNalIdrWRadl || nalType == kHevcNalIdrNLp;
  const bool rasl = nalType == kHevcNalRaslN || nalType == kHevcNalRaslR;
  const bool irapNoRasl = pic.irap && pic.noRaslOutputFlag;
  if (pic.irap) lastIrapNoRaslOutput_ = pic.noRaslOutputFlag;
  const int32_t poc = pic.poc;
  const int maxLsb = sps->maxPicOrderCntLsb();

  // ---- 8.3.2: RPS
  if (irapNoRasl)
    for (auto& p : dpb_) p.shortRef = p.longRef = false;
  std::vector<int32_t> stBefore, stAfter, stFoll;
  struct LtItem {
    int32_t poc;
    bool msb;
    bool curr;
  };
  std::vector<LtItem> lts;
  if (!idr) {
    const HevcShortTermRps& rps = sh->shortTermRps;
    for (size_t i = 0; i < rps.deltaPocS0.size(); ++i)
      (rps.usedByCurrPicS0[i] ? stBefore : stFoll).push_back(poc + rps.deltaPocS0[i]);
    for (size_t i = 0; i < rps.deltaPocS1.size(); ++i)
      (rps.usedByCurrPicS1[i] ? stAfter : stFoll).push_back(poc + rps.deltaPocS1[i]);
    int32_t msbCycle = 0;
    for (size_t i = 0; i < sh->longTerm.size(); ++i) {
      const auto& lt = sh->longTerm[i];
      if (i == 0 || int(i) == sh->numLongTermSps) msbCycle = int32_t(lt.deltaPocMsbCycleLt);
      else msbCycle += int32_t(lt.deltaPocMsbCycleLt);
      LtItem item;
      item.poc = int32_t(lt.pocLsbLt);
      item.msb = lt.deltaPocMsbPresent;
      if (item.msb) item.poc += poc - msbCycle * maxLsb - (poc & (maxLsb - 1));
      item.curr = lt.usedByCurrPicLt;
      lts.push_back(item);
    }
  }
  // match pictures (long-term first, among all reference pictures; short-term among short-term ones)
  std::vector<int> ltIdx(lts.size(), -1);
  std::vector<bool> keep(dpb_.size(), false);
  std::vector<uint32_t> extra(dpb_.size(), 0);
  for (size_t i = 0; i < lts.size(); ++i) {
    for (size_t k = 0; k < dpb_.size(); ++k) {
      const Pic& p = dpb_[k];
      if (!(p.shortRef || p.longRef)) continue;
      bool match = lts[i].msb ? p.poc == lts[i].poc : (p.poc & (maxLsb - 1)) == lts[i].poc;
      if (match) {
        ltIdx[i] = int(k);
        break;
      }
    }
  }
  auto matchSt = [&](int32_t target) -> int {
    for (size_t k = 0; k < dpb_.size(); ++k)
      if (dpb_[k].shortRef && dpb_[k].poc == target) return int(k);
    return -1;
  };
  std::vector<int> beforeIdx, afterIdx, follIdx;
  for (int32_t p : stBefore) beforeIdx.push_back(matchSt(p));
  for (int32_t p : stAfter) afterIdx.push_back(matchSt(p));
  for (int32_t p : stFoll) follIdx.push_back(matchSt(p));
  for (int k : beforeIdx) if (k >= 0) { keep[size_t(k)] = true; extra[size_t(k)] |= kDpbUsedByCurrent; }
  for (int k : afterIdx) if (k >= 0) { keep[size_t(k)] = true; extra[size_t(k)] |= kDpbUsedByCurrent; }
  for (int k : follIdx) if (k >= 0) { keep[size_t(k)] = true; extra[size_t(k)] |= kDpbFoll; }
  std::vector<bool> isLt(dpb_.size(), false);
  for (size_t i = 0; i < lts.size(); ++i) {
    int k = ltIdx[i];
    if (k < 0) continue;
    keep[size_t(k)] = true;
    isLt[size_t(k)] = true;
    extra[size_t(k)] |= lts[i].curr ? kDpbUsedByCurrent : kDpbFoll;
  }
  for (size_t k = 0; k < dpb_.size(); ++k) {
    Pic& p = dpb_[k];
    if (!keep[k]) {
      p.shortRef = p.longRef = false;
    } else if (isLt[k]) {
      p.shortRef = false;
      p.longRef = true;
    }
  }
  // missing references (pictures used by the current picture but absent): placeholders for the lists
  int missingCount = 0;
  for (int k : beforeIdx) missingCount += k < 0 ? 1 : 0;
  for (int k : afterIdx) missingCount += k < 0 ? 1 : 0;
  for (size_t i = 0; i < lts.size(); ++i) missingCount += (ltIdx[i] < 0 && lts[i].curr) ? 1 : 0;
  if (missingCount > 0) {
    snap.note = strf("%d reference picture(s) missing from the DPB", missingCount);
    snap.partial = true;
  }

  // ---- C.5.2.2: output and removal before decoding the current picture
  // (indices into dpb_ change here, so lists are built afterwards by POC lookup)
  if (irapNoRasl && !first_) {
    bool noOutput = nalType == kHevcNalCra ? true : sh->noOutputOfPriorPics;
    if (noOutput) {
      dpb_.clear();
    } else {
      dpb_.erase(std::remove_if(dpb_.begin(), dpb_.end(), [](const Pic& p) { return !p.neededForOutput && !p.shortRef && !p.longRef; }),
                 dpb_.end());
      for (int guard = 0; guard < 1024; ++guard) {
        bool any = false;
        for (const auto& p : dpb_) any |= p.neededForOutput;
        if (!any) break;
        bump(&outputs);
      }
      dpb_.clear();
    }
  } else {
    // keep the RPS based extra flags attached to the surviving pictures
    std::vector<Pic> kept;
    std::vector<uint32_t> keptExtra;
    for (size_t k = 0; k < dpb_.size(); ++k) {
      if (!dpb_[k].neededForOutput && !dpb_[k].shortRef && !dpb_[k].longRef) continue;
      kept.push_back(dpb_[k]);
      keptExtra.push_back(extra[k]);
    }
    dpb_ = kept;
    extra = keptExtra;
    for (int guard = 0; guard < 1024; ++guard) {
      int waiting = 0;
      bool latencyHit = false;
      for (const auto& p : dpb_) {
        if (!p.neededForOutput) continue;
        ++waiting;
        if (latencyPlus1 != 0 && p.latency >= maxLatency) latencyHit = true;
      }
      if (!(waiting > maxReorder || latencyHit || int(dpb_.size()) >= maxDec)) break;
      if (waiting == 0) break;
      // bump while tracking the extra flags
      int best = -1;
      for (size_t i = 0; i < dpb_.size(); ++i)
        if (dpb_[i].neededForOutput && (best < 0 || dpb_[i].poc < dpb_[size_t(best)].poc)) best = int(i);
      dpb_[size_t(best)].neededForOutput = false;
      outputs.push_back(dpb_[size_t(best)].decodeIndex);
      if (!dpb_[size_t(best)].shortRef && !dpb_[size_t(best)].longRef) {
        dpb_.erase(dpb_.begin() + best);
        extra.erase(extra.begin() + best);
      }
    }
  }
  if (extra.size() != dpb_.size()) extra.assign(dpb_.size(), 0);

  // ---- snapshot entries
  for (size_t k = 0; k < dpb_.size(); ++k) {
    const Pic& p = dpb_[k];
    DpbEntry e;
    e.decodeIndex = p.decodeIndex;
    e.poc = p.poc;
    e.type = p.type;
    if (p.shortRef) e.marking |= kDpbShortTerm;
    if (p.longRef) e.marking |= kDpbLongTerm;
    if (p.neededForOutput) e.marking |= kDpbNeededForOutput;
    if (p.shortRef || p.longRef) e.marking |= extra[k];
    snap.entries.push_back(e);
  }
  auto entryByPoc = [&](int32_t target, bool lt, bool msb) -> int {
    for (size_t k = 0; k < dpb_.size(); ++k) {
      const Pic& p = dpb_[k];
      if (lt ? !p.longRef : !p.shortRef) continue;
      if (lt && !msb ? (p.poc & (maxLsb - 1)) == target : p.poc == target) return int(k);
    }
    return -1;
  };

  // ---- 8.3.4: reference picture lists
  const HevcSliceHeader* ls = nullptr;
  for (const auto& s : pic.slices) {
    if (s.dependentSliceSegment) continue;
    if (s.sliceType == 0) {
      ls = &s;
      break;
    }
    if (s.sliceType == 1 && !ls) ls = &s;
  }
  if (ls) {
    struct Cand {
      int dpb;
      int32_t poc;
      bool lt;
    };
    std::vector<Cand> before, after, ltCurr;
    for (int32_t p : stBefore) before.push_back(Cand{entryByPoc(p, false, true), p, false});
    for (int32_t p : stAfter) after.push_back(Cand{entryByPoc(p, false, true), p, false});
    for (const auto& l : lts)
      if (l.curr) ltCurr.push_back(Cand{entryByPoc(l.poc, true, l.msb), l.poc, true});
    int numPicTotalCurr = int(before.size() + after.size() + ltCurr.size());
    for (int l = 0; l < (ls->sliceType == 0 ? 2 : 1); ++l) {
      int numActive = l == 0 ? ls->numRefIdxL0Active : ls->numRefIdxL1Active;
      snap.numRefIdxActive[l] = numActive;
      std::vector<RefListEntry>& out = l == 0 ? snap.refList0 : snap.refList1;
      if (numPicTotalCurr == 0) {
        for (int i = 0; i < numActive; ++i) {
          RefListEntry e;
          e.missing = true;
          out.push_back(e);
        }
        continue;
      }
      int numRpsCurrTempList = std::max(numActive, numPicTotalCurr);
      std::vector<Cand> temp;
      const std::vector<Cand>& first = l == 0 ? before : after;
      const std::vector<Cand>& second = l == 0 ? after : before;
      while (int(temp.size()) < numRpsCurrTempList) {
        for (size_t i = 0; i < first.size() && int(temp.size()) < numRpsCurrTempList; ++i) temp.push_back(first[i]);
        for (size_t i = 0; i < second.size() && int(temp.size()) < numRpsCurrTempList; ++i) temp.push_back(second[i]);
        for (size_t i = 0; i < ltCurr.size() && int(temp.size()) < numRpsCurrTempList; ++i) temp.push_back(ltCurr[i]);
      }
      bool mod = l == 0 ? ls->refPicListModificationL0 : ls->refPicListModificationL1;
      const std::vector<uint32_t>& entries = l == 0 ? ls->listEntryL0 : ls->listEntryL1;
      for (int i = 0; i < numActive; ++i) {
        size_t ti = size_t(i);
        if (mod && size_t(i) < entries.size()) ti = size_t(entries[size_t(i)]);
        RefListEntry e;
        if (ti < temp.size()) {
          const Cand& c = temp[ti];
          e.dpbIndex = c.dpb;
          e.poc = c.dpb >= 0 ? dpb_[size_t(c.dpb)].poc : c.poc;
          e.longTerm = c.lt;
          e.missing = c.dpb < 0;
          if (c.dpb >= 0) e.decodeIndex = dpb_[size_t(c.dpb)].decodeIndex;
        } else {
          e.missing = true;
        }
        out.push_back(e);
      }
    }
  }

  // ---- C.5.2.3: current picture decoded, marking and additional bumping
  for (auto& p : dpb_)
    if (p.neededForOutput) ++p.latency;
  Pic cur;
  cur.decodeIndex = decodeIndex;
  cur.poc = poc;
  cur.type = pic.info.type;
  cur.shortRef = true;
  bool picOutputFlag = sh->picOutputFlag;
  if (rasl && lastIrapNoRaslOutput_) picOutputFlag = false;
  cur.neededForOutput = picOutputFlag;
  cur.latency = 0;
  dpb_.push_back(cur);
  for (int guard = 0; guard < 1024; ++guard) {
    int waiting = 0;
    bool latencyHit = false;
    for (const auto& p : dpb_) {
      if (!p.neededForOutput) continue;
      ++waiting;
      if (latencyPlus1 != 0 && p.latency >= maxLatency) latencyHit = true;
    }
    if (!(waiting > maxReorder || latencyHit) || waiting == 0) break;
    bump(&outputs);
  }
  first_ = false;
  return snap;
}

}  // namespace codec
}  // namespace mats
