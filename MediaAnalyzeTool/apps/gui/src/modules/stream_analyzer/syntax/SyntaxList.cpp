#include "modules/stream_analyzer/syntax/SyntaxList.h"

#include <QDateTime>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QScrollBar>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <climits>

#include "app/Icons.h"
#include "app/ThemeManager.h"

namespace mats::gui::sa {

namespace {
constexpr int kBlock = 128;
constexpr int kMaxCache = 4096;
// Background index scans (filter / find) hold the index lock for their whole duration: while one runs the model only
// serves cached rows so the GUI thread never waits for the lock.
std::atomic<int> gBackgroundScans{0};

bool isDarkTheme() { return ThemeManager::instance().background().lightness() < 128; }
}  // namespace

QColor SyntaxListModel::colorFor(mats::ts::IndexColor c, bool dark) {
  using C = mats::ts::IndexColor;
  switch (c) {
    case C::TsPacket: return dark ? QColor(0x4a, 0xb0, 0x6a) : QColor(0x1f, 0x7a, 0x3a);
    case C::Psi: return dark ? QColor(0x5f, 0xa8, 0xff) : QColor(0x1d, 0x4e, 0xd8);
    case C::Pes: return dark ? QColor(0x3d, 0xd6, 0x8c) : QColor(0x16, 0xa3, 0x4a);
    case C::ParameterSet: return dark ? QColor(0xff, 0x6b, 0x6b) : QColor(0xc0, 0x1c, 0x28);
    case C::Sei: return dark ? QColor(0xd4, 0xc4, 0x4a) : QColor(0x8a, 0x7a, 0x00);
    case C::SliceI: return dark ? QColor(0xff, 0x55, 0x55) : QColor(0xdc, 0x26, 0x26);
    case C::SliceP: return dark ? QColor(0x7c, 0x8c, 0xff) : QColor(0x25, 0x3e, 0xe0);
    case C::SliceB: return dark ? QColor(0x55, 0xdd, 0x77) : QColor(0x15, 0x9a, 0x3c);
    case C::AudioFrame: return dark ? QColor(0xe0, 0x70, 0xe8) : QColor(0xa2, 0x1c, 0xaf);
    case C::Data: return dark ? QColor(0x4a, 0xc8, 0xd8) : QColor(0x0e, 0x7c, 0x86);
    case C::Error: return dark ? QColor(0xff, 0x40, 0x40) : QColor(0xd0, 0x00, 0x00);
    case C::Other: break;
  }
  return dark ? QColor(0xb8, 0xb8, 0xb8) : QColor(0x55, 0x55, 0x55);
}

// ================================================================================================ model

SyntaxListModel::SyntaxListModel(QObject* parent) : QAbstractTableModel(parent) {}

SyntaxListModel::~SyntaxListModel() {
  if (watcher_) watcher_->waitForFinished();
}

void SyntaxListModel::setIndex(std::shared_ptr<mats::ts::StreamIndex> index) {
  if (watcher_) watcher_->waitForFinished();
  beginResetModel();
  index_ = std::move(index);
  revision_ = index_ ? index_->revision() : 0;
  filtered_.clear();
  cache_.clear();
  rows_ = index_ && !filterActive_ ? int(std::min<size_t>(index_->size(), size_t(INT_MAX))) : 0;
  endResetModel();
  if (filterActive_) startFilter();
  Q_EMIT rowsReloaded();
}

size_t SyntaxListModel::totalItems() const { return index_ ? index_->size() : 0; }

void SyntaxListModel::setFilter(const std::map<uint16_t, uint8_t>& pidLayers, const QString& text, bool errorsOnly) {
  mats::ts::IndexFilter f;
  f.pidLayers = pidLayers;
  f.text = text.toStdString();
  f.errorsOnly = errorsOnly;
  bool all = true;
  for (const auto& kv : pidLayers) all = all && (kv.second & mats::ts::kAllIndexLayers) == mats::ts::kAllIndexLayers;
  const bool active = !all || !text.isEmpty() || errorsOnly;
  filter_ = f;
  if (!active) {
    const bool was = filterActive_;
    filterActive_ = false;
    if (was) {
      beginResetModel();
      filtered_.clear();
      cache_.clear();
      rows_ = index_ ? int(std::min<size_t>(index_->size(), size_t(INT_MAX))) : 0;
      endResetModel();
      Q_EMIT rowsReloaded();
    }
    return;
  }
  filterActive_ = true;
  startFilter();
}

void SyntaxListModel::startFilter() {
  if (!index_) return;
  if (watcher_ && watcher_->isRunning()) {
    filterPending_ = true;
    return;
  }
  if (!watcher_) {
    watcher_ = new QFutureWatcher<std::vector<uint32_t>>(this);
    connect(watcher_, &QFutureWatcher<std::vector<uint32_t>>::finished, this, [this]() {
      std::vector<uint32_t> result = watcher_->result();
      if (filterActive_) {
        beginResetModel();
        filtered_ = std::move(result);
        cache_.clear();
        rows_ = int(std::min<size_t>(filtered_.size(), size_t(INT_MAX)));
        revision_ = index_ ? index_->revision() : 0;
        endResetModel();
        Q_EMIT rowsReloaded();
      }
      Q_EMIT filteringChanged(false);
      if (filterPending_) {
        filterPending_ = false;
        startFilter();
      }
    });
  }
  std::shared_ptr<mats::ts::StreamIndex> idx = index_;
  const mats::ts::IndexFilter f = filter_;
  Q_EMIT filteringChanged(true);
  watcher_->setFuture(QtConcurrent::run([idx, f]() {
    ++gBackgroundScans;
    std::vector<uint32_t> r = idx->filter(f);
    --gBackgroundScans;
    return r;
  }));
}

void SyntaxListModel::refresh(bool force) {
  if (!index_) return;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (!force && now - lastRefreshMs_ < 700) return;
  if (gBackgroundScans.load() > 0) return;
  lastRefreshMs_ = now;
  const uint64_t rev = index_->revision();
  if (rev == revision_ && !force) return;
  if (filterActive_) {
    // re-filter at most every 2 s while the index grows
    if (force || now - lastFilterMs_ > 2000) {
      lastFilterMs_ = now;
      startFilter();
    }
    return;
  }
  const size_t n = index_->size();
  revision_ = rev;
  beginResetModel();
  cache_.clear();
  rows_ = int(std::min<size_t>(n, size_t(INT_MAX)));
  endResetModel();
  Q_EMIT rowsReloaded();
}

int SyntaxListModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : rows_; }

int SyntaxListModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : ColCount; }

int64_t SyntaxListModel::positionOfRow(int row) const {
  if (row < 0 || row >= rows_) return -1;
  if (filterActive_) return size_t(row) < filtered_.size() ? int64_t(filtered_[size_t(row)]) : -1;
  return row;
}

int SyntaxListModel::rowOfPosition(int64_t pos) const {
  if (!filterActive_) return int(std::max<int64_t>(0, std::min<int64_t>(pos, rows_)));
  const auto it = std::lower_bound(filtered_.begin(), filtered_.end(), uint32_t(std::max<int64_t>(0, std::min<int64_t>(pos, UINT32_MAX))));
  return int(it - filtered_.begin());
}

int SyntaxListModel::rowForOffset(int64_t offset) const {
  if (!index_) return 0;
  return rowOfPosition(int64_t(index_->lowerBound(offset)));
}

const SyntaxListModel::Row* SyntaxListModel::row(int r) const {
  auto it = cache_.find(r);
  if (it != cache_.end()) return &it.value();
  if (!index_ || r < 0 || r >= rows_ || gBackgroundScans.load() > 0) return nullptr;
  if (cache_.size() > kMaxCache) cache_.clear();
  if (!filterActive_) {
    const int first = (r / kBlock) * kBlock;
    const std::vector<mats::ts::IndexItem> items = index_->items(size_t(first), size_t(kBlock));
    for (size_t i = 0; i < items.size(); ++i) {
      Row entry;
      entry.item = items[i];
      entry.text = QString::fromStdString(index_->describe(items[i]));
      cache_.insert(first + int(i), entry);
    }
  } else {
    const int first = (r / kBlock) * kBlock;
    for (int k = first; k < std::min(rows_, first + kBlock); ++k) {
      Row entry;
      entry.item = index_->item(size_t(filtered_[size_t(k)]));
      entry.text = QString::fromStdString(index_->describe(entry.item));
      cache_.insert(k, entry);
    }
  }
  it = cache_.find(r);
  return it != cache_.end() ? &it.value() : nullptr;
}

bool SyntaxListModel::itemAt(int r, mats::ts::IndexItem* out) const {
  const Row* rw = row(r);
  if (!rw) return false;
  *out = rw->item;
  return true;
}

QString SyntaxListModel::descriptionAt(int r) const {
  const Row* rw = row(r);
  return rw ? rw->text : QString();
}

QVariant SyntaxListModel::data(const QModelIndex& idx, int role) const {
  if (!idx.isValid()) return QVariant();
  const Row* rw = row(idx.row());
  if (!rw) return role == Qt::DisplayRole && idx.column() == ColDescription ? QVariant(QStringLiteral("...")) : QVariant();
  const mats::ts::IndexItem& it = rw->item;
  switch (role) {
    case Qt::DisplayRole:
      switch (idx.column()) {
        case ColOffset: return QStringLiteral("0x%1").arg(qulonglong(it.offset), 8, 16, QLatin1Char('0'));
        case ColDescription: {
          const QString pre = it.layer == mats::ts::IndexLayer::ES ? QStringLiteral("    ") : it.layer == mats::ts::IndexLayer::TS ? QString() : QStringLiteral("  ");
          return pre + rw->text;
        }
        case ColPacket: return it.packetIndex >= 0 ? QVariant(qlonglong(it.packetIndex)) : QVariant();
        default: break;
      }
      break;
    case Qt::BackgroundRole:
      if (idx.column() == ColColor) return colorFor(it.color, isDarkTheme());
      break;
    case Qt::ForegroundRole:
      if (idx.column() == ColDescription) return colorFor(it.color, isDarkTheme());
      if (idx.column() == ColPacket) return ThemeManager::instance().mutedForeground();
      break;
    case Qt::TextAlignmentRole:
      if (idx.column() == ColPacket) return int(Qt::AlignRight | Qt::AlignVCenter);
      break;
    case Qt::FontRole:
      if (idx.column() == ColOffset || idx.column() == ColPacket) return QFontDatabase::systemFont(QFontDatabase::FixedFont);
      break;
    case Qt::ToolTipRole:
      return QStringLiteral("%1\nPID 0x%2  layer %3  kind %4  packet %5")
          .arg(rw->text)
          .arg(it.pid, 4, 16, QLatin1Char('0'))
          .arg(QLatin1String(mats::ts::indexLayerName(it.layer)), QLatin1String(mats::ts::indexKindName(it.kind)))
          .arg(qlonglong(it.packetIndex));
    default: break;
  }
  return QVariant();
}

QVariant SyntaxListModel::headerData(int section, Qt::Orientation orientation, int role) const {
  if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return QVariant();
  switch (section) {
    case ColOffset: return tr("Offset");
    case ColColor: return QString();
    case ColDescription: return tr("Item");
    case ColPacket: return tr("Packet");
    default: break;
  }
  return QVariant();
}

// ================================================================================================ view

SyntaxView::SyntaxView(QWidget* parent) : QWidget(parent) {
  qRegisterMetaType<mats::ts::IndexItem>("mats::ts::IndexItem");
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(0, 0, 0, 0);
  v->setSpacing(2);
  auto* bar = new QHBoxLayout();
  bar->setContentsMargins(4, 2, 4, 0);
  bar->addWidget(new QLabel(tr("Go to:"), this));
  offsetEdit_ = new QLineEdit(this);
  offsetEdit_->setPlaceholderText(QStringLiteral("0x0000cda0"));
  offsetEdit_->setToolTip(tr("Byte offset (0x... hex or decimal); Enter jumps to the first item at or after it"));
  offsetEdit_->setMinimumWidth(80);
  offsetEdit_->setMaximumWidth(140);
  bar->addWidget(offsetEdit_);
  bar->addSpacing(10);
  findEdit_ = new QLineEdit(this);
  findEdit_->setPlaceholderText(tr("Find text (e.g. SPS, PCR, PAT error)"));
  findEdit_->setClearButtonEnabled(true);
  findEdit_->setMinimumWidth(110);
  findEdit_->setMaximumWidth(320);
  bar->addWidget(findEdit_);
  auto tool = [this, bar](const QString& icon, const QString& tip, bool checkable) {
    auto* b = new QToolButton(this);
    b->setIcon(Icons::icon(icon));
    b->setToolTip(tip);
    b->setCheckable(checkable);
    b->setAutoRaise(true);
    bar->addWidget(b);
    return b;
  };
  QToolButton* next = tool(QStringLiteral("step_forward"), tr("Find next (F3)"), false);
  QToolButton* prev = tool(QStringLiteral("step_back"), tr("Find previous (Shift+F3)"), false);
  filterButton_ = tool(QStringLiteral("filter"), tr("Show only items containing the find text"), true);
  errorsButton_ = tool(QStringLiteral("alarm"), tr("Show only errors (TR 101 290 occurrences / CRC errors)"), true);
  followButton_ = tool(QStringLiteral("step_forward"), tr("Follow: keep the newest items visible (live inputs)"), true);
  followButton_->setText(tr("Follow"));
  followButton_->setToolButtonStyle(Qt::ToolButtonTextOnly);
  info_ = new QLabel(this);
  info_->setObjectName(QStringLiteral("statusLabel"));
  info_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);  // long texts must not widen the workspace
  info_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  bar->addWidget(info_, 1);
  v->addLayout(bar);

  model_ = new SyntaxListModel(this);
  table_ = new QTableView(this);
  table_->setModel(model_);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->setShowGrid(false);
  table_->setWordWrap(false);
  table_->setAlternatingRowColors(false);
  table_->verticalHeader()->setVisible(false);
  table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  table_->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 2);
  table_->horizontalHeader()->setSectionResizeMode(SyntaxListModel::ColOffset, QHeaderView::Fixed);
  table_->horizontalHeader()->setSectionResizeMode(SyntaxListModel::ColColor, QHeaderView::Fixed);
  table_->horizontalHeader()->setSectionResizeMode(SyntaxListModel::ColDescription, QHeaderView::Stretch);
  table_->horizontalHeader()->setSectionResizeMode(SyntaxListModel::ColPacket, QHeaderView::Fixed);
  const QFontMetrics mono(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  table_->setColumnWidth(SyntaxListModel::ColOffset, mono.horizontalAdvance(QStringLiteral("0x00000000000")) + 8);
  table_->setColumnWidth(SyntaxListModel::ColColor, 6);
  table_->setColumnWidth(SyntaxListModel::ColPacket, mono.horizontalAdvance(QStringLiteral("000000000")) + 8);
  table_->horizontalHeader()->setHighlightSections(false);
  v->addWidget(table_, 1);

  connect(table_->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this](const QModelIndex& cur, const QModelIndex&) {
    mats::ts::IndexItem it;
    if (cur.isValid() && model_->itemAt(cur.row(), &it)) Q_EMIT itemSelected(it, model_->descriptionAt(cur.row()));
  });
  connect(model_, &QAbstractItemModel::modelAboutToBeReset, this, [this]() {
    mats::ts::IndexItem it;
    keepOffset_ = currentItem(&it) ? it.offset : -1;
    keepSeq_ = keepOffset_ >= 0 ? it.seq : 0;
    const QModelIndex top = table_->indexAt(QPoint(0, 0));
    mats::ts::IndexItem t;
    keepTopOffset_ = top.isValid() && model_->itemAt(top.row(), &t) ? t.offset : -1;
  });
  connect(model_, &SyntaxListModel::rowsReloaded, this, [this]() {
    restoreAfterReset();
    updateInfo();
  });
  connect(model_, &SyntaxListModel::filteringChanged, this, [this](bool) { updateInfo(); });
  connect(offsetEdit_, &QLineEdit::returnPressed, this, [this]() {
    QString t = offsetEdit_->text().trimmed();
    bool ok = false;
    qlonglong off = 0;
    if (t.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
      off = t.mid(2).toLongLong(&ok, 16);
    else
      off = t.toLongLong(&ok, 10);
    if (!ok) off = t.toLongLong(&ok, 16);
    if (ok) jumpToOffset(off);
  });
  connect(findEdit_, &QLineEdit::returnPressed, this, [this]() { findNext(true); });
  connect(findEdit_, &QLineEdit::textChanged, this, [this](const QString&) {
    if (filterButton_->isChecked()) applyFilter();
  });
  connect(next, &QToolButton::clicked, this, [this]() { findNext(true); });
  connect(prev, &QToolButton::clicked, this, [this]() { findNext(false); });
  connect(filterButton_, &QToolButton::toggled, this, [this](bool) { applyFilter(); });
  connect(errorsButton_, &QToolButton::toggled, this, [this](bool) { applyFilter(); });
  updateInfo();
}

void SyntaxView::setIndex(std::shared_ptr<mats::ts::StreamIndex> index) {
  findHits_.clear();
  findText_.clear();
  model_->setIndex(std::move(index));
  updateInfo();
}

void SyntaxView::setLayerFilter(const std::map<uint16_t, uint8_t>& pidLayers) {
  layers_ = pidLayers;
  applyFilter();
}

void SyntaxView::applyFilter() {
  model_->setFilter(layers_, filterButton_->isChecked() ? findEdit_->text() : QString(), errorsButton_->isChecked());
  updateInfo();
}

void SyntaxView::refresh() {
  model_->refresh(false);
  if (followButton_->isChecked() && model_->rowCount() > 0) table_->scrollToBottom();
}

bool SyntaxView::currentItem(mats::ts::IndexItem* out) const {
  const QModelIndex cur = table_->currentIndex();
  return cur.isValid() && model_->itemAt(cur.row(), out);
}

void SyntaxView::restoreAfterReset() {
  if (keepTopOffset_ >= 0) {
    const int top = model_->rowForOffset(keepTopOffset_);
    if (top < model_->rowCount()) table_->scrollTo(model_->index(top, 0), QAbstractItemView::PositionAtTop);
  }
  if (keepOffset_ >= 0) {
    int r = model_->rowForOffset(keepOffset_);
    // several items share an offset: prefer the one with the same insertion number
    mats::ts::IndexItem it;
    for (int k = r; k < std::min(model_->rowCount(), r + 16) && model_->itemAt(k, &it) && it.offset == keepOffset_; ++k)
      if (it.seq == keepSeq_) {
        r = k;
        break;
      }
    if (r < model_->rowCount()) {
      const QSignalBlocker block(table_->selectionModel());
      table_->selectionModel()->setCurrentIndex(model_->index(r, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    }
  }
  keepOffset_ = keepTopOffset_ = -1;
}

bool SyntaxView::jumpToOffset(int64_t offset) {
  if (!model_->streamIndex()) return false;
  const int r = model_->rowForOffset(offset);
  if (r >= model_->rowCount()) return false;
  const QModelIndex idx = model_->index(r, 0);
  table_->selectionModel()->setCurrentIndex(idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  table_->scrollTo(idx, QAbstractItemView::PositionAtCenter);
  table_->setFocus();
  return true;
}

bool SyntaxView::findNext(bool forward) {
  std::shared_ptr<mats::ts::StreamIndex> idx = model_->streamIndex();
  const QString text = findEdit_->text().trimmed();
  if (!idx || text.isEmpty()) return false;
  if (text != findText_ || idx->revision() != findRevision_) {
    // (re)compute the hit list in the background, then continue the search
    findText_ = text;
    findRevision_ = idx->revision();
    findHits_.clear();
    findForwardPending_ = forward;
    if (!findWatcher_) {
      findWatcher_ = new QFutureWatcher<std::vector<uint32_t>>(this);
      connect(findWatcher_, &QFutureWatcher<std::vector<uint32_t>>::finished, this, [this]() {
        findHits_ = findWatcher_->result();
        info_->setText(tr("%1 matches for '%2'").arg(findHits_.size()).arg(findText_));
        if (!findHits_.empty()) findNext(findForwardPending_);
      });
    }
    if (findWatcher_->isRunning()) return false;
    mats::ts::IndexFilter f;
    f.text = text.toStdString();
    info_->setText(tr("searching '%1'...").arg(text));
    findWatcher_->setFuture(QtConcurrent::run([idx, f]() {
      ++gBackgroundScans;
      std::vector<uint32_t> r = idx->filter(f);
      --gBackgroundScans;
      return r;
    }));
    return false;
  }
  if (findHits_.empty()) return false;
  const QModelIndex cur = table_->currentIndex();
  const int64_t curPos = cur.isValid() ? model_->positionOfRow(cur.row()) : (forward ? -1 : INT64_MAX);
  // walk the hits in the requested direction until one is visible with the current filter
  auto visibleRow = [this](uint32_t pos) {
    const int r = model_->rowOfPosition(pos);
    return r < model_->rowCount() && model_->positionOfRow(r) == int64_t(pos) ? r : -1;
  };
  if (forward) {
    for (auto it = std::upper_bound(findHits_.begin(), findHits_.end(), uint32_t(std::max<int64_t>(-1, curPos) + 1) - 1); it != findHits_.end(); ++it) {
      if (int64_t(*it) <= curPos) continue;
      const int r = visibleRow(*it);
      if (r < 0) continue;
      table_->selectionModel()->setCurrentIndex(model_->index(r, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
      table_->scrollTo(model_->index(r, 0), QAbstractItemView::PositionAtCenter);
      return true;
    }
  } else {
    auto it = std::lower_bound(findHits_.begin(), findHits_.end(), uint32_t(std::max<int64_t>(0, std::min<int64_t>(curPos, UINT32_MAX))));
    while (it != findHits_.begin()) {
      --it;
      if (int64_t(*it) >= curPos) continue;
      const int r = visibleRow(*it);
      if (r < 0) continue;
      table_->selectionModel()->setCurrentIndex(model_->index(r, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
      table_->scrollTo(model_->index(r, 0), QAbstractItemView::PositionAtCenter);
      return true;
    }
  }
  info_->setText(tr("no further match for '%1'").arg(text));
  return false;
}

void SyntaxView::updateInfo() {
  const size_t total = model_->totalItems();
  QString t;
  if (!model_->streamIndex())
    t = tr("no stream index - open a file or start a live input");
  else if (model_->isFiltering())
    t = tr("filtering %1 items...").arg(total);
  else if (model_->isFiltered())
    t = tr("%1 of %2 items").arg(model_->rowCount()).arg(total);
  else
    t = tr("%1 items").arg(total);
  info_->setText(t);
  Q_EMIT statusText(t);
}

}  // namespace mats::gui::sa
