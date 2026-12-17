#include "modules/stream_analyzer/syntax/SyntaxPanels.h"

#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSplitter>
#include <QTableView>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>

#include "app/Icons.h"
#include "app/ThemeManager.h"
#include "mats/ts/Etr290.h"
#include "mats/ts/TsAnalyzer.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"
#include "modules/stream_analyzer/panels/PanelUtil.h"
#include "widgets/HexViewWidget.h"
#include "widgets/TableWidgetBase.h"

namespace mats::gui::sa {

namespace {
constexpr int kRolePid = Qt::UserRole;
constexpr int kRoleLayer = Qt::UserRole + 1;  // layer bit for layer leaves, 0 for PID nodes
constexpr int kRoleCheck = Qt::UserRole + 2;

QString hexPid(int pid) { return QStringLiteral("0x%1").arg(pid, 4, 16, QLatin1Char('0')); }

QColor priorityColor(int prio) {
  switch (prio) {
    case 1: return QColor(0xe5, 0x39, 0x35);
    case 2: return QColor(0x1e, 0x88, 0xe5);
    default: break;
  }
  return QColor(0xfb, 0x8c, 0x00);
}

QIcon dotIcon(const QColor& c) {
  static QHash<QRgb, QIcon> cache;
  auto it = cache.find(c.rgb());
  if (it != cache.end()) return it.value();
  QPixmap pm(12, 12);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  p.setBrush(c);
  p.drawEllipse(QRectF(2, 2, 8, 8));
  p.end();
  QIcon icon(pm);
  cache.insert(c.rgb(), icon);
  return icon;
}
}  // namespace

// ================================================================================================ explorer

ExplorerPanel::ExplorerPanel(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  tree_ = new QTreeWidget(this);
  tree_->setColumnCount(2);
  tree_->setHeaderLabels({tr("Stream"), tr("PID/ID")});
  tree_->setUniformRowHeights(true);
  tree_->setIconSize(QSize(14, 14));
  tree_->header()->setStretchLastSection(false);
  tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  tree_->setToolTip(tr("Checked layers of each PID are listed in the syntax view (TS packets, PSI sections, PES headers, ES units)"));
  v->addWidget(tree_);
  connect(model_, &AnalyzerModel::servicesChanged, this, [this]() { rebuild(false); });
  connect(model_, &AnalyzerModel::pidsChanged, this, [this]() { rebuild(false); });
  connect(model_, &AnalyzerModel::cleared, this, [this]() {
    saved_.clear();
    rebuild(true);
  });
  connect(tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem*, int col) {
    if (building_ || col != 0) return;
    saved_ = layerMasks();
    Q_EMIT layersChanged(saved_);
  });
  connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* it, int) {
    if (it && it->data(0, kRolePid).isValid()) Q_EMIT pidActivated(it->data(0, kRolePid).toInt());
  });
  rebuild(true);
}

QTreeWidgetItem* ExplorerPanel::addPid(QTreeWidgetItem* parent, int pid, const QString& label, bool pes, bool section) {
  auto* it = new QTreeWidgetItem(parent, {label, hexPid(pid)});
  it->setData(0, kRolePid, pid);
  it->setData(0, kRoleLayer, 0);
  it->setFlags(it->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
  const auto sv = saved_.find(uint16_t(pid));
  const uint8_t mask = sv != saved_.end() ? sv->second : mats::ts::kAllIndexLayers;
  auto layer = [&](mats::ts::IndexLayer l, const QString& name) {
    auto* c = new QTreeWidgetItem(it, {name, QString()});
    c->setData(0, kRolePid, pid);
    c->setData(0, kRoleLayer, int(mats::ts::indexLayerBit(l)));
    c->setFlags(c->flags() | Qt::ItemIsUserCheckable);
    c->setCheckState(0, (mask & mats::ts::indexLayerBit(l)) ? Qt::Checked : Qt::Unchecked);
  };
  layer(mats::ts::IndexLayer::TS, QStringLiteral("TS"));
  if (section) layer(mats::ts::IndexLayer::PSI, QStringLiteral("PSI"));
  if (pes) {
    layer(mats::ts::IndexLayer::PES, QStringLiteral("PES"));
    layer(mats::ts::IndexLayer::ES, QStringLiteral("ES"));
  }
  if (!section && !pes) {
    // unknown content: keep the remaining layers implicitly enabled
  }
  return it;
}

void ExplorerPanel::rebuild(bool force) {
  // Rebuild only when the PID / service structure changed (bitrate updates arrive every timeslice).
  QStringList sig;
  for (const PidInfo& p : model_->pids()) sig << QStringLiteral("%1:%2:%3").arg(p.pid).arg(int(p.kind)).arg(p.programs.size());
  for (const ServiceInfo& s : model_->services()) sig << QStringLiteral("s%1:%2:%3").arg(s.programNumber).arg(s.name).arg(s.streams.size());
  const QString signature = sig.join(QLatin1Char(','));
  if (!force && signature == signature_) return;
  signature_ = signature;
  building_ = true;
  tree_->clear();
  const ThemeManager& tm = ThemeManager::instance();
  auto* root = new QTreeWidgetItem(tree_, {tr("Transport stream"), QStringLiteral("TS id %1").arg(model_->tsId())});
  root->setFlags(root->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
  root->setIcon(0, Icons::icon(QStringLiteral("blocks")));
  QFont bold = root->font(0);
  bold.setBold(true);
  root->setFont(0, bold);
  auto* psi = new QTreeWidgetItem(root, {tr("PSI Table"), QString()});
  psi->setFlags(psi->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
  psi->setIcon(0, Icons::icon(QStringLiteral("grid")));
  auto* other = new QTreeWidgetItem(root, {tr("Other PIDs"), QString()});
  other->setFlags(other->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
  other->setIcon(0, Icons::icon(QStringLiteral("file")));
  QSet<int> inPrograms;
  for (const ServiceInfo& s : model_->services()) {
    inPrograms.insert(s.pmtPid);
    for (const ElementaryStream& es : s.streams) inPrograms.insert(es.pid);
  }
  for (const PidInfo& p : model_->pids()) {
    if (inPrograms.contains(p.pid)) continue;
    QTreeWidgetItem* parent = p.kind == PidKind::Section ? psi : other;
    QTreeWidgetItem* it = addPid(parent, p.pid, p.description, p.pes, p.kind == PidKind::Section);
    it->setIcon(0, kindIcon(p.kind));
  }
  for (const ServiceInfo& s : model_->services()) {
    auto* prog = new QTreeWidgetItem(root, {tr("Program #%1 %2").arg(s.programNumber).arg(s.name), hexPid(s.pmtPid)});
    prog->setFlags(prog->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
    prog->setIcon(0, serviceIcon(s.isRadio(), tm.ok()));
    QFont f = prog->font(0);
    f.setItalic(true);
    f.setBold(true);
    prog->setFont(0, f);
    QTreeWidgetItem* pmt = addPid(prog, s.pmtPid, tr("PSI Table (PMT)"), false, true);
    pmt->setIcon(0, kindIcon(PidKind::Section));
    for (const ElementaryStream& es : s.streams) {
      const PidInfo* p = model_->pid(es.pid);
      QTreeWidgetItem* e = addPid(prog, es.pid, es.typeName + (es.language.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(es.language)), true, false);
      e->setIcon(0, kindIcon(p ? p->kind : PidKind::Unknown));
      QFont ef = e->font(0);
      ef.setBold(true);
      e->setFont(0, ef);
    }
  }
  if (psi->childCount() == 0) psi->setCheckState(0, Qt::Checked);
  if (other->childCount() == 0) other->setCheckState(0, Qt::Checked);
  tree_->expandToDepth(1);
  for (int i = 0; i < root->childCount(); ++i) {
    QTreeWidgetItem* c = root->child(i);
    if (c->data(0, kRolePid).isValid()) continue;
    for (int k = 0; k < c->childCount(); ++k) c->child(k)->setExpanded(c != psi && c != other);
  }
  building_ = false;
}

std::map<uint16_t, uint8_t> ExplorerPanel::layerMasks() const {
  std::map<uint16_t, uint8_t> out;
  std::function<void(QTreeWidgetItem*)> walk = [&](QTreeWidgetItem* it) {
    if (it->data(0, kRolePid).isValid() && it->data(0, kRoleLayer).toInt() == 0) {
      // PID node: start from "all layers", clear unchecked leaves (layers without a leaf stay enabled)
      uint8_t mask = mats::ts::kAllIndexLayers;
      for (int i = 0; i < it->childCount(); ++i) {
        QTreeWidgetItem* c = it->child(i);
        const int bit = c->data(0, kRoleLayer).toInt();
        if (bit && c->checkState(0) == Qt::Unchecked) mask = uint8_t(mask & ~bit);
      }
      // a PID that is listed twice (e.g. shared PCR) keeps the union of its nodes
      const uint16_t pid = uint16_t(it->data(0, kRolePid).toInt());
      const auto e = out.find(pid);
      out[pid] = e == out.end() ? mask : uint8_t(e->second | mask);
      return;
    }
    for (int i = 0; i < it->childCount(); ++i) walk(it->child(i));
  };
  for (int i = 0; i < tree_->topLevelItemCount(); ++i) walk(tree_->topLevelItem(i));
  return out;
}

void ExplorerPanel::setCounts(const std::map<uint16_t, mats::ts::IndexPidCounts>& counts) {
  building_ = true;
  std::function<void(QTreeWidgetItem*)> walk = [&](QTreeWidgetItem* it) {
    const int bit = it->data(0, kRoleLayer).toInt();
    if (bit && it->data(0, kRolePid).isValid()) {
      const auto c = counts.find(uint16_t(it->data(0, kRolePid).toInt()));
      int layer = 0;
      while (layer < 4 && (1 << layer) != bit) ++layer;
      it->setText(1, c != counts.end() && layer < 4 ? QString::number(qulonglong(c->second.items[layer])) : QString());
    }
    for (int i = 0; i < it->childCount(); ++i) walk(it->child(i));
  };
  for (int i = 0; i < tree_->topLevelItemCount(); ++i) walk(tree_->topLevelItem(i));
  building_ = false;
}

// ================================================================================================ property

PropertyPanel::PropertyPanel(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  title_ = new QLabel(this);
  title_->setWordWrap(true);
  QFont f = title_->font();
  f.setBold(true);
  f.setItalic(true);
  title_->setFont(f);
  v->addWidget(title_);
  tree_ = new QTreeWidget(this);
  tree_->setHeaderHidden(true);
  tree_->setColumnCount(1);
  tree_->setUniformRowHeights(true);
  tree_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  v->addWidget(tree_, 1);
  clear();
}

void PropertyPanel::clear() { showMessage(QString(), tr("Select an item in the syntax list")); }

void PropertyPanel::showMessage(const QString& title, const QString& message) {
  title_->setText(title);
  tree_->clear();
  auto* it = new QTreeWidgetItem(tree_, {message});
  it->setForeground(0, ThemeManager::instance().mutedForeground());
}

void PropertyPanel::showDetails(const QString& title, const mats::ts::FieldNode& root) {
  title_->setText(title);
  tree_->clear();
  std::function<void(QTreeWidgetItem*, const mats::ts::FieldNode&)> add = [&](QTreeWidgetItem* parent, const mats::ts::FieldNode& n) {
    const QString text = n.value.empty() ? QString::fromStdString(n.name) : QStringLiteral("%1 = %2").arg(QString::fromStdString(n.name), QString::fromStdString(n.value));
    auto* it = parent ? new QTreeWidgetItem(parent, {text}) : new QTreeWidgetItem(tree_, {text});
    if (!n.children.empty()) {
      QFont f = it->font(0);
      f.setItalic(true);
      it->setFont(0, f);
    }
    for (const mats::ts::FieldNode& c : n.children) add(it, c);
  };
  if (root.name.empty() && !root.children.empty())
    for (const mats::ts::FieldNode& c : root.children) add(nullptr, c);
  else
    add(nullptr, root);
  tree_->expandAll();
}

// ================================================================================================ TR 101 290

Etr290OccurrenceModel::Etr290OccurrenceModel(QObject* parent) : QAbstractTableModel(parent) {}

void Etr290OccurrenceModel::setAnalyzer(std::shared_ptr<mats::ts::TsAnalyzer> analyzer) {
  beginResetModel();
  analyzer_ = std::move(analyzer);
  total_ = 0;
  rows_ = 0;
  filtered_.clear();
  scanned_ = 0;
  cache_.clear();
  endResetModel();
  refresh();
}

void Etr290OccurrenceModel::setCheckFilter(int check) {
  if (check == check_) return;
  beginResetModel();
  check_ = check;
  filtered_.clear();
  scanned_ = 0;
  rows_ = 0;
  cache_.clear();
  endResetModel();
  refresh();
}

void Etr290OccurrenceModel::startScan() {
  // incremental scan of the occurrences of one check (bounded per call)
  if (!analyzer_ || check_ < 0) return;
  const size_t chunk = 20000;
  size_t budget = 200000;
  while (scanned_ < total_ && budget > 0) {
    const std::vector<mats::ts::Etr290Occurrence> occ = analyzer_->etr290Occurrences(scanned_, chunk);
    if (occ.empty()) break;
    for (size_t i = 0; i < occ.size(); ++i)
      if (int(occ[i].check) == check_) filtered_.push_back(uint32_t(scanned_ + i));
    scanned_ += occ.size();
    budget -= std::min(budget, occ.size());
  }
}

void Etr290OccurrenceModel::refresh() {
  if (!analyzer_) return;
  const size_t n = analyzer_->etr290OccurrenceCount();
  total_ = n;
  int newRows = 0;
  if (check_ < 0) {
    newRows = int(std::min<size_t>(n, size_t(INT_MAX)));
  } else {
    startScan();
    newRows = int(filtered_.size());
  }
  if (newRows > rows_) {
    beginInsertRows(QModelIndex(), rows_, newRows - 1);
    rows_ = newRows;
    endInsertRows();
  } else if (newRows < rows_) {
    beginResetModel();
    rows_ = newRows;
    cache_.clear();
    endResetModel();
  }
}

int Etr290OccurrenceModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : rows_; }
int Etr290OccurrenceModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : ColCount; }

size_t Etr290OccurrenceModel::occurrenceIndex(int r) const { return check_ < 0 ? size_t(r) : size_t(filtered_[size_t(r)]); }

const Etr290OccurrenceModel::Row* Etr290OccurrenceModel::row(int r) const {
  auto it = cache_.find(r);
  if (it != cache_.end()) return &it.value();
  if (!analyzer_ || r < 0 || r >= rows_) return nullptr;
  if (cache_.size() > 4096) cache_.clear();
  const int first = (r / 128) * 128;
  const int last = std::min(rows_, first + 128);
  if (check_ < 0) {
    const std::vector<mats::ts::Etr290Occurrence> occ = analyzer_->etr290Occurrences(size_t(first), size_t(last - first));
    for (size_t i = 0; i < occ.size(); ++i) {
      Row rw;
      rw.offset = occ[i].byteOffset;
      rw.packet = occ[i].packetIndex;
      rw.priority = occ[i].priority;
      rw.pid = occ[i].pid;
      rw.code = QLatin1String(occ[i].code());
      rw.message = QString::fromStdString(occ[i].message);
      rw.streamSec = occ[i].streamTimeNs == mats::kInvalidTimestamp ? -1.0 : double(occ[i].streamTimeNs) / 1e9;
      cache_.insert(first + int(i), rw);
    }
  } else {
    for (int k = first; k < last; ++k) {
      const std::vector<mats::ts::Etr290Occurrence> occ = analyzer_->etr290Occurrences(occurrenceIndex(k), 1);
      if (occ.empty()) continue;
      Row rw;
      rw.offset = occ[0].byteOffset;
      rw.packet = occ[0].packetIndex;
      rw.priority = occ[0].priority;
      rw.pid = occ[0].pid;
      rw.code = QLatin1String(occ[0].code());
      rw.message = QString::fromStdString(occ[0].message);
      rw.streamSec = occ[0].streamTimeNs == mats::kInvalidTimestamp ? -1.0 : double(occ[0].streamTimeNs) / 1e9;
      cache_.insert(k, rw);
    }
  }
  it = cache_.find(r);
  return it != cache_.end() ? &it.value() : nullptr;
}

int64_t Etr290OccurrenceModel::offsetAt(int r) const {
  const Row* rw = row(r);
  return rw ? rw->offset : -1;
}

QVariant Etr290OccurrenceModel::data(const QModelIndex& idx, int role) const {
  if (!idx.isValid()) return QVariant();
  const Row* rw = row(idx.row());
  if (!rw) return QVariant();
  if (role == Qt::DisplayRole) {
    if (idx.column() == ColOffset) return rw->offset >= 0 ? QStringLiteral("0x%1").arg(qulonglong(rw->offset), 8, 16, QLatin1Char('0')) : QStringLiteral("-");
    return rw->message;
  }
  if (role == Qt::DecorationRole && idx.column() == ColMessage) return dotIcon(priorityColor(rw->priority));
  if (role == Qt::FontRole && idx.column() == ColOffset) return QFontDatabase::systemFont(QFontDatabase::FixedFont);
  if (role == Qt::ToolTipRole)
    return QStringLiteral("%1 (priority %2)\nPID %3, packet %4, stream time %5 s\n%6")
        .arg(rw->code)
        .arg(rw->priority)
        .arg(rw->pid >= 0 ? hexPid(rw->pid) : QStringLiteral("-"))
        .arg(qlonglong(rw->packet))
        .arg(rw->streamSec, 0, 'f', 3)
        .arg(rw->message);
  return QVariant();
}

QVariant Etr290OccurrenceModel::headerData(int section, Qt::Orientation o, int role) const {
  if (o != Qt::Horizontal || role != Qt::DisplayRole) return QVariant();
  return section == ColOffset ? tr("Offset") : tr("Message");
}

Tr101290Panel::Tr101290Panel(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  auto* split = new QSplitter(Qt::Horizontal, this);
  tree_ = new QTreeWidget(split);
  tree_->setColumnCount(2);
  tree_->setHeaderLabels({tr("Check"), tr("Count")});
  tree_->setUniformRowHeights(true);
  tree_->header()->setStretchLastSection(false);
  tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  tree_->setMinimumWidth(150);
  auto* right = new QWidget(split);
  auto* rv = new QVBoxLayout(right);
  rv->setContentsMargins(0, 0, 0, 0);
  rv->setSpacing(2);
  info_ = new QLabel(right);
  info_->setObjectName(QStringLiteral("statusLabel"));
  info_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  rv->addWidget(info_);
  occ_ = new Etr290OccurrenceModel(this);
  list_ = new QTableView(right);
  list_->setModel(occ_);
  list_->setSelectionBehavior(QAbstractItemView::SelectRows);
  list_->setSelectionMode(QAbstractItemView::SingleSelection);
  list_->setShowGrid(false);
  list_->setWordWrap(false);
  list_->verticalHeader()->setVisible(false);
  list_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  list_->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 2);
  list_->horizontalHeader()->setSectionResizeMode(Etr290OccurrenceModel::ColOffset, QHeaderView::ResizeToContents);
  list_->horizontalHeader()->setSectionResizeMode(Etr290OccurrenceModel::ColMessage, QHeaderView::Stretch);
  rv->addWidget(list_, 1);
  split->addWidget(tree_);
  split->addWidget(right);
  split->setStretchFactor(0, 0);
  split->setStretchFactor(1, 1);
  split->setSizes({240, 520});
  split->setChildrenCollapsible(false);
  right->setMinimumWidth(160);
  v->addWidget(split);
  buildTree();
  connect(list_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
    const int64_t off = occ_->offsetAt(idx.row());
    if (off >= 0) Q_EMIT jumpToOffset(off);
  });
  connect(tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* it, int col) {
    if (updating_ || col != 0 || !it->data(0, kRoleCheck).isValid()) return;
    if (analyzer_) analyzer_->setEtr290CheckEnabled(mats::ts::Etr290Check(it->data(0, kRoleCheck).toInt()), it->checkState(0) == Qt::Checked);
  });
  connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur, QTreeWidgetItem*) {
    occ_->setCheckFilter(cur && cur->data(0, kRoleCheck).isValid() ? cur->data(0, kRoleCheck).toInt() : -1);
    updateCounts();
  });
  connect(model_, &AnalyzerModel::etr290Changed, this, [this](const QString&) { updateCounts(); });
  connect(model_, &AnalyzerModel::cleared, this, [this]() { updateCounts(); });
  updateCounts();
}

void Tr101290Panel::buildTree() {
  updating_ = true;
  tree_->clear();
  static const char* names[3] = {QT_TR_NOOP("First priority"), QT_TR_NOOP("Second priority"), QT_TR_NOOP("Third priority")};
  QTreeWidgetItem* groups[3];
  for (int p = 0; p < 3; ++p) {
    groups[p] = new QTreeWidgetItem(tree_, {tr(names[p]), QStringLiteral("0")});
    groups[p]->setFlags(groups[p]->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
    QFont f = groups[p]->font(0);
    f.setBold(true);
    f.setItalic(true);
    groups[p]->setFont(0, f);
    groups[p]->setForeground(0, priorityColor(p + 1));
  }
  for (int c = 0; c < mats::ts::kEtr290CheckCount; ++c) {
    const mats::ts::Etr290Check chk = mats::ts::Etr290Check(c);
    const int prio = qBound(1, mats::ts::etr290CheckPriority(chk), 3);
    QString label = QString::fromLatin1(mats::ts::etr290CheckCode(chk)).replace(QLatin1Char('_'), QLatin1Char(' '));
    auto* it = new QTreeWidgetItem(groups[prio - 1], {label, QStringLiteral("0")});
    it->setData(0, kRoleCheck, c);
    it->setToolTip(0, QString::fromLatin1(mats::ts::etr290CheckDescription(chk)));
    it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
    it->setCheckState(0, Qt::Checked);
    if (!mats::ts::etr290CheckImplemented(chk)) {
      it->setFlags(it->flags() & ~Qt::ItemIsEnabled);
      it->setToolTip(0, tr("not implemented by the analyser: %1").arg(it->toolTip(0)));
    }
  }
  tree_->expandAll();
  updating_ = false;
}

void Tr101290Panel::setAnalyzer(std::shared_ptr<mats::ts::TsAnalyzer> analyzer) {
  analyzer_ = std::move(analyzer);
  occ_->setAnalyzer(analyzer_);
  // re-apply the user's check selection to the new analysis
  if (analyzer_) {
    for (int g = 0; g < tree_->topLevelItemCount(); ++g)
      for (int i = 0; i < tree_->topLevelItem(g)->childCount(); ++i) {
        QTreeWidgetItem* it = tree_->topLevelItem(g)->child(i);
        if (it->checkState(0) == Qt::Unchecked) analyzer_->setEtr290CheckEnabled(mats::ts::Etr290Check(it->data(0, kRoleCheck).toInt()), false);
      }
  }
  updateCounts();
}

void Tr101290Panel::refresh() {
  occ_->refresh();
  updateCounts();
}

void Tr101290Panel::updateCounts() {
  updating_ = true;
  const ThemeManager& tm = ThemeManager::instance();
  const QHash<QString, Etr290State>& st = model_->etr290();
  for (int g = 0; g < tree_->topLevelItemCount(); ++g) {
    QTreeWidgetItem* grp = tree_->topLevelItem(g);
    qint64 sum = 0;
    for (int i = 0; i < grp->childCount(); ++i) {
      QTreeWidgetItem* it = grp->child(i);
      const QString code = QLatin1String(mats::ts::etr290CheckCode(mats::ts::Etr290Check(it->data(0, kRoleCheck).toInt())));
      const auto s = st.find(code);
      const int count = s != st.end() ? s->count : 0;
      sum += count;
      it->setText(1, QString::number(count));
      const QColor fg = count > 0 ? tm.error() : tm.foreground();
      it->setForeground(0, (it->flags() & Qt::ItemIsEnabled) ? fg : tm.mutedForeground());
      it->setForeground(1, fg);
    }
    grp->setText(1, QString::number(sum));
    grp->setForeground(1, sum > 0 ? priorityColor(g + 1) : tm.foreground());
  }
  updating_ = false;
  if (!analyzer_)
    info_->setText(tr("No analysis - open a file or start a live input"));
  else
    info_->setText(tr("%1 occurrences%2 (double click jumps to the offset)")
                       .arg(qulonglong(occ_->total()))
                       .arg(occ_->rowCount() != int(occ_->total()) ? tr(", %1 shown").arg(occ_->rowCount()) : QString()));
}

// ================================================================================================ hex / epg / comments

SyntaxHexPanel::SyntaxHexPanel(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  title_ = new QLabel(this);
  title_->setObjectName(QStringLiteral("statusLabel"));
  v->addWidget(title_);
  hex_ = new HexViewWidget(this);
  v->addWidget(hex_, 1);
  clear(tr("Select an item in the syntax list"));
}

void SyntaxHexPanel::showBytes(const QString& title, const std::vector<uint8_t>& raw, int64_t baseOffset) {
  hex_->setData(QByteArray(reinterpret_cast<const char*>(raw.data()), int(raw.size())));
  hex_->setBaseOffset(baseOffset >= 0 ? baseOffset : 0);
  hex_->clearHighlights();
  if (raw.size() >= 4 && raw[0] == 0x47) hex_->addHighlight(0, 4, ThemeManager::instance().seriesColor(0), tr("TS header"));
  title_->setText(tr("%1 - %2 bytes%3").arg(title).arg(raw.size()).arg(baseOffset >= 0 ? tr(" at 0x%1").arg(qulonglong(baseOffset), 8, 16, QLatin1Char('0')) : QString()));
}

void SyntaxHexPanel::clear(const QString& message) {
  hex_->setData(QByteArray());
  title_->setText(message);
}

SyntaxEpgPanel::SyntaxEpgPanel(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  table_ = new TableWidgetBase({tr("Service"), tr("Start (local)"), tr("Duration"), tr("Table"), tr("Event"), tr("Title"), tr("Genre")}, this);
  v->addWidget(table_);
  connect(model_, &AnalyzerModel::epgChanged, this, &SyntaxEpgPanel::rebuild);
  connect(model_, &AnalyzerModel::cleared, this, &SyntaxEpgPanel::rebuild);
  rebuild();
}

int SyntaxEpgPanel::rowCount() const { return table_->rowCount(); }

void SyntaxEpgPanel::rebuild() {
  table_->setUpdatesEnabled(false);
  table_->removeAllRows();
  int n = 0;
  for (const EpgEvent& e : model_->epg()) {
    if (++n > 5000) break;
    const int d = e.durationSec;
    table_->appendRow({model_->serviceName(e.serviceId), e.start.isValid() ? e.start.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")) : QString(),
                       QStringLiteral("%1:%2").arg(d / 3600, 2, 10, QLatin1Char('0')).arg((d / 60) % 60, 2, 10, QLatin1Char('0')),
                       e.presentFollowing ? (e.following ? tr("p/f next") : tr("p/f now")) : QStringLiteral("0x%1").arg(e.tableId, 2, 16, QLatin1Char('0')),
                       QString::number(e.eventId), e.title, e.genre});
  }
  table_->setUpdatesEnabled(true);
}

CommentsPanel::CommentsPanel(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  label_ = new QLabel(tr("Notes for the current source (saved automatically)"), this);
  label_->setObjectName(QStringLiteral("statusLabel"));
  v->addWidget(label_);
  edit_ = new QPlainTextEdit(this);
  edit_->setPlaceholderText(tr("Comments, findings, ticket numbers..."));
  v->addWidget(edit_, 1);
  connect(edit_, &QPlainTextEdit::textChanged, this, &CommentsPanel::save);
}

void CommentsPanel::save() {
  if (source_.isEmpty()) return;
  QSettings s;
  s.setValue(QStringLiteral("streamAnalyzer/comments/") + QString::fromLatin1(source_.toUtf8().toBase64(QByteArray::Base64UrlEncoding)), edit_->toPlainText());
}

void CommentsPanel::setSource(const QString& source) {
  source_.clear();
  QSettings s;
  const QString text = source.isEmpty() ? QString() : s.value(QStringLiteral("streamAnalyzer/comments/") + QString::fromLatin1(source.toUtf8().toBase64(QByteArray::Base64UrlEncoding))).toString();
  edit_->setPlainText(text);
  source_ = source;
  label_->setText(source.isEmpty() ? tr("No source") : tr("Notes for %1 (saved automatically)").arg(source));
}

}  // namespace mats::gui::sa
