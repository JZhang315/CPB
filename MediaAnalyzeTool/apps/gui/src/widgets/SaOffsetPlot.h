// SaOffsetPlot: x/y plot over byte offsets (hex x axis) for the Stream Analyzer "Graphics" / "Time Dynamics" docks.
//
// The widget only draws what it is given: callers decimate their (possibly millions of) samples for the visible range
// (mats::ts::decimateMinMax) when viewChanged() is emitted, and push the result with setSeriesPoints(). Wheel = zoom
// around the cursor, drag = pan, double click = fit. Hover shows a crosshair and a tooltip produced by an optional
// formatter. Normalised mode scales every series to its own min/max (series with different units in one plot).
#pragma once
#include <QColor>
#include <QPointF>
#include <QString>
#include <QVector>
#include <QWidget>
#include <functional>

namespace mats::gui {

class SaOffsetPlot : public QWidget {
  Q_OBJECT
 public:
  enum class Style { Line, Impulses, Points };
  using HoverFormatter = std::function<QString(int seriesId, double x, double y)>;

  explicit SaOffsetPlot(QWidget* parent = nullptr);

  int addSeries(const QString& name, const QColor& color, Style style = Style::Line);
  void removeSeries(int id);
  void clearSeries();
  QList<int> seriesIds() const;
  QString seriesName(int id) const;
  QColor seriesColor(int id) const;
  void setSeriesPoints(int id, const QVector<QPointF>& points);  // sorted by x
  // Full data extent of a series (used by fitAll(); set by the caller since points are decimated).
  void setDataRange(double x0, double x1);
  void setNormalized(bool on);
  bool isNormalized() const { return normalized_; }
  void setYUnit(const QString& unit) { yUnit_ = unit; update(); }
  void setHoverFormatter(HoverFormatter f) { formatter_ = std::move(f); }
  void setEmptyText(const QString& text) { emptyText_ = text; update(); }

  double viewX0() const { return x0_; }
  double viewX1() const { return x1_; }
  void setView(double x0, double x1);
  void fitAll();
  void zoom(double factor);  // > 1 zooms in around the centre
  int plotWidthPx() const;

  QSize sizeHint() const override { return QSize(520, 240); }
  QSize minimumSizeHint() const override { return QSize(200, 120); }

  static QString hexOffset(double x);

 signals:
  void viewChanged(double x0, double x1, int widthPx);
  void clicked(double x);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void leaveEvent(QEvent* e) override;

 private:
  struct Series {
    int id = 0;
    QString name;
    QColor color;
    Style style = Style::Line;
    QVector<QPointF> pts;
  };
  QRectF plotRect() const;
  void yRange(const Series& s, double* y0, double* y1) const;
  void yRangeAll(double* y0, double* y1) const;
  double toPx(double x, const QRectF& r) const;
  double toX(double px, const QRectF& r) const;

  QVector<Series> series_;
  int nextId_ = 1;
  double dataX0_ = 0, dataX1_ = 1;
  double x0_ = 0, x1_ = 1;
  bool normalized_ = false;
  QString yUnit_;
  QString emptyText_;
  HoverFormatter formatter_;
  bool dragging_ = false;
  bool moved_ = false;
  QPointF dragStart_;
  double dragX0_ = 0, dragX1_ = 1;
  bool hover_ = false;
  QPointF hoverPos_;
};

}  // namespace mats::gui
