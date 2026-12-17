#include "modules/ip_probe/FlowCardStrip.h"

#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>

#include "app/ThemeManager.h"

namespace mats::gui::ipprobe {

namespace {
constexpr int kCardWidth = 244;
constexpr int kCardHeight = 70;
}  // namespace

FlowCard::FlowCard(QWidget* parent) : QWidget(parent) {
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  setCursor(Qt::PointingHandCursor);
}

QSize FlowCard::sizeHint() const { return QSize(kCardWidth, qMax(kCardHeight, fontMetrics().height() * 3 + 18)); }

void FlowCard::setData(const FlowCardData& d) {
  data_ = d;
  QString tip = QStringLiteral("<b>%1</b><br>%2<br>%3 - %4").arg(d.name.toHtmlEscaped(), d.route.toHtmlEscaped(), d.type, d.status);
  if (!d.reasons.isEmpty()) tip += QStringLiteral("<br>") + d.reasons.toHtmlEscaped();
  setToolTip(tip);
  update();
}

void FlowCard::setSelected(bool selected) {
  if (selected_ == selected) return;
  selected_ = selected;
  update();
}

void FlowCard::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  const ThemeManager& tm = ThemeManager::instance();
  const QRectF r = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5);
  QPainterPath path;
  path.addRoundedRect(r, 5, 5);
  p.fillPath(path, tm.panel());
  // status bar on the left
  QPainterPath bar;
  bar.addRoundedRect(QRectF(r.left(), r.top(), 7, r.height()), 3, 3);
  p.fillPath(bar, data_.statusColor.isValid() ? data_.statusColor : tm.mutedForeground());
  p.setPen(QPen(selected_ ? tm.accent() : tm.grid(), selected_ ? 2.0 : 1.0));
  p.drawPath(path);

  const QFontMetrics fm = fontMetrics();
  const int lh = fm.height();
  const int x = int(r.left()) + 13;
  const int w = int(r.width()) - 18;
  QFont bold = font();
  bold.setBold(true);
  const QFontMetrics bfm(bold);
  // row 1: name (left) + bitrate (right)
  const QString br = data_.bitrate;
  const int brW = fm.horizontalAdvance(br);
  p.setPen(tm.foreground());
  p.drawText(QRect(int(r.right()) - 6 - brW, int(r.top()) + 4, brW, lh), Qt::AlignRight | Qt::AlignVCenter, br);
  const int nameW = w - brW - 8;
  p.setFont(bold);
  p.setPen(data_.active ? tm.foreground() : tm.mutedForeground());
  p.drawText(QRect(x, int(r.top()) + 4, nameW, lh), Qt::AlignLeft | Qt::AlignVCenter, bfm.elidedText(data_.name, Qt::ElideRight, nameW));
  p.setFont(font());
  // row 2: route
  p.setPen(tm.mutedForeground());
  p.drawText(QRect(x, int(r.top()) + 4 + lh, w, lh), Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(data_.route, Qt::ElideMiddle, w));
  // row 3: type pill + status (+ latched status)
  const int y = int(r.top()) + 8 + 2 * lh;
  const int pillW = fm.horizontalAdvance(data_.type) + 10;
  QPainterPath pill;
  pill.addRoundedRect(QRectF(x, y, pillW, lh + 2), 3, 3);
  QColor pillBg = tm.accent();
  pillBg.setAlpha(60);
  p.fillPath(pill, pillBg);
  p.setPen(tm.foreground());
  p.drawText(QRect(x, y, pillW, lh + 2), Qt::AlignCenter, data_.type);
  const int sx = x + pillW + 6;
  const int sw = int(r.right()) - 6 - sx;
  if (sw > 10) {
    p.setFont(bold);
    p.setPen(data_.statusColor.isValid() ? data_.statusColor : tm.mutedForeground());
    p.drawText(QRect(sx, y, sw, lh + 2), Qt::AlignLeft | Qt::AlignVCenter, bfm.elidedText(data_.status, Qt::ElideRight, sw));
    p.setFont(font());
  }
}

void FlowCard::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton) Q_EMIT clicked(data_.id);
  QWidget::mousePressEvent(e);
}

void FlowCard::contextMenuEvent(QContextMenuEvent* e) {
  QMenu menu(this);
  QAction* mon = menu.addAction(tr("Monitored"));
  mon->setCheckable(true);
  mon->setChecked(data_.monitored);
  QAction* chosen = menu.exec(e->globalPos());
  if (chosen == mon) Q_EMIT monitoredToggled(data_.id, mon->isChecked());
}

// ---------------------------------------------------------------------------------------------------------- strip

FlowCardStrip::FlowCardStrip(QWidget* parent) : QScrollArea(parent) {
  setFrameShape(QFrame::NoFrame);
  setWidgetResizable(true);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  content_ = new QWidget(this);
  layout_ = new QHBoxLayout(content_);
  layout_->setContentsMargins(2, 2, 2, 2);
  layout_->setSpacing(6);
  empty_ = new QLabel(tr("No flows"), content_);
  empty_->setObjectName(QStringLiteral("placeholderNote"));
  layout_->addWidget(empty_);
  layout_->addStretch(1);
  setWidget(content_);
}

QSize FlowCardStrip::sizeHint() const {
  const int cardH = FlowCard().sizeHint().height();
  return QSize(600, cardH + 8 + horizontalScrollBar()->sizeHint().height());
}

QSize FlowCardStrip::minimumSizeHint() const { return QSize(200, sizeHint().height()); }

void FlowCardStrip::setEmptyText(const QString& text) { empty_->setText(text); }

void FlowCardStrip::setCards(const QVector<FlowCardData>& cards) {
  while (cards_.size() > cards.size()) {
    FlowCard* c = cards_.takeLast();
    layout_->removeWidget(c);
    c->deleteLater();
  }
  while (cards_.size() < cards.size()) {
    auto* c = new FlowCard(content_);
    layout_->insertWidget(int(cards_.size()), c);
    connect(c, &FlowCard::clicked, this, [this](int id) {
      setSelectedId(id);
      Q_EMIT flowSelected(id);
    });
    connect(c, &FlowCard::monitoredToggled, this, &FlowCardStrip::monitoredToggled);
    cards_.push_back(c);
  }
  for (int i = 0; i < cards.size(); ++i) {
    cards_[i]->setData(cards[i]);
    cards_[i]->setSelected(cards[i].id == selected_);
  }
  empty_->setVisible(cards.isEmpty());
}

void FlowCardStrip::setSelectedId(int id) {
  const bool changed = id != selected_;
  selected_ = id;
  for (FlowCard* c : cards_) {
    c->setSelected(c->data().id == id);
    if (changed && c->data().id == id) ensureWidgetVisible(c, 10, 0);
  }
}

}  // namespace mats::gui::ipprobe
