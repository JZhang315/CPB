#include "modules/vq_estimator/model/VqDemoData.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "app/DummyData.h"

namespace mats::gui::vq {

namespace {

constexpr int kW = 192, kH = 108, kFrames = 16;

// Reference picture n: diagonal gradient, moving disc, chroma ramps (I420).
void makeReference(int n, std::vector<uint8_t>* out) {
  out->assign(size_t(kW) * kH * 3 / 2, 0);
  uint8_t* y = out->data();
  uint8_t* u = y + kW * kH;
  uint8_t* v = u + (kW / 2) * (kH / 2);
  const double cx = 30 + n * 8.0, cy = 54 + 20 * std::sin(n * 0.4);
  for (int j = 0; j < kH; ++j)
    for (int i = 0; i < kW; ++i) {
      double val = 40 + (i + j + n * 3) % 160;
      const double d = std::hypot(i - cx, j - cy);
      if (d < 18) val = 220 - d * 2;
      if ((i / 12 + j / 12) % 2 == 0 && j > 80) val = 16 + (i * 3) % 200;
      y[j * kW + i] = uint8_t(std::lround(std::min(235.0, std::max(16.0, val))));
    }
  for (int j = 0; j < kH / 2; ++j)
    for (int i = 0; i < kW / 2; ++i) {
      u[j * (kW / 2) + i] = uint8_t(90 + (i * 2 + n) % 80);
      v[j * (kW / 2) + i] = uint8_t(100 + (j * 3) % 70);
    }
}

// Distortion: gaussian noise (sigma) + 8x8 block flattening of a share of blocks.
void distort(const std::vector<uint8_t>& ref, double sigma, double blockShare, dummy::Rng& rng, std::vector<uint8_t>* out) {
  *out = ref;
  uint8_t* y = out->data();
  for (int by = 0; by < kH / 8; ++by)
    for (int bx = 0; bx < kW / 8; ++bx) {
      if (!rng.chance(blockShare)) continue;
      int sum = 0;
      for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 8; ++i) sum += y[(by * 8 + j) * kW + bx * 8 + i];
      for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 8; ++i) y[(by * 8 + j) * kW + bx * 8 + i] = uint8_t(sum / 64);
    }
  for (uint8_t& s : *out) s = uint8_t(std::lround(std::min(255.0, std::max(0.0, s + rng.gaussian(0.0, sigma)))));
}

bool writeFile(const QString& path, const std::vector<std::vector<uint8_t>>& frames, QString* error) {
  QFile f(path);
  if (QFileInfo(path).size() == qint64(frames.size() * frames.front().size())) return true;  // reuse
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  for (const auto& fr : frames) f.write(reinterpret_cast<const char*>(fr.data()), qint64(fr.size()));
  return true;
}

}  // namespace

bool VqDemoData::writeFiles(DemoFiles* out, QString* error) {
  const QString dir = QDir::temp().filePath(QStringLiteral("mats_vq_demo"));
  QDir().mkpath(dir);
  out->raw = QDir(dir).filePath(QStringLiteral("demo_ref_%1x%2_yuv420p_25fps.yuv").arg(kW).arg(kH));
  out->a = QDir(dir).filePath(QStringLiteral("demo_A_%1x%2_yuv420p_25fps.yuv").arg(kW).arg(kH));
  out->b = QDir(dir).filePath(QStringLiteral("demo_B_%1x%2_yuv420p_25fps.yuv").arg(kW).arg(kH));
  out->width = kW;
  out->height = kH;
  out->frames = kFrames;
  dummy::Rng rng(4242);
  std::vector<std::vector<uint8_t>> ref(kFrames), a(kFrames), b(kFrames);
  for (int n = 0; n < kFrames; ++n) {
    makeReference(n, &ref[size_t(n)]);
    distort(ref[size_t(n)], 2.0 + (n % 4), 0.05, rng, &a[size_t(n)]);
    distort(ref[size_t(n)], 4.0 + (n % 8 == 0 ? 0 : 2), 0.25, rng, &b[size_t(n)]);
  }
  return writeFile(out->raw, ref, error) && writeFile(out->a, a, error) && writeFile(out->b, b, error);
}

EsProbeResult VqDemoData::probe(int stream, int frames, int width, int height) {
  EsProbeResult r;
  r.ok = true;
  r.path = stream == 0 ? QStringLiteral("demo stream A (synthetic)") : QStringLiteral("demo stream B (synthetic)");
  r.inputMode = QStringLiteral("demo data");
  r.codec = stream == 0 ? QStringLiteral("hevc") : QStringLiteral("h264");
  r.codecLong = r.codec;
  r.codecDisplay = QStringLiteral("demo ") + codecDisplayName(r.codec);
  r.profile = QStringLiteral("Main");
  r.chroma = QStringLiteral("4:2:0");
  r.width = width;
  r.height = height;
  r.fps = 25.0;
  r.durationSec = frames / 25.0;
  dummy::Rng rng(stream == 0 ? 77u : 99u);
  for (int i = 0; i < frames; ++i) {
    EsPicture p;
    p.decodeIndex = i;
    p.displayIndex = i;
    p.type = i % 8 == 0 ? 'I' : (i % 2 == 0 ? 'P' : 'B');
    const double base = p.type == 'I' ? 9000 : p.type == 'P' ? 3000 : 1200;
    p.bytes = int64_t(base * (stream == 0 ? 1.0 : 0.6) * rng.uniform(0.8, 1.2));
    p.qp = (p.type == 'I' ? 26 : p.type == 'P' ? 29 : 31) + (stream == 0 ? 0 : 4);
    r.pictures.push_back(p);
  }
  computeStats(&r);
  r.headers = mats::Json::object().set("demo", "synthetic stream - no headers");
  return r;
}

void VqDemoData::computeStats(EsProbeResult* r) {
  mats::codec::StreamStats st;
  const int frames = int(r->pictures.size());
  const double fps = r->fps > 0 ? r->fps : 25.0;
  st.pictureCount = frames;
  st.frameRate = fps;
  st.durationSec = frames / fps;
  st.width = r->width;
  st.height = r->height;
  double qpSum = 0;
  int qpN = 0;
  int64_t total = 0;
  st.bitsMin = std::numeric_limits<int64_t>::max();
  for (int i = 0; i < frames; ++i) {
    const EsPicture& p = r->pictures[size_t(i)];
    if (p.qp >= 0) {
      qpSum += p.qp;
      ++qpN;
      st.qpMin = st.qpMin < 0 ? p.qp : std::min(st.qpMin, p.qp);
      st.qpMax = std::max(st.qpMax, p.qp);
    }
    total += p.bytes;
    mats::codec::FrameTypeStreamStats& t = p.type == 'I' ? st.i : p.type == 'P' ? st.p : st.b;
    ++t.count;
    t.bytes += p.bytes;
    if (p.bytes * 8 > st.bitsMax) {
      st.bitsMax = p.bytes * 8;
      st.bitsMaxIndex = i;
    }
    if (p.bytes * 8 < st.bitsMin) {
      st.bitsMin = p.bytes * 8;
      st.bitsMinIndex = i;
    }
  }
  const double raw = double(r->width) * r->height * 1.5;
  for (mats::codec::FrameTypeStreamStats* t : {&st.i, &st.p, &st.b}) {
    t->countShare = frames ? double(t->count) / frames : 0.0;
    t->sizeAvg = t->count ? double(t->bytes) / double(t->count) : 0.0;
    t->bitsShare = total ? double(t->bytes) / double(total) : 0.0;
    t->encodeRatio = t->sizeAvg > 0 ? raw / t->sizeAvg : 0.0;
  }
  st.all.count = frames;
  st.all.bytes = total;
  st.all.sizeAvg = frames ? double(total) / frames : 0.0;
  st.all.encodeRatio = st.all.sizeAvg > 0 ? raw / st.all.sizeAvg : 0.0;
  st.bitsAvg = frames ? double(total) * 8.0 / frames : 0.0;
  st.avgBitrateBps = st.bitsAvg * fps;
  st.instantBitrateMaxBps = st.avgBitrateBps * 1.3;
  st.instantBitrateMinBps = st.avgBitrateBps * 0.7;
  st.qpAvg = qpN ? qpSum / qpN : -1;
  r->stats = st;
  r->durationSec = st.durationSec;
}

}  // namespace mats::gui::vq
