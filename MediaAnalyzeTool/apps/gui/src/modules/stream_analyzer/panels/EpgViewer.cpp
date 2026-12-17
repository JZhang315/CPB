#include "modules/stream_analyzer/panels/EpgViewer.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QSlider>
#include <QSplitter>
#include <QVBoxLayout>
#include <functional>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"

namespace mats::gui::sa {

class EpgCanvas : public QWidget {
 public:
  EpgCanvas(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {}

  // Filters (empty / < 0 = all)
  int eitPid = -1;
  int tsId = -1;
  int type = 0;  // 0 all, 1 p/f, 2 schedule
  QString language;
  double pxPerMinute = 4.0;
  std::function<void(const EpgEvent*)> onSelected;

  void rebuild() {
    selected_ = nullptr;
    services_.clear();
    events_.clear();
    for (const EpgEvent& e : model_->epg()) {
      if (eitPid >= 0 && e.eitPid != eitPid) continue;
      if (tsId >= 0 && e.tsId != tsId) continue;
      if (type == 1 && !e.presentFollowing) continue;
      if (type == 2 && e.presentFollowing) continue;
      if (!language.isEmpty() && e.language != language) continue;
      if (type == 0 && e.presentFollowing) continue;  // "All" shows the schedule copy of p/f events only once
      events_.append(&e);
      if (!services_.contains(e.serviceId)) services_.append(e.serviceId);
    }
    if (type == 0 && events_.isEmpty()) {  // no schedule: fall back to p/f
      for (const EpgEvent& e : model_->epg()) {
        events_.append(&e);
        if (!services_.contains(e.serviceId)) services_.append(e.serviceId);
      }
    }
    t0_ = QDateTime();
    t1_ = QDateTime();
    for (const EpgEvent* e : events_) {
      if (!t0_.isValid() || e->start < t0_) t0_ = e->start;
      if (!t1_.isValid() || e->end() > t1_) t1_ = e->end();
    }
    if (t0_.isValid()) {
      // round to the quarter hour
      const QTime tm = t0_.time();
      t0_ = QDateTime(t0_.date(), QTime(tm.hour(), (tm.minute() / 15) * 15), Qt::UTC);
    }
    const int minutes = t0_.isValid() ? int(t0_.secsTo(t1_) / 60) + 15 : 60;
    setMinimumSize(kLeft + int(minutes * pxPerMinute) + 10, kTop + services_.size() * kRow + 10);
    update();
  }

  const EpgEvent* selected() const { return selected_; }
  void select(const EpgEvent* e) {
    selected_ = e;
    update();
    if (onSelected) onSelected(e);
  }
  const QVector<const EpgEvent*>& events() const { return events_; }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    const ThemeManager& tm = ThemeManager::instance();
    p.fillRect(rect(), tm.background());
    if (events_.isEmpty()) {
      p.setPen(tm.mutedForeground());
      p.drawText(rect(), Qt::AlignCenter, tr("No EIT events for the current filter"));
      return;
    }
    // ruler
    p.fillRect(QRect(0, 0, width(), kTop), tm.panel());
    const int minutes = int(t0_.secsTo(t1_) / 60) + 15;
    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
    for (int m = 0; m <= minutes; m += 15) {
      const int x = kLeft + int(m * pxPerMinute);
      p.setPen(tm.grid());
      p.drawLine(x, kTop, x, height());
      p.setPen(tm.foreground());
      p.drawText(QRect(x + 3, 0, 60, kTop), Qt::AlignLeft | Qt::AlignVCenter, t0_.addSecs(m * 60).toLocalTime().toString(QStringLiteral("HH:mm")));
    }
    // service column + events
    QFont small = font();
    small.setPointSizeF(small.pointSizeF() * 0.9);
    for (int si = 0; si < services_.size(); ++si) {
      const int y = kTop + si * kRow;
      const QRect box(2, y + 2, kLeft - 6, kRow - 4);
      p.setRenderHint(QPainter::Antialiasing, true);
      p.setPen(Qt::NoPen);
      p.setBrush(tm.accent().darker(tm.isDark() ? 130 : 100));
      p.drawRoundedRect(box, 4, 4);
      p.setRenderHint(QPainter::Antialiasing, false);
      p.setPen(Qt::white);
      QFont bold = font();
      bold.setBold(true);
      p.setFont(bold);
      p.drawText(box.adjusted(6, 4, -4, -box.height() / 2), Qt::AlignLeft | Qt::AlignVCenter, model_->serviceName(services_[si]));
      p.setFont(small);
      p.drawText(box.adjusted(6, box.height() / 2 - 4, -4, -2), Qt::AlignLeft | Qt::AlignTop,
                 tr("SID %1  TSID %2\nONID %3").arg(services_[si]).arg(model_->tsId()).arg(model_->originalNetworkId()));
      for (const EpgEvent* e : events_) {
        if (e->serviceId != services_[si]) continue;
        const QRect r = eventRect(*e, si);
        const bool running = e->start <= nowUtc && e->end() > nowUtc;
        QColor fill = running ? tm.ok() : tm.panel();
        if (running) fill.setAlpha(tm.isDark() ? 110 : 80);
        p.fillRect(r, fill);
        p.setPen(QPen(e == selected_ ? tm.accent() : tm.grid(), e == selected_ ? 2 : 1));
        p.drawRect(r.adjusted(0, 0, -1, -1));
        p.setPen(tm.foreground());
        p.setFont(bold);
        p.drawText(r.adjusted(4, 2, -4, -r.height() / 2), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("%1 (%2)").arg(e->title, e->start.toLocalTime().toString(QStringLiteral("HH:mm"))));
        p.setFont(small);
        p.setPen(tm.mutedForeground());
        p.drawText(r.adjusted(4, r.height() / 2 - 2, -4, -2), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
                   QStringLiteral("%1 (%2 min)").arg(e->shortText).arg(e->durationSec / 60));
      }
      p.setFont(font());
    }
    // now line
    if (nowUtc >= t0_ && nowUtc <= t1_) {
      const int x = kLeft + int(t0_.secsTo(nowUtc) / 60.0 * pxPerMinute);
      p.setPen(QPen(tm.error(), 2));
      p.drawLine(x, 0, x, height());
    }
  }

  void mousePressEvent(QMouseEvent* e) override {
    const QPoint pt = compat::pos(e).toPoint();
    for (int si = 0; si < services_.size(); ++si)
      for (const EpgEvent* ev : events_)
        if (ev->serviceId == services_[si] && eventRect(*ev, si).contains(pt)) {
          select(ev);
          return;
        }
  }

 private:
  static constexpr int kLeft = 130;
  static constexpr int kTop = 22;
  static constexpr int kRow = 62;

  QRect eventRect(const EpgEvent& e, int row) const {
    const int x0 = kLeft + int(t0_.secsTo(e.start) / 60.0 * pxPerMinute);
    const int x1 = kLeft + int(t0_.secsTo(e.end()) / 60.0 * pxPerMinute);
    return QRect(x0, kTop + row * kRow + 2, qMax(4, x1 - x0 - 1), kRow - 4);
  }

  AnalyzerModel* model_;
  QVector<int> services_;
  QVector<const EpgEvent*> events_;
  QDateTime t0_, t1_;
  const EpgEvent* selected_ = nullptr;
};

EpgViewer::EpgViewer(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  auto* bar = new QHBoxLayout();
  auto addCombo = [this, bar](const QString& label) {
    bar->addWidget(new QLabel(label, this));
    auto* c = new QComboBox(this);
    c->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    bar->addWidget(c);
    connect(c, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { applyFilters(); });
    return c;
  };
  pidCombo_ = addCombo(tr("EIT PIDs:"));
  tsCombo_ = addCombo(tr("TS-ID:"));
  typeCombo_ = addCombo(tr("Type:"));
  langCombo_ = addCombo(tr("Lang:"));
  bar->addSpacing(12);
  bar->addWidget(new QLabel(tr("Zoom:"), this));
  zoom_ = new QSlider(Qt::Horizontal, this);
  zoom_->setRange(2, 16);
  zoom_->setValue(4);
  zoom_->setMaximumWidth(120);
  bar->addWidget(zoom_);
  bar->addStretch(1);
  v->addLayout(bar);
  auto* split = new QSplitter(Qt::Vertical, this);
  scroll_ = new QScrollArea(split);
  scroll_->setFrameShape(QFrame::NoFrame);
  canvas_ = new EpgCanvas(model_, scroll_);
  scroll_->setWidget(canvas_);
  scroll_->setWidgetResizable(true);
  split->addWidget(scroll_);
  details_ = new QLabel(split);
  details_->setWordWrap(true);
  details_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  details_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  details_->setMargin(6);
  split->addWidget(details_);
  split->setStretchFactor(0, 4);
  split->setStretchFactor(1, 1);
  v->addWidget(split, 1);
  canvas_->onSelected = [this](const EpgEvent* e) { showEventDetails(e); };
  connect(zoom_, &QSlider::valueChanged, this, [this](int z) {
    canvas_->pxPerMinute = z;
    canvas_->rebuild();
  });
  connect(model_, &AnalyzerModel::epgChanged, this, &EpgViewer::refreshFilters);
  connect(model_, &AnalyzerModel::cleared, this, &EpgViewer::refreshFilters);
  refreshFilters();
}

void EpgViewer::refreshFilters() {
  QList<int> pids, tsIds;
  QStringList langs;
  for (const EpgEvent& e : model_->epg()) {
    if (!pids.contains(e.eitPid)) pids << e.eitPid;
    if (!tsIds.contains(e.tsId)) tsIds << e.tsId;
    if (!e.language.isEmpty() && !langs.contains(e.language)) langs << e.language;
  }
  for (QComboBox* c : {pidCombo_, tsCombo_, typeCombo_, langCombo_}) c->blockSignals(true);
  pidCombo_->clear();
  pidCombo_->addItem(tr("All"), -1);
  for (int p : pids) pidCombo_->addItem(QStringLiteral("0x%1").arg(p, 4, 16, QLatin1Char('0')), p);
  tsCombo_->clear();
  tsCombo_->addItem(tr("All"), -1);
  for (int t : tsIds) tsCombo_->addItem(t == model_->tsId() ? tr("%1 (Actual)").arg(t) : QString::number(t), t);
  if (typeCombo_->count() == 0) typeCombo_->addItems({tr("All (schedule)"), tr("Present/following"), tr("Schedule")});
  langCombo_->clear();
  langCombo_->addItem(tr("All"), QString());
  for (const QString& l : langs) langCombo_->addItem(l, l);
  for (QComboBox* c : {pidCombo_, tsCombo_, typeCombo_, langCombo_}) c->blockSignals(false);
  applyFilters();
}

void EpgViewer::applyFilters() {
  canvas_->eitPid = pidCombo_->currentData().isValid() ? pidCombo_->currentData().toInt() : -1;
  canvas_->tsId = tsCombo_->currentData().isValid() ? tsCombo_->currentData().toInt() : -1;
  canvas_->type = qMax(0, typeCombo_->currentIndex());
  canvas_->language = langCombo_->currentData().toString();
  canvas_->rebuild();
  showEventDetails(nullptr);
}

void EpgViewer::showEventDetails(const EpgEvent* e) {
  if (!e) {
    details_->setText(tr("<i>Click an event to see its description.</i>"));
    return;
  }
  details_->setText(tr("<b>%1</b> &mdash; %2<br>%3 - %4 (%5 min), service %6, event_id %7, table 0x%8, %9 / %10<br><br>%11")
                        .arg(e->title.toHtmlEscaped(), e->shortText.toHtmlEscaped(),
                             e->start.toLocalTime().toString(QStringLiteral("ddd dd.MM. HH:mm")), e->end().toLocalTime().toString(QStringLiteral("HH:mm")))
                        .arg(e->durationSec / 60)
                        .arg(model_->serviceName(e->serviceId).toHtmlEscaped())
                        .arg(e->eventId)
                        .arg(e->tableId, 2, 16, QLatin1Char('0'))
                        .arg(e->genre.toHtmlEscaped(), e->language, e->description.toHtmlEscaped()));
}

bool EpgViewer::selectEvent(int serviceId, int eventId) {
  for (const EpgEvent* e : canvas_->events())
    if (e->serviceId == serviceId && e->eventId == eventId) {
      canvas_->select(e);
      return true;
    }
  return false;
}

}  // namespace mats::gui::sa
