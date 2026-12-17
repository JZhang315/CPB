#include "widgets/JsonTreeView.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QMenu>
#include <QSortFilterProxyModel>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include "app/Icons.h"
#include "widgets/JsonTreeModel.h"

namespace mats::gui {

JsonTreeView::JsonTreeView(QWidget* parent) : QWidget(parent) {
  model_ = new JsonTreeModel(this);
  proxy_ = new QSortFilterProxyModel(this);
  proxy_->setSourceModel(model_);
  proxy_->setRecursiveFilteringEnabled(true);
  proxy_->setFilterCaseSensitivity(Qt::CaseInsensitive);
  proxy_->setFilterKeyColumn(-1);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(2);

  toolbar_ = new QWidget(this);
  auto* tb = new QHBoxLayout(toolbar_);
  tb->setContentsMargins(0, 0, 0, 0);
  tb->setSpacing(2);
  filter_ = new QLineEdit(toolbar_);
  filter_->setPlaceholderText(tr("Filter..."));
  filter_->setClearButtonEnabled(true);
  tb->addWidget(filter_, 1);
  auto* expand = new QToolButton(toolbar_);
  expand->setIcon(Icons::icon(QStringLiteral("expand")));
  expand->setToolTip(tr("Expand all"));
  expand->setAutoRaise(true);
  tb->addWidget(expand);
  auto* collapse = new QToolButton(toolbar_);
  collapse->setIcon(Icons::icon(QStringLiteral("collapse")));
  collapse->setToolTip(tr("Collapse all"));
  collapse->setAutoRaise(true);
  tb->addWidget(collapse);
  auto* copy = new QToolButton(toolbar_);
  copy->setIcon(Icons::icon(QStringLiteral("copy")));
  copy->setToolTip(tr("Copy selection as JSON"));
  copy->setAutoRaise(true);
  tb->addWidget(copy);
  layout->addWidget(toolbar_);

  tree_ = new QTreeView(this);
  tree_->setModel(proxy_);
  tree_->setAlternatingRowColors(true);
  tree_->setUniformRowHeights(true);
  tree_->setContextMenuPolicy(Qt::CustomContextMenu);
  tree_->header()->setStretchLastSection(false);
  tree_->header()->setSectionResizeMode(JsonTreeModel::ColName, QHeaderView::Interactive);
  tree_->header()->setSectionResizeMode(JsonTreeModel::ColValue, QHeaderView::Stretch);
  tree_->header()->setSectionResizeMode(JsonTreeModel::ColType, QHeaderView::ResizeToContents);
  tree_->setColumnWidth(JsonTreeModel::ColName, 180);
  tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
  layout->addWidget(tree_, 1);

  connect(filter_, &QLineEdit::textChanged, this, &JsonTreeView::setFilterText);
  connect(expand, &QToolButton::clicked, this, &JsonTreeView::expandAll);
  connect(collapse, &QToolButton::clicked, this, &JsonTreeView::collapseAll);
  connect(copy, &QToolButton::clicked, this, &JsonTreeView::copyAsJson);
  connect(tree_, &QTreeView::customContextMenuRequested, this, &JsonTreeView::showContextMenu);
  connect(tree_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex& cur, const QModelIndex&) {
    const QModelIndex src = sourceIndex(cur);
    const mats::Json* j = model_->jsonAt(src);
    Q_EMIT currentChanged(model_->pathAt(src), j ? *j : mats::Json());
  });
}

void JsonTreeView::setJson(const mats::Json& json) {
  model_->setJson(json);
  if (autoExpandDepth_ > 0) tree_->expandToDepth(autoExpandDepth_ - 1);
}

const mats::Json& JsonTreeView::json() const { return model_->json(); }

void JsonTreeView::clear() { model_->clear(); }

void JsonTreeView::setFilterText(const QString& text) {
  proxy_->setFilterFixedString(text);
  if (!text.isEmpty()) tree_->expandAll();
}

void JsonTreeView::setToolbarVisible(bool visible) { toolbar_->setVisible(visible); }

void JsonTreeView::expandAll() { tree_->expandAll(); }

void JsonTreeView::collapseAll() { tree_->collapseAll(); }

QModelIndex JsonTreeView::sourceIndex(const QModelIndex& proxyIndex) const { return proxy_->mapToSource(proxyIndex); }

const mats::Json* JsonTreeView::currentJson() const {
  const QModelIndex cur = tree_->currentIndex();
  if (!cur.isValid()) return &model_->json();
  return model_->jsonAt(sourceIndex(cur));
}

void JsonTreeView::copyValue() {
  if (const mats::Json* j = currentJson()) QApplication::clipboard()->setText(JsonTreeModel::valueToString(*j));
}

void JsonTreeView::copyName() { QApplication::clipboard()->setText(model_->nameAt(sourceIndex(tree_->currentIndex()))); }

void JsonTreeView::copyPath() { QApplication::clipboard()->setText(model_->pathAt(sourceIndex(tree_->currentIndex()))); }

void JsonTreeView::copyAsJson() {
  if (const mats::Json* j = currentJson()) QApplication::clipboard()->setText(QString::fromStdString(j->dump(2)));
}

void JsonTreeView::showContextMenu(const QPoint& pos) {
  QMenu menu(this);
  menu.addAction(tr("Copy value"), this, &JsonTreeView::copyValue);
  menu.addAction(tr("Copy name"), this, &JsonTreeView::copyName);
  menu.addAction(tr("Copy path"), this, &JsonTreeView::copyPath);
  menu.addAction(Icons::icon(QStringLiteral("copy")), tr("Copy as JSON"), this, &JsonTreeView::copyAsJson);
  menu.addSeparator();
  menu.addAction(Icons::icon(QStringLiteral("expand")), tr("Expand all"), this, &JsonTreeView::expandAll);
  menu.addAction(Icons::icon(QStringLiteral("collapse")), tr("Collapse all"), this, &JsonTreeView::collapseAll);
  menu.exec(tree_->viewport()->mapToGlobal(pos));
}

}  // namespace mats::gui
