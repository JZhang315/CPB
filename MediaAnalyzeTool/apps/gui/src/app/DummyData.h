// Deterministic pseudo-random helpers used by selfTest() implementations to fill widgets with plausible data.
// Nothing here is used by real analysis paths.
#pragma once
#include <QColor>
#include <QImage>
#include <QPointF>
#include <QString>
#include <QVector>
#include <cstdint>

#include "mats/core/Event.h"
#include "mats/core/Json.h"

namespace mats::gui::dummy {

// Small deterministic LCG so self tests are reproducible and do not depend on QRandomGenerator seeding.
class Rng {
 public:
  explicit Rng(uint32_t seed = 12345u) : state_(seed ? seed : 1u) {}
  uint32_t next();
  int range(int lo, int hi);          // inclusive
  double uniform(double lo = 0.0, double hi = 1.0);
  double gaussian(double mean, double stddev);
  bool chance(double p);
 private:
  uint32_t state_;
};

// Time series of `count` points, x = 0..durationSec, noisy around `base` with amplitude `noise`.
QVector<QPointF> series(Rng& rng, int count, double durationSec, double base, double noise, double drift = 0.0);
// Test image: colour bars + moving circle (BGRA / Format_ARGB32).
QImage testImage(int width, int height, int frameIndex = 0);
// Random mats::Event with plausible category/code/severity.
mats::Event event(Rng& rng, int index, const QString& source = QStringLiteral("selftest"));
// Nested JSON document exercising all value types.
mats::Json sampleJson();
// Sample TS bytes: `packets` x 188 bytes with sync bytes and a synthetic PAT in the first packet.
QByteArray tsPackets(Rng& rng, int packets);

}  // namespace mats::gui::dummy
