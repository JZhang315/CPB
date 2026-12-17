#include "widgets/VqStreamInfoTree.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QHeaderView>
#include <QMenu>
#include <QPainter>
#include <QResizeEvent>
#include <QStyledItemDelegate>
#include <functional>

#include "app/ThemeManager.h"

namespace mats::gui {

namespace {

// Draws the share bar of column 2 and the optional value tint of column 1.
class InfoDelegate : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    const QVariant tint = index.data(VqStreamInfoTree::kCellColorRole);
    if (index.column() == 1 && tint.isValid()) {
      QColor c = tint.value<QColor>();
      p->fillRect(option.rect.adjusted(0, 1, 0, -1), c);
    }
    QStyledItemDelegate::paint(p, option, index);
    if (index.column() != 2) return;
    const QVariant fv = index.data(VqStreamInfoTree::kFractionRole);
    if (!fv.isValid()) return;
    const double f = fv.toDouble();
    if (f < 0.0) return;
    QColor c = index.data(VqStreamInfoTree::kBarColorRole).value<QColor>();
    if (!c.isValid()) c = ThemeManager::instance().accent();
    const QRect r = option.rect.adjusted(3, option.rect.height() / 4, -3, -option.rect.height() / 4);
    const int w = qMax(f > 0.0 ? 2 : 0, int(double(r.width()) * qBound(0.0, f, 1.0) + 0.5));
    p->save();
    p->fillRect(QRect(r.left(), r.top(), w, r.height()), c);
    p->restore();
  }
};

}  // namespace

VqStreamInfoTree::VqStreamInfoTree(QWidget* parent) : QTreeWidget(parent) {
  setColumnCount(3);
  setHeaderLabels({tr("name"), tr("value"), tr("%")});
  setRootIsDecorated(true);
  setIndentation(12);
  setUniformRowHeights(true);
  setAlternatingRowColors(false);
  setSelectionMode(QAbstractItemView::SingleSelection);
  setItemDelegate(new InfoDelegate(this));
  header()->setStretchLastSection(false);
  header()->setSectionResizeMode(0, QHeaderView::Interactive);
  header()->setSectionResizeMode(1, QHeaderView::Stretch);
  header()->setSectionResizeMode(2, QHeaderView::Fixed);
  header()->resizeSection(0, 150);
  header()->resizeSection(2, 56);
}

void VqStreamInfoTree::clearInfo() { clear(); }

QTreeWidgetItem* VqStreamInfoTree::addSection(const QString& title, QTreeWidgetItem* parent) {
  auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(this);
  item->setText(0, title);
  QFont f = font();
  f.setBold(true);
  item->setFont(0, f);
  item->setForeground(0, ThemeManager::instance().accent());
  item->setFirstColumnSpanned(true);
  item->setExpanded(true);
  return item;
}

QTreeWidgetItem* VqStreamInfoTree::addRow(QTreeWidgetItem* parent, const QString& name, const QString& value, double fraction,
                                          const QColor& barColor) {
  auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(this);
  item->setText(0, name);
  item->setText(1, value);
  item->setToolTip(1, value);
  if (fraction >= 0.0) {
    item->setData(2, kFractionRole, fraction);
    item->setData(2, kBarColorRole, barColor);
    item->setToolTip(2, QStringLiteral("%1 %").arg(fraction * 100.0, 0, 'f', 2));
  }
  return item;
}

void VqStreamInfoTree::setValueTint(QTreeWidgetItem* item, const QColor& color) {
  if (item) item->setData(1, kCellColorRole, color);
}

void VqStreamInfoTree::setPlaceholderText(const QString& text) {
  placeholder_ = text;
  viewport()->update();
}

QString VqStreamInfoTree::toText() const {
  QString out;
  std::function<void(QTreeWidgetItem*, int)> walk = [&](QTreeWidgetItem* it, int depth) {
    out += QString(depth * 2, QLatin1Char(' ')) + it->text(0);
    if (!it->text(1).isEmpty()) out += QLatin1Char('\t') + it->text(1);
    out += QLatin1Char('\n');
    for (int i = 0; i < it->childCount(); ++i) walk(it->child(i), depth + 1);
  };
  for (int i = 0; i < topLevelItemCount(); ++i) walk(topLevelItem(i), 0);
  return out;
}

void VqStreamInfoTree::paintEvent(QPaintEvent* e) {
  QTreeWidget::paintEvent(e);
  if (topLevelItemCount() > 0 || placeholder_.isEmpty()) return;
  QPainter p(viewport());
  p.setPen(ThemeManager::instance().mutedForeground());
  p.drawText(viewport()->rect().adjusted(8, 8, -8, -8), Qt::AlignCenter | Qt::TextWordWrap, placeholder_);
}

void VqStreamInfoTree::resizeEvent(QResizeEvent* e) {
  QTreeWidget::resizeEvent(e);
  // name ~ half of the space left by the bar column; value stretches
  const int barW = isColumnHidden(2) ? 0 : 48;
  header()->resizeSection(0, qMax(80, (viewport()->width() - barW) * 56 / 100));
  if (barW) header()->resizeSection(2, barW);
}

void VqStreamInfoTree::contextMenuEvent(QContextMenuEvent* e) {
  QMenu menu(this);
  QAction* copyValue = menu.addAction(tr("Copy value"));
  QAction* copyAll = menu.addAction(tr("Copy all"));
  menu.addSeparator();
  QAction* expand = menu.addAction(tr("Expand all"));
  QAction* collapse = menu.addAction(tr("Collapse all"));
  QAction* chosen = menu.exec(e->globalPos());
  if (chosen == copyValue && currentItem())
    QApplication::clipboard()->setText(currentItem()->text(1).isEmpty() ? currentItem()->text(0) : currentItem()->text(1));
  else if (chosen == copyAll)
    QApplication::clipboard()->setText(toText());
  else if (chosen == expand)
    expandAll();
  else if (chosen == collapse)
    collapseAll();
}

}  // namespace mats::gui
