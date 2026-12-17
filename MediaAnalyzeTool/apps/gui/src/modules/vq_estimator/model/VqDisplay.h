// Picture loading for the VQ Estimator views (A / Diff / B / RAW). Runs on a worker thread: reads the frame of
// every input (own FrameReaders, guarded by a mutex), adapts A/B to the reference geometry (RAW, else A),
// converts to BGRA and renders the difference picture with mats::yuv (absolute / amplified / temperature heatmap,
// per component).
#pragma once
#include <QImage>
#include <QString>
#include <memory>
#include <mutex>

#include "mats/core/Frame.h"
#include "mats/yuv/YuvConvert.h"
#include "mats/yuv/YuvDiff.h"
#include "modules/vq_estimator/model/VqInput.h"

namespace mats::gui::vq {

enum class DiffView { None = 0, Absolute, Amplified, Heatmap };
enum class DiffPair { ARaw = 0, BRaw, AB };
enum InputSlot { SlotA = 0, SlotB = 1, SlotRaw = 2, SlotCount = 3 };

struct DisplayRequest {
  int64_t index = 0;
  DiffView diff = DiffView::Heatmap;
  DiffPair pair = DiffPair::ARaw;
  int plane = 0;              // 0 Y, 1 U, 2 V
  double amplification = 4.0; // Amplified / Heatmap
};

struct DisplayResult {
  int64_t index = -1;
  QImage image[SlotCount];
  QImage diff;
  std::shared_ptr<const mats::VideoFrame> frame[SlotCount];  // adapted to the reference geometry
  QString error[SlotCount];
  QString diffLabel;          // "A - RAW (heatmap, Y, x4)"
  double diffMeanAbs = -1.0;  // mean |a-b| of the selected plane
  int refWidth = 0, refHeight = 0;
};

QImage bgraToImage(const std::vector<uint8_t>& bgra, int w, int h, int stride);
// Picture of a frame (BGRA via mats::yuv::toBgra8). Large frames (>= 1 Mpixel, e.g. 4K) are converted as
// chroma-aligned horizontal stripes in parallel (QtConcurrent), which keeps 4K playback fluid.
QImage frameToImage(const mats::VideoFrame& f, const mats::yuv::ConvertOptions& options = mats::yuv::ConvertOptions());
// Difference picture a - b (mats::yuv::diffToBgra8, striped in parallel like frameToImage) plus mean / max absolute
// difference of options.plane (nullable outputs).
QImage diffToImage(const mats::VideoFrame& a, const mats::VideoFrame& b, const mats::yuv::DiffOptions& options, double* meanAbs, int* maxAbs);

class DisplaySources {
 public:
  // Opens the inputs (unset specs are skipped). Returns a summary of errors (empty when all good).
  QString open(const InputSpec specs[SlotCount]);
  void close();
  int64_t frameCount() const;   // shortest known input, -1 unknown
  double fps() const;
  bool has(int slot) const;
  DisplayResult load(const DisplayRequest& req);

 private:
  mutable std::mutex mutex_;
  std::unique_ptr<FrameReader> readers_[SlotCount];
};

}  // namespace mats::gui::vq
