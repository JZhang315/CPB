#include "widgets/JsonTreeModel.h"

#include <QColor>
#include <QFont>

#include "app/ThemeManager.h"

namespace mats::gui {

JsonTreeModel::JsonTreeModel(QObject* parent) : QAbstractItemModel(parent), rootNode_(new Node) {
  rootNode_->value = &root_;
}

JsonTreeModel::~JsonTreeModel() = default;

void JsonTreeModel::setJson(const mats::Json& json) {
  beginResetModel();
  root_ = json;
  rootNode_.reset(new Node);
  rootNode_->value = &root_;
  endResetModel();
}

void JsonTreeModel::clear() { setJson(mats::Json()); }

JsonTreeModel::Node* JsonTreeModel::nodeFor(const QModelIndex& index) const {
  if (!index.isValid()) return rootNode_.get();
  return static_cast<Node*>(index.internalPointer());
}

void JsonTreeModel::buildChildren(Node* n) const {
  if (n->built) return;
  n->built = true;
  if (!n->value) return;
  if (n->value->isObject()) {
    int row = 0;
    for (const auto& kv : n->value->asObject()) {
      auto c = std::make_unique<Node>();
      c->value = &kv.second;
      c->key = QString::fromStdString(kv.first);
      c->parent = n;
      c->row = row++;
      n->children.push_back(std::move(c));
    }
  } else if (n->value->isArray()) {
    int row = 0;
    for (const auto& item : n->value->asArray()) {
      auto c = std::make_unique<Node>();
      c->value = &item;
      c->key = QStringLiteral("[%1]").arg(row);
      c->parent = n;
      c->row = row++;
      n->children.push_back(std::move(c));
    }
  }
}

const mats::Json* JsonTreeModel::jsonAt(const QModelIndex& index) const {
  Node* n = nodeFor(index);
  return n ? n->value : nullptr;
}

QString JsonTreeModel::nameAt(const QModelIndex& index) const {
  Node* n = nodeFor(index);
  return n ? n->key : QString();
}

QString JsonTreeModel::pathAt(const QModelIndex& index) const {
  Node* n = nodeFor(index);
  QStringList parts;
  while (n && n->parent) {
    parts.prepend(n->key);
    n = n->parent;
  }
  QString path;
  for (const QString& k : parts) {
    if (k.startsWith(QLatin1Char('['))) {
      path += k;
    } else {
      if (!path.isEmpty()) path += QLatin1Char('.');
      path += k;
    }
  }
  return path;
}

QString JsonTreeModel::valueToString(const mats::Json& j) {
  switch (j.type()) {
    case mats::Json::Type::Null: return QStringLiteral("null");
    case mats::Json::Type::Bool: return j.asBool() ? QStringLiteral("true") : QStringLiteral("false");
    case mats::Json::Type::Number: {
      const double d = j.asDouble();
      if (d == double(qint64(d))) return QString::number(qint64(d));
      return QString::number(d, 'g', 10);
    }
    case mats::Json::Type::String: return QString::fromStdString(j.asString());
    case mats::Json::Type::Array: return QStringLiteral("[%1 items]").arg(j.size());
    case mats::Json::Type::Object: return QStringLiteral("{%1 keys}").arg(j.size());
  }
  return QString();
}

QString JsonTreeModel::typeName(const mats::Json& j) {
  switch (j.type()) {
    case mats::Json::Type::Null: return QStringLiteral("null");
    case mats::Json::Type::Bool: return QStringLiteral("bool");
    case mats::Json::Type::Number: return QStringLiteral("number");
    case mats::Json::Type::String: return QStringLiteral("string");
    case mats::Json::Type::Array: return QStringLiteral("array");
    case mats::Json::Type::Object: return QStringLiteral("object");
  }
  return QString();
}

QModelIndex JsonTreeModel::index(int row, int column, const QModelIndex& parent) const {
  if (row < 0 || column < 0 || column >= ColumnCount) return QModelIndex();
  Node* p = nodeFor(parent);
  if (!p) return QModelIndex();
  buildChildren(p);
  if (row >= int(p->children.size())) return QModelIndex();
  return createIndex(row, column, p->children[size_t(row)].get());
}

QModelIndex JsonTreeModel::parent(const QModelIndex& child) const {
  if (!child.isValid()) return QModelIndex();
  Node* n = nodeFor(child);
  if (!n || !n->parent || n->parent == rootNode_.get()) return QModelIndex();
  return createIndex(n->parent->row, 0, n->parent);
}

int JsonTreeModel::rowCount(const QModelIndex& parent) const {
  if (parent.isValid() && parent.column() != 0) return 0;
  Node* p = nodeFor(parent);
  if (!p || !p->value) return 0;
  if (!p->built) return int(p->value->size());  // lazy: size known without building
  return int(p->children.size());
}

int JsonTreeModel::columnCount(const QModelIndex&) const { return ColumnCount; }

bool JsonTreeModel::hasChildren(const QModelIndex& parent) const {
  Node* p = nodeFor(parent);
  return p && p->value && (p->value->isArray() || p->value->isObject()) && p->value->size() > 0;
}

Qt::ItemFlags JsonTreeModel::flags(const QModelIndex& index) const {
  if (!index.isValid()) return Qt::NoItemFlags;
  return Qt::ItemIsEnabled | Qt::ItemIsSelectable;
}

QVariant JsonTreeModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid()) return QVariant();
  Node* n = nodeFor(index);
  if (!n || !n->value) return QVariant();
  const mats::Json& j = *n->value;
  switch (role) {
    case Qt::DisplayRole:
      switch (index.column()) {
        case ColName: return n->key;
        case ColValue: return valueToString(j);
        case ColType: return typeName(j);
        default: return QVariant();
      }
    case Qt::ToolTipRole: {
      if (index.column() == ColValue && (j.isArray() || j.isObject())) {
        QString dump = QString::fromStdString(j.dump(2));
        if (dump.size() > 2000) dump = dump.left(2000) + QStringLiteral("\n...");
        return dump;
      }
      return pathAt(index);
    }
    case Qt::ForegroundRole: {
      if (index.column() != ColValue) return QVariant();
      const ThemeManager& th = ThemeManager::instance();
      switch (j.type()) {
        case mats::Json::Type::Number: return th.isDark() ? QColor(0xf9, 0xa8, 0x5c) : QColor(0xc2, 0x41, 0x0c);
        case mats::Json::Type::String: return th.isDark() ? QColor(0x86, 0xef, 0xac) : QColor(0x15, 0x80, 0x3d);
        case mats::Json::Type::Bool: return th.isDark() ? QColor(0xc4, 0xb5, 0xfd) : QColor(0x6d, 0x28, 0xd9);
        case mats::Json::Type::Null: return th.mutedForeground();
        default: return th.mutedForeground();
      }
    }
    case Qt::FontRole: {
      if (index.column() == ColName && (j.isArray() || j.isObject())) {
        QFont f;
        f.setBold(true);
        return f;
      }
      return QVariant();
    }
    case Qt::TextAlignmentRole:
      if (index.column() == ColValue && j.isNumber()) return int(Qt::AlignRight | Qt::AlignVCenter);
      return QVariant();
    case JsonPathRole: return pathAt(index);
    case RawValueRole: return QString::fromStdString(j.dump());
    default: return QVariant();
  }
}

QVariant JsonTreeModel::headerData(int section, Qt::Orientation orientation, int role) const {
  if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return QVariant();
  switch (section) {
    case ColName: return tr("Name");
    case ColValue: return tr("Value");
    case ColType: return tr("Type");
    default: return QVariant();
  }
}

}  // namespace mats::gui
