#include "modules/yuv_viewer/model/YuvViewerSource.h"

#include <QFuture>
#include <QtConcurrent>
#include <algorithm>
#include <cmath>

#include "mats/quality/Metrics.h"
#include "modules/vq_estimator/model/VqDisplay.h"
#include "modules/vq_estimator/model/VqMetrics.h"

namespace mats::gui::yuvv {

mats::Status YuvViewerSource::open(const QString& path, const mats::yuv::YuvFormat& format, int frameOffset) {
  path_ = path;
  offset_ = std::max(0, frameOffset);
  const std::string p = path.toStdString();
  mats::Status s = display_.openAuto(p, format.valid() ? &format : nullptr);
  if (!s.ok()) return s;
  s = thumbs_.openAuto(p, format.valid() ? &format : nullptr);
  if (!s.ok()) return s;
  format_ = display_.format();
  frames_ = std::max<int64_t>(0, display_.frameCount() - offset_);
  return mats::Status::Ok();
}

mats::Status YuvViewerSource::read(int64_t index, mats::VideoFrame* out) {
  std::lock_guard<std::mutex> lock(displayMutex_);
  if (index < 0 || index >= frames_) return mats::Status::Error("frame index out of range");
  return display_.readFrame(index + offset_, out);
}

QImage YuvViewerSource::thumbnail(int64_t index, int maxW, int maxH) {
  mats::VideoFrame f;
  {
    std::lock_guard<std::mutex> lock(thumbMutex_);
    if (index < 0 || index >= frames_) return QImage();
    if (!thumbs_.readFrame(index + offset_, &f).ok()) return QImage();
  }
  if (!f.valid() || maxW <= 0 || maxH <= 0) return QImage();
  const double s = std::min(double(maxW) / f.width, double(maxH) / f.height);
  const int tw = std::max(2, int(f.width * s) & ~1), th = std::max(2, int(f.height * s) & ~1);
  mats::VideoFrame small;
  if (!mats::yuv::scaleFrameNearest(f, tw, th, &small).ok()) return QImage();
  return vq::frameToImage(small);
}

QImage renderFrame(const mats::VideoFrame& f, mats::yuv::ComponentView view) {
  mats::yuv::ConvertOptions o;
  o.view = view;
  return vq::frameToImage(f, o);
}

ViewResult renderView(const std::shared_ptr<YuvViewerSource>& a, const std::shared_ptr<YuvViewerSource>& b, const ViewRequest& req) {
  ViewResult r;
  r.index = req.index;
  // 1. read (each source has its own reader + mutex) and adapt B to A's geometry / format
  std::shared_ptr<mats::VideoFrame> fa, fb;
  if (a) {
    fa = std::make_shared<mats::VideoFrame>();
    const mats::Status s = a->read(req.index, fa.get());
    if (!s.ok()) {
      r.errorA = QString::fromStdString(s.message());
      fa.reset();
    }
  }
  if (b) {
    mats::VideoFrame raw;
    const mats::Status s = b->read(req.index, &raw);
    if (s.ok()) {
      fb = std::make_shared<mats::VideoFrame>();
      if (fa) {
        r.bScaled = raw.width != fa->width || raw.height != fa->height;
        const mats::Status as = vq::adaptFrame(raw, fa->width, fa->height, fa->format, fb.get());
        if (!as.ok()) {
          r.errorB = QString::fromStdString(as.message());
          fb.reset();
        }
      } else {
        *fb = std::move(raw);
      }
    } else {
      r.errorB = QString::fromStdString(s.message());
    }
  }
  r.a = fa;
  r.b = fb;
  // 2. pictures of A and B on pool threads while the difference is computed here (each is striped internally)
  auto render = [&req](const std::shared_ptr<mats::VideoFrame>& f, QImage* colour, QImage* image) {
    if (!f) return;
    *colour = renderFrame(*f, mats::yuv::ComponentView::Color);
    *image = req.view == mats::yuv::ComponentView::Color ? *colour : renderFrame(*f, req.view);
  };
  QFuture<void> ja = QtConcurrent::run([&]() { render(fa, &r.colourA, &r.imageA); });
  QFuture<void> jb = QtConcurrent::run([&]() { render(fb, &r.colourB, &r.imageB); });
  if (fa && fb && req.diff != DiffMode::None) {
    mats::yuv::DiffOptions o;
    o.plane = qBound(0, req.diffPlane, 2);
    o.amplification = req.diff == DiffMode::Absolute ? 1.0 : std::max(1.0, req.amplification);
    o.mode = req.diff == DiffMode::Heatmap ? mats::yuv::DiffMode::Heatmap
             : req.diff == DiffMode::Signed ? mats::yuv::DiffMode::SignedCentered
                                            : mats::yuv::DiffMode::Absolute;
    r.diff = vq::diffToImage(*fa, *fb, o, &r.diffMeanAbs, &r.diffMaxAbs);
    const double p = mats::quality::psnrCapped(*fa, *fb, 0);
    if (std::isfinite(p)) r.psnrY = p;
  }
  ja.waitForFinished();
  jb.waitForFinished();
  return r;
}

}  // namespace mats::gui::yuvv
