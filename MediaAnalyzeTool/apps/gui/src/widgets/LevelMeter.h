// Multi-channel vertical audio level meter (dBFS or LUFS scale) with peak hold + decay and colour zones.
#pragma once
#include <QColor>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QTimer;

namespace mats::gui {

class LevelMeter : public QWidget {
  Q_OBJECT
 public:
  enum class Mode { DbFs, Lufs };
  Q_ENUM(Mode)

  explicit LevelMeter(QWidget* parent = nullptr);

  Mode mode() const { return mode_; }
  int channelCount() const { return levels_.size(); }
  bool isCompact() const { return compact_; }
  // Scale range in dB of the current mode (defaults: dBFS -60..0, LUFS -40..0 relative to "0" = -23 LUFS target).
  void setRange(double minDb, double maxDb);
  double minDb() const { return minDb_; }
  double maxDb() const { return maxDb_; }
  // Zone thresholds: values >= yellowFrom are yellow, >= redFrom are red (defaults -18/-6 dBFS; -1/+1 LU for LUFS).
  void setZones(double yellowFrom, double redFrom);
  void setPeakHoldEnabled(bool enabled);
  void setPeakDecay(double dbPerSecond) { peakDecay_ = dbPerSecond; }
  void setChannelLabels(const QStringList& labels);
  void setScaleVisible(bool visible);
  void setTitle(const QString& title);

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

 public slots:
  void setMode(Mode mode);
  void setChannelCount(int n);
  // One value per channel in the current mode's unit (dBFS or LUFS/LU). Missing channels keep their value.
  void setLevels(const QVector<float>& levels);
  // Convenience for single channel / loudness meters.
  void setLevel(int channel, float value);
  void setCompact(bool compact);
  void reset();

 protected:
  void paintEvent(QPaintEvent* e) override;

 private:
  void tick();
  double norm(double db) const;  // 0..1
  QColor zoneColor(double db) const;
  Mode mode_ = Mode::DbFs;
  double minDb_ = -60.0, maxDb_ = 0.0;
  double yellowFrom_ = -18.0, redFrom_ = -6.0;
  bool peakHold_ = true;
  double peakDecay_ = 12.0;  // dB/s
  bool compact_ = false;
  bool scaleVisible_ = true;
  QString title_;
  QVector<float> levels_;
  QVector<float> peaks_;
  QVector<qint64> peakTimeMs_;
  QStringList labels_;
  QTimer* timer_ = nullptr;
};

}  // namespace mats::gui
