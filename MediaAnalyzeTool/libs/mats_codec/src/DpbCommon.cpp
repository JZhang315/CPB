// DPB snapshot helpers and the AV1 / MPEG-2 reference models.
#include <algorithm>

#include "mats/codec/Av1Parser.h"
#include "mats/codec/Dpb.h"
#include "mats/codec/Mpeg2VideoParser.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

std::string dpbMarkingString(uint32_t m) {
  std::string s;
  auto add = [&](const char* t) {
    if (!s.empty()) s += ", ";
    s += t;
  };
  if (m & kDpbNonExisting) add("non-existing");
  if (m & kDpbShortTerm) add("short term reference");
  if (m & kDpbLongTerm) add("long term reference");
  if (m & kDpbNeededForOutput) add("needed for output");
  if (m & kDpbUsedByCurrent) add("used by current");
  if (m & kDpbFoll) add("kept for following pictures");
  if (s.empty()) s = "unused for reference";
  return s;
}

Json DpbEntry::toJson() const {
  Json j = Json::object();
  j.set("decode_index", Json(static_cast<long long>(decodeIndex)));
  j.set("display_index", Json(static_cast<long long>(displayIndex)));
  j.set("poc", poc);
  j.set("type", std::string(1, static_cast<char>(type)));
  j.set("marking", markingString());
  j.set("short_term", (marking & kDpbShortTerm) != 0);
  j.set("long_term", (marking & kDpbLongTerm) != 0);
  j.set("needed_for_output", (marking & kDpbNeededForOutput) != 0);
  j.set("used_by_current", (marking & kDpbUsedByCurrent) != 0);
  if (frameNum >= 0) j.set("frame_num", frameNum);
  if (longTermFrameIdx >= 0) j.set("long_term_frame_idx", longTermFrameIdx);
  if (slotMask) j.set("slot_mask", int(slotMask));
  if (!label.empty()) j.set("label", label);
  return j;
}

Json RefListEntry::toJson() const {
  Json j = Json::object();
  j.set("dpb_index", dpbIndex);
  j.set("decode_index", Json(static_cast<long long>(decodeIndex)));
  j.set("display_index", Json(static_cast<long long>(displayIndex)));
  j.set("poc", poc);
  if (longTerm) j.set("long_term", true);
  if (missing) j.set("missing", true);
  if (parity) j.set("parity", std::string(1, parity));
  if (!name.empty()) j.set("name", name);
  return j;
}

Json DpbSnapshot::toJson() const {
  Json j = Json::object();
  j.set("decode_index", Json(static_cast<long long>(decodeIndex)));
  j.set("display_index", Json(static_cast<long long>(displayIndex)));
  j.set("poc", poc);
  j.set("type", std::string(1, static_cast<char>(type)));
  j.set("dpb_capacity", dpbCapacity);
  j.set("max_num_reorder", maxNumReorder);
  j.set("num_ref_idx_active_l0", numRefIdxActive[0]);
  j.set("num_ref_idx_active_l1", numRefIdxActive[1]);
  Json e = Json::array();
  for (const auto& x : entries) e.push_back(x.toJson());
  j.set("entries", e);
  Json l0 = Json::array(), l1 = Json::array();
  for (const auto& x : refList0) l0.push_back(x.toJson());
  for (const auto& x : refList1) l1.push_back(x.toJson());
  j.set("ref_list0", l0);
  j.set("ref_list1", l1);
  Json o = Json::array();
  for (int64_t x : outputDecodeIndices) o.push_back(Json(static_cast<long long>(x)));
  j.set("output", o);
  if (partial) j.set("partial", true);
  if (!note.empty()) j.set("note", note);
  return j;
}

// ------------------------------------------------------------------ AV1

DpbSnapshot Av1DpbModel::process(const Av1Picture& pic, int64_t decodeIndex) {
  const Av1FrameHeader& fh = pic.frameHeader;
  DpbSnapshot snap;
  snap.decodeIndex = decodeIndex;
  snap.displayIndex = pic.info.displayIndex;
  snap.poc = int32_t(fh.orderHint);
  snap.type = pic.info.type;
  snap.dpbCapacity = kAv1NumRefFrames;
  // unique frames held in the slots
  std::vector<int64_t> frames;
  std::vector<uint32_t> masks;
  for (int s = 0; s < kAv1NumRefFrames; ++s) {
    if (!slots_[s].valid) continue;
    auto it = std::find(frames.begin(), frames.end(), slots_[s].decodeIndex);
    if (it == frames.end()) {
      frames.push_back(slots_[s].decodeIndex);
      masks.push_back(1u << s);
    } else {
      masks[size_t(it - frames.begin())] |= 1u << s;
    }
  }
  uint32_t usedSlots = 0;
  if (!fh.showExistingFrame && !fh.frameIsIntra) {
    for (int i = 0; i < kAv1RefsPerFrame; ++i) {
      int slot = fh.refFrameIdx[i];
      if (slot < 0 || slot >= kAv1NumRefFrames) continue;
      usedSlots |= 1u << slot;
      RefListEntry e;
      e.name = av1RefFrameName(i + 1);
      const Slot& sl = slots_[slot];
      e.missing = !sl.valid;
      if (sl.valid) {
        e.decodeIndex = sl.decodeIndex;
        e.poc = sl.orderHint;
        e.dpbIndex = int(std::find(frames.begin(), frames.end(), sl.decodeIndex) - frames.begin());
      }
      (i < 4 ? snap.refList0 : snap.refList1).push_back(e);
    }
    snap.numRefIdxActive[0] = int(snap.refList0.size());
    snap.numRefIdxActive[1] = int(snap.refList1.size());
  }
  for (size_t f = 0; f < frames.size(); ++f) {
    const Slot* sl = nullptr;
    for (int s = 0; s < kAv1NumRefFrames; ++s)
      if (masks[f] & (1u << s)) {
        sl = &slots_[s];
        break;
      }
    DpbEntry e;
    e.decodeIndex = frames[f];
    e.poc = sl ? sl->orderHint : 0;
    e.type = sl ? sl->type : mats::PictureType::Unknown;
    e.slotMask = masks[f];
    e.marking = kDpbShortTerm;
    if (sl && !sl->shown && sl->showable) e.marking |= kDpbNeededForOutput;
    if (masks[f] & usedSlots) e.marking |= kDpbUsedByCurrent;
    std::string label = "slot";
    for (int s = 0; s < kAv1NumRefFrames; ++s)
      if (masks[f] & (1u << s)) label += strf("%s%d", label.size() > 4 ? "," : " ", s);
    e.label = label;
    snap.entries.push_back(e);
  }
  if (fh.showExistingFrame) {
    int idx = fh.frameToShowMapIdx;
    if (idx >= 0 && idx < kAv1NumRefFrames && slots_[idx].valid) {
      snap.outputDecodeIndices.push_back(slots_[idx].decodeIndex);
      Slot shown = slots_[idx];
      shown.shown = true;
      for (auto& s : slots_)
        if (s.valid && s.decodeIndex == shown.decodeIndex) s.shown = true;
      if (shown.type == mats::PictureType::I && fh.frameType == kAv1KeyFrame) {
        // key frame shown with show_existing_frame: refresh all slots (7.21)
        for (auto& s : slots_) s = shown;
      }
    }
    return snap;
  }
  Slot cur;
  cur.valid = true;
  cur.decodeIndex = decodeIndex;
  cur.orderHint = int32_t(fh.orderHint);
  cur.type = pic.info.type;
  cur.shown = fh.showFrame;
  cur.showable = fh.showableFrame;
  for (int s = 0; s < kAv1NumRefFrames; ++s)
    if (fh.refreshFrameFlags & (1u << s)) slots_[s] = cur;
  if (fh.showFrame) snap.outputDecodeIndices.push_back(decodeIndex);
  return snap;
}

std::vector<int64_t> Av1DpbModel::flush() {
  for (auto& s : slots_) s = Slot();
  return {};
}

// ------------------------------------------------------------------ MPEG-2

DpbSnapshot Mpeg2DpbModel::process(const Mpeg2Picture& pic, int64_t decodeIndex) {
  DpbSnapshot snap;
  snap.decodeIndex = decodeIndex;
  snap.displayIndex = pic.info.displayIndex;
  snap.poc = pic.header.temporalReference;
  snap.type = pic.info.type;
  snap.dpbCapacity = 2;
  int t = pic.header.pictureCodingType;
  bool anchor = t == 1 || t == 2;
  auto entry = [&](const Anchor& a, const char* label, bool used) {
    DpbEntry e;
    e.decodeIndex = a.decodeIndex;
    e.poc = a.tr;
    e.type = a.type;
    e.marking = kDpbShortTerm | (a.outputPending ? kDpbNeededForOutput : 0u) | (used ? kDpbUsedByCurrent : 0u);
    e.label = label;
    snap.entries.push_back(e);
    return int(snap.entries.size()) - 1;
  };
  int olderIdx = -1, newerIdx = -1;
  bool useOlder = t == 3 && older_.valid;
  bool useNewer = (t == 2 || t == 3) && newer_.valid;
  if (older_.valid) olderIdx = entry(older_, "forward anchor (older)", useOlder);
  if (newer_.valid) newerIdx = entry(newer_, t == 3 ? "backward anchor" : "forward anchor", useNewer);
  auto ref = [&](const Anchor& a, int idx) {
    RefListEntry e;
    e.dpbIndex = idx;
    e.decodeIndex = a.decodeIndex;
    e.poc = a.tr;
    e.missing = !a.valid;
    return e;
  };
  if (t == 2) {
    snap.refList0.push_back(ref(newer_, newerIdx));
  } else if (t == 3) {
    // forward reference = older anchor, backward reference = newest anchor (forward may be missing after a
    // broken link / open GOP start)
    snap.refList0.push_back(older_.valid ? ref(older_, olderIdx) : ref(Anchor(), -1));
    snap.refList1.push_back(ref(newer_, newerIdx));
  }
  snap.numRefIdxActive[0] = int(snap.refList0.size());
  snap.numRefIdxActive[1] = int(snap.refList1.size());
  if (anchor) {
    // the previous anchor is displayed when the next anchor is decoded
    if (newer_.valid && newer_.outputPending) {
      snap.outputDecodeIndices.push_back(newer_.decodeIndex);
      newer_.outputPending = false;
    }
    older_ = newer_;
    newer_ = Anchor();
    newer_.valid = true;
    newer_.decodeIndex = decodeIndex;
    newer_.tr = pic.header.temporalReference;
    newer_.type = pic.info.type;
    newer_.outputPending = true;
  } else {
    snap.outputDecodeIndices.push_back(decodeIndex);  // B pictures are displayed immediately
  }
  return snap;
}

std::vector<int64_t> Mpeg2DpbModel::flush() {
  std::vector<int64_t> out;
  if (newer_.valid && newer_.outputPending) out.push_back(newer_.decodeIndex);
  older_ = newer_ = Anchor();
  return out;
}

}  // namespace codec
}  // namespace mats
