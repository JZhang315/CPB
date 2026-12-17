#pragma once
// Internal: VideoEsAnalyzer extension state (stream viewer units, DPB snapshots, CPB inputs, stream
// statistics). Fed by small hooks in VideoEsAnalyzer.cpp.
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <vector>

#include "mats/codec/Av1Parser.h"
#include "mats/codec/Dpb.h"
#include "mats/codec/HrdBuffer.h"
#include "mats/codec/PictureInfo.h"
#include "mats/codec/StreamStats.h"
#include "mats/codec/SyntaxTrace.h"

namespace mats {
namespace codec {

class VideoEsAnalyzer;
struct H264Picture;
struct HevcPicture;
struct Mpeg2Picture;
struct Av1Picture;

// Receives codec specific pictures from the analyzer backends (before PictureInfo is handed to onPicture).
class PictureHook {
 public:
  virtual ~PictureHook() = default;
  virtual void onBytes(const uint8_t* data, size_t size) = 0;
  virtual void onH264(const H264Picture& pic, PictureInfo* info) = 0;
  virtual void onHevc(const HevcPicture& pic, PictureInfo* info) = 0;
  virtual void onMpeg2(const Mpeg2Picture& pic, PictureInfo* info) = 0;
  virtual void onAv1(const Av1Picture& pic, PictureInfo* info) = 0;
};
inline void callPictureHook(PictureHook& h, const H264Picture& p, PictureInfo* i) { h.onH264(p, i); }
inline void callPictureHook(PictureHook& h, const HevcPicture& p, PictureInfo* i) { h.onHevc(p, i); }
inline void callPictureHook(PictureHook& h, const Mpeg2Picture& p, PictureInfo* i) { h.onMpeg2(p, i); }
inline void callPictureHook(PictureHook& h, const Av1Picture& p, PictureInfo* i) { h.onAv1(p, i); }
template <typename Other>
inline void callPictureHook(PictureHook&, const Other&, PictureInfo*) {}

class AnalyzerExtras : public PictureHook {
 public:
  AnalyzerExtras(const VideoEsAnalyzer* owner, CodecId codec, StreamFormat format);
  ~AnalyzerExtras() override;

  // PictureHook
  void onBytes(const uint8_t* data, size_t size) override;
  void onH264(const H264Picture& pic, PictureInfo* info) override;
  void onHevc(const HevcPicture& pic, PictureInfo* info) override;
  void onMpeg2(const Mpeg2Picture& pic, PictureInfo* info) override;
  void onAv1(const Av1Picture& pic, PictureInfo* info) override;

  // Called by VideoEsAnalyzer::onPicture after decodeIndex / timing assignment (may modify pic.qp).
  void onPicture(PictureInfo& pic);
  void flush();

  const VideoEsAnalyzer* owner;
  CodecId codec;
  StreamFormat format;
  // options (copied from VideoEsAnalyzer::Options)
  bool collectUnits = true;
  bool retainBytes = false;
  size_t maxRetainedBytes = 0;
  bool collectDpb = true;
  size_t maxSnapshots = 0;
  std::function<void(const DpbSnapshot&)> dpbCallback;

  // stream viewer
  std::unique_ptr<SyntaxUnitScanner> scanner;
  std::vector<uint8_t> scanPending;        // AV1 bytes waiting for the format detection
  std::vector<SyntaxUnit> units;
  int64_t firstStoredUnitIndex = 0;
  size_t maxUnits = 0;
  std::vector<std::pair<SyntaxUnit, std::vector<uint8_t>>> contextUnits;  // context units with their bytes
  std::vector<uint8_t> retained;           // stream bytes from offset 0
  bool retainedTruncated = false;
  std::map<int64_t, Av1FrameHeader> av1Headers;  // OBU header stream offset -> parsed frame header
  int64_t bytesSeen = 0;

  // DPB
  H264DpbModel h264Dpb;
  HevcDpbModel hevcDpb;
  Av1DpbModel av1Dpb;
  Mpeg2DpbModel mpeg2Dpb;
  bool havePendingSnapshot = false;
  DpbSnapshot pendingSnapshot;
  std::vector<DpbSnapshot> snapshots;
  std::vector<int64_t> finalOutputs;

  // CPB
  bool havePendingCpb = false;
  CpbPictureInput pendingCpb;
  std::vector<CpbPictureInput> cpbInputs;
  int firstVbvDelay = -1;

  // stream statistics
  StreamStatsAccumulator stats;
  int bitDepth = 8;
  int chromaFormatIdc = 1;
  std::vector<std::pair<int64_t, int64_t>> pictureOffsets;  // (byteOffset, decodeIndex)
  int64_t hookCounter = 0;   // pictures seen by the hooks (= decode index of the next picture)

 private:
  void storeSnapshot(DpbSnapshot&& s);
  void scan(const uint8_t* data, size_t size);
  void addUnits(std::vector<SyntaxUnitScanner::Output>& out);
};

}  // namespace codec
}  // namespace mats
