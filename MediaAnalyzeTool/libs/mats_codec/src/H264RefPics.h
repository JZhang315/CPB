#pragma once
// Minimal H.264 decoded picture buffer for the block parser (internal): POC derivation (8.2.1), frame_num gap
// handling (8.2.5.2), reference marking (8.2.5.3 / 8.2.5.4), reference picture list initialisation and
// modification (8.2.4) incl. MBAFF field lists, plus temporal direct scale factors. No sample buffers.
#include <memory>
#include <string>
#include <vector>

#include "H264SliceData.h"

namespace mats {
namespace codec {
namespace h264 {

class Dpb {
 public:
  void reset();
  // First slice of a new picture: derives POC, handles frame_num gaps, pairs second fields and allocates the
  // frame store of the current picture. Returns nullptr on error (*err set).
  FrameStore* startPicture(const H264SliceHeader& sh, const H264Sps& sps, int32_t* topPoc, int32_t* bottomPoc,
                           bool* secondField, std::string* err);
  // Reference lists of one slice (into setup->list / fieldList, dsf, colParity, colFieldOff).
  // Returns false when a list could not be built completely (*err set; missing entries stay empty).
  bool buildLists(const H264SliceHeader& sh, const H264Sps& sps, const PictureState& pic, SliceSetup* setup,
                  std::string* err);
  // Reference marking of the finished picture (dec_ref_pic_marking of its first slice).
  void finishPicture(const H264SliceHeader& sh, const H264Sps& sps, const PictureState& pic);
  size_t size() const { return frames_.size(); }

 private:
  FrameStore* newFrameStore();
  void removeUnused(const FrameStore* keep);
  void slidingWindow(const H264Sps& sps, const FrameStore* cur);
  void applyMmco(const H264SliceHeader& sh, const H264Sps& sps, const PictureState& pic, bool* currentLongTerm);
  void computeFrameNumWrap(uint32_t frameNum, int maxFrameNum);
  void fillFrameGap(const H264SliceHeader& sh, const H264Sps& sps);

  std::vector<std::unique_ptr<FrameStore>> frames_;
  int nextUid_ = 1;
  FrameStore* firstField_ = nullptr;    // unpaired first field (candidate for the next field)
  int firstFieldParity_ = 0;            // 0 top, 1 bottom
  bool firstFieldRef_ = false;
  int maxLongTermFrameIdx_ = -1;        // -1: no long-term frame indices
  // POC state
  int32_t prevPocMsb_ = 0;
  int32_t prevPocLsb_ = 0;
  int32_t prevFrameNumOffset_ = 0;
  uint32_t prevFrameNum_ = 0;
  uint32_t prevRefFrameNum_ = 0;
  bool havePrev_ = false;
  // current picture
  int32_t curPocMsb_ = 0;
  int32_t curFrameNumOffset_ = 0;
};

}  // namespace h264
}  // namespace codec
}  // namespace mats
