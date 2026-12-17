#include "widgets/LedIndicator.h"

#include <QPainter>
#include <QRadialGradient>
#include <QTimer>

#include "app/ThemeManager.h"

namespace mats::gui {

LedIndicator::LedIndicator(QWidget* parent) : QWidget(parent) {
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  setAttribute(Qt::WA_TranslucentBackground, true);
}

LedIndicator::LedIndicator(State state, QWidget* parent) : LedIndicator(parent) { state_ = state; }

QString LedIndicator::stateName(State s) {
  switch (s) {
    case State::Off: return QStringLiteral("Off");
    case State::Ok: return QStringLiteral("OK");
    case State::Warning: return QStringLiteral("Warning");
    case State::Error: return QStringLiteral("Error");
    case State::Unknown: return QStringLiteral("Unknown");
  }
  return QString();
}

QColor LedIndicator::colorForState(State s) const {
  const int idx = int(s);
  if (idx >= 0 && idx < 5 && custom_[idx].isValid()) return custom_[idx];
  const ThemeManager& t = ThemeManager::instance();
  switch (s) {
    case State::Off: return t.isDark() ? QColor(0x3a, 0x3f, 0x4a) : QColor(0xc4, 0xc9, 0xd1);
    case State::Ok: return t.ok();
    case State::Warning: return t.warning();
    case State::Error: return t.error();
    case State::Unknown: return t.isDark() ? QColor(0x6b, 0x72, 0x80) : QColor(0x9c, 0xa3, 0xaf);
  }
  return Qt::gray;
}

void LedIndicator::setStateColor(State s, const QColor& color) {
  const int idx = int(s);
  if (idx >= 0 && idx < 5) {
    custom_[idx] = color;
    update();
  }
}

QSize LedIndicator::sizeHint() const { return QSize(diameter_ + 4, diameter_ + 4); }

void LedIndicator::setState(State state) {
  if (state_ == state) return;
  state_ = state;
  setToolTip(stateName(state));
  update();
  Q_EMIT stateChanged(state_);
}

void LedIndicator::setBlinking(bool blinking) {
  if (blinking_ == blinking) return;
  blinking_ = blinking;
  blinkPhase_ = true;
  updateTimer();
  update();
}

void LedIndicator::setDiameter(int px) {
  diameter_ = qMax(4, px);
  updateGeometry();
  update();
}

void LedIndicator::updateTimer() {
  if (blinking_) {
    if (!timer_) {
      timer_ = new QTimer(this);
      timer_->setInterval(500);
      connect(timer_, &QTimer::timeout, this, [this]() {
        blinkPhase_ = !blinkPhase_;
        update();
      });
    }
    timer_->start();
  } else if (timer_) {
    timer_->stop();
  }
}

void LedIndicator::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  const qreal d = qMin(width(), height()) - 2.0;
  const QRectF r((width() - d) / 2.0, (height() - d) / 2.0, d, d);
  QColor c = colorForState(state_);
  if (blinking_ && !blinkPhase_) c = colorForState(State::Off);
  QRadialGradient g(r.center() - QPointF(d * 0.18, d * 0.18), d * 0.7);
  g.setColorAt(0.0, c.lighter(150));
  g.setColorAt(0.6, c);
  g.setColorAt(1.0, c.darker(160));
  p.setPen(QPen(c.darker(200), 1.0));
  p.setBrush(g);
  p.drawEllipse(r);
  // glossy highlight
  if (state_ != State::Off) {
    QRectF hl(r.left() + d * 0.2, r.top() + d * 0.12, d * 0.45, d * 0.3);
    QColor white(255, 255, 255, 110);
    p.setPen(Qt::NoPen);
    p.setBrush(white);
    p.drawEllipse(hl);
  }
}

}  // namespace mats::gui
