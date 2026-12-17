#include "modules/vq_estimator/model/VqDisplay.h"

#include <QStringList>
#include <QThread>
#include <QtConcurrent>
#include <atomic>
#include <algorithm>
#include <cstring>

#include "mats/yuv/YuvConvert.h"
#include "mats/yuv/YuvDiff.h"
#include "modules/vq_estimator/model/VqMetrics.h"

namespace mats::gui::vq {

QImage bgraToImage(const std::vector<uint8_t>& bgra, int w, int h, int stride) {
  if (w <= 0 || h <= 0 || bgra.size() < size_t(stride) * size_t(h)) return QImage();
  QImage img(w, h, QImage::Format_ARGB32);
  for (int y = 0; y < h; ++y) std::memcpy(img.scanLine(y), bgra.data() + size_t(y) * size_t(stride), size_t(w) * 4);
  return img;
}

namespace {

constexpr int64_t kStripeThresholdPixels = 1 << 20;

// Chroma-aligned stripe boundaries (rows) for parallel processing; one stripe for small frames.
std::vector<int> stripeRows(const mats::VideoFrame& f) {
  std::vector<int> rows{0};
  if (int64_t(f.width) * f.height >= kStripeThresholdPixels) {
    const int n = std::max(2, std::min(16, QThread::idealThreadCount()));
    const int step = std::max(16, (f.height / n + 15) & ~15);
    for (int y = step; y < f.height; y += step) rows.push_back(y);
  }
  rows.push_back(f.height);
  return rows;
}

// Runs fn(stripeIndex, y0, h) for every stripe (parallel when there is more than one).
template <typename Fn>
void forStripes(const std::vector<int>& rows, Fn fn) {
  const int n = int(rows.size()) - 1;
  if (n <= 1) {
    fn(0, rows[0], rows[1] - rows[0]);
    return;
  }
  std::vector<int> idx(size_t(n), 0);
  for (int i = 0; i < n; ++i) idx[size_t(i)] = i;
  QtConcurrent::blockingMap(idx, [&rows, &fn](int i) { fn(i, rows[size_t(i)], rows[size_t(i) + 1] - rows[size_t(i)]); });
}

void copyRows(QImage* img, int y0, const std::vector<uint8_t>& bgra, int w, int h, int stride) {
  for (int y = 0; y < h && y0 + y < img->height(); ++y)
    std::memcpy(img->scanLine(y0 + y), bgra.data() + size_t(y) * size_t(stride), size_t(w) * 4);
}

}  // namespace

QImage frameToImage(const mats::VideoFrame& f, const mats::yuv::ConvertOptions& options) {
  if (!f.valid()) return QImage();
  const std::vector<int> rows = stripeRows(f);
  if (rows.size() <= 2) {
    std::vector<uint8_t> bgra;
    int stride = 0;
    if (!mats::yuv::toBgra8(f, &bgra, &stride, options).ok()) return QImage();
    return bgraToImage(bgra, f.width, f.height, stride);
  }
  QImage img(f.width, f.height, QImage::Format_ARGB32);
  // the colour matrix must not depend on the stripe height (Auto picks BT.709 from 720 lines up)
  mats::yuv::ConvertOptions o = options;
  o.matrix = mats::yuv::resolveMatrix(f, options.matrix);
  o.range = mats::yuv::resolveRange(f, options.range);
  std::atomic<bool> ok{true};
  forStripes(rows, [&](int, int y0, int h) {
    mats::VideoFrame part;
    std::vector<uint8_t> bgra;
    int stride = 0;
    if (!mats::yuv::cropFrame(f, 0, y0, f.width, h, &part).ok() || !mats::yuv::toBgra8(part, &bgra, &stride, o).ok()) {
      ok = false;
      return;
    }
    copyRows(&img, y0, bgra, f.width, part.height, stride);
  });
  return ok ? img : QImage();
}

QImage diffToImage(const mats::VideoFrame& a, const mats::VideoFrame& b, const mats::yuv::DiffOptions& options, double* meanAbs, int* maxAbs) {
  if (meanAbs) *meanAbs = -1.0;
  if (maxAbs) *maxAbs = -1;
  if (!a.valid() || !b.valid() || a.width != b.width || a.height != b.height || a.format != b.format) return QImage();
  const std::vector<int> rows = stripeRows(a);
  const size_t n = rows.size() - 1;
  QImage img(a.width, a.height, QImage::Format_ARGB32);
  std::vector<double> sums(n, 0.0);
  std::vector<int64_t> counts(n, 0);
  std::vector<int> maxima(n, 0);
  std::atomic<bool> ok{true};
  const int plane = qBound(0, options.plane, 2);
  forStripes(rows, [&](int i, int y0, int h) {
    mats::VideoFrame pa, pb;
    const mats::VideoFrame* ua = &a;
    const mats::VideoFrame* ub = &b;
    if (n > 1) {
      if (!mats::yuv::cropFrame(a, 0, y0, a.width, h, &pa).ok() || !mats::yuv::cropFrame(b, 0, y0, b.width, h, &pb).ok()) {
        ok = false;
        return;
      }
      ua = &pa;
      ub = &pb;
    }
    std::vector<uint8_t> bgra;
    int stride = 0;
    if (!mats::yuv::diffToBgra8(*ua, *ub, options, &bgra, &stride).ok()) {
      ok = false;
      return;
    }
    copyRows(&img, y0, bgra, ua->width, ua->height, stride);
    mats::yuv::DiffStats st;
    if ((meanAbs || maxAbs) && mats::yuv::computeDiffStats(*ua, *ub, &st).ok() && plane < st.planes) {
      sums[size_t(i)] = st.plane[plane].meanAbs * double(st.plane[plane].totalSamples);
      counts[size_t(i)] = st.plane[plane].totalSamples;
      maxima[size_t(i)] = st.plane[plane].maxAbs;
    }
  });
  if (!ok) return QImage();
  double sum = 0;
  int64_t count = 0;
  int mx = 0;
  for (size_t i = 0; i < n; ++i) {
    sum += sums[i];
    count += counts[i];
    mx = std::max(mx, maxima[i]);
  }
  if (count > 0) {
    if (meanAbs) *meanAbs = sum / double(count);
    if (maxAbs) *maxAbs = mx;
  }
  return img;
}

QString DisplaySources::open(const InputSpec specs[SlotCount]) {
  std::lock_guard<std::mutex> lock(mutex_);
  QStringList errors;
  static const char* names[] = {"A", "B", "RAW"};
  for (int i = 0; i < SlotCount; ++i) {
    readers_[i].reset();
    if (!specs[i].isSet()) continue;
    auto r = std::make_unique<FrameReader>();
    const mats::Status s = r->open(specs[i]);
    if (!s.ok()) {
      errors << QStringLiteral("%1: %2").arg(QLatin1String(names[i]), QString::fromStdString(s.message()));
      continue;
    }
    readers_[i] = std::move(r);
  }
  return errors.join(QLatin1Char('\n'));
}

void DisplaySources::close() {
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto& r : readers_) r.reset();
}

bool DisplaySources::has(int slot) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return slot >= 0 && slot < SlotCount && readers_[slot] != nullptr;
}

int64_t DisplaySources::frameCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  int64_t n = -1;
  for (const auto& r : readers_)
    if (r && r->frameCount() > 0) n = n < 0 ? r->frameCount() : std::min(n, r->frameCount());
  return n;
}

double DisplaySources::fps() const {
  std::lock_guard<std::mutex> lock(mutex_);
  for (int i : {SlotRaw, SlotA, SlotB})
    if (readers_[i]) return readers_[i]->fps();
  return 25.0;
}

DisplayResult DisplaySources::load(const DisplayRequest& req) {
  std::lock_guard<std::mutex> lock(mutex_);
  DisplayResult res;
  res.index = req.index;
  mats::VideoFrame raw[SlotCount];
  bool ok[SlotCount] = {false, false, false};
  for (int i = 0; i < SlotCount; ++i) {
    if (!readers_[i]) continue;
    const mats::Status s = readers_[i]->readFrame(req.index, &raw[i]);
    if (!s.ok()) {
      res.error[i] = QString::fromStdString(s.message());
      continue;
    }
    ok[i] = true;
  }
  // reference geometry: RAW, else A, else B
  const int refSlot = ok[SlotRaw] ? SlotRaw : ok[SlotA] ? SlotA : ok[SlotB] ? SlotB : -1;
  if (refSlot < 0) return res;
  const mats::VideoFrame& ref = raw[refSlot];
  res.refWidth = ref.width;
  res.refHeight = ref.height;
  for (int i = 0; i < SlotCount; ++i) {
    if (!ok[i]) continue;
    auto adapted = std::make_shared<mats::VideoFrame>();
    if (i == refSlot) {
      *adapted = std::move(raw[i]);
    } else {
      const mats::Status s = adaptFrame(raw[i], ref.width, ref.height, ref.format, adapted.get());
      if (!s.ok()) {
        res.error[i] = QString::fromStdString(s.message());
        continue;
      }
    }
    res.image[i] = frameToImage(*adapted);
    res.frame[i] = adapted;
  }
  // difference picture
  int sa = SlotA, sb = SlotRaw;
  QString pairName = QStringLiteral("A - RAW");
  if (req.pair == DiffPair::BRaw) {
    sa = SlotB;
    pairName = QStringLiteral("B - RAW");
  } else if (req.pair == DiffPair::AB) {
    sa = SlotA;
    sb = SlotB;
    pairName = QStringLiteral("A - B");
  }
  if (req.diff == DiffView::None) {
    res.diffLabel = QStringLiteral("none");
    return res;
  }
  if (!res.frame[sa] || !res.frame[sb]) {
    res.diffLabel = QStringLiteral("%1: input missing").arg(pairName);
    return res;
  }
  mats::yuv::DiffOptions o;
  o.plane = qBound(0, req.plane, 2);
  o.amplification = req.diff == DiffView::Absolute ? 1.0 : std::max(1.0, req.amplification);
  o.mode = req.diff == DiffView::Heatmap ? mats::yuv::DiffMode::Heatmap : mats::yuv::DiffMode::Absolute;
  res.diff = diffToImage(*res.frame[sa], *res.frame[sb], o, &res.diffMeanAbs, nullptr);
  static const char* planes[] = {"Y", "U", "V"};
  static const char* modes[] = {"none", "absolute", "amplified", "temperature"};
  res.diffLabel = QStringLiteral("%1 (%2, %3%4)")
                      .arg(pairName, QLatin1String(modes[int(req.diff)]), QLatin1String(planes[o.plane]),
                           req.diff == DiffView::Absolute ? QString() : QStringLiteral(", x%1").arg(o.amplification));
  return res;
}

}  // namespace mats::gui::vq
