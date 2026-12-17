// StreamEye "Stream Viewer": list of NAL units / OBUs / start code units (offset, coloured kind bar, syntax structure
// name). Each unit expands lazily to its syntax element tree (name / value); selecting an element highlights its bits
// in the HEX viewer.
#pragma once
#include <QAbstractItemModel>
#include <QHash>
#include <QWidget>
#include <memory>
#include <vector>

#include "modules/streameye/model/StreamEyeModel.h"

class QLabel;
class QTreeView;

namespace mats::gui::se {

class UnitTreeModel : public QAbstractItemModel {
  Q_OBJECT
 public:
  explicit UnitTreeModel(StreamEyeModel* model, QObject* parent = nullptr);
  ~UnitTreeModel() override;

  QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
  QModelIndex parent(const QModelIndex& child) const override;
  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
  bool hasChildren(const QModelIndex& parent = QModelIndex()) const override;
  bool canFetchMore(const QModelIndex& parent) const override;
  void fetchMore(const QModelIndex& parent) override;

  // Unit index of any row (top level or element), -1 when invalid.
  int unitOf(const QModelIndex& index) const;
  // Element node of a child row (nullptr for unit rows).
  const TreeNode* elementOf(const QModelIndex& index) const;
  void reload();

 private:
  struct Node {
    int unit = -1;
    int row = 0;
    const TreeNode* tn = nullptr;
    Node* parent = nullptr;    // nullptr: child of the top level unit row
    std::vector<std::unique_ptr<Node>> kids;
  };
  struct UnitTree {
    TreeNode root;
    std::vector<std::unique_ptr<Node>> top;
    QString error;
  };
  void build(Node* n, const TreeNode& tn, int unit);
  StreamEyeModel* model_;
  QHash<int, std::shared_ptr<UnitTree>> trees_;
};

class StreamViewerPanel : public QWidget {
  Q_OBJECT
 public:
  explicit StreamViewerPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  void selectUnit(int unitIndex, bool expand = false);
  QTreeView* view() const { return view_; }
  UnitTreeModel* unitModel() const { return tree_; }

 private:
  void onCurrentChanged(const QModelIndex& current);
  StreamEyeModel* model_;
  UnitTreeModel* tree_ = nullptr;
  QTreeView* view_ = nullptr;
  QLabel* status_ = nullptr;
  bool syncing_ = false;
};

}  // namespace mats::gui::se
