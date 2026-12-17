// Bottom docks of the Stream Analyzer workspace: EIT Now/Next table, bitrate plot (TS / payload / stuffing), PCR timing
// plot and ETR 290 grid (the latter two reuse the generic widgets and are fed from AnalyzerModel).
#pragma once
#include <QWidget>

class QComboBox;

namespace mats::gui {
class Etr290GridWidget;
class PlotWidget;
class TableWidgetBase;
}  // namespace mats::gui

namespace mats::gui::sa {

class AnalyzerModel;
struct BitrateSample;

class EitNowNextPanel : public QWidget {
  Q_OBJECT
 public:
  EitNowNextPanel(AnalyzerModel* model, QWidget* parent = nullptr);
  int rowCount() const;

 signals:
  void eventActivated(int serviceId, int eventId);

 private:
  void rebuild();
  AnalyzerModel* model_;
  QComboBox* tsCombo_ = nullptr;
  TableWidgetBase* table_ = nullptr;
};

class BitratePanel : public QWidget {
  Q_OBJECT
 public:
  BitratePanel(AnalyzerModel* model, QWidget* parent = nullptr);
  PlotWidget* plot() const { return plot_; }

 private:
  void reload();
  void append(const BitrateSample& s);
  AnalyzerModel* model_;
  PlotWidget* plot_ = nullptr;
  int ts_ = -1, payload_ = -1, stuffing_ = -1;
};

class PcrPanel : public QWidget {
  Q_OBJECT
 public:
  PcrPanel(AnalyzerModel* model, QWidget* parent = nullptr);

 private:
  void reload();
  AnalyzerModel* model_;
  PlotWidget* interval_ = nullptr;
  PlotWidget* accuracy_ = nullptr;
  int intervalSeries_ = -1, accuracySeries_ = -1;
};

class Etr290Panel : public QWidget {
  Q_OBJECT
 public:
  Etr290Panel(AnalyzerModel* model, QWidget* parent = nullptr);
  Etr290GridWidget* grid() const { return grid_; }

 private:
  void reload();
  AnalyzerModel* model_;
  Etr290GridWidget* grid_ = nullptr;
};

}  // namespace mats::gui::sa
