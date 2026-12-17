#include "modules/monitor/pages/DashboardPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStandardItemModel>
#include <QTableView>
#include <QVBoxLayout>

#include "app/Icons.h"
#include "app/ThemeManager.h"
#include "modules/monitor/model/MonitorModel.h"
#include "modules/monitor/pages/FlowLayout.h"

namespace mats::gui::monitor {

namespace {
enum Col { CDate = 0, CInput, CService, CPid, CCategory, CAlarm, CDetails, CEnd, CAck, CCount };
constexpr int kIdRole = Qt::UserRole;
constexpr int kSortRole = Qt::UserRole + 1;
constexpr int kActiveRole = Qt::UserRole + 2;
constexpr int kCategoryRole = Qt::UserRole + 3;

QIcon programIcon(bool radio, State state) {
  QPixmap pm(32, 32);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  const QColor c = stateColor(state);
  p.setPen(QPen(c, 3));
  if (radio) {
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(QPointF(16, 18), 6, 6);
    p.drawArc(QRectF(4, 6, 24, 24), 30 * 16, 120 * 16);
  } else {
    p.setBrush(QColor(c.red(), c.green(), c.blue(), 70));
    p.drawRoundedRect(QRectF(4, 7, 24, 17), 3, 3);
    p.drawLine(QPointF(11, 28), QPointF(21, 28));
  }
  return QIcon(pm);
}
}  // namespace

class AlarmFilterProxy : public QSortFilterProxyModel {
 public:
  using QSortFilterProxyModel::QSortFilterProxyModel;
  QString text;
  int category = -1;
  bool activeOnly = false;
  void refresh() { invalidate(); }

 protected:
  bool filterAcceptsRow(int row, const QModelIndex& parent) const override {
    const QAbstractItemModel* m = sourceModel();
    if (activeOnly && !m->index(row, CDate, parent).data(kActiveRole).toBool()) return false;
    if (category >= 0 && m->index(row, CCategory, parent).data(kCategoryRole).toInt() != category) return false;
    if (text.isEmpty()) return true;
    for (int c = 0; c < CCount; ++c)
      if (m->index(row, c, parent).data().toString().contains(text, Qt::CaseInsensitive)) return true;
    return false;
  }
};

DashboardPage::DashboardPage(MonitorModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  auto* split = new QSplitter(Qt::Vertical, this);
  auto* scroll = new QScrollArea(split);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  cardHost_ = new QWidget(scroll);
  new FlowLayout(cardHost_, 10);
  scroll->setWidget(cardHost_);
  split->addWidget(scroll);

  auto* alarms = new QWidget(split);
  auto* av = new QVBoxLayout(alarms);
  av->setContentsMargins(0, 0, 0, 0);
  auto* bar = new QHBoxLayout();
  auto* title = new QLabel(tr("Alarm log"), alarms);
  title->setObjectName(QStringLiteral("sectionTitle"));
  bar->addWidget(title);
  filter_ = new QLineEdit(alarms);
  filter_->setPlaceholderText(tr("Filter (input, service, alarm, details...)"));
  filter_->setClearButtonEnabled(true);
  category_ = new QComboBox(alarms);
  category_->addItem(tr("All categories"), -1);
  for (int c = 0; c < int(AlarmCategory::Count); ++c) category_->addItem(categoryName(AlarmCategory(c)), c);
  activeOnly_ = new QCheckBox(tr("Active only"), alarms);
  auto* ackSel = new QPushButton(Icons::icon(QStringLiteral("alarm")), tr("Acknowledge"), alarms);
  auto* ackAll = new QPushButton(tr("Acknowledge all"), alarms);
  count_ = new QLabel(alarms);
  count_->setObjectName(QStringLiteral("statusLabel"));
  bar->addWidget(filter_, 1);
  bar->addWidget(category_);
  bar->addWidget(activeOnly_);
  bar->addWidget(ackSel);
  bar->addWidget(ackAll);
  bar->addWidget(count_);
  av->addLayout(bar);
  alarmModel_ = new QStandardItemModel(0, CCount, this);
  alarmModel_->setHorizontalHeaderLabels({tr("Date"), tr("Input"), tr("Service"), tr("PID / type"), tr("Category"), tr("Alarm"), tr("Details / threshold"),
                                          tr("End time"), tr("Ack")});
  proxy_ = new AlarmFilterProxy(this);
  proxy_->setSourceModel(alarmModel_);
  proxy_->setSortRole(kSortRole);
  alarmView_ = new QTableView(alarms);
  alarmView_->setModel(proxy_);
  alarmView_->setSortingEnabled(true);
  alarmView_->sortByColumn(CDate, Qt::DescendingOrder);
  alarmView_->setSelectionBehavior(QAbstractItemView::SelectRows);
  alarmView_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  alarmView_->setAlternatingRowColors(true);
  alarmView_->verticalHeader()->setVisible(false);
  alarmView_->verticalHeader()->setDefaultSectionSize(22);
  alarmView_->horizontalHeader()->setSectionResizeMode(CDetails, QHeaderView::Stretch);
  alarmView_->horizontalHeader()->setSectionsMovable(true);
  alarmView_->setColumnWidth(CDate, 150);
  alarmView_->setColumnWidth(CInput, 170);
  alarmView_->setColumnWidth(CService, 120);
  alarmView_->setColumnWidth(CPid, 140);
  alarmView_->setColumnWidth(CCategory, 80);
  alarmView_->setColumnWidth(CAlarm, 170);
  alarmView_->setColumnWidth(CEnd, 150);
  alarmView_->setColumnWidth(CAck, 40);
  av->addWidget(alarmView_, 1);
  split->addWidget(alarms);
  split->setStretchFactor(0, 3);
  split->setStretchFactor(1, 2);
  split->setSizes({330, 260});
  scroll->setMinimumHeight(240);
  v->addWidget(split);

  connect(filter_, &QLineEdit::textChanged, this, [this](const QString& t) {
    proxy_->text = t;
    proxy_->refresh();
    count_->setText(tr("%1 / %2").arg(visibleAlarmRowCount()).arg(alarmRowCount()));
  });
  connect(category_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
    proxy_->category = category_->currentData().toInt();
    proxy_->refresh();
    count_->setText(tr("%1 / %2").arg(visibleAlarmRowCount()).arg(alarmRowCount()));
  });
  connect(activeOnly_, &QCheckBox::toggled, this, [this](bool on) {
    proxy_->activeOnly = on;
    proxy_->refresh();
    count_->setText(tr("%1 / %2").arg(visibleAlarmRowCount()).arg(alarmRowCount()));
  });
  connect(ackSel, &QPushButton::clicked, this, &DashboardPage::acknowledgeSelected);
  connect(ackAll, &QPushButton::clicked, this, &DashboardPage::acknowledgeAll);
  connect(model_, &MonitorModel::inputsChanged, this, [this]() {
    rebuildCards();
    reloadAlarms();
  });
  connect(model_, &MonitorModel::inputChanged, this, &DashboardPage::refreshCard);
  connect(model_, &MonitorModel::alarmAdded, this, [this](const AlarmRecord& a) {
    appendAlarmRow(a);
    refreshCard(a.inputId);
    count_->setText(tr("%1 / %2").arg(visibleAlarmRowCount()).arg(alarmRowCount()));
  });
  connect(model_, &MonitorModel::alarmUpdated, this, &DashboardPage::refreshAlarmRow);
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](const QString&) {
    for (auto it = cards_.begin(); it != cards_.end(); ++it) refreshCard(it.key());
  });
  rebuildCards();
  reloadAlarms();
}

// ------------------------------------------------------------------------------------------- cards

void DashboardPage::rebuildCards() {
  for (const Card& c : cards_) c.frame->deleteLater();
  cards_.clear();
  for (const InputStatus& in : model_->inputs()) {
    Card c;
    c.frame = new QFrame(cardHost_);
    c.frame->setFrameShape(QFrame::StyledPanel);
    c.frame->setFixedSize(330, 230);
    auto* v = new QVBoxLayout(c.frame);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    c.header = new QLabel(c.frame);
    c.header->setMargin(6);
    QFont f = c.header->font();
    f.setBold(true);
    f.setPointSizeF(f.pointSizeF() * 1.25);
    c.header->setFont(f);
    c.list = new QListWidget(c.frame);
    c.list->setIconSize(QSize(16, 16));
    c.list->setFrameShape(QFrame::NoFrame);
    v->addWidget(c.header);
    v->addWidget(c.list, 1);
    const QString id = in.id;
    connect(c.list, &QListWidget::itemDoubleClicked, this, [this, id](QListWidgetItem* it) { Q_EMIT programActivated(id, it->data(Qt::UserRole).toInt()); });
    cardHost_->layout()->addWidget(c.frame);
    cards_.insert(in.id, c);
    refreshCard(in.id);
  }
}

void DashboardPage::refreshCard(const QString& inputId) {
  const InputStatus* in = model_->input(inputId);
  auto it = cards_.find(inputId);
  if (!in || it == cards_.end()) return;
  Card& c = it.value();
  const QColor bg = stateColor(in->state);
  c.header->setText(in->title());
  c.header->setToolTip(QStringLiteral("%1\n%2 Mbit/s, %3 active alarm(s)").arg(in->url).arg(in->bitrateBps / 1e6, 0, 'f', 2).arg(model_->activeAlarmCount(inputId)));
  c.header->setStyleSheet(QStringLiteral("background:%1; color:%2;").arg(bg.name(), in->state == State::Stopped ? QStringLiteral("#e5e7eb") : QStringLiteral("#0b1220")));
  if (c.list->count() != in->programs.size()) {
    c.list->clear();
    for (int i = 0; i < in->programs.size(); ++i) c.list->addItem(new QListWidgetItem());
  }
  for (int i = 0; i < in->programs.size(); ++i) {
    const ProgramStatus& p = in->programs[i];
    QListWidgetItem* item = c.list->item(i);
    item->setText(QStringLiteral("Program %1 - %2").arg(p.programNumber, 5, 10, QLatin1Char('0')).arg(p.name));
    item->setIcon(programIcon(p.radio, p.state));
    item->setData(Qt::UserRole, p.programNumber);
    item->setForeground(p.state == State::Error ? stateColor(State::Error) : ThemeManager::instance().foreground());
  }
}

// ------------------------------------------------------------------------------------------- alarms

void DashboardPage::appendAlarmRow(const AlarmRecord& a) {
  const InputStatus* in = model_->input(a.inputId);
  QList<QStandardItem*> row;
  const QStringList texts = {a.start.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")), in ? in->title() : a.inputId, a.service,
                             a.pid >= 0 ? QStringLiteral("%1 - %2").arg(a.pid, 4, 10, QLatin1Char('0')).arg(a.pidType) : a.pidType,
                             categoryName(a.category), a.alarm, a.details,
                             a.end.isValid() ? a.end.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString(), a.acknowledged ? tr("yes") : QString()};
  for (int c = 0; c < CCount; ++c) {
    auto* it = new QStandardItem(texts[c]);
    it->setData(texts[c], kSortRole);
    row << it;
  }
  row[CDate]->setData(a.id, kIdRole);
  row[CDate]->setData(a.start, kSortRole);
  row[CDate]->setData(a.active(), kActiveRole);
  row[CCategory]->setData(int(a.category), kCategoryRole);
  row[CCategory]->setBackground(categoryColor(a.category));
  row[CCategory]->setForeground(QColor(Qt::white));
  row[CCategory]->setTextAlignment(Qt::AlignCenter);
  const ThemeManager& tm = ThemeManager::instance();
  if (a.active()) row[CAlarm]->setForeground(a.severity >= mats::Severity::Error ? tm.error() : tm.warning());
  alarmModel_->appendRow(row);
}

void DashboardPage::refreshAlarmRow(qint64 id) {
  for (const AlarmRecord& a : model_->alarms()) {
    if (a.id != id) continue;
    for (int r = 0; r < alarmModel_->rowCount(); ++r) {
      QStandardItem* first = alarmModel_->item(r, CDate);
      if (first->data(kIdRole).toLongLong() != id) continue;
      first->setData(a.active(), kActiveRole);
      const QString end = a.end.isValid() ? a.end.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString();
      alarmModel_->item(r, CEnd)->setText(end);
      alarmModel_->item(r, CEnd)->setData(end, kSortRole);
      alarmModel_->item(r, CAck)->setText(a.acknowledged ? tr("yes") : QString());
      if (!a.active()) alarmModel_->item(r, CAlarm)->setForeground(ThemeManager::instance().mutedForeground());
      break;
    }
    refreshCard(a.inputId);
    break;
  }
}

void DashboardPage::reloadAlarms() {
  alarmModel_->removeRows(0, alarmModel_->rowCount());
  for (const AlarmRecord& a : model_->alarms()) appendAlarmRow(a);
  count_->setText(tr("%1 / %2").arg(visibleAlarmRowCount()).arg(alarmRowCount()));
}

int DashboardPage::alarmRowCount() const { return alarmModel_->rowCount(); }

int DashboardPage::visibleAlarmRowCount() const { return proxy_->rowCount(); }

void DashboardPage::acknowledgeSelected() {
  for (const QModelIndex& idx : alarmView_->selectionModel()->selectedRows(CDate))
    model_->acknowledge(proxy_->mapToSource(idx).data(kIdRole).toLongLong());
}

void DashboardPage::acknowledgeAll() { model_->acknowledge(-1); }

bool DashboardPage::exportAlarmsCsv(const QString& path, QString* error) const {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
    if (error) *error = f.errorString();
    return false;
  }
  auto esc = [](QString s) {
    if (s.contains(QLatin1Char(',')) || s.contains(QLatin1Char('"'))) s = QLatin1Char('"') + s.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"');
    return s;
  };
  QStringList header;
  for (int c = 0; c < CCount; ++c) header << esc(alarmModel_->headerData(c, Qt::Horizontal).toString());
  f.write(header.join(QLatin1Char(',')).toUtf8() + '\n');
  for (int r = 0; r < proxy_->rowCount(); ++r) {
    QStringList cells;
    for (int c = 0; c < CCount; ++c) cells << esc(proxy_->index(r, c).data().toString());
    f.write(cells.join(QLatin1Char(',')).toUtf8() + '\n');
  }
  return true;
}

}  // namespace mats::gui::monitor
