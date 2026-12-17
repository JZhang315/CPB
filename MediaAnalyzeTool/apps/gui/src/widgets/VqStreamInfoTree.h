// Name / value / % tree used by the Video Quality Estimator (Stream A / Stream B panels) and the Stream Compare
// module (Stream panel): coloured section rows ("frames", "bit allocation", "qp"...), value rows and an optional
// horizontal share bar drawn in the third column (fraction 0..1 + colour).
#pragma once
#include <QColor>
#include <QTreeWidget>

namespace mats::gui {

class VqStreamInfoTree : public QTreeWidget {
  Q_OBJECT
 public:
  static constexpr int kFractionRole = Qt::UserRole + 101;  // double 0..1 (column 2), < 0 = no bar
  static constexpr int kBarColorRole = Qt::UserRole + 102;  // QColor of the bar
  static constexpr int kCellColorRole = Qt::UserRole + 103; // optional QColor tint of the value cell

  explicit VqStreamInfoTree(QWidget* parent = nullptr);

  void clearInfo();
  // Section header row (accent coloured, spans the row). parent = nullptr -> top level.
  QTreeWidgetItem* addSection(const QString& title, QTreeWidgetItem* parent = nullptr);
  // Value row; fraction >= 0 draws a share bar in column 2 with `barColor` (default: accent).
  QTreeWidgetItem* addRow(QTreeWidgetItem* parent, const QString& name, const QString& value, double fraction = -1.0,
                          const QColor& barColor = QColor());
  // Tints the value cell (e.g. metric colour scales).
  static void setValueTint(QTreeWidgetItem* item, const QColor& color);
  // Text shown (grey, centred) while the tree is empty.
  void setPlaceholderText(const QString& text);
  // Copies "name<TAB>value" lines of the whole tree (context menu).
  QString toText() const;

 protected:
  void paintEvent(QPaintEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;
  void contextMenuEvent(QContextMenuEvent* e) override;

 private:
  QString placeholder_;
};

}  // namespace mats::gui
