#pragma once
// HevcBlockParser: H.265 / HEVC block level analysis (CTU / CU / PU / TU structure, motion vectors with merge /
// AMVP candidate lists, QP, SAO, bit accounting) by parsing slice_segment_data() with CABAC, without pixel
// reconstruction. Feed NAL units in decoding order (or an Annex B byte stream); one HevcPictureBlocks is
// produced per coded picture (callback or pull).
//
// Scope: Main, Main 10, Main Still Picture and the RExt 4:0:0 / 4:2:2 / 4:4:4 syntax (transform skip
// extensions, implicit / explicit RDPCM, persistent Rice adaptation, cross component prediction, chroma QP
// offset lists). Slices using SCC (palette, current picture referencing), extended_precision_processing,
// cabac_bypass_alignment or separate colour planes are reported as unsupported; nuh_layer_id > 0 NAL units
// are ignored. Reference picture lists are built from the RPS (8.3.2 / 8.3.4) or supplied by the caller.
// Never throws; corrupted or truncated input produces errors in the result structures.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "mats/codec/HevcBlockInfo.h"
#include "mats/codec/HevcParser.h"
#include "mats/codec/Nal.h"
#include "mats/core/Status.h"

namespace mats {
namespace codec {

// Reference picture lists of one slice, as POCs (caller supplied override).
struct HevcRefListOverride {
  std::vector<int32_t> poc[2];
  std::vector<bool> isLongTerm[2];
};

namespace hevc {
struct PicContext;
struct MotionField;
}  // namespace hevc

struct HevcBlockParserOptions {
  bool keepCandidates = true;       // keep the merge / AMVP candidate list of every PU
  bool accumulateStats = true;      // maintain streamStats() over all output pictures
  size_t maxMotionFields = 32;      // motion fields kept for TMVP (pictures of the RPS are kept first)
  size_t maxQueuedPictures = 64;    // pull mode: oldest pictures are dropped beyond this (counted)
};

class HevcBlockParser {
 public:
  using Options = HevcBlockParserOptions;
  struct Counters {
    int64_t nalUnits = 0;
    int64_t pictures = 0;
    int64_t slices = 0;               // slice segments seen
    int64_t slicesParsed = 0;         // parsed to end_of_slice_segment_flag
    int64_t slicesInSync = 0;         // ended exactly at the RBSP trailing bits
    int64_t slicesFailed = 0;
    int64_t slicesUnsupported = 0;
    int64_t slicesSkipped = 0;        // no active parameter sets / header errors
    int64_t missingReferences = 0;    // slices whose RPS references pictures not decoded
    int64_t missingCollocated = 0;    // slices with TMVP whose collocated motion field was unavailable
    int64_t droppedPictures = 0;
    double syncPercent() const { return slices ? 100.0 * double(slicesInSync) / double(slices) : 0.0; }
  };
  using PictureCallback = std::function<void(HevcPictureBlocks& picture)>;
  // Return true and fill *out to override the RPS based reference lists of a slice.
  using RefListProvider = std::function<bool(const HevcSliceHeader& sh, int32_t poc, HevcRefListOverride* out)>;

  HevcBlockParser();
  explicit HevcBlockParser(const Options& options);
  ~HevcBlockParser();
  HevcBlockParser(const HevcBlockParser&) = delete;
  HevcBlockParser& operator=(const HevcBlockParser&) = delete;

  // When set, every completed picture is passed to the callback instead of being queued for popPicture().
  void setPictureCallback(PictureCallback cb) { callback_ = std::move(cb); }
  void setRefListProvider(RefListProvider provider) { refListProvider_ = std::move(provider); }

  // One NAL unit (header first, emulation prevention bytes present, no start code). Returns an error status
  // when the NAL unit could not be handled (the picture result also records slice errors).
  Status feedNal(const uint8_t* data, size_t size, int64_t streamOffset = -1);
  // Already parsed NAL unit (nal.raw may be null; entry points are then not cross-checked).
  Status feedNal(const NalUnit& nal);
  // Annex B byte stream chunk (any size). NAL units are emitted when the next start code is seen.
  void feedAnnexB(const uint8_t* data, size_t size);
  // Ends the stream: flushes the Annex B splitter and completes the pending picture.
  void flush();
  bool popPicture(HevcPictureBlocks* out);
  size_t queuedPictures() const { return ready_.size(); }
  void reset();

  const Counters& counters() const { return counters_; }
  const HevcBlockStats& streamStats() const { return streamStats_; }
  const std::string& lastError() const { return lastError_; }
  const HevcSps* sps(int id) const;
  const HevcPps* pps(int id) const;

  // Convenience: parses a whole Annex B buffer.
  static bool parseAnnexB(const uint8_t* data, size_t size, std::vector<HevcPictureBlocks>* out,
                          Counters* counters = nullptr, const Options& options = Options());

 private:
  Status handleSlice(const NalUnit& nal);
  void finishPicture();
  void emitPicture(HevcPictureBlocks&& pic);
  void setError(const std::string& msg) { lastError_ = msg; }

  Options opt_;
  PictureCallback callback_;
  RefListProvider refListProvider_;
  std::map<int, HevcSps> sps_;
  std::map<int, HevcPps> pps_;
  Counters counters_;
  HevcBlockStats streamStats_;
  std::string lastError_;
  std::deque<HevcPictureBlocks> ready_;
  AnnexBSplitter splitter_;

  // picture in progress
  std::unique_ptr<hevc::PicContext> pic_;
  std::unique_ptr<HevcPictureBlocks> cur_;
  HevcSliceHeader lastIndependent_;
  bool haveIndependent_ = false;
  uint32_t sliceAddrRs_ = 0;
  // POC / DPB state
  int32_t prevTid0PocLsb_ = 0, prevTid0PocMsb_ = 0;
  bool firstPicture_ = true;
  bool afterEos_ = false;
  int64_t decodeIndex_ = 0;
  std::vector<int32_t> dpbPocs_;                       // decoded pictures still referenced (RPS marking)
  std::deque<std::shared_ptr<hevc::MotionField>> motion_;  // motion fields of decoded pictures
};

}  // namespace codec
}  // namespace mats
