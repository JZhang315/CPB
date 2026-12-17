#include "modules/vq_estimator/model/VqMetrics.h"

#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <memory>

#include "mats/quality/Vmaf.h"
#include "mats/yuv/YuvConvert.h"
#if defined(MATS_GUI_HAVE_MEDIA)
#include "mats/media/Scaler.h"
#endif

namespace mats::gui::vq {

using mats::quality::FrameMetrics;
using mats::quality::hasValue;
using mats::quality::MetricSet;

QString metricName(Metric m) {
  static const char* names[] = {"PSNR", "SSIM", "MS-SSIM", "MSE", "MSAD", "VQM", "NQI", "VMAF"};
  const int i = int(m);
  return i >= 0 && i < kMetricCount ? QString::fromLatin1(names[i]) : QString();
}

bool higherIsBetter(Metric m) { return !(m == Metric::Mse || m == Metric::Msad || m == Metric::Vqm); }

bool hasPlanes(Metric m) { return m == Metric::Psnr || m == Metric::Ssim || m == Metric::Mse || m == Metric::Msad; }

int metricDecimals(Metric m) {
  switch (m) {
    case Metric::Psnr:
    case Metric::Vmaf:
      return 3;
    case Metric::Mse:
    case Metric::Msad:
    case Metric::Vqm:
      return 4;
    default:
      return 5;
  }
}

MetricSet metricFlag(Metric m) {
  switch (m) {
    case Metric::Psnr: return MetricSet::Psnr;
    case Metric::Ssim: return MetricSet::Ssim;
    case Metric::MsSsim: return MetricSet::MsSsim;
    case Metric::Mse: return MetricSet::Mse;
    case Metric::Msad: return MetricSet::Msad;
    case Metric::Vqm: return MetricSet::Vqm;
    case Metric::Nqi: return MetricSet::Nqi;
    case Metric::Vmaf: return MetricSet::Vmaf;
    default: return MetricSet::None;
  }
}

bool vmafAvailable() { return mats::quality::VmafScorer::isAvailable(); }

double metricValue(const FrameMetrics& fm, Metric m, int comp, double chromaWeight) {
  const double nan = mats::quality::kNoValue;
  const int c = qBound(0, comp, 3);
  switch (m) {
    case Metric::Psnr:
      return c < 3 ? fm.psnr[c] : fm.psnrAvg;
    case Metric::Ssim:
      return c < 3 ? fm.ssim[c] : fm.ssimAvg;
    case Metric::Mse:
      return c < 3 ? fm.mse[c] : fm.mseAvg;
    case Metric::Msad: {
      if (c < 3) return fm.msad[c];
      if (!hasValue(fm.msad[0])) return nan;
      if (!hasValue(fm.msad[1]) || !hasValue(fm.msad[2]) || chromaWeight <= 0) return fm.msad[0];
      return (fm.msad[0] + chromaWeight * (fm.msad[1] + fm.msad[2])) / (1.0 + 2.0 * chromaWeight);
    }
    case Metric::MsSsim:
      return c == 0 || c == 3 ? fm.msSsim : nan;
    case Metric::Vqm:
      return c == 0 || c == 3 ? fm.vqm : nan;
    case Metric::Nqi:
      return c == 0 || c == 3 ? fm.nqi : nan;
    case Metric::Vmaf:
      return c == 0 || c == 3 ? fm.vmaf : nan;
    default:
      return nan;
  }
}

double sequenceValue(const mats::quality::SequenceMetrics& s, Metric m, int comp, bool apsnr, double chromaWeight) {
  const double nan = mats::quality::kNoValue;
  const int c = qBound(0, comp, 3);
  auto mean = [](const RunningStats& r) { return r.count() ? r.mean() : mats::quality::kNoValue; };
  switch (m) {
    case Metric::Psnr:
      if (apsnr) return c < 3 ? s.sequencePsnr[c] : s.sequencePsnrAvg;
      return c < 3 ? mean(s.psnr[c]) : mean(s.psnrAvg);
    case Metric::Ssim:
      return c < 3 ? mean(s.ssim[c]) : mean(s.ssimAvg);
    case Metric::Mse:
      return c < 3 ? mean(s.mse[c]) : mean(s.mseAvg);
    case Metric::Msad: {
      if (c < 3) return mean(s.msad[c]);
      const double y = mean(s.msad[0]), u = mean(s.msad[1]), v = mean(s.msad[2]);
      if (!hasValue(y)) return nan;
      if (!hasValue(u) || !hasValue(v) || chromaWeight <= 0) return y;
      return (y + chromaWeight * (u + v)) / (1.0 + 2.0 * chromaWeight);
    }
    case Metric::MsSsim:
      return c == 0 || c == 3 ? mean(s.msSsim) : nan;
    case Metric::Vqm:
      return c == 0 || c == 3 ? mean(s.vqm) : nan;
    case Metric::Nqi:
      return c == 0 || c == 3 ? mean(s.nqi) : nan;
    case Metric::Vmaf:
      return c == 0 || c == 3 ? mean(s.vmaf) : nan;
    default:
      return nan;
  }
}

mats::Status adaptFrame(const mats::VideoFrame& in, int w, int h, mats::PixelFormat format, mats::VideoFrame* out) {
  if (in.width == w && in.height == h && in.format == format) {
    *out = in;
    return mats::Status::Ok();
  }
  if (in.width == w && in.height == h) return mats::yuv::convertFormat(in, format, out);
#if defined(MATS_GUI_HAVE_MEDIA)
  mats::Status s = mats::media::scaleFrame(in, format, w, h, out, mats::media::ScaleAlgo::Bicubic);
  if (s.ok()) return s;
#endif
  mats::VideoFrame scaled;
  mats::Status s2 = mats::yuv::scaleFrameBilinear(in, w, h, &scaled);
  if (!s2.ok()) return s2;
  if (scaled.format == format) {
    *out = std::move(scaled);
    return mats::Status::Ok();
  }
  return mats::yuv::convertFormat(scaled, format, out);
}

mats::Status runComparison(const RunConfig& cfg, const std::atomic<bool>* cancel, const FrameCallback& onFrame, RunResult* out) {
  *out = RunResult();
  out->metrics = cfg.metrics;
  const bool haveRaw = cfg.raw.isSet();
  const InputSpec& refSpec = haveRaw ? cfg.raw : cfg.a;
  std::vector<const InputSpec*> dists;
  if (haveRaw) {
    if (cfg.a.isSet()) {
      dists.push_back(&cfg.a);
      out->names << QStringLiteral("A - RAW");
      out->distInput << 0;
    }
    if (cfg.b.isSet()) {
      dists.push_back(&cfg.b);
      out->names << QStringLiteral("B - RAW");
      out->distInput << 1;
    }
  } else if (cfg.a.isSet() && cfg.b.isSet()) {
    dists.push_back(&cfg.b);
    out->names << QStringLiteral("B - A");
    out->distInput << 1;
  }
  if (!refSpec.isSet() || dists.empty())
    return mats::Status::Error("set a RAW reference and Stream A (and/or B), or Streams A and B without RAW");

  FrameReader ref;
  mats::Status s = ref.open(refSpec);
  if (!s.ok()) return mats::Status::Error("reference " + refSpec.path.toStdString() + ": " + s.message());
  std::vector<std::unique_ptr<FrameReader>> readers;
  for (const InputSpec* d : dists) {
    readers.push_back(std::make_unique<FrameReader>());
    s = readers.back()->open(*d);
    if (!s.ok()) return mats::Status::Error(d->path.toStdString() + ": " + s.message());
  }
  out->refWidth = ref.width();
  out->refHeight = ref.height();
  out->fps = ref.fps();
  const mats::PixelFormatInfo& refInfo = mats::pixelFormatInfo(ref.pixelFormat());
  out->chromaWeight = refInfo.hasChroma && !refInfo.isRgb ? 1.0 / double((1 << refInfo.chromaShiftX) * (1 << refInfo.chromaShiftY)) : 0.0;
  for (size_t k = 0; k < readers.size(); ++k) {
    const FrameReader& r = *readers[k];
    const QString who = out->names[int(k)].left(1);
    if (r.width() != ref.width() || r.height() != ref.height())
      out->notes << QStringLiteral("%1 scaled from %2x%3 to %4x%5").arg(who).arg(r.width()).arg(r.height()).arg(ref.width()).arg(ref.height());
    else if (r.pixelFormat() != ref.pixelFormat())
      out->notes << QStringLiteral("%1 converted from %2 to %3")
                        .arg(who, QString::fromLatin1(mats::pixelFormatInfo(r.pixelFormat()).name), QString::fromLatin1(refInfo.name));
  }

  // total frames: shortest known input
  int64_t total = ref.frameCount();
  for (const auto& r : readers)
    if (r->frameCount() > 0) total = total > 0 ? std::min(total, r->frameCount()) : r->frameCount();
  if (cfg.maxFrames > 0) total = total > 0 ? std::min(total, cfg.maxFrames) : cfg.maxFrames;

  MetricSet set = MetricSet::None;
  for (int m = 0; m < kMetricCount; ++m)
    if (cfg.metrics & (1u << m)) set = set | metricFlag(Metric(m));
  if (mats::quality::has(set, MetricSet::Psnr)) set = set | MetricSet::Mse;  // APSNR needs the MSE
  const bool wantVmaf = mats::quality::has(set, MetricSet::Vmaf);
  set = set & ~MetricSet::Vmaf;

  std::vector<std::unique_ptr<mats::quality::VmafScorer>> vmaf;
  if (wantVmaf) {
    if (!mats::quality::VmafScorer::isAvailable()) {
      out->vmafStatus = QStringLiteral("VMAF unavailable: %1").arg(QString::fromStdString(mats::quality::VmafScorer::availabilityInfo()));
    } else {
      for (size_t k = 0; k < readers.size(); ++k) {
        vmaf.push_back(std::make_unique<mats::quality::VmafScorer>());
        const mats::Status vs = vmaf.back()->open(mats::quality::VmafOptions());
        if (!vs.ok()) {
          out->vmafStatus = QStringLiteral("VMAF: %1").arg(QString::fromStdString(vs.message()));
          vmaf.clear();
          break;
        }
      }
      if (!vmaf.empty()) out->vmafStatus = QString::fromStdString(vmaf.front()->backendInfo());
    }
  }

  // ROI aligned to the chroma grid and clipped
  QRect roi = cfg.roi;
  if (roi.isValid() && roi.width() > 0 && roi.height() > 0) {
    const int mx = (1 << refInfo.chromaShiftX) - 1, my = (1 << refInfo.chromaShiftY) - 1;
    int x0 = roi.x() & ~mx, y0 = roi.y() & ~my;
    int x1 = (roi.x() + roi.width() + mx) & ~mx, y1 = (roi.y() + roi.height() + my) & ~my;
    x0 = qBound(0, x0, ref.width());
    y0 = qBound(0, y0, ref.height());
    x1 = qBound(x0, x1, ref.width());
    y1 = qBound(y0, y1, ref.height());
    roi = QRect(x0, y0, x1 - x0, y1 - y0);
    if (roi.width() < 8 || roi.height() < 8) roi = QRect();
    if (roi == QRect(0, 0, ref.width(), ref.height())) roi = QRect();
  } else {
    roi = QRect();
  }
  out->roi = roi;

  out->frames.assign(dists.size(), {});
  if (total > 0)
    for (auto& v : out->frames) v.reserve(size_t(total));
  mats::VideoFrame refFrame, refCrop, distFrame, adapted, distCrop;
  std::vector<FrameMetrics> current(dists.size());
  int64_t index = 0;
  while (total <= 0 || index < total) {
    if (cancel && cancel->load()) {
      out->cancelled = true;
      break;
    }
    if (!ref.next(&refFrame)) break;
    const mats::VideoFrame* refUse = &refFrame;
    if (roi.isValid()) {
      if (!mats::yuv::cropFrame(refFrame, roi.x(), roi.y(), roi.width(), roi.height(), &refCrop).ok()) return mats::Status::Error("ROI crop failed");
      refUse = &refCrop;
    }
    bool eof = false;
    for (size_t k = 0; k < readers.size(); ++k) {
      if (!readers[k]->next(&distFrame)) {
        eof = true;
        break;
      }
      s = adaptFrame(distFrame, refFrame.width, refFrame.height, refFrame.format, &adapted);
      if (!s.ok()) return mats::Status::Error(out->names[int(k)].toStdString() + ": " + s.message());
      const mats::VideoFrame* distUse = &adapted;
      if (roi.isValid()) {
        if (!mats::yuv::cropFrame(adapted, roi.x(), roi.y(), roi.width(), roi.height(), &distCrop).ok()) return mats::Status::Error("ROI crop failed");
        distUse = &distCrop;
      }
      FrameMetrics fm;
      s = mats::quality::computeFrameMetrics(*refUse, *distUse, set, &fm);
      if (!s.ok()) return mats::Status::Error(out->names[int(k)].toStdString() + ": " + s.message());
      fm.index = index;
      fm.timeSec = double(index) / out->fps;
      if (k < vmaf.size()) vmaf[k]->pushPair(*refUse, *distUse, index);
      current[k] = fm;
    }
    if (eof) break;
    for (size_t k = 0; k < readers.size(); ++k) out->frames[k].push_back(current[k]);
    ++index;
    if (onFrame) onFrame(index - 1, total, current);
  }
  out->framesCompared = index;

  for (size_t k = 0; k < vmaf.size(); ++k) {
    const mats::Status vs = vmaf[k]->finish();
    if (!vs.ok()) {
      out->vmafStatus = QStringLiteral("VMAF: %1").arg(QString::fromStdString(vs.message()));
      break;
    }
    for (FrameMetrics& fm : out->frames[k]) fm.vmaf = vmaf[k]->scoreAt(fm.index);
  }
  out->sequence.assign(dists.size(), mats::quality::SequenceMetrics());
  for (size_t k = 0; k < dists.size(); ++k) {
    for (const FrameMetrics& fm : out->frames[k]) out->sequence[k].add(fm);
    out->sequence[k].finish();
  }
  if (index == 0 && !out->cancelled) return mats::Status::Error("no frame could be read from the inputs");
  return mats::Status::Ok();
}

}  // namespace mats::gui::vq
