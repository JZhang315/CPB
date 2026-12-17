// QPainter based time-series plot. Handles 100k+ points per series by min/max downsampling per pixel column.
//
// Typical use (bitrate per PID, PCR jitter, QoS metrics, VQ metrics):
//   int s = plot->addSeries("PID 0x100", color);
//   plot->appendPoint(s, tSeconds, bitrateMbps);     // live
//   plot->setSeriesData(s, points);                   // batch (x ascending)
//   plot->addThreshold(40.0, Qt::red, "PCR max interval");
#pragma once
#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QWidget>

namespace mats::gui {

class PlotWidget : public QWidget {
  Q_OBJECT
 public:
  enum class Style { Line, Steps, Points, Area };
  Q_ENUM(Style)

  explicit PlotWidget(QWidget* parent = nullptr);
  ~PlotWidget() override;

  // Series -----------------------------------------------------------------------------------
  int addSeries(const QString& name, const QColor& color, Style style = Style::Line);
  void removeSeries(int id);
  void setSeriesData(int id, const QVector<QPointF>& points);  // sorted by x ascending (sorted if not)
  void appendPoint(int id, double x, double y);                 // x must be >= last x
  void setSeriesVisible(int id, bool visible);
  bool isSeriesVisible(int id) const;
  void setSeriesStyle(int id, Style style);
  void setSeriesName(int id, const QString& name);
  QString seriesName(int id) const;
  QColor seriesColor(int id) const;
  int seriesPointCount(int id) const;
  QList<int> seriesIds() const;
  // Maximum points kept per series for appendPoint() (oldest dropped). Default 200000.
  void setMaxPoints(int perSeries);
  int maxPoints() const { return maxPoints_; }
  // Stacked area mode (e.g. bitrate per PID). Series are aggregated per pixel column.
  void setStacked(bool stacked);
  bool isStacked() const { return stacked_; }

  // Axes -------------------------------------------------------------------------------------
  void setTitle(const QString& title);
  void setXLabel(const QString& label, const QString& unit = QString());
  void setYLabel(const QString& label, const QString& unit = QString());
  void setXAxisTime(bool timeFormat);          // format x as hh:mm:ss(.mmm)
  bool isXAxisTime() const { return xTime_; }
  void setYRange(double minY, double maxY);    // fixed range (disables auto-scale)
  void setAutoScaleY(bool enabled);            // auto-scale over the visible X range (default on)
  void setYIncludeZero(bool include);          // auto-scale always includes 0 (default on)
  void setXRange(double minX, double maxX);    // zoom to this view (disables follow until resetZoom())
  void resetZoom();                            // show all data again
  // Keep the newest `seconds` of data visible as points are appended (0 = show everything).
  void setVisibleSpan(double seconds);
  double visibleSpan() const { return visibleSpan_; }
  QRectF viewRange() const;                    // x = xMin, width = span, y = yMin, height = span
  void setYValueDecimals(int decimals) { yDecimals_ = decimals; update(); }

  // Thresholds / decoration ------------------------------------------------------------------
  int addThreshold(double y, const QColor& color, const QString& label);
  void removeThreshold(int id);
  void clearThresholds();
  void setLegendVisible(bool visible);
  void setGridVisible(bool visible);
  void setCrosshairEnabled(bool enabled);
  void setShowLastValueInLegend(bool enabled) { legendLastValue_ = enabled; update(); }

  // Data lifecycle / export ------------------------------------------------------------------
  void clear();     // removes points of all series; keeps series + thresholds
  void clearAll();  // removes series and thresholds too
  QImage renderToImage(const QSize& size = QSize()) const;
  bool exportPng(const QString& path, const QSize& size = QSize()) const;

  QSize sizeHint() const override { return QSize(480, 220); }
  QSize minimumSizeHint() const override { return QSize(160, 80); }

  // Formatting helpers (public for tests / other widgets)
  static QString formatTime(double seconds, bool withMillis);
  static double niceStep(double range, int targetTicks);

 signals:
  void pointHovered(int seriesId, double x, double y);
  void viewRangeChanged(double xMin, double xMax);
  void clicked(double x, double y);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void leaveEvent(QEvent* e) override;

 private:
  struct Series {
    int id = 0;
    QString name;
    QColor color;
    Style style = Style::Line;
    bool visible = true;
    QVector<QPointF> pts;
  };
  struct Threshold {
    int id = 0;
    double y = 0;
    QColor color;
    QString label;
  };
  struct Layout {
    QRectF plot;        // inner plot rectangle
    double x0 = 0, x1 = 1;  // visible x range
    double y0 = 0, y1 = 1;  // visible y range
  };

  Series* findSeries(int id);
  const Series* findSeries(int id) const;
  void dataRangeX(double* minX, double* maxX) const;
  void computeLayout(Layout* lay, const QRectF& area) const;
  void visibleYRange(const Layout& lay, double* y0, double* y1) const;
  void paintTo(QPainter& p, const QRectF& area, bool interactive) const;
  void drawGrid(QPainter& p, const Layout& lay) const;
  void drawSeries(QPainter& p, const Layout& lay, const Series& s) const;
  void drawStacked(QPainter& p, const Layout& lay) const;
  void drawThresholds(QPainter& p, const Layout& lay) const;
  void drawLegend(QPainter& p, const Layout& lay) const;
  void drawCrosshair(QPainter& p, const Layout& lay) const;
  QString formatX(double x, double span) const;
  QString formatY(double y) const;
  void setView(double x0, double x1);
  // Downsample the visible part of a series into a polyline (<= 4 points per pixel column).
  void downsample(const Series& s, const Layout& lay, QVector<QPointF>* out) const;

  QVector<Series> series_;
  QVector<Threshold> thresholds_;
  int nextSeriesId_ = 1;
  int nextThresholdId_ = 1;
  int maxPoints_ = 200000;
  bool stacked_ = false;
  QString title_, xLabel_, xUnit_, yLabel_, yUnit_;
  bool xTime_ = false;
  bool autoY_ = true;
  bool yIncludeZero_ = true;
  double fixedY0_ = 0, fixedY1_ = 1;
  bool zoomed_ = false;
  double viewX0_ = 0, viewX1_ = 1;
  double visibleSpan_ = 0;
  bool legend_ = true;
  bool grid_ = true;
  bool crosshair_ = true;
  bool legendLastValue_ = true;
  int yDecimals_ = -1;  // -1 = auto
  // interaction
  bool dragging_ = false;
  QPointF dragStart_;
  double dragX0_ = 0, dragX1_ = 1;
  bool hover_ = false;
  QPointF hoverPos_;
  mutable Layout lastLayout_;
};

}  // namespace mats::gui
