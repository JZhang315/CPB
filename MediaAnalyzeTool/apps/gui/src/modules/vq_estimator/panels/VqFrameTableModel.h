// Per-frame table of the Video Quality Estimator: Frame | type A | type B | <comparison> Y U V Avg ... for the
// selected metric, with a red -> green colour scale per column (direction from the metric). Reads the module's
// RunResult in place (call resetData() / rowsAppended() when it changes).
#pragma once
#include <QAbstractTableModel>
#include <QVector>

#include "modules/vq_estimator/model/VqMetrics.h"

namespace mats::gui::vq {

class VqFrameTableModel : public QAbstractTableModel {
  Q_OBJECT
 public:
  explicit VqFrameTableModel(QObject* parent = nullptr);

  void setSource(const RunResult* result);
  void setMetric(Metric m);
  Metric metric() const { return metric_; }
  void setFrameTypes(const QVector<char>& a, const QVector<char>& b);
  void resetData();
  void rowsAppended(int oldRows);
  // Column -> (comparison, component) or (-1, -1) for the leading columns.
  int comparisonOfColumn(int column, int* comp) const;

  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

  static QColor scaleColor(double t, bool dark);  // t 0 = worst (red) .. 1 = best (green)

 private:
  void computeRanges();
  double value(int row, int column) const;

  const RunResult* result_ = nullptr;
  Metric metric_ = Metric::Psnr;
  QVector<char> typesA_, typesB_;
  QVector<double> colMin_, colMax_;
  static constexpr int kLead = 3;  // Frame, type A, type B
};

}  // namespace mats::gui::vq
