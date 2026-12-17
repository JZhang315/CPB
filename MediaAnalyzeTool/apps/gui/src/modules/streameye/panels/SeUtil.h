// Shared helpers of the StreamEye panels: name / value / % trees with percentage bars, painted toolbar icons,
// selection helpers.
#pragma once
#include <QColor>
#include <QIcon>
#include <QStyledItemDelegate>
#include <QVector>

#include "modules/streameye/model/StreamEyeModel.h"

class QLabel;
class QTreeWidget;
class QTreeWidgetItem;

namespace mats::gui::se {

// Item data roles used by the StreamEye trees.
enum SeRole {
  kRolePercent = Qt::UserRole + 1,   // double 0..100 (bar column)
  kRoleBarColor,                     // QColor
  kRoleBitOffset,                    // qint64 (-1 none)
  kRoleBitLength,                    // qint64
  kRolePicture,                      // int decode index
  kRoleSection,                      // bool
};

// Paints a horizontal percentage bar (kRolePercent / kRoleBarColor) in the cell.
class PercentBarDelegate : public QStyledItemDelegate {
  Q_OBJECT
 public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
};

// Colour used for section rows (blue in the reference UI), theme aware.
QColor sectionColor();
// Fills a 2 column name / value tree from a TreeNode (children of root become top level items).
// expandDepth: sections up to this depth are expanded.
void fillTree(QTreeWidget* tree, const TreeNode& root, int expandDepth = 1);
QTreeWidgetItem* addTreeNode(QTreeWidgetItem* parent, QTreeWidget* tree, const TreeNode& node, int depth, int expandDepth);
// Name / value / % / bar rows (statistics, stream summary). Columns: 0 name, 1 value, 2 % text, 3 bar (when barColumn = 3)
void fillStatTree(QTreeWidget* tree, const QVector<StatRow>& rows, int percentTextColumn, int barColumn);

// Painted monochrome toolbar icons (theme icon colour): "first", "prev", "play", "pause", "next", "last", "grid", "ctu",
// "tu", "pred", "mv", "qp", "slices", "order", "numbers", "hex", "text", "binary", "find", "goto", "cancel".
QIcon seIcon(const QString& name);
QIcon seIcon(const QString& name, const QColor& color);

// "0x0016083a"
QString hexOffset(qint64 offset, int digits = 8);
// Status style label that never widens its parent (long texts are clipped instead of raising the minimum width).
void makeClippingLabel(QLabel* label);
// Circled ref-index badge used by the bar chart / thumbnails.
void paintRefBadge(QPainter& p, const QPointF& centre, int number, const QColor& color, qreal radius = 7.0);

}  // namespace mats::gui::se
