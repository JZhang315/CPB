#include "widgets/EventLogWidget.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QScrollBar>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "app/Icons.h"
#include "widgets/EventLogModel.h"

namespace mats::gui {

// Filter proxy: severity mask + category + free text over code/message/category.
class EventFilterProxy : public QSortFilterProxyModel {
 public:
  explicit EventFilterProxy(QObject* parent = nullptr) : QSortFilterProxyModel(parent) {}
  void setSeverityEnabled(mats::Severity s, bool enabled) {
    const int bit = 1 << int(s);
    mask_ = enabled ? (mask_ | bit) : (mask_ & ~bit);
    invalidateFilter();
  }
  void setCategory(const QString& c) {
    category_ = c;
    invalidateFilter();
  }
  void setText(const QString& t) {
    text_ = t;
    invalidateFilter();
  }

 protected:
  bool filterAcceptsRow(int row, const QModelIndex& parent) const override {
    auto* m = static_cast<EventLogModel*>(sourceModel());
    if (!m) return false;
    const mats::Event& e = m->eventAt(row);
    if (!(mask_ & (1 << int(e.severity)))) return false;
    if (!category_.isEmpty() && e.category != category_.toStdString()) return false;
    if (!text_.isEmpty()) {
      const QString hay = QString::fromStdString(e.code + " " + e.message + " " + e.category + " " + e.source);
      if (!hay.contains(text_, Qt::CaseInsensitive)) return false;
    }
    Q_UNUSED(parent);
    return true;
  }

 private:
  int mask_ = 0x0f;
  QString category_;
  QString text_;
};

EventLogWidget::EventLogWidget(QWidget* parent) : QWidget(parent) {
  model_ = new EventLogModel(this);
  proxy_ = new EventFilterProxy(this);
  proxy_->setSourceModel(model_);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(2, 2, 2, 2);
  layout->setSpacing(2);

  auto* bar = new QHBoxLayout();
  bar->setSpacing(4);
  static const char* names[] = {"Info", "Warning", "Error", "Critical"};
  for (int i = 0; i < 4; ++i) {
    sevBoxes_[i] = new QCheckBox(tr(names[i]), this);
    sevBoxes_[i]->setChecked(true);
    bar->addWidget(sevBoxes_[i]);
    connect(sevBoxes_[i], &QCheckBox::toggled, this, [this, i](bool on) { proxy_->setSeverityEnabled(mats::Severity(i), on); });
  }
  bar->addSpacing(8);
  categoryCombo_ = new QComboBox(this);
  categoryCombo_->addItem(tr("All categories"), QString());
  categoryCombo_->setMinimumWidth(130);
  bar->addWidget(categoryCombo_);
  textFilter_ = new QLineEdit(this);
  textFilter_->setPlaceholderText(tr("Filter text..."));
  textFilter_->setClearButtonEnabled(true);
  bar->addWidget(textFilter_, 1);
  autoScroll_ = new QToolButton(this);
  autoScroll_->setText(tr("Auto-scroll"));
  autoScroll_->setCheckable(true);
  autoScroll_->setChecked(true);
  autoScroll_->setAutoRaise(true);
  bar->addWidget(autoScroll_);
  auto* clearBtn = new QToolButton(this);
  clearBtn->setIcon(Icons::icon(QStringLiteral("clear")));
  clearBtn->setToolTip(tr("Clear events"));
  clearBtn->setAutoRaise(true);
  bar->addWidget(clearBtn);
  auto* exportBtn = new QToolButton(this);
  exportBtn->setIcon(Icons::icon(QStringLiteral("export")));
  exportBtn->setToolTip(tr("Export events (CSV / JSON)"));
  exportBtn->setAutoRaise(true);
  bar->addWidget(exportBtn);
  counters_ = new QLabel(this);
  counters_->setObjectName(QStringLiteral("statusLabel"));
  bar->addWidget(counters_);
  layout->addLayout(bar);

  table_ = new QTableView(this);
  table_->setModel(proxy_);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->setAlternatingRowColors(true);
  table_->setSortingEnabled(false);
  table_->setWordWrap(false);
  table_->verticalHeader()->setVisible(false);
  table_->verticalHeader()->setDefaultSectionSize(20);
  table_->horizontalHeader()->setStretchLastSection(true);
  table_->horizontalHeader()->setHighlightSections(false);
  table_->setColumnWidth(EventLogModel::ColTime, 95);
  table_->setColumnWidth(EventLogModel::ColSeverity, 70);
  table_->setColumnWidth(EventLogModel::ColCategory, 90);
  table_->setColumnWidth(EventLogModel::ColCode, 180);
  table_->setColumnWidth(EventLogModel::ColPid, 60);
  table_->setColumnWidth(EventLogModel::ColService, 60);
  layout->addWidget(table_, 1);

  flushTimer_ = new QTimer(this);
  flushTimer_->setInterval(60);
  flushTimer_->setSingleShot(true);
  connect(flushTimer_, &QTimer::timeout, this, &EventLogWidget::flushPending);

  connect(categoryCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int idx) { proxy_->setCategory(categoryCombo_->itemData(idx).toString()); });
  connect(textFilter_, &QLineEdit::textChanged, this, &EventLogWidget::setTextFilter);
  connect(clearBtn, &QToolButton::clicked, this, &EventLogWidget::clear);
  connect(exportBtn, &QToolButton::clicked, this, &EventLogWidget::exportDialog);
  connect(model_, &EventLogModel::categoryAdded, this, [this](const QString& c) { categoryCombo_->addItem(c, c); });
  connect(model_, &EventLogModel::countsChanged, this, &EventLogWidget::updateCounters);
  connect(table_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
    const QModelIndex src = proxy_->mapToSource(idx);
    if (src.isValid()) Q_EMIT eventActivated(model_->eventAt(src.row()));
  });
  connect(table_->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this](const QModelIndex& cur, const QModelIndex&) {
    const QModelIndex src = proxy_->mapToSource(cur);
    if (src.isValid()) Q_EMIT eventSelected(model_->eventAt(src.row()));
  });
  updateCounters();
}

EventLogWidget::~EventLogWidget() = default;

void EventLogWidget::setMaxEvents(int max) { model_->setMaxEvents(max); }

int EventLogWidget::eventCount() const { return model_->rowCount(); }

int EventLogWidget::countBySeverity(mats::Severity s) const { return model_->countBySeverity(s); }

void EventLogWidget::addEvent(const mats::Event& event) {
  {
    std::lock_guard<std::mutex> lock(pendingMutex_);
    pending_.push_back(event);
  }
  if (QThread::currentThread() == thread()) {
    if (!flushTimer_->isActive()) flushTimer_->start();
  } else {
    QMetaObject::invokeMethod(
        this, [this]() {
          if (!flushTimer_->isActive()) flushTimer_->start();
        },
        Qt::QueuedConnection);
  }
}

void EventLogWidget::flushPending() {
  std::vector<mats::Event> batch;
  {
    std::lock_guard<std::mutex> lock(pendingMutex_);
    batch.swap(pending_);
  }
  if (batch.empty()) return;
  model_->appendBatch(batch);
  if (autoScroll_->isChecked()) table_->scrollToBottom();
}

void EventLogWidget::clear() {
  {
    std::lock_guard<std::mutex> lock(pendingMutex_);
    pending_.clear();
  }
  model_->clear();
}

void EventLogWidget::setAutoScroll(bool enabled) { autoScroll_->setChecked(enabled); }

void EventLogWidget::setSeverityVisible(mats::Severity s, bool visible) { sevBoxes_[int(s)]->setChecked(visible); }

void EventLogWidget::setCategoryFilter(const QString& category) {
  const int idx = categoryCombo_->findData(category);
  categoryCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
}

void EventLogWidget::setTextFilter(const QString& text) {
  if (textFilter_->text() != text) textFilter_->setText(text);
  proxy_->setText(text);
}

void EventLogWidget::updateCounters() {
  const int i = model_->countBySeverity(mats::Severity::Info);
  const int w = model_->countBySeverity(mats::Severity::Warning);
  const int e = model_->countBySeverity(mats::Severity::Error);
  const int c = model_->countBySeverity(mats::Severity::Critical);
  counters_->setText(tr("Total %1 | Info %2 | Warn %3 | Err %4 | Crit %5").arg(model_->rowCount()).arg(i).arg(w).arg(e).arg(c));
  Q_EMIT countsChanged(i, w, e, c);
}

bool EventLogWidget::exportCsv(const QString& path, QString* error) const {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  auto esc = [](const QString& s) {
    QString out = s;
    if (out.contains(QLatin1Char(',')) || out.contains(QLatin1Char('"')) || out.contains(QLatin1Char('\n'))) {
      out.replace(QLatin1Char('"'), QStringLiteral("\"\""));
      out = QLatin1Char('"') + out + QLatin1Char('"');
    }
    return out;
  };
  QString out = QStringLiteral("time,severity,category,code,pid,service,source,message\n");
  for (int r = 0; r < model_->rowCount(); ++r) {
    const mats::Event& e = model_->eventAt(r);
    QStringList cols{EventLogModel::formatTime(e),
                     EventLogModel::severityName(e.severity),
                     QString::fromStdString(e.category),
                     QString::fromStdString(e.code),
                     e.pid >= 0 ? QString::number(e.pid) : QString(),
                     e.serviceId >= 0 ? QString::number(e.serviceId) : QString(),
                     QString::fromStdString(e.source),
                     QString::fromStdString(e.message)};
    for (auto& c : cols) c = esc(c);
    out += cols.join(QLatin1Char(',')) + QLatin1Char('\n');
  }
  f.write(out.toUtf8());
  return true;
}

bool EventLogWidget::exportJson(const QString& path, QString* error) const {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  mats::Json arr = mats::Json::array();
  for (int r = 0; r < model_->rowCount(); ++r) arr.push_back(model_->eventAt(r).toJson());
  f.write(QByteArray::fromStdString(arr.dump(2)));
  return true;
}

void EventLogWidget::exportDialog() {
  QString filter;
  const QString path = QFileDialog::getSaveFileName(this, tr("Export events"), QString(),
                                                    tr("CSV (*.csv);;JSON (*.json)"), &filter);
  if (path.isEmpty()) return;
  QString err;
  const bool ok = path.endsWith(QLatin1String(".json"), Qt::CaseInsensitive) || filter.contains(QLatin1String("JSON"))
                      ? exportJson(path, &err)
                      : exportCsv(path, &err);
  if (!ok) QMessageBox::warning(this, tr("Export failed"), err);
}

}  // namespace mats::gui
