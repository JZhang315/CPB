#include "modules/streameye/panels/SeStreamViewer.h"

#include <QFont>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QTreeView>
#include <QVBoxLayout>

#include "modules/streameye/panels/SeUtil.h"

namespace mats::gui::se {

namespace {
QColor unitColor(const StreamEyeModel* m, const SyntaxUnitEntry& u) {
  if (u.header) return QColor(0x8a, 0x5c, 0xf0);
  if (u.vcl) {
    const PictureEntry* p = m->picture(u.picture);
    return p ? pictureTypeColor(p->type) : QColor(0x3c, 0xc0, 0x4a);
  }
  if (u.name.contains(QLatin1String("sei"), Qt::CaseInsensitive)) return QColor(0xe0, 0x90, 0x30);
  return QColor(0x9c, 0xa3, 0xaf);
}

QPixmap barPixmap(const QColor& c) {
  static QHash<QRgb, QPixmap> cache;
  auto it = cache.constFind(c.rgb());
  if (it != cache.constEnd()) return it.value();
  QPixmap pm(6, 16);
  pm.fill(c);
  cache.insert(c.rgb(), pm);
  return pm;
}
}  // namespace

// ================================================================================================= item model

UnitTreeModel::UnitTreeModel(StreamEyeModel* model, QObject* parent) : QAbstractItemModel(parent), model_(model) {
  connect(model_, &StreamEyeModel::unitsChanged, this, &UnitTreeModel::reload);
  connect(model_, &StreamEyeModel::cleared, this, &UnitTreeModel::reload);
}

UnitTreeModel::~UnitTreeModel() = default;

void UnitTreeModel::reload() {
  beginResetModel();
  trees_.clear();
  endResetModel();
}

void UnitTreeModel::build(Node* n, const TreeNode& tn, int unit) {
  n->kids.reserve(size_t(tn.children.size()));
  for (int i = 0; i < tn.children.size(); ++i) {
    auto k = std::make_unique<Node>();
    k->unit = unit;
    k->row = i;
    k->tn = &tn.children[i];
    k->parent = n;
    build(k.get(), tn.children[i], unit);
    n->kids.push_back(std::move(k));
  }
}

QModelIndex UnitTreeModel::index(int row, int column, const QModelIndex& parent) const {
  if (row < 0 || column < 0 || column >= 3) return QModelIndex();
  if (!parent.isValid()) {
    if (row >= model_->units().size()) return QModelIndex();
    return createIndex(row, column, nullptr);
  }
  auto* pn = static_cast<Node*>(parent.internalPointer());
  if (!pn) {
    auto it = trees_.constFind(parent.row());
    if (it == trees_.constEnd() || row >= int(it.value()->top.size())) return QModelIndex();
    return createIndex(row, column, it.value()->top[size_t(row)].get());
  }
  if (row >= int(pn->kids.size())) return QModelIndex();
  return createIndex(row, column, pn->kids[size_t(row)].get());
}

QModelIndex UnitTreeModel::parent(const QModelIndex& child) const {
  if (!child.isValid()) return QModelIndex();
  auto* n = static_cast<Node*>(child.internalPointer());
  if (!n) return QModelIndex();
  if (!n->parent) return createIndex(n->unit, 0, nullptr);
  return createIndex(n->parent->row, 0, n->parent);
}

int UnitTreeModel::rowCount(const QModelIndex& parent) const {
  if (!parent.isValid()) return int(model_->units().size());
  if (parent.column() != 0) return 0;
  auto* n = static_cast<Node*>(parent.internalPointer());
  if (!n) {
    auto it = trees_.constFind(parent.row());
    return it == trees_.constEnd() ? 0 : int(it.value()->top.size());
  }
  return int(n->kids.size());
}

int UnitTreeModel::columnCount(const QModelIndex&) const { return 3; }

bool UnitTreeModel::hasChildren(const QModelIndex& parent) const {
  if (!parent.isValid()) return !model_->units().isEmpty();
  if (parent.column() != 0) return false;
  auto* n = static_cast<Node*>(parent.internalPointer());
  if (!n) {
    auto it = trees_.constFind(parent.row());
    return it == trees_.constEnd() || !it.value()->top.empty();
  }
  return !n->kids.empty();
}

bool UnitTreeModel::canFetchMore(const QModelIndex& parent) const {
  return parent.isValid() && parent.internalPointer() == nullptr && !trees_.contains(parent.row());
}

void UnitTreeModel::fetchMore(const QModelIndex& parent) {
  if (!canFetchMore(parent)) return;
  const int unit = parent.row();
  auto t = std::make_shared<UnitTree>();
  QString err;
  if (!model_->syntaxTree(unit, &t->root, &err)) {
    t->root = TreeNode();
    t->root.children.append(TreeNode(tr("not available"), err));
  }
  const int count = int(t->root.children.size());
  for (int i = 0; i < count; ++i) {
    auto k = std::make_unique<Node>();
    k->unit = unit;
    k->row = i;
    k->tn = &t->root.children[i];
    build(k.get(), t->root.children[i], unit);
    t->top.push_back(std::move(k));
  }
  if (count > 0) beginInsertRows(parent, 0, count - 1);
  trees_.insert(unit, t);
  if (count > 0) endInsertRows();
}

int UnitTreeModel::unitOf(const QModelIndex& index) const {
  if (!index.isValid()) return -1;
  auto* n = static_cast<Node*>(index.internalPointer());
  return n ? n->unit : index.row();
}

const TreeNode* UnitTreeModel::elementOf(const QModelIndex& index) const {
  if (!index.isValid()) return nullptr;
  auto* n = static_cast<Node*>(index.internalPointer());
  return n ? n->tn : nullptr;
}

QVariant UnitTreeModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid()) return QVariant();
  auto* n = static_cast<Node*>(index.internalPointer());
  if (!n) {
    const QVector<SyntaxUnitEntry>& units = model_->units();
    if (index.row() >= units.size()) return QVariant();
    const SyntaxUnitEntry& u = units[index.row()];
    if (role == Qt::DisplayRole) {
      if (index.column() == 0) return hexOffset(u.offset);
      if (index.column() == 1) return u.name;
      if (index.column() == 2) return QStringLiteral("%1 bytes").arg(u.size);
    } else if (role == Qt::DecorationRole && index.column() == 1) {
      return barPixmap(unitColor(model_, u));
    } else if (role == Qt::ToolTipRole) {
      return QStringLiteral("#%1 %2\noffset %3, %4 bytes\npicture %5, temporal id %6")
          .arg(u.index)
          .arg(u.name, hexOffset(u.offset))
          .arg(u.size)
          .arg(u.picture)
          .arg(u.temporalId);
    } else if (role == Qt::FontRole && u.vcl && index.column() == 1) {
      return QVariant();
    }
    return QVariant();
  }
  const TreeNode* t = n->tn;
  if (!t) return QVariant();
  if (role == Qt::DisplayRole) {
    if (index.column() == 0) return t->bitOffset >= 0 ? QStringLiteral("b%1").arg(t->bitOffset) : QString();
    if (index.column() == 1) return t->name;
    if (index.column() == 2) return t->value;
  } else if (role == Qt::ForegroundRole) {
    if (t->section && index.column() == 1) return sectionColor();
  } else if (role == Qt::FontRole && t->derived) {
    QFont f;
    f.setItalic(true);
    return f;
  } else if (role == Qt::ToolTipRole) {
    if (t->bitOffset >= 0) return QStringLiteral("%1 = %2\nbits %3 .. %4 (%5 bits)").arg(t->name, t->value).arg(t->bitOffset).arg(t->bitOffset + t->bitLength - 1).arg(t->bitLength);
    return QStringLiteral("%1 = %2").arg(t->name, t->value);
  }
  return QVariant();
}

QVariant UnitTreeModel::headerData(int section, Qt::Orientation orientation, int role) const {
  if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return QVariant();
  switch (section) {
    case 0: return tr("offset");
    case 1: return tr("name");
    case 2: return tr("value");
    default: return QVariant();
  }
}

// ================================================================================================= panel

StreamViewerPanel::StreamViewerPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(1);
  tree_ = new UnitTreeModel(model_, this);
  view_ = new QTreeView(this);
  view_->setModel(tree_);
  view_->setUniformRowHeights(true);
  view_->setAlternatingRowColors(true);
  view_->setIndentation(12);
  view_->setSelectionBehavior(QAbstractItemView::SelectRows);
  view_->header()->setStretchLastSection(true);
  view_->setColumnWidth(0, view_->fontMetrics().horizontalAdvance(QStringLiteral("0x00000000")) + 24);
  view_->setColumnWidth(1, 300);
  view_->setIconSize(QSize(6, 16));
  l->addWidget(view_, 1);
  status_ = new QLabel(this);
  makeClippingLabel(status_);
  status_->setContentsMargins(4, 0, 4, 1);
  l->addWidget(status_);
  connect(view_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex& cur) { onCurrentChanged(cur); });
  connect(tree_, &QAbstractItemModel::modelReset, this, [this]() {
    view_->setColumnWidth(0, view_->fontMetrics().horizontalAdvance(QStringLiteral("0x00000000")) + 24);
    status_->setText(tr("%1 syntax units").arg(model_->units().size()));
  });
  connect(model_, &StreamEyeModel::currentPictureChanged, this, [this](int d) {
    if (syncing_ || d < 0) return;
    const int cur = tree_->unitOf(view_->currentIndex());
    if (cur >= 0 && cur < model_->units().size() && model_->units()[cur].picture == d) return;
    int first = model_->firstUnitOfPicture(d);
    // prefer the first VCL unit of the picture
    for (int u = first; u >= 0 && u < model_->units().size() && model_->units()[u].picture == d; ++u)
      if (model_->units()[u].vcl) {
        first = u;
        break;
      }
    if (first >= 0) selectUnit(first);
  });
  connect(model_, &StreamEyeModel::selectedUnitChanged, this, [this](int u) {
    if (!syncing_ && u >= 0 && tree_->unitOf(view_->currentIndex()) != u) selectUnit(u);
  });
}

void StreamViewerPanel::selectUnit(int unitIndex, bool expand) {
  if (unitIndex < 0 || unitIndex >= model_->units().size()) return;
  const QModelIndex idx = tree_->index(unitIndex, 0);
  syncing_ = true;
  view_->setCurrentIndex(idx);
  view_->scrollTo(idx, QAbstractItemView::PositionAtCenter);
  if (expand) view_->expand(idx);
  syncing_ = false;
  onCurrentChanged(idx);
}

void StreamViewerPanel::onCurrentChanged(const QModelIndex& current) {
  const int u = tree_->unitOf(current);
  if (u < 0 || u >= model_->units().size()) return;
  const SyntaxUnitEntry& unit = model_->units()[u];
  const bool wasSyncing = syncing_;
  syncing_ = true;
  model_->setSelectedUnit(u);
  if (const TreeNode* t = tree_->elementOf(current)) {
    if (t->bitOffset >= 0) model_->setHexHighlight(unit.offset, t->bitOffset, qMax<qint64>(1, t->bitLength));
    status_->setText(QStringLiteral("%1 = %2   (bit %3, %4 bits)").arg(t->name, t->value).arg(t->bitOffset).arg(t->bitLength));
  } else {
    model_->setHexHighlight(unit.offset, 0, unit.size * 8);
    status_->setText(QStringLiteral("#%1  %2  @ %3, %4 bytes").arg(u).arg(unit.name, hexOffset(unit.offset)).arg(unit.size));
  }
  if (!wasSyncing && unit.picture >= 0) model_->setCurrentPicture(unit.picture);
  syncing_ = wasSyncing;
}

}  // namespace mats::gui::se
