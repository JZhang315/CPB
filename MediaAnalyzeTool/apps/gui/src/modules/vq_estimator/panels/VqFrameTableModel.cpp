#include "modules/vq_estimator/panels/VqFrameTableModel.h"

#include <QColor>
#include <cmath>
#include <limits>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"

namespace mats::gui::vq {

namespace {
const char* kComp[] = {"Y", "U", "V", "Avg"};
}

VqFrameTableModel::VqFrameTableModel(QObject* parent) : QAbstractTableModel(parent) {}

void VqFrameTableModel::setSource(const RunResult* result) {
  beginResetModel();
  result_ = result;
  endResetModel();
  computeRanges();
}

void VqFrameTableModel::setMetric(Metric m) {
  beginResetModel();
  metric_ = m;
  endResetModel();
  computeRanges();
}

void VqFrameTableModel::setFrameTypes(const QVector<char>& a, const QVector<char>& b) {
  typesA_ = a;
  typesB_ = b;
  if (rowCount() > 0) Q_EMIT dataChanged(index(0, 1), index(rowCount() - 1, 2));
}

void VqFrameTableModel::resetData() {
  beginResetModel();
  endResetModel();
  computeRanges();
}

void VqFrameTableModel::rowsAppended(int oldRows) {
  const int n = rowCount();
  if (n <= oldRows) return;
  beginInsertRows(QModelIndex(), oldRows, n - 1);
  endInsertRows();
  computeRanges();
  if (oldRows > 0) Q_EMIT dataChanged(index(0, kLead), index(oldRows - 1, columnCount() - 1), {Qt::BackgroundRole});
}

int VqFrameTableModel::rowCount(const QModelIndex& parent) const {
  if (parent.isValid() || !result_ || result_->frames.empty()) return 0;
  return int(result_->frames.front().size());
}

int VqFrameTableModel::columnCount(const QModelIndex& parent) const {
  if (parent.isValid()) return 0;
  return kLead + (result_ ? compat::count(result_->names) * 4 : 0);
}

int VqFrameTableModel::comparisonOfColumn(int column, int* comp) const {
  if (column < kLead || !result_) {
    if (comp) *comp = -1;
    return -1;
  }
  const int k = (column - kLead) / 4;
  if (comp) *comp = (column - kLead) % 4;
  return k < result_->names.size() ? k : -1;
}

double VqFrameTableModel::value(int row, int column) const {
  int comp = 0;
  const int k = comparisonOfColumn(column, &comp);
  if (k < 0 || size_t(k) >= result_->frames.size() || row < 0 || size_t(row) >= result_->frames[size_t(k)].size())
    return std::numeric_limits<double>::quiet_NaN();
  return metricValue(result_->frames[size_t(k)][size_t(row)], metric_, comp, result_->chromaWeight);
}

void VqFrameTableModel::computeRanges() {
  const int cols = columnCount();
  colMin_.fill(std::numeric_limits<double>::max(), cols);
  colMax_.fill(std::numeric_limits<double>::lowest(), cols);
  const int rows = rowCount();
  for (int c = kLead; c < cols; ++c)
    for (int r = 0; r < rows; ++r) {
      const double v = value(r, c);
      if (!std::isfinite(v)) continue;
      colMin_[c] = std::min(colMin_[c], v);
      colMax_[c] = std::max(colMax_[c], v);
    }
}

QColor VqFrameTableModel::scaleColor(double t, bool dark) {
  t = std::max(0.0, std::min(1.0, t));
  // integer HSV API: identical on Qt 5 (qreal) and Qt 6 (float) without narrowing warnings
  QColor c = QColor::fromHsv(int(t * 120.0), dark ? 166 : 115, dark ? 140 : 250);
  c.setAlpha(dark ? 140 : 217);
  return c;
}

QVariant VqFrameTableModel::data(const QModelIndex& idx, int role) const {
  if (!idx.isValid() || !result_) return QVariant();
  const int r = idx.row(), c = idx.column();
  if (role == Qt::TextAlignmentRole) return int(Qt::AlignRight | Qt::AlignVCenter);
  if (c == 0) {
    if (role == Qt::DisplayRole) return r;
    return QVariant();
  }
  if (c == 1 || c == 2) {
    if (role != Qt::DisplayRole) return QVariant();
    const QVector<char>& t = c == 1 ? typesA_ : typesB_;
    return r < t.size() ? QString(QLatin1Char(t[r])) : QString();
  }
  const double v = value(r, c);
  if (role == Qt::DisplayRole) {
    if (std::isnan(v)) return QStringLiteral("-");
    if (std::isinf(v)) return QStringLiteral("inf");
    return QString::number(v, 'f', metricDecimals(metric_));
  }
  if (role == Qt::UserRole) return v;
  if (role == Qt::BackgroundRole) {
    if (!std::isfinite(v) || c >= colMin_.size() || colMax_[c] <= colMin_[c]) return QVariant();
    double t = (v - colMin_[c]) / (colMax_[c] - colMin_[c]);
    if (!higherIsBetter(metric_)) t = 1.0 - t;
    return scaleColor(t, ThemeManager::instance().isDark());
  }
  return QVariant();
}

QVariant VqFrameTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
  if (role != Qt::DisplayRole || orientation != Qt::Horizontal) return QVariant();
  if (section == 0) return tr("Frame");
  if (section == 1) return tr("A type");
  if (section == 2) return tr("B type");
  int comp = 0;
  const int k = comparisonOfColumn(section, &comp);
  if (k < 0) return QVariant();
  return QStringLiteral("%1 %2 %3").arg(result_->names[k], metricName(metric_), QLatin1String(kComp[comp]));
}

}  // namespace mats::gui::vq
