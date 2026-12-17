// Raw YUV / Y4M source of the YUV Viewer (A or B). Two mats::yuv::YuvReader instances (display, thumbnails), each
// guarded by its own mutex so the navigation strip never blocks frame display. Rendering helpers run on worker
// threads: frame -> BGRA for one output component (mats::yuv::toBgra8), difference pictures (mats::yuv diff),
// thumbnails (nearest-neighbour downscale before conversion, cheap even for 4K).
#pragma once
#include <QImage>
#include <QString>
#include <memory>
#include <mutex>

#include "mats/core/Frame.h"
#include "mats/core/Status.h"
#include "mats/yuv/YuvConvert.h"
#include "mats/yuv/YuvDiff.h"
#include "mats/yuv/YuvFormat.h"
#include "mats/yuv/YuvReader.h"

namespace mats::gui::yuvv {

class YuvViewerSource {
 public:
  mats::Status open(const QString& path, const mats::yuv::YuvFormat& format, int frameOffset);
  const QString& path() const { return path_; }
  const mats::yuv::YuvFormat& format() const { return format_; }
  int frameOffset() const { return offset_; }
  int64_t frameCount() const { return frames_; }
  mats::Status read(int64_t index, mats::VideoFrame* out);
  QImage thumbnail(int64_t index, int maxW, int maxH);

 private:
  QString path_;
  mats::yuv::YuvFormat format_;
  int offset_ = 0;
  int64_t frames_ = 0;
  std::mutex displayMutex_, thumbMutex_;
  mats::yuv::YuvReader display_, thumbs_;
};

enum class DiffMode { None = 0, Absolute, Signed, Heatmap };

struct ViewRequest {
  int64_t index = 0;
  mats::yuv::ComponentView view = mats::yuv::ComponentView::Color;
  DiffMode diff = DiffMode::Absolute;
  int diffPlane = 0;
  double amplification = 4.0;
};

struct ViewResult {
  int64_t index = -1;
  std::shared_ptr<const mats::VideoFrame> a, b;  // b adapted to A's geometry / format
  QImage imageA, imageB, diff;
  QImage colourA, colourB;  // full colour (zoom panel tint), shares data with image* when view == Color
  QString errorA, errorB;
  double diffMeanAbs = -1.0;
  int diffMaxAbs = -1;
  double psnrY = -1.0;
  bool bScaled = false;
};

ViewResult renderView(const std::shared_ptr<YuvViewerSource>& a, const std::shared_ptr<YuvViewerSource>& b, const ViewRequest& req);
QImage renderFrame(const mats::VideoFrame& f, mats::yuv::ComponentView view);

}  // namespace mats::gui::yuvv
