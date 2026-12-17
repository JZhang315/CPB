// Categorical histogram: one bar per labelled bin (e.g. log-spaced timing bins), optional per-bin colour and
// tooltip, linear or logarithmic count axis, bin labels thinned to avoid overlap, hover tooltip. Theme aware.
// Used by the IP Probe for the ST 2110-21 TRO and packet-deviation distributions.
#pragma once
#include <QColor>
#include <QString>
#include <QVector>
#include <QWidget>

namespace mats::gui {

class HistogramWidget : public QWidget {
  Q_OBJECT
 public:
  struct Bin {
    QString label;      // shown under the bar (thinned when crowded)
    double count = 0;
    QColor color;       // invalid -> default bar colour
    QString tooltip;    // optional; default "<label>: <count>"
  };

  explicit HistogramWidget(QWidget* parent = nullptr);

  void setBins(const QVector<Bin>& bins);
  const QVector<Bin>& bins() const { return bins_; }
  void clear();
  void setTitle(const QString& title);
  void setPlaceholderText(const QString& text);   // drawn when there are no bins / all counts are zero
  void setLogScale(bool log);                     // log10(1 + count) bar heights
  bool logScale() const { return log_; }
  void setBarColor(const QColor& color);          // default: theme accent

  QSize sizeHint() const override { return QSize(320, 150); }
  QSize minimumSizeHint() const override { return QSize(160, 90); }

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void leaveEvent(QEvent* e) override;

 private:
  QRectF plotRect() const;
  int binAt(double x) const;

  QVector<Bin> bins_;
  QString title_;
  QString placeholder_;
  QColor barColor_;
  bool log_ = false;
  int hover_ = -1;
};

}  // namespace mats::gui
