#pragma once
// Decoded picture buffer / reference picture list models for a "DPB" panel. For every picture the models
// produce a DpbSnapshot: the DPB content available when the picture is decoded (before the picture itself is
// stored) with the marking of each entry, and RefPicList0 / RefPicList1.
//
//   H.264 : sliding window + MMCO marking (8.2.5), frame_num gaps, list initialisation for P/B (8.2.4.2) with
//           field pairs handled by parity alternation, ref_pic_list_modification (8.2.4.3), output / bumping
//           (C.4.5.3, max_num_reorder_frames when signalled). Field pictures: lists are derived for the first
//           field of the pair with frame based marking (snapshot.partial = true).
//   HEVC  : RPS derivation (8.3.2, short term from SPS or slice, long term with MSB), RefPicList construction
//           with list_entry modification (8.3.4), output / bumping (C.5.2) using sps_max_num_reorder_pics,
//           sps_max_latency_increase_plus1 and sps_max_dec_pic_buffering_minus1 of HighestTid.
//   AV1   : 8 reference slots, ref_frame_idx[] (LAST..ALTREF) and refresh_frame_flags; show_existing_frame.
//   MPEG-2: forward / backward anchor pictures.
//   VVC   : not modelled (partial, no snapshots).
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Json.h"

namespace mats {
namespace codec {

struct H264Picture;
struct H264Sps;
struct HevcPicture;
struct HevcSps;
struct Av1Picture;
struct Mpeg2Picture;

enum DpbMarking : uint32_t {
  kDpbShortTerm = 1u << 0,        // used for short-term reference (AV1: held in a reference slot; MPEG-2: anchor)
  kDpbLongTerm = 1u << 1,         // used for long-term reference
  kDpbNeededForOutput = 1u << 2,  // decoded, waiting for output (display)
  kDpbUsedByCurrent = 1u << 3,    // referenced by the current picture (in RefPicList0/1, HEVC RPS *Curr*)
  kDpbFoll = 1u << 4,             // HEVC: kept by the RPS (StFoll/LtFoll) but not used by the current picture
  kDpbNonExisting = 1u << 5,      // H.264 frame_num gap frame / HEVC "no reference picture" placeholder
};
std::string dpbMarkingString(uint32_t marking);  // "short term reference, needed for output, used by current"

struct DpbEntry {
  int64_t decodeIndex = -1;       // stream (decode order) index of the picture, -1 for generated pictures
  int64_t displayIndex = -1;      // display index (resolved by VideoEsAnalyzer::dpbSnapshot(); may be -1 in callbacks)
  int32_t poc = 0;                // PicOrderCnt (H.264 frame: min(top, bottom)), AV1 order_hint, MPEG-2 temporal_reference
  mats::PictureType type = mats::PictureType::Unknown;
  uint32_t marking = 0;           // DpbMarking bits
  int frameNum = -1;              // H.264 FrameNum
  int longTermFrameIdx = -1;      // H.264 LongTermFrameIdx
  uint32_t slotMask = 0;          // AV1: reference slots holding the frame (bit i = slot i)
  std::string label;              // codec specific ("slots 0,1,4", "backward anchor", "missing POC 12")
  std::string markingString() const { return dpbMarkingString(marking); }
  Json toJson() const;
};

struct RefListEntry {
  int dpbIndex = -1;              // index into DpbSnapshot::entries (-1 when missing)
  int64_t decodeIndex = -1;
  int64_t displayIndex = -1;
  int32_t poc = 0;
  bool longTerm = false;
  bool missing = false;           // "no reference picture"
  char parity = 0;                // H.264 field lists: 'T' / 'B'; 0 for frames
  std::string name;               // AV1: "LAST_FRAME" ... "ALTREF_FRAME"
  Json toJson() const;
};

struct DpbSnapshot {
  int64_t decodeIndex = -1;
  int64_t displayIndex = -1;
  int32_t poc = 0;
  mats::PictureType type = mats::PictureType::Unknown;
  std::vector<DpbEntry> entries;
  std::vector<RefListEntry> refList0, refList1;
  int numRefIdxActive[2] = {0, 0};   // H.264/HEVC num_ref_idx_lX_active of the slice used for the lists
  int dpbCapacity = 0;               // H.264 max_dec_frame_buffering (frames), HEVC sps_max_dec_pic_buffering_minus1 + 1, AV1 8, MPEG-2 2
  int maxNumReorder = -1;            // -1 when not signalled
  std::vector<int64_t> outputDecodeIndices;  // pictures output (bumped / displayed) while this picture was processed
  bool partial = false;              // approximation (fields, unavailable parameter sets ...)
  std::string note;
  Json toJson() const;
};

// ------------------------------------------------------------------ models

class H264DpbModel {
 public:
  // sps may be null (snapshot is then empty and marked partial).
  DpbSnapshot process(const H264Picture& pic, const H264Sps* sps, int64_t decodeIndex);
  // End of stream: remaining pictures in output order.
  std::vector<int64_t> flush();
  void reset() { *this = H264DpbModel(); }

  struct Frame {
    int64_t decodeIndex = -1;
    int32_t poc = 0;
    int frameNum = 0;
    int frameNumWrap = 0;
    bool shortRef = false;
    bool longRef = false;
    int longTermFrameIdx = -1;
    bool neededForOutput = false;
    bool nonExisting = false;
    mats::PictureType type = mats::PictureType::Unknown;
  };

 private:
  void bump(std::vector<int64_t>* out);
  void slidingWindow(int maxNumRefFrames);
  void outputAll(std::vector<int64_t>* out);
  std::vector<Frame> dpb_;
  int maxLongTermFrameIdx_ = -1;   // -1 = "no long-term frame indices"
  int prevRefFrameNum_ = 0;
  bool havePrevRef_ = false;
};

class HevcDpbModel {
 public:
  DpbSnapshot process(const HevcPicture& pic, const HevcSps* sps, int64_t decodeIndex);
  std::vector<int64_t> flush();
  void reset() { *this = HevcDpbModel(); }

  struct Pic {
    int64_t decodeIndex = -1;
    int32_t poc = 0;
    bool shortRef = false;
    bool longRef = false;
    bool neededForOutput = false;
    int latency = 0;
    bool missing = false;
    mats::PictureType type = mats::PictureType::Unknown;
  };

 private:
  void bump(std::vector<int64_t>* out);
  std::vector<Pic> dpb_;
  bool first_ = true;
  bool lastIrapNoRaslOutput_ = false;
};

class Av1DpbModel {
 public:
  DpbSnapshot process(const Av1Picture& pic, int64_t decodeIndex);
  std::vector<int64_t> flush();
  void reset() { *this = Av1DpbModel(); }

 private:
  struct Slot {
    bool valid = false;
    int64_t decodeIndex = -1;
    int32_t orderHint = 0;
    mats::PictureType type = mats::PictureType::Unknown;
    bool shown = true;
    bool showable = false;
  };
  Slot slots_[8];
};

class Mpeg2DpbModel {
 public:
  DpbSnapshot process(const Mpeg2Picture& pic, int64_t decodeIndex);
  std::vector<int64_t> flush();
  void reset() { *this = Mpeg2DpbModel(); }

 private:
  struct Anchor {
    bool valid = false;
    int64_t decodeIndex = -1;
    int32_t tr = 0;
    mats::PictureType type = mats::PictureType::Unknown;
    bool outputPending = false;
  };
  Anchor older_, newer_;
};

}  // namespace codec
}  // namespace mats
