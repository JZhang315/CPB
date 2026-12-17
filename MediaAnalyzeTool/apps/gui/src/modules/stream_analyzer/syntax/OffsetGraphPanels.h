// "Graphics" and "Time Dynamics" docks of the Syntax workspace: timing values over the byte offset of the stream,
// read from mats::ts::TsAnalyzer::offsetSeries() and decimated per visible range with mats::ts::decimateMinMax().
#pragma once
#include <QHash>
#include <QWidget>
#include <memory>
#include <vector>

#include "mats/ts/TimingSeries.h"

class QComboBox;
class QHBoxLayout;
class QLabel;

namespace mats {
namespace ts {
class TsAnalyzer;
}
}  // namespace mats

namespace mats::gui {
class SaOffsetPlot;
}

namespace mats::gui::sa {

class GraphicsPanel : public QWidget {
  Q_OBJECT
 public:
  explicit GraphicsPanel(QWidget* parent = nullptr);
  void setAnalyzer(std::shared_ptr<mats::ts::TsAnalyzer> analyzer);
  // Adds a series (no-op when present). Returns false when the analyzer has no such series.
  bool addSeries(mats::ts::OffsetSeriesType type, int pid);
  void addDefaultSeries();  // PTS of the first video PID + PCR of its PCR PID
  void refresh();           // re-reads the series (call while the analysis grows)
  int seriesCount() const { return int(series_.size()); }
  SaOffsetPlot* plot() const { return plot_; }

 signals:
  void offsetClicked(qint64 offset);

 private:
  struct Entry {
    mats::ts::OffsetSeriesType type;
    int pid = 0;
    int plotId = 0;
    std::vector<mats::ts::OffsetSample> samples;
    QWidget* chip = nullptr;
  };
  void refillPids();
  void redecimate();
  void removeEntry(int plotId);
  void updateUnits();
  QWidget* makeChip(Entry& e);
  void updateChip(Entry& e);

  std::shared_ptr<mats::ts::TsAnalyzer> analyzer_;
  QComboBox* typeCombo_ = nullptr;
  QComboBox* pidCombo_ = nullptr;
  QHBoxLayout* chips_ = nullptr;
  SaOffsetPlot* plot_ = nullptr;
  std::vector<Entry> series_;
  int colorIndex_ = 0;
};

class TimeDynamicsPanel : public QWidget {
  Q_OBJECT
 public:
  enum class Mode { PtsOnly = 0, PtsDtsDynamics, PtsMinusPcr };
  explicit TimeDynamicsPanel(QWidget* parent = nullptr);
  void setAnalyzer(std::shared_ptr<mats::ts::TsAnalyzer> analyzer);
  void refresh();
  void setMode(Mode m);
  bool selectPid(int pid);
  int pointCount() const { return int(values_.size()); }
  SaOffsetPlot* plot() const { return plot_; }

 signals:
  void offsetClicked(qint64 offset);

 private:
  void refillPids();
  void reload();
  void redecimate();
  QString hoverText(double x, double y) const;

  std::shared_ptr<mats::ts::TsAnalyzer> analyzer_;
  QComboBox* modeCombo_ = nullptr;
  QComboBox* pidCombo_ = nullptr;
  QLabel* stats_ = nullptr;
  SaOffsetPlot* plot_ = nullptr;
  int plotId_ = 0;
  std::vector<mats::ts::OffsetSample> values_;  // plotted values (ms)
  std::vector<mats::ts::OffsetSample> pts_;     // PTS (90 kHz) of the PID for the hover text
};

}  // namespace mats::gui::sa
