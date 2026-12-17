#include "widgets/Etr290GridWidget.h"

#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include "app/Icons.h"
#include "app/ThemeManager.h"
#include "widgets/LedIndicator.h"

namespace mats::gui {

namespace {
enum Col { ColLed = 0, ColCheck, ColCount, ColLast, ColActive, ColCountTotal };
}

const QVector<Etr290GridWidget::CheckDef>& Etr290GridWidget::checks() {
  static const QVector<CheckDef> defs = {
      // Priority 1
      {1, "TS_sync_loss", "1.1", "Loss of synchronisation"},
      {1, "Sync_byte_error", "1.2", "Sync byte != 0x47"},
      {1, "PAT_error", "1.3", "PAT missing / wrong PID 0 content"},
      {1, "PAT_error_2", "1.3a", "PAT repetition > 0.5 s or scrambled"},
      {1, "Continuity_count_error", "1.4", "Incorrect packet order / lost packets"},
      {1, "PMT_error", "1.5", "PMT not received within 0.5 s"},
      {1, "PMT_error_2", "1.5a", "PMT repetition > 0.5 s or scrambled"},
      {1, "PID_error", "1.6", "Referenced PID not present"},
      // Priority 2
      {2, "Transport_error", "2.1", "Transport_error_indicator set"},
      {2, "CRC_error", "2.2", "CRC error in PSI/SI table"},
      {2, "PCR_error", "2.3", "PCR interval > 100 ms / discontinuity"},
      {2, "PCR_repetition_error", "2.3a", "PCR repetition > 40 ms"},
      {2, "PCR_discontinuity_indicator_error", "2.3b", "PCR jump without discontinuity indicator"},
      {2, "PCR_accuracy_error", "2.4", "PCR accuracy > +/- 500 ns"},
      {2, "PTS_error", "2.5", "PTS repetition > 700 ms"},
      {2, "CAT_error", "2.6", "CAT missing with scrambling"},
      // Priority 3
      {3, "NIT_error", "3.1", "NIT missing / wrong table on PID 0x10"},
      {3, "NIT_actual_error", "3.1a", "NIT_actual repetition > 10 s"},
      {3, "NIT_other_error", "3.1b", "NIT_other repetition > 10 s"},
      {3, "SI_repetition_error", "3.2", "SI table repetition outside limits"},
      {3, "Buffer_error", "3.3", "Buffer overflow / underflow (T-STD)"},
      {3, "Unreferenced_PID", "3.4", "PID not referenced within 0.5 s"},
      {3, "SDT_error", "3.5", "SDT missing on PID 0x11"},
      {3, "SDT_actual_error", "3.5a", "SDT_actual repetition > 2 s"},
      {3, "SDT_other_error", "3.5b", "SDT_other repetition > 10 s"},
      {3, "EIT_error", "3.6", "EIT missing on PID 0x12"},
      {3, "EIT_actual_error", "3.6a", "EIT_actual p/f repetition > 2 s"},
      {3, "EIT_other_error", "3.6b", "EIT_other p/f repetition > 10 s"},
      {3, "EIT_PF_error", "3.6c", "EIT p/f incomplete"},
      {3, "RST_error", "3.7", "RST repetition / wrong table"},
      {3, "TDT_error", "3.8", "TDT missing / repetition > 30 s"},
      {3, "Empty_buffer_error", "3.9", "Buffer underflow (T-STD)"},
      {3, "Data_delay_error", "3.10", "Data delay > 1 s"},
  };
  return defs;
}

QStringList Etr290GridWidget::codesForPriority(int priority) {
  QStringList out;
  for (const auto& c : checks())
    if (c.priority == priority) out << QString::fromLatin1(c.code);
  return out;
}

bool Etr290GridWidget::isKnownCode(const QString& code) {
  for (const auto& c : checks())
    if (code == QLatin1String(c.code)) return true;
  return false;
}

Etr290GridWidget::Etr290GridWidget(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(4);

  auto* header = new QHBoxLayout();
  summary_ = new QLabel(this);
  summary_->setObjectName(QStringLiteral("statusLabel"));
  header->addWidget(summary_, 1);
  resetButton_ = new QPushButton(Icons::icon(QStringLiteral("reset")), tr("Reset"), this);
  resetButton_->setToolTip(tr("Reset all ETR 290 counters"));
  header->addWidget(resetButton_);
  layout->addLayout(header);

  auto* groups = new QHBoxLayout();
  groups->setSpacing(6);
  static const char* titles[] = {"Priority 1 - necessary for decodability", "Priority 2 - recommended for continuous monitoring",
                                 "Priority 3 - application dependent"};
  for (int prio = 1; prio <= 3; ++prio) {
    auto* box = new QGroupBox(tr(titles[prio - 1]), this);
    auto* bl = new QVBoxLayout(box);
    bl->setContentsMargins(4, 4, 4, 4);
    tables_[prio - 1] = makeTable(prio);
    bl->addWidget(tables_[prio - 1]);
    groups->addWidget(box, prio == 3 ? 5 : 4);
  }
  layout->addLayout(groups, 1);

  connect(resetButton_, &QPushButton::clicked, this, [this]() {
    reset();
    Q_EMIT resetRequested();
  });
  updateSummary();
}

QTableWidget* Etr290GridWidget::makeTable(int priority) {
  auto* t = new QTableWidget(this);
  t->setColumnCount(ColCountTotal);
  t->setHorizontalHeaderLabels({QString(), tr("Check"), tr("Count"), tr("Last"), tr("Active")});
  t->verticalHeader()->setVisible(false);
  t->verticalHeader()->setDefaultSectionSize(22);
  t->setSelectionBehavior(QAbstractItemView::SelectRows);
  t->setSelectionMode(QAbstractItemView::SingleSelection);
  t->setEditTriggers(QAbstractItemView::NoEditTriggers);
  t->setAlternatingRowColors(true);
  t->setShowGrid(false);
  t->horizontalHeader()->setSectionResizeMode(ColLed, QHeaderView::Fixed);
  t->horizontalHeader()->resizeSection(ColLed, 26);
  t->horizontalHeader()->setSectionResizeMode(ColCheck, QHeaderView::Stretch);
  t->horizontalHeader()->setSectionResizeMode(ColCount, QHeaderView::ResizeToContents);
  t->horizontalHeader()->setSectionResizeMode(ColLast, QHeaderView::ResizeToContents);
  t->horizontalHeader()->setSectionResizeMode(ColActive, QHeaderView::ResizeToContents);
  t->horizontalHeader()->setHighlightSections(false);

  const QStringList codes = codesForPriority(priority);
  t->setRowCount(codes.size());
  int r = 0;
  for (const auto& def : checks()) {
    if (def.priority != priority) continue;
    const QString code = QString::fromLatin1(def.code);
    auto* led = new LedIndicator(LedIndicator::State::Off, t);
    auto* ledHolder = new QWidget(t);
    auto* hl = new QHBoxLayout(ledHolder);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->setAlignment(Qt::AlignCenter);
    hl->addWidget(led);
    t->setCellWidget(r, ColLed, ledHolder);
    auto* nameItem = new QTableWidgetItem(code);
    nameItem->setToolTip(QStringLiteral("%1 %2\n%3").arg(QLatin1String(def.number), code, QLatin1String(def.summary)));
    nameItem->setData(Qt::UserRole, code);
    t->setItem(r, ColCheck, nameItem);
    auto* countItem = new QTableWidgetItem(QStringLiteral("0"));
    countItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    t->setItem(r, ColCount, countItem);
    t->setItem(r, ColLast, new QTableWidgetItem(QString()));
    auto* activeItem = new QTableWidgetItem(QString());
    activeItem->setTextAlignment(Qt::AlignCenter);
    t->setItem(r, ColActive, activeItem);
    Row row;
    row.table = t;
    row.row = r;
    row.led = led;
    rows_.insert(code, row);
    ++r;
  }
  connect(t, &QTableWidget::cellDoubleClicked, this, [this, t](int row, int) {
    if (auto* item = t->item(row, ColCheck)) Q_EMIT checkActivated(item->data(Qt::UserRole).toString());
  });
  return t;
}

void Etr290GridWidget::setCheck(const QString& code, int count, const QString& last, bool active, bool implemented) {
  auto it = rows_.find(code);
  if (it == rows_.end()) return;
  Row& r = it.value();
  r.count = count;
  r.active = active;
  r.implemented = implemented;
  r.table->item(r.row, ColCount)->setText(QString::number(count));
  r.table->item(r.row, ColLast)->setText(last);
  r.table->item(r.row, ColActive)->setText(active ? tr("yes") : QString());
  applyRowStyle(code);
  updateSummary();
}

void Etr290GridWidget::setImplemented(const QString& code, bool implemented) {
  auto it = rows_.find(code);
  if (it == rows_.end()) return;
  it->implemented = implemented;
  applyRowStyle(code);
}

void Etr290GridWidget::setAllImplemented(bool implemented) {
  for (auto it = rows_.begin(); it != rows_.end(); ++it) {
    it->implemented = implemented;
    applyRowStyle(it.key());
  }
}

void Etr290GridWidget::applyRowStyle(const QString& code) {
  auto it = rows_.find(code);
  if (it == rows_.end()) return;
  Row& r = it.value();
  const ThemeManager& th = ThemeManager::instance();
  LedIndicator::State st = LedIndicator::State::Off;
  if (!r.implemented)
    st = LedIndicator::State::Unknown;
  else if (r.active)
    st = LedIndicator::State::Error;
  else if (r.count > 0)
    st = LedIndicator::State::Warning;
  else
    st = LedIndicator::State::Ok;
  r.led->setState(st);
  r.led->setBlinking(r.active && r.implemented);
  for (int c = ColCheck; c < ColCountTotal; ++c) {
    if (auto* item = r.table->item(r.row, c)) {
      if (!r.implemented) {
        item->setForeground(th.mutedForeground());
      } else if (r.active) {
        item->setForeground(th.error());
      } else if (r.count > 0) {
        item->setForeground(th.warning());
      } else {
        item->setForeground(QBrush());
      }
    }
  }
  if (auto* item = r.table->item(r.row, ColCheck)) {
    QString tip = item->toolTip().section(QLatin1Char('\n'), 0, 1);
    if (!r.implemented) tip += tr("\n(not implemented by this analyser)");
    item->setToolTip(tip);
  }
}

int Etr290GridWidget::count(const QString& code) const {
  auto it = rows_.find(code);
  return it != rows_.end() ? it->count : 0;
}

int Etr290GridWidget::totalErrors(int priority) const {
  int total = 0;
  for (const auto& def : checks()) {
    if (priority != 0 && def.priority != priority) continue;
    total += count(QString::fromLatin1(def.code));
  }
  return total;
}

void Etr290GridWidget::setCompact(bool compact) {
  for (auto* t : tables_) {
    if (!t) continue;
    t->verticalHeader()->setDefaultSectionSize(compact ? 18 : 22);
    t->setColumnHidden(ColLast, compact);
  }
}

void Etr290GridWidget::reset() {
  for (auto it = rows_.begin(); it != rows_.end(); ++it) {
    Row& r = it.value();
    r.count = 0;
    r.active = false;
    r.table->item(r.row, ColCount)->setText(QStringLiteral("0"));
    r.table->item(r.row, ColLast)->setText(QString());
    r.table->item(r.row, ColActive)->setText(QString());
    applyRowStyle(it.key());
  }
  updateSummary();
}

void Etr290GridWidget::updateSummary() {
  int active = 0;
  for (const auto& r : rows_)
    if (r.active) ++active;
  summary_->setText(tr("P1: %1   P2: %2   P3: %3   active: %4")
                        .arg(totalErrors(1))
                        .arg(totalErrors(2))
                        .arg(totalErrors(3))
                        .arg(active));
}

}  // namespace mats::gui
