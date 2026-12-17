#include "modules/streameye/panels/SeUtil.h"

#include <QApplication>
#include <QFont>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QTreeWidget>

#include "app/ThemeManager.h"

namespace mats::gui::se {

void PercentBarDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
  const QVariant pv = index.data(kRolePercent);
  if (!pv.isValid()) {
    QStyledItemDelegate::paint(painter, option, index);
    return;
  }
  QStyleOptionViewItem opt(option);
  initStyleOption(&opt, index);
  opt.text.clear();
  const QWidget* w = opt.widget;
  QStyle* style = w ? w->style() : QApplication::style();
  style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, w);
  const double pct = qBound(0.0, pv.toDouble(), 100.0);
  QColor c = index.data(kRoleBarColor).value<QColor>();
  if (!c.isValid()) c = ThemeManager::instance().accent();
  const QRect r = opt.rect.adjusted(3, 4, -3, -4);
  const int bw = int(double(r.width()) * pct / 100.0);
  painter->save();
  painter->fillRect(QRect(r.left(), r.top(), qMax(pct > 0 ? 1 : 0, bw), r.height()), c);
  painter->restore();
}

QColor sectionColor() { return ThemeManager::instance().isDark() ? QColor(0x6c, 0xa8, 0xff) : QColor(0x1a, 0x5f, 0xd0); }

QTreeWidgetItem* addTreeNode(QTreeWidgetItem* parent, QTreeWidget* tree, const TreeNode& node, int depth, int expandDepth) {
  auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
  item->setText(0, node.name);
  item->setText(1, node.value);
  item->setToolTip(0, node.name);
  item->setToolTip(1, node.value);
  item->setData(0, kRoleBitOffset, node.bitOffset);
  item->setData(0, kRoleBitLength, node.bitLength);
  item->setData(0, kRoleSection, node.section);
  if (node.section) {
    item->setForeground(0, sectionColor());
    if (!node.children.isEmpty() && node.value.isEmpty()) item->setFirstColumnSpanned(false);
  }
  if (node.derived) {
    QFont f = item->font(0);
    f.setItalic(true);
    item->setFont(0, f);
    item->setFont(1, f);
  }
  for (const TreeNode& c : node.children) addTreeNode(item, tree, c, depth + 1, expandDepth);
  if (!node.children.isEmpty() && depth < expandDepth) item->setExpanded(true);
  return item;
}

void fillTree(QTreeWidget* tree, const TreeNode& root, int expandDepth) {
  tree->setUpdatesEnabled(false);
  tree->clear();
  for (const TreeNode& c : root.children) addTreeNode(nullptr, tree, c, 0, expandDepth);
  tree->setUpdatesEnabled(true);
}

void fillStatTree(QTreeWidget* tree, const QVector<StatRow>& rows, int percentTextColumn, int barColumn) {
  tree->setUpdatesEnabled(false);
  tree->clear();
  QTreeWidgetItem* section = nullptr;
  for (const StatRow& r : rows) {
    QTreeWidgetItem* parent = (r.level > 0 && section) ? section : nullptr;
    if (r.section) parent = nullptr;
    auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
    item->setText(0, r.name);
    item->setText(1, r.value);
    item->setToolTip(0, r.name);
    item->setToolTip(1, r.value);
    if (r.percent >= 0) {
      if (percentTextColumn >= 0) item->setText(percentTextColumn, QString::number(r.percent, 'f', 2));
      if (barColumn >= 0) {
        item->setData(barColumn, kRolePercent, r.percent);
        if (r.color.isValid()) item->setData(barColumn, kRoleBarColor, r.color);
      }
    }
    if (r.section) {
      item->setForeground(0, sectionColor());
      section = item;
      item->setExpanded(true);
    } else if (r.level == 0) {
      section = nullptr;
    }
  }
  tree->expandAll();
  tree->setUpdatesEnabled(true);
}

void makeClippingLabel(QLabel* label) {
  label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  label->setMinimumWidth(16);
}

QString hexOffset(qint64 offset, int digits) {
  return QStringLiteral("0x%1").arg(qMax<qint64>(0, offset), digits, 16, QLatin1Char('0'));
}

void paintRefBadge(QPainter& p, const QPointF& centre, int number, const QColor& color, qreal radius) {
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen(color, 1.4));
  p.setBrush(Qt::NoBrush);
  p.drawEllipse(centre, radius, radius);
  QFont f = p.font();
  f.setPixelSize(int(radius * 1.5));
  f.setBold(true);
  p.setFont(f);
  p.drawText(QRectF(centre.x() - radius, centre.y() - radius, 2 * radius, 2 * radius), Qt::AlignCenter, QString::number(number));
  p.restore();
}

// ------------------------------------------------------------------------------------------------ icons

namespace {

void drawIcon(QPainter& p, const QString& name, const QColor& c) {
  p.setRenderHint(QPainter::Antialiasing, true);
  QPen pen(c, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(pen);
  p.setBrush(Qt::NoBrush);
  auto tri = [&p, &c](qreal x0, qreal x1, bool right) {
    QPainterPath t;
    if (right) {
      t.moveTo(x0, 7);
      t.lineTo(x1, 16);
      t.lineTo(x0, 25);
    } else {
      t.moveTo(x1, 7);
      t.lineTo(x0, 16);
      t.lineTo(x1, 25);
    }
    t.closeSubpath();
    p.fillPath(t, c);
  };
  if (name == QLatin1String("first")) {
    p.drawLine(QPointF(8, 7), QPointF(8, 25));
    tri(10, 24, false);
  } else if (name == QLatin1String("last")) {
    p.drawLine(QPointF(24, 7), QPointF(24, 25));
    tri(8, 22, true);
  } else if (name == QLatin1String("prev")) {
    p.drawLine(QPointF(22, 7), QPointF(22, 25));
    tri(6, 19, false);
  } else if (name == QLatin1String("next")) {
    p.drawLine(QPointF(10, 7), QPointF(10, 25));
    tri(13, 26, true);
  } else if (name == QLatin1String("play")) {
    tri(9, 25, true);
  } else if (name == QLatin1String("pause")) {
    p.fillRect(QRectF(9, 7, 5, 18), c);
    p.fillRect(QRectF(18, 7, 5, 18), c);
  } else if (name == QLatin1String("grid") || name == QLatin1String("ctu")) {
    p.setPen(QPen(c, name == QLatin1String("ctu") ? 2.6 : 1.6));
    p.drawRect(QRectF(5, 5, 22, 22));
    p.drawLine(QPointF(16, 5), QPointF(16, 27));
    p.drawLine(QPointF(5, 16), QPointF(27, 16));
    if (name == QLatin1String("grid")) {
      p.drawLine(QPointF(21.5, 16), QPointF(21.5, 27));
      p.drawLine(QPointF(16, 21.5), QPointF(27, 21.5));
    }
  } else if (name == QLatin1String("tu")) {
    p.setPen(QPen(c, 1.6, Qt::DashLine));
    p.drawRect(QRectF(5, 5, 22, 22));
    p.drawLine(QPointF(16, 5), QPointF(16, 27));
    p.drawLine(QPointF(5, 16), QPointF(27, 16));
  } else if (name == QLatin1String("pred")) {
    p.setPen(QPen(c, 1.4));
    p.fillRect(QRectF(5, 5, 11, 11), QColor(0xe8, 0x2a, 0x2a));
    p.fillRect(QRectF(16, 5, 11, 11), QColor(0x2f, 0x6b, 0xff));
    p.fillRect(QRectF(5, 16, 11, 11), QColor(0x30, 0xc0, 0x40));
    p.fillRect(QRectF(16, 16, 11, 11), QColor(0xa0, 0xa8, 0xb4));
    p.drawRect(QRectF(5, 5, 22, 22));
  } else if (name == QLatin1String("mv")) {
    p.setPen(QPen(QColor(0x30, 0xd0, 0x40), 2.2));
    p.drawLine(QPointF(6, 24), QPointF(22, 10));
    p.drawLine(QPointF(22, 10), QPointF(15, 11));
    p.drawLine(QPointF(22, 10), QPointF(20, 17));
    p.setPen(QPen(QColor(0xe8, 0x30, 0x30), 2.2));
    p.drawLine(QPointF(10, 27), QPointF(27, 22));
  } else if (name == QLatin1String("qp")) {
    QLinearGradient g(4, 0, 28, 0);
    g.setColorAt(0, QColor(0x20, 0x60, 0xff));
    g.setColorAt(0.5, QColor(0x30, 0xd0, 0x40));
    g.setColorAt(1, QColor(0xff, 0x30, 0x20));
    p.fillRect(QRectF(4, 9, 24, 14), g);
    p.setPen(QPen(c, 1.2));
    p.drawRect(QRectF(4, 9, 24, 14));
  } else if (name == QLatin1String("slices")) {
    p.setPen(QPen(c, 1.4));
    p.drawRect(QRectF(5, 5, 22, 22));
    p.setPen(QPen(QColor(0xf0, 0xc0, 0x20), 3.0));
    p.drawLine(QPointF(5, 13), QPointF(27, 13));
    p.drawLine(QPointF(5, 21), QPointF(27, 21));
  } else if (name == QLatin1String("order")) {
    p.drawLine(QPointF(6, 10), QPointF(26, 10));
    p.drawLine(QPointF(26, 10), QPointF(21, 6));
    p.drawLine(QPointF(6, 22), QPointF(26, 22));
    p.drawLine(QPointF(6, 22), QPointF(11, 26));
  } else if (name == QLatin1String("numbers") || name == QLatin1String("hex") || name == QLatin1String("text") || name == QLatin1String("binary")) {
    QFont f;
    f.setPixelSize(name == QLatin1String("binary") ? 14 : 16);
    f.setBold(true);
    p.setFont(f);
    const QString t = name == QLatin1String("numbers") ? QStringLiteral("12") : name == QLatin1String("hex") ? QStringLiteral("FF")
                      : name == QLatin1String("text") ? QStringLiteral("T")
                                                       : QStringLiteral("01");
    p.drawText(QRectF(0, 0, 32, 32), Qt::AlignCenter, t);
  } else if (name == QLatin1String("find")) {
    p.drawEllipse(QPointF(14, 14), 7.5, 7.5);
    p.drawLine(QPointF(19.5, 19.5), QPointF(26, 26));
  } else if (name == QLatin1String("goto")) {
    p.drawLine(QPointF(6, 16), QPointF(24, 16));
    p.drawLine(QPointF(24, 16), QPointF(18, 10));
    p.drawLine(QPointF(24, 16), QPointF(18, 22));
    p.drawLine(QPointF(27, 8), QPointF(27, 24));
  } else if (name == QLatin1String("cancel")) {
    p.drawLine(QPointF(9, 9), QPointF(23, 23));
    p.drawLine(QPointF(23, 9), QPointF(9, 23));
  }
}

}  // namespace

QIcon seIcon(const QString& name, const QColor& color) {
  static QHash<QString, QIcon> cache;
  const QString key = name + QLatin1Char('/') + color.name(QColor::HexArgb);
  auto it = cache.constFind(key);
  if (it != cache.constEnd()) return it.value();
  QIcon icon;
  for (int sz : {16, 24, 32, 48}) {
    QPixmap pm(sz, sz);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.scale(sz / 32.0, sz / 32.0);
    drawIcon(p, name, color);
    p.end();
    icon.addPixmap(pm);
    QPixmap dis(sz, sz);
    dis.fill(Qt::transparent);
    QPainter pd(&dis);
    pd.scale(sz / 32.0, sz / 32.0);
    QColor dc = color;
    dc.setAlpha(90);
    drawIcon(pd, name, dc);
    pd.end();
    icon.addPixmap(dis, QIcon::Disabled);
  }
  cache.insert(key, icon);
  return icon;
}

QIcon seIcon(const QString& name) { return seIcon(name, ThemeManager::instance().iconColor()); }

}  // namespace mats::gui::se
