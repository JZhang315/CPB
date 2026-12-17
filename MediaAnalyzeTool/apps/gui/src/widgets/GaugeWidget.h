// Semicircle gauge (e.g. no-reference blurring / ringing %): coloured zones, value arc, numeric value, min/max markers
// and a "Min / Max" caption. Theme aware.
#pragma once
#include <QString>
#include <QWidget>

namespace mats::gui {

class GaugeWidget : public QWidget {
  Q_OBJECT
 public:
  explicit GaugeWidget(QWidget* parent = nullptr);

  void setTitle(const QString& title);
  void setUnit(const QString& unit);      // appended to the value, e.g. "%"
  void setRange(double minValue, double maxValue);
  // Values >= warningFrom are amber, >= errorFrom red (set both > max to disable).
  void setZones(double warningFrom, double errorFrom);
  void setDecimals(int decimals);
  double value() const { return value_; }
  double observedMin() const { return obsMin_; }
  double observedMax() const { return obsMax_; }

  QSize sizeHint() const override { return QSize(200, 150); }
  QSize minimumSizeHint() const override { return QSize(120, 90); }

 public slots:
  void setValue(double v);        // also updates the observed min / max
  void resetMinMax();

 protected:
  void paintEvent(QPaintEvent* e) override;

 private:
  QColor colorFor(double v) const;
  QString title_, unit_;
  double min_ = 0, max_ = 100;
  double warn_ = 40, error_ = 70;
  double value_ = 0;
  double obsMin_ = 0, obsMax_ = 0;
  bool hasValue_ = false;
  int decimals_ = 1;
};

}  // namespace mats::gui
