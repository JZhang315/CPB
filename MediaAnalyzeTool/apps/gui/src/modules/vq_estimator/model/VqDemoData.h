// Demo content for the Video Quality Estimator selftest / demo: three small synthetic raw YUV files written to the
// temp directory (reference + two distortions) and synthetic "encoded stream" panels for A and B. The files go
// through the real reader / metric / display paths; only the Stream A/B bitstream panels are synthetic (labelled).
#pragma once
#include <QString>

#include "modules/vq_estimator/model/VqEsProbe.h"

namespace mats::gui::vq {

struct DemoFiles {
  QString raw, a, b;
  int width = 0, height = 0, frames = 0;
};

class VqDemoData {
 public:
  // Writes (or reuses) the demo files. Returns false and fills *error on I/O failure.
  static bool writeFiles(DemoFiles* out, QString* error = nullptr);
  // Synthetic bitstream statistics for the side panels (stream 0 = A, 1 = B), clearly marked as demo.
  static EsProbeResult probe(int stream, int frames, int width, int height);
  // Recomputes the StreamStats of a synthetic result from its pictures (types / sizes / QP).
  static void computeStats(EsProbeResult* r);
};

}  // namespace mats::gui::vq
