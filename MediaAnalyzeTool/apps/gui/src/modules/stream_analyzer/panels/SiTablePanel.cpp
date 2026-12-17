#include "modules/stream_analyzer/panels/SiTablePanel.h"

#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QScrollBar>
#include <QSet>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <functional>

#include "app/Icons.h"
#include "app/ThemeManager.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"
#include "widgets/HexViewWidget.h"

namespace mats::gui::sa {

namespace {
constexpr int kRoleSection = Qt::UserRole;
}

SiTablePanel::SiTablePanel(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  search_ = new QLineEdit(this);
  search_->setPlaceholderText(tr("Search tables / fields..."));
  search_->setClearButtonEnabled(true);
  v->addWidget(search_);
  tree_ = new QTreeWidget(this);
  tree_->setHeaderLabels({tr("Table / field"), tr("Value")});
  tree_->setUniformRowHeights(true);
  tree_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  v->addWidget(tree_, 1);
  connect(model_, &AnalyzerModel::siTablesChanged, this, &SiTablePanel::rebuild);
  connect(model_, &AnalyzerModel::cleared, this, &SiTablePanel::rebuild);
  connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur, QTreeWidgetItem*) {
    if (!cur) return;
    QString title = cur->text(0);
    for (QTreeWidgetItem* p = cur->parent(); p; p = p->parent()) title = p->text(0) + QStringLiteral(" / ") + title;
    Q_EMIT sectionSelected(cur->data(0, kRoleSection).toByteArray(), title);
  });
  connect(search_, &QLineEdit::textChanged, this, [this](const QString& text) {
    // Show items whose label/value contains the text (and their ancestors).
    std::function<bool(QTreeWidgetItem*)> filter = [&](QTreeWidgetItem* it) {
      bool any = false;
      for (int i = 0; i < it->childCount(); ++i) any = filter(it->child(i)) || any;
      const bool self = text.isEmpty() || it->text(0).contains(text, Qt::CaseInsensitive) || it->text(1).contains(text, Qt::CaseInsensitive);
      it->setHidden(!(self || any));
      if (!text.isEmpty() && any) it->setExpanded(true);
      return self || any;
    };
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) filter(tree_->topLevelItem(i));
  });
  rebuild();
}

void SiTablePanel::addNode(QTreeWidgetItem* parent, const SiNode& n) {
  auto* it = parent ? new QTreeWidgetItem(parent, {n.label, n.value}) : new QTreeWidgetItem(tree_, {n.label, n.value});
  it->setData(0, kRoleSection, n.sectionData);
  if (!parent) {
    QFont f = it->font(0);
    f.setBold(true);
    it->setFont(0, f);
    it->setIcon(0, Icons::icon(QStringLiteral("blocks")));
  }
  for (const SiNode& c : n.children) addNode(it, c);
}

void SiTablePanel::rebuild() {
  // Tables are re-sent when a version changes (and periodically for the repetition statistics): keep the expanded
  // nodes, the current node and the scroll position.
  auto pathOf = [](QTreeWidgetItem* it) {
    QStringList parts;
    for (; it; it = it->parent()) parts.prepend(it->text(0));
    return parts.join(QChar(0x1F));
  };
  QSet<QString> expanded;
  std::function<void(QTreeWidgetItem*)> collect = [&](QTreeWidgetItem* it) {
    if (it->isExpanded()) expanded.insert(pathOf(it));
    for (int i = 0; i < it->childCount(); ++i)
      if (it->child(i)->childCount() > 0) collect(it->child(i));
  };
  for (int i = 0; i < tree_->topLevelItemCount(); ++i) collect(tree_->topLevelItem(i));
  const QString current = tree_->currentItem() ? pathOf(tree_->currentItem()) : QString();
  const int scroll = tree_->verticalScrollBar()->value();
  tree_->setUpdatesEnabled(false);
  {
    const QSignalBlocker block(tree_);
    tree_->clear();
    for (const SiNode& n : model_->siTables()) addNode(nullptr, n);
    QTreeWidgetItem* cur = nullptr;
    std::function<void(QTreeWidgetItem*)> restore = [&](QTreeWidgetItem* it) {
      const QString path = pathOf(it);
      if (expanded.contains(path)) it->setExpanded(true);
      if (!current.isEmpty() && path == current) cur = it;
      for (int i = 0; i < it->childCount(); ++i) restore(it->child(i));
    };
    if (!expanded.isEmpty() || !current.isEmpty())
      for (int i = 0; i < tree_->topLevelItemCount(); ++i) restore(tree_->topLevelItem(i));
    if (cur) tree_->setCurrentItem(cur);
  }
  if (!search_->text().isEmpty()) Q_EMIT search_->textChanged(search_->text());
  tree_->setUpdatesEnabled(true);
  tree_->verticalScrollBar()->setValue(scroll);
}

bool SiTablePanel::selectTable(const QString& label) {
  for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
    QTreeWidgetItem* it = tree_->topLevelItem(i);
    if (it->text(0).startsWith(label)) {
      it->setExpanded(true);
      tree_->setCurrentItem(it->childCount() > 0 ? it->child(0) : it);
      return true;
    }
  }
  return false;
}

// ------------------------------------------------------------------------------------------- hex

SectionHexPanel::SectionHexPanel(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  title_ = new QLabel(tr("Select a table node to see its section"), this);
  title_->setObjectName(QStringLiteral("statusLabel"));
  title_->setWordWrap(true);
  v->addWidget(title_);
  hex_ = new HexViewWidget(this);
  v->addWidget(hex_, 1);
}

void SectionHexPanel::showSection(const QByteArray& section, const QString& title) {
  hex_->setData(section);
  hex_->clearHighlights();
  if (section.size() >= 3) {
    const ThemeManager& tm = ThemeManager::instance();
    hex_->addHighlight(0, 1, tm.seriesColor(0), tr("table_id"));
    hex_->addHighlight(1, 2, tm.seriesColor(1), tr("section_syntax_indicator / section_length"));
    const bool longForm = (quint8(section[1]) & 0x80) != 0;
    if (longForm && section.size() >= 12) {
      hex_->addHighlight(3, 5, tm.seriesColor(2), tr("table_id_extension / version / section numbers"));
      hex_->addHighlight(section.size() - 4, 4, tm.seriesColor(3), tr("CRC_32"));
    }
  }
  title_->setText(section.isEmpty() ? tr("%1 - no section data").arg(title) : tr("%1 - %2 bytes").arg(title).arg(section.size()));
}

}  // namespace mats::gui::sa
