#include "widgets/LevelMeter.h"

#include <QDateTime>
#include <QFontMetrics>
#include <QLinearGradient>
#include <QPainter>
#include <QTimer>
#include <cmath>

#include "app/ThemeManager.h"

namespace mats::gui {

LevelMeter::LevelMeter(QWidget* parent) : QWidget(parent) {
  setChannelCount(2);
  timer_ = new QTimer(this);
  timer_->setInterval(50);
  connect(timer_, &QTimer::timeout, this, &LevelMeter::tick);
  setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
}

void LevelMeter::setMode(Mode mode) {
  if (mode_ == mode) return;
  mode_ = mode;
  if (mode_ == Mode::Lufs) {
    minDb_ = -40.0;
    maxDb_ = 0.0;
    yellowFrom_ = -24.0;  // approaching the -23 LUFS target
    redFrom_ = -22.0;
  } else {
    minDb_ = -60.0;
    maxDb_ = 0.0;
    yellowFrom_ = -18.0;
    redFrom_ = -6.0;
  }
  reset();
}

void LevelMeter::setRange(double minDb, double maxDb) {
  if (maxDb <= minDb) return;
  minDb_ = minDb;
  maxDb_ = maxDb;
  update();
}

void LevelMeter::setZones(double yellowFrom, double redFrom) {
  yellowFrom_ = yellowFrom;
  redFrom_ = redFrom;
  update();
}

void LevelMeter::setPeakHoldEnabled(bool enabled) {
  peakHold_ = enabled;
  if (!enabled) timer_->stop();
  update();
}

void LevelMeter::setChannelLabels(const QStringList& labels) {
  labels_ = labels;
  update();
}

void LevelMeter::setScaleVisible(bool visible) {
  scaleVisible_ = visible;
  updateGeometry();
  update();
}

void LevelMeter::setTitle(const QString& title) {
  title_ = title;
  update();
}

void LevelMeter::setChannelCount(int n) {
  n = qBound(1, n, 64);
  levels_.resize(n);
  peaks_.resize(n);
  peakTimeMs_.resize(n);
  for (int i = 0; i < n; ++i) {
    levels_[i] = float(minDb_);
    peaks_[i] = float(minDb_);
    peakTimeMs_[i] = 0;
  }
  updateGeometry();
  update();
}

void LevelMeter::setLevels(const QVector<float>& levels) {
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  const int n = qMin(int(levels.size()), int(levels_.size()));
  for (int i = 0; i < n; ++i) {
    levels_[i] = levels[i];
    if (levels[i] >= peaks_[i]) {
      peaks_[i] = levels[i];
      peakTimeMs_[i] = now;
    }
  }
  if (peakHold_ && !timer_->isActive()) timer_->start();
  update();
}

void LevelMeter::setLevel(int channel, float value) {
  if (channel < 0 || channel >= levels_.size()) return;
  QVector<float> v = levels_;
  v[channel] = value;
  setLevels(v);
}

void LevelMeter::setCompact(bool compact) {
  compact_ = compact;
  updateGeometry();
  update();
}

void LevelMeter::reset() {
  for (int i = 0; i < levels_.size(); ++i) {
    levels_[i] = float(minDb_);
    peaks_[i] = float(minDb_);
  }
  timer_->stop();
  update();
}

void LevelMeter::tick() {
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  bool active = false;
  for (int i = 0; i < peaks_.size(); ++i) {
    if (now - peakTimeMs_[i] > 800) {  // hold 800 ms, then decay
      peaks_[i] = float(qMax(double(levels_[i]), peaks_[i] - peakDecay_ * 0.05));
    }
    if (peaks_[i] > levels_[i] + 0.01f) active = true;
  }
  if (!active) timer_->stop();
  update();
}

double LevelMeter::norm(double db) const { return qBound(0.0, (db - minDb_) / (maxDb_ - minDb_), 1.0); }

QColor LevelMeter::zoneColor(double db) const {
  const ThemeManager& t = ThemeManager::instance();
  if (db >= redFrom_) return t.error();
  if (db >= yellowFrom_) return t.warning();
  return t.ok();
}

QSize LevelMeter::sizeHint() const {
  const int ch = qMax(1, int(levels_.size()));
  const int barW = compact_ ? 8 : 16;
  const int scaleW = (scaleVisible_ && !compact_) ? 34 : 0;
  return QSize(scaleW + ch * (barW + 4) + 6, compact_ ? 60 : 160);
}

QSize LevelMeter::minimumSizeHint() const {
  const int ch = qMax(1, int(levels_.size()));
  return QSize(ch * 8 + 6, 40);
}

void LevelMeter::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, false);
  const ThemeManager& t = ThemeManager::instance();
  const QRect full = rect().adjusted(1, 1, -1, -1);
  p.fillRect(rect(), t.panel());

  int top = full.top() + 2;
  if (!title_.isEmpty() && !compact_) {
    p.setPen(t.mutedForeground());
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.85);
    p.setFont(f);
    p.drawText(QRect(full.left(), top, full.width(), 14), Qt::AlignCenter, title_);
    top += 16;
  }
  const bool showLabels = !compact_ && !labels_.isEmpty();
  const int bottom = full.bottom() - (showLabels ? 14 : 2);
  const int scaleW = (scaleVisible_ && !compact_) ? 34 : 0;
  const QRect barsArea(full.left() + scaleW + 2, top, full.width() - scaleW - 4, bottom - top);
  if (barsArea.height() < 4 || barsArea.width() < 2) return;

  // Scale
  if (scaleW > 0) {
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.8);
    p.setFont(f);
    const QFontMetrics fm(f);
    const double span = maxDb_ - minDb_;
    double step = span <= 24 ? 3 : (span <= 60 ? 6 : 10);
    if (mode_ == Mode::Lufs) step = span <= 24 ? 2 : 5;
    for (double v = maxDb_; v >= minDb_ - 1e-6; v -= step) {
      const int y = barsArea.bottom() - int(std::lround(norm(v) * barsArea.height()));
      p.setPen(t.grid());
      p.drawLine(barsArea.left() - 3, y, barsArea.right(), y);
      p.setPen(t.mutedForeground());
      QString label = mode_ == Mode::Lufs ? QString::number(v - 23.0, 'f', 0) : QString::number(v, 'f', 0);
      if (mode_ == Mode::Lufs && v - 23.0 > 0) label.prepend(QLatin1Char('+'));
      p.drawText(QRect(full.left(), y - fm.height() / 2, scaleW - 4, fm.height()), Qt::AlignRight | Qt::AlignVCenter,
                 label);
    }
  }

  // Bars
  const int ch = int(levels_.size());
  const int gap = compact_ ? 2 : 4;
  const int barW = qMax(2, (barsArea.width() - gap * (ch - 1)) / ch);
  for (int i = 0; i < ch; ++i) {
    const QRect bar(barsArea.left() + i * (barW + gap), barsArea.top(), barW, barsArea.height());
    p.fillRect(bar, t.isDark() ? QColor(0x14, 0x16, 0x1a) : QColor(0xe5, 0xe7, 0xeb));
    // zone background (faint)
    const int yYellow = bar.bottom() - int(std::lround(norm(yellowFrom_) * bar.height()));
    const int yRed = bar.bottom() - int(std::lround(norm(redFrom_) * bar.height()));
    // level fill with zone colours
    const double lvl = levels_[i];
    const int yLvl = bar.bottom() - int(std::lround(norm(lvl) * bar.height()));
    if (yLvl < bar.bottom()) {
      const int gTop = qMax(yLvl, yYellow);
      if (gTop < bar.bottom()) p.fillRect(QRect(bar.left(), gTop, bar.width(), bar.bottom() - gTop + 1), t.ok());
      if (yLvl < yYellow) {
        const int yTop = qMax(yLvl, yRed);
        p.fillRect(QRect(bar.left(), yTop, bar.width(), yYellow - yTop), t.warning());
      }
      if (yLvl < yRed) p.fillRect(QRect(bar.left(), yLvl, bar.width(), yRed - yLvl), t.error());
    }
    // peak marker
    if (peakHold_) {
      const double pk = peaks_[i];
      if (pk > minDb_) {
        const int yPk = bar.bottom() - int(std::lround(norm(pk) * bar.height()));
        p.fillRect(QRect(bar.left(), qMax(bar.top(), yPk - 1), bar.width(), 2), zoneColor(pk).lighter(130));
      }
    }
    // numeric readout when not compact
    if (!compact_ && bar.height() > 40) {
      QFont f = font();
      f.setPointSizeF(f.pointSizeF() * 0.75);
      p.setFont(f);
      p.setPen(t.foreground());
      const QString txt = lvl <= minDb_ + 0.01 ? QStringLiteral("-inf") : QString::number(lvl, 'f', 1);
      p.save();
      p.translate(bar.left() + bar.width() / 2.0, bar.top() + 4);
      p.rotate(90);
      p.drawText(QRect(0, -bar.width() / 2, bar.height() / 2, bar.width()), Qt::AlignLeft | Qt::AlignVCenter, txt);
      p.restore();
    }
    p.setPen(t.grid());
    p.drawRect(bar.adjusted(0, 0, -1, -1));
    if (showLabels) {
      p.setPen(t.mutedForeground());
      QFont f = font();
      f.setPointSizeF(f.pointSizeF() * 0.8);
      p.setFont(f);
      const QString lab = i < labels_.size() ? labels_[i] : QString::number(i + 1);
      p.drawText(QRect(bar.left() - gap, bar.bottom() + 1, bar.width() + 2 * gap, 13), Qt::AlignCenter, lab);
    }
  }
}

}  // namespace mats::gui
