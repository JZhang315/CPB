// QAbstractItemModel over a mats::Json document. Columns: Name | Value | Type. Children are created lazily.
#pragma once
#include <QAbstractItemModel>
#include <QString>
#include <memory>
#include <vector>

#include "mats/core/Json.h"

namespace mats::gui {

class JsonTreeModel : public QAbstractItemModel {
  Q_OBJECT
 public:
  enum Column { ColName = 0, ColValue = 1, ColType = 2, ColumnCount = 3 };
  enum Roles { JsonPathRole = Qt::UserRole + 1, RawValueRole };

  explicit JsonTreeModel(QObject* parent = nullptr);
  ~JsonTreeModel() override;

  void setJson(const mats::Json& json);
  const mats::Json& json() const { return root_; }
  void clear();

  // Access helpers
  const mats::Json* jsonAt(const QModelIndex& index) const;   // nullptr for invalid
  QString pathAt(const QModelIndex& index) const;              // "streams[1].codec"
  QString nameAt(const QModelIndex& index) const;
  static QString valueToString(const mats::Json& j);
  static QString typeName(const mats::Json& j);

  // QAbstractItemModel
  QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
  QModelIndex parent(const QModelIndex& child) const override;
  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
  bool hasChildren(const QModelIndex& parent = QModelIndex()) const override;
  Qt::ItemFlags flags(const QModelIndex& index) const override;

 private:
  struct Node {
    const mats::Json* value = nullptr;
    QString key;        // object key or "[i]"
    Node* parent = nullptr;
    int row = 0;
    bool built = false;
    std::vector<std::unique_ptr<Node>> children;
  };
  Node* nodeFor(const QModelIndex& index) const;
  void buildChildren(Node* n) const;

  mats::Json root_;
  std::unique_ptr<Node> rootNode_;
};

}  // namespace mats::gui
