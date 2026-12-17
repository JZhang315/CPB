// One stream of the Stream Compare module: bitstream statistics (vq::probeEncodedStream: VideoEsAnalyzer over a
// raw ES or the demuxed packets of a container) and per-frame content features (mats::quality::ContentAnalyzer on
// frames decoded through mats_media: mean luminance, movement = mean |Y(n) - Y(n-1)|, SI / TI), plus the derived
// chart series on a time axis (display order, t = frame / fps).
#pragma once
#include <QColor>
#include <QString>
#include <QVector>
#include <atomic>
#include <functional>
#include <vector>

#include "modules/vq_estimator/model/VqEsProbe.h"

namespace mats::gui::sc {

enum class Series { BitAllocation = 0, InstantBitrate, Luminance, Movement, LumaMovement, Sizes, Qp, Count };
constexpr int kSeriesCount = int(Series::Count);
QString seriesName(Series s);
QColor seriesColor(Series s);

struct ContentResult {
  std::vector<double> luma;      // per decoded frame (display order), 8-bit scale
  std::vector<double> movement;  // mean |Y(n) - Y(n-1)|, 0 for the first frame
  double lumaAvg = 0, siMax = 0, tiMax = 0, movementAvg = 0;
  QString decoder;
  QString error;
  bool cancelled = false;
};

// Decodes every video frame of `path` (mats_media) and runs ContentAnalyzer. progress: 0..1.
ContentResult analyzeContent(const QString& path, const std::atomic<bool>* cancel, const std::function<void(double)>& progress);

struct StreamData {
  int id = 0;
  QString path;
  bool demo = false;
  bool probeDone = false;
  vq::EsProbeResult probe;
  bool contentDone = false;
  bool contentRunning = false;
  double contentProgress = 0.0;
  ContentResult content;

  double fps() const { return probe.fps > 0 ? probe.fps : 25.0; }
  int frames() const { return int(probe.pictures.size()); }
  // Chart data (x = seconds of the slot start).
  void series(Series s, QVector<double>* x, QVector<double>* y) const;
  // Instant bitrate (bit/s) over a sliding window of `windowSec` in display order.
  std::vector<double> instantBitrate(double windowSec = 1.0) const;
  QString headerTitle() const;
  QString headerDetail() const;
};

}  // namespace mats::gui::sc
