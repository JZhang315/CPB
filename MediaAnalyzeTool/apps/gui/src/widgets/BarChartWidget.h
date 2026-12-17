// Frame-size style bar chart (StreamEye): one bar per frame coloured by category (I/P/B/other), click selection,
// hover tooltip, horizontal scrolling + zoom (Ctrl+wheel), aggregation of several bars per pixel column and an
// optional overlay line series (e.g. average QP per frame) on a secondary axis.
#pragma once
#include <QAbstractScrollArea>
#include <QColor>
#include <QHash>
#include <QString>
#include <QVector>

namespace mats::gui {

class BarChartWidget : public QAbstractScrollArea {
  Q_OBJECT
 public:
  struct Bar {
    double value = 0.0;
    int category = 3;    // default: "other"
    qint64 index = -1;   // frame number / user id reported by barSelected()
  };
  // Default categories: 0 = I (red), 1 = P (blue), 2 = B (green), 3 = other (gray).
  enum DefaultCategory { CategoryI = 0, CategoryP = 1, CategoryB = 2, CategoryOther = 3 };

  explicit BarChartWidget(QWidget* parent = nullptr);

  void setBars(const QVector<Bar>& bars);
  void appendBar(const Bar& bar);
  void clear();
  int barCount() const { return bars_.size(); }
  const QVector<Bar>& bars() const { return bars_; }

  void setCategoryColor(int category, const QColor& color, const QString& name);
  QColor categoryColor(int category) const;
  QString categoryName(int category) const;

  void setSelectedIndex(qint64 index);  // -1 clears
  qint64 selectedIndex() const { return selected_; }
  // One overlay value per bar (same order as bars); drawn as a line on a right-hand axis.
  void setOverlaySeries(const QVector<double>& values, const QColor& color, const QString& name);
  void clearOverlay();
  void setAxisLabels(const QString& xLabel, const QString& yLabel);
  void setYUnit(const QString& unit);
  void setValueFormatter(QString (*fn)(double));

  // Zoom: logical pixels per bar (may be < 1 -> several bars aggregated per column). zoomToFit() shows all bars.
  void setBarWidth(double px);
  double barWidth() const { return barWidth_; }
  void zoomToFit();
  void zoomIn();
  void zoomOut();
  void setVisibleRange(int firstBar, int count);
  void ensureVisible(qint64 index);
  int firstVisibleBar() const;
  int visibleBarCount() const;

  QSize sizeHint() const override { return QSize(600, 180); }
  QSize minimumSizeHint() const override { return QSize(200, 80); }

 signals:
  void barSelected(qint64 index);
  void barHovered(qint64 index);
  void visibleRangeChanged(int firstBar, int count);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void leaveEvent(QEvent* e) override;
  bool viewportEvent(QEvent* e) override;

 private:
  struct Cat {
    QColor color;
    QString name;
  };
  QRect plotRect() const;
  int barAtX(int x) const;          // bar position (0..size-1) or -1
  int positionOfIndex(qint64 index) const;
  void updateScrollBar();
  double visibleMax(int first, int count, double* overlayMax) const;
  QString tooltipFor(int pos) const;

  QVector<Bar> bars_;
  QVector<double> overlay_;
  QColor overlayColor_;
  QString overlayName_;
  QHash<int, Cat> cats_;
  qint64 selected_ = -1;
  int hoverPos_ = -1;
  double barWidth_ = 4.0;
  QString xLabel_, yLabel_, yUnit_;
  QString (*formatter_)(double) = nullptr;
};

}  // namespace mats::gui
