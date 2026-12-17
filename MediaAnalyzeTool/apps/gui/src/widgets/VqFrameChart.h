// Per-frame chart used by the Video Quality Estimator (metric lines over frame-size bars) and the Stream Compare
// module (one chart per stream, stacked, with a synchronised time axis):
//   * bar series: one bar per frame coloured by picture type (I red, P blue, B green), several series are drawn
//     side by side inside a slot (second series lighter, e.g. stream B)
//   * line series: scaleGroup 0 shares the labelled left axis; groups > 0 are normalised independently to the
//     plot height (different units on one chart, e.g. bits / QP / luminance)
//   * cursor (current frame / time), hover read-out, optional header line (stream path + codec summary)
//   * wheel = zoom around the mouse, drag = pan, click = move cursor, double click = show everything
// Thousands of points are drawn per pixel column (min/max), so 100k-frame streams stay responsive.
#pragma once
#include <QColor>
#include <QString>
#include <QVector>
#include <QWidget>

namespace mats::gui {

class VqFrameChart : public QWidget {
  Q_OBJECT
 public:
  enum class XFormat { Index, Time };
  struct BarSeries {
    QString name;
    QVector<double> x;      // slot start positions (ascending)
    QVector<double> value;  // bar heights
    QVector<char> type;     // 'I', 'P', 'B' or anything else (grey); may be empty
    bool light = false;     // lighter shade (second stream)
  };
  struct LineSeries {
    QString name;
    QColor color;
    QVector<double> x;      // ascending
    QVector<double> y;      // NaN = gap
    int scaleGroup = 0;     // 0 = labelled left axis, > 0 = own normalised scale
    QString unit;           // shown in the hover read-out
    int decimals = -1;      // -1 = automatic
  };

  explicit VqFrameChart(QWidget* parent = nullptr);

  void setHeader(const QString& title, const QString& detail);
  void setHeaderVisible(bool visible);
  void setSelected(bool selected);
  bool isSelected() const { return selected_; }
  void setXFormat(XFormat f);
  void setSlotWidth(double w);  // width of one bar slot in x units (1 for frame indices, 1/fps for time)
  void setBarSeries(const QVector<BarSeries>& bars);
  void setLineSeries(const QVector<LineSeries>& lines);
  void clearSeries();
  void setBarsVisible(bool visible);
  void setLegendVisible(bool visible);
  void setPlaceholderText(const QString& text);
  // Visible x range. Values <= 0 width show the whole data range.
  void setView(double x0, double x1);
  double viewStart() const;
  double viewEnd() const;
  void dataRange(double* x0, double* x1) const;
  // Shared x extent for synchronised charts (zoom / pan limits and "show all"); x1 <= x0 = own data range.
  void setDataRangeOverride(double x0, double x1);
  void setCursorX(double x);  // NaN hides the cursor
  double cursorX() const { return cursor_; }
  void setAxisValueFormatter(QString (*fn)(double));

  QSize sizeHint() const override { return QSize(600, 180); }
  QSize minimumSizeHint() const override { return QSize(160, 90); }

  static QColor typeColor(char type, bool light);
  static QString formatTime(double seconds);

 signals:
  void cursorRequested(double x);          // click on the plot
  void viewChanged(double x0, double x1);  // user zoom / pan
  void activated();                        // any click (select the chart / stream)

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void leaveEvent(QEvent* e) override;

 private:
  struct Geometry {
    QRectF plot;
    double v0 = 0, v1 = 1;
    int headerH = 0;
  };
  Geometry geometry() const;
  double xToPx(const Geometry& g, double x) const;
  double pxToX(const Geometry& g, double px) const;
  void groupRange(int group, bool visibleOnly, const Geometry& g, double* lo, double* hi) const;
  void applyView(double x0, double x1, bool emitSignal);
  QString valueText(double v, int decimals) const;

  QString title_, detail_, placeholder_;
  bool headerVisible_ = false;
  bool selected_ = false;
  bool barsVisible_ = true;
  bool legendVisible_ = true;
  XFormat xFormat_ = XFormat::Index;
  double slot_ = 1.0;
  QVector<BarSeries> bars_;
  QVector<LineSeries> lines_;
  double view0_ = 0, view1_ = 0;  // view1_ <= view0_ -> whole range
  double range0_ = 0, range1_ = 0;  // data range override (range1_ <= range0_ -> none)
  double cursor_;
  QString (*axisFormatter_)(double) = nullptr;
  // interaction
  bool pressed_ = false;
  bool panning_ = false;
  QPointF pressPos_;
  double pressV0_ = 0, pressV1_ = 0;
  bool hover_ = false;
  QPointF hoverPos_;
};

}  // namespace mats::gui
