// QTreeView + filter line edit over a JsonTreeModel (recursive filtering), expand/collapse all, copy actions.
#pragma once
#include <QWidget>

#include "mats/core/Json.h"

class QLineEdit;
class QTreeView;
class QSortFilterProxyModel;
class QToolButton;

namespace mats::gui {

class JsonTreeModel;

class JsonTreeView : public QWidget {
  Q_OBJECT
 public:
  explicit JsonTreeView(QWidget* parent = nullptr);

  void setJson(const mats::Json& json);
  const mats::Json& json() const;
  void clear();
  void setFilterText(const QString& text);
  void setAutoExpandDepth(int depth) { autoExpandDepth_ = depth; }
  void setToolbarVisible(bool visible);
  QTreeView* treeView() const { return tree_; }
  JsonTreeModel* model() const { return model_; }

 public slots:
  void expandAll();
  void collapseAll();
  void copyValue();
  void copyName();
  void copyPath();
  void copyAsJson();

 signals:
  // Emitted when the current item changes: dotted path + the value at that path.
  void currentChanged(const QString& path, const mats::Json& value);

 private:
  void showContextMenu(const QPoint& pos);
  QModelIndex sourceIndex(const QModelIndex& proxyIndex) const;
  const mats::Json* currentJson() const;

  JsonTreeModel* model_ = nullptr;
  QSortFilterProxyModel* proxy_ = nullptr;
  QTreeView* tree_ = nullptr;
  QLineEdit* filter_ = nullptr;
  QWidget* toolbar_ = nullptr;
  int autoExpandDepth_ = 1;
};

}  // namespace mats::gui
