#pragma once
// Picture level statistics for a "Stream" panel: per frame type counts / sizes / encode ratio / QP,
// bit allocation (bits per picture), instant bitrate over a sliding window, QP range and a per picture
// series for bar charts.
#include <cstdint>
#include <deque>
#include <vector>

#include "mats/core/Json.h"
#include "mats/codec/PictureInfo.h"

namespace mats {
namespace codec {

struct FrameTypeStreamStats {
  int64_t count = 0;
  double countShare = 0.0;       // 0..1 of all pictures
  int64_t bytes = 0;
  double sizeAvg = 0.0;          // bytes
  int64_t sizeMin = 0;
  int64_t sizeMax = 0;
  double encodeRatio = 0.0;      // raw (uncompressed) picture bytes / average coded bytes; 0 when the format is unknown
  double avgBitsPerFrame = 0.0;  // sizeAvg * 8 ("distribution (avg bits per frame)")
  double bitsShare = 0.0;        // 0..1 of the total coded bits
  double qpMin = -1.0;           // over PictureInfo::qp (-1 when no QP is known)
  double qpMax = -1.0;
  double qpAvg = -1.0;
  int64_t qpCount = 0;
  Json toJson() const;
};

// One picture of the per picture series (decode order).
struct PictureStatPoint {
  int64_t decodeIndex = 0;
  int64_t displayIndex = -1;     // as known when the picture was added (-1 when assigned later)
  char type = '?';               // 'I', 'P', 'B', ...
  int64_t bits = 0;
  double qp = -1.0;
  double timeSec = 0.0;          // presentation slot time used for the sliding window
  double instantBitrateBps = 0.0;
  bool windowFull = false;       // the sliding window covered a full window length
};

struct StreamStats {
  int64_t pictureCount = 0;
  double frameRate = 0.0;
  double durationSec = 0.0;
  double avgBitrateBps = 0.0;
  // picture format used for the encode ratio
  int width = 0;
  int height = 0;
  int bitDepth = 8;
  int chromaFormatIdc = 1;       // 0 4:0:0, 1 4:2:0, 2 4:2:2, 3 4:4:4
  int64_t rawPictureBytes = 0;   // width*height*(1 + 2/(SubWidthC*SubHeightC)) * bitDepth/8
  // per frame type (all = every picture; I includes SI, P includes SP, B includes BI)
  FrameTypeStreamStats all, i, p, b, other;
  // bit allocation: coded bits per picture
  int64_t bitsMax = 0;
  int64_t bitsMaxIndex = -1;     // decode index of the largest picture
  int64_t bitsMin = 0;
  int64_t bitsMinIndex = -1;
  double bitsAvg = 0.0;
  // instant bitrate (sliding window, bit/s). Max/min consider full windows only (all windows when none is full).
  double instantWindowSec = 1.0;
  double instantBitrateMaxBps = 0.0;
  int64_t instantBitrateMaxIndex = -1;
  double instantBitrateMinBps = 0.0;
  int64_t instantBitrateMinIndex = -1;
  // QP over all pictures
  double qpMin = -1.0;
  int64_t qpMinIndex = -1;
  double qpMax = -1.0;
  int64_t qpMaxIndex = -1;
  double qpAvg = -1.0;
  std::vector<PictureStatPoint> series;   // empty when the accumulator does not keep it
  Json toJson(bool includeSeries = false) const;
};

// Raw picture size in bytes (0 when width/height are unknown).
int64_t rawPictureBytes(int width, int height, int bitDepth, int chromaFormatIdc);

class StreamStatsAccumulator {
 public:
  // windowSec: instant bitrate window; maxSeries: number of per picture points kept (0 = unlimited,
  // older points are dropped first).
  explicit StreamStatsAccumulator(double windowSec = 1.0, size_t maxSeries = 0);
  void setFrameRate(double fps) { fps_ = fps; }
  void setPictureFormat(int width, int height, int bitDepth, int chromaFormatIdc);
  void setKeepSeries(bool keep) { keepSeries_ = keep; }
  // Pictures in decode order. Shown pictures advance the time slot (1/fps); without a frame rate the DTS
  // (90 kHz, when present) is used, else 25 fps is assumed.
  void add(const PictureInfo& pic);
  StreamStats result() const;
  void reset();

 private:
  double windowSec_;
  size_t maxSeries_;
  bool keepSeries_ = true;
  double fps_ = 0.0;
  int width_ = 0, height_ = 0, bitDepth_ = 8, chroma_ = 1;
  StreamStats s_;
  double qpSum_ = 0.0;
  int64_t qpCount_ = 0;
  double typeQpSum_[5] = {0, 0, 0, 0, 0};
  int64_t shown_ = 0;
  int64_t firstDts_ = INT64_MIN;
  struct WinEntry {
    double t;
    int64_t bits;
  };
  std::deque<WinEntry> window_;
  int64_t windowBits_ = 0;
  bool haveFullWindow_ = false;
  bool haveAnyWindow_ = false;
};

}  // namespace codec
}  // namespace mats
