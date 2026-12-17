#include "modules/stream_analyzer/panels/PidPanel.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "app/ThemeManager.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"
#include "modules/stream_analyzer/panels/PanelUtil.h"

namespace mats::gui::sa {

PidPanel::PidPanel(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  auto* bar = new QHBoxLayout();
  bar->addWidget(new QLabel(tr("Filter:"), this));
  filter_ = new QComboBox(this);
  filter_->addItems({tr("All PIDs"), tr("Video"), tr("Audio"), tr("Data / subtitles / teletext"), tr("SI / PSI"), tr("Unreferenced"), tr("Errors")});
  bar->addWidget(filter_, 1);
  v->addLayout(bar);
  tree_ = new QTreeWidget(this);
  tree_->setColumnCount(1);
  tree_->setUniformRowHeights(true);
  tree_->setHeaderHidden(true);
  tree_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
  tree_->header()->setStretchLastSection(false);
  tree_->setIconSize(QSize(14, 14));
  v->addWidget(tree_, 1);
  connect(filter_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { rebuild(); });
  connect(model_, &AnalyzerModel::pidsChanged, this, &PidPanel::rebuild);
  connect(model_, &AnalyzerModel::cleared, this, &PidPanel::rebuild);
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](const QString&) { rebuild(); });
  connect(tree_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* it) {
    if (it->data(0, Qt::UserRole).isValid()) expanded_.insert(it->data(0, Qt::UserRole).toInt());
  });
  connect(tree_, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* it) { expanded_.remove(it->data(0, Qt::UserRole).toInt()); });
  connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur, QTreeWidgetItem*) {
    while (cur && !cur->data(0, Qt::UserRole).isValid()) cur = cur->parent();
    if (cur) Q_EMIT pidSelected(cur->data(0, Qt::UserRole).toInt());
  });
  rebuild();
}

void PidPanel::setFilter(Filter f) { filter_->setCurrentIndex(int(f)); }

bool PidPanel::passes(int index) const {
  const PidInfo& p = model_->pids()[index];
  switch (Filter(filter_->currentIndex())) {
    case Filter::All: return true;
    case Filter::Video: return p.kind == PidKind::Video;
    case Filter::Audio: return p.kind == PidKind::Audio;
    case Filter::Data: return p.kind == PidKind::Data || p.kind == PidKind::Subtitle || p.kind == PidKind::Teletext;
    case Filter::Si: return p.kind == PidKind::Section;
    case Filter::Unreferenced: return !p.referenced;
    case Filter::Errors: return p.hasErrors();
  }
  return true;
}

int PidPanel::visiblePidCount() const {
  const QTreeWidgetItem* root = tree_->topLevelItem(0);
  return root ? root->childCount() : 0;
}

void PidPanel::rebuild() {
  const ThemeManager& tm = ThemeManager::instance();
  const QVector<PidInfo>& pids = model_->pids();
  QVector<int> shownPids;
  for (int i = 0; i < pids.size(); ++i)
    if (passes(i)) shownPids.append(i);
  QVector<int> pidList;
  for (int i : shownPids) pidList.append(pids[i].pid);
  QTreeWidgetItem* root = tree_->topLevelItem(0);
  // Same rows as before (normal case: bitrate / counter updates every timeslice): update the texts in place so
  // scroll position, selection and expansion stay untouched.
  const bool inPlace = root && pidList == shownPidList_;
  if (!inPlace) {
    const int currentPid = tree_->currentItem() && tree_->currentItem()->data(0, Qt::UserRole).isValid() ? tree_->currentItem()->data(0, Qt::UserRole).toInt() : -1;
    tree_->clear();
    root = new QTreeWidgetItem(tree_);
    QFont bold = root->font(0);
    bold.setBold(true);
    root->setFont(0, bold);
    for (int i : shownPids) {
      auto* it = new QTreeWidgetItem(root);
      it->setData(0, Qt::UserRole, pids[i].pid);
      if (expanded_.contains(pids[i].pid)) it->setExpanded(true);
      if (pids[i].pid == currentPid) tree_->setCurrentItem(it);
    }
    root->setExpanded(true);
    shownPidList_ = pidList;
  }
  for (int k = 0; k < shownPids.size(); ++k) {
    const PidInfo& p = pids[shownPids[k]];
    QTreeWidgetItem* it = root->child(k);
    if (!it) continue;
    QString text = p.kind == PidKind::Null ? QStringLiteral("%1 [%2]").arg(pidLabel(p.pid), p.description)
                                            : QStringLiteral("%1 [%2 -> %3]").arg(pidLabel(p.pid), p.pes ? QStringLiteral("PES") : QStringLiteral("SEC"), p.description);
    if (!p.language.isEmpty()) text += QStringLiteral(" (%1)").arg(p.language);
    if (it->text(0) != text) it->setText(0, text);
    it->setIcon(0, kindIcon(p.kind));
    QColor fg = tm.foreground();
    QString tip;
    if (p.hasErrors()) {
      fg = tm.error();
      tip = tr("%1 continuity / transport errors").arg(p.ccErrors + p.transportErrors);
    } else if (p.scrambled) {
      fg = tm.warning();
      tip = tr("scrambled");
    } else if (!p.referenced) {
      fg = tm.mutedForeground();
      tip = tr("not referenced by PAT/PMT/CAT");
    }
    it->setForeground(0, fg);
    it->setToolTip(0, tip);
    QStringList details;
    auto detail = [&details](const QString& name, const QString& value) { details << QStringLiteral("%1: %2").arg(name, value); };
    detail(tr("Type"), AnalyzerModel::kindName(p.kind) + (p.streamType >= 0 ? QStringLiteral(" (stream_type 0x%1)").arg(p.streamType, 2, 16, QLatin1Char('0')) : QString()));
    detail(tr("Bitrate"), QStringLiteral("%1 / %2 %").arg(AnalyzerModel::formatBitrate(p.bitrateBps)).arg(p.percent, 0, 'f', 2));
    detail(tr("Packets"), QString::number(p.packets));
    detail(tr("CC errors"), QString::number(p.ccErrors));
    detail(tr("Transport errors"), QString::number(p.transportErrors));
    detail(tr("PCR"), p.pcr ? tr("yes") : tr("no"));
    detail(tr("Scrambling"), p.scrambled ? tr("scrambled") : tr("clear"));
    if (p.pes)
      detail(tr("PES packets"), QString::number(p.pesPackets));
    else
      detail(tr("Sections"), QString::number(p.sections));
    if (!p.programs.isEmpty()) {
      QStringList progs;
      for (int prog : p.programs) progs << QStringLiteral("%1 (%2)").arg(prog).arg(model_->serviceName(prog));
      detail(tr("Programs"), progs.join(QStringLiteral(", ")));
    }
    while (it->childCount() > details.size()) delete it->takeChild(it->childCount() - 1);
    for (int d = 0; d < details.size(); ++d) {
      if (d < it->childCount()) {
        if (it->child(d)->text(0) != details[d]) it->child(d)->setText(0, details[d]);
      } else {
        new QTreeWidgetItem(it, {details[d]});
      }
    }
  }
  root->setText(0, tr("PID info (%1/%2 PIDs)").arg(shownPids.size()).arg(pids.size()));
}

}  // namespace mats::gui::sa
