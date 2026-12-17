#include "modules/stream_analyzer/panels/ServicePanel.h"

#include <QHeaderView>
#include <QSet>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "app/ThemeManager.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"
#include "modules/stream_analyzer/panels/PanelUtil.h"

namespace mats::gui::sa {

namespace {
constexpr int kRoleProgram = Qt::UserRole;
constexpr int kRolePid = Qt::UserRole + 1;
}  // namespace

ServicePanel::ServicePanel(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  tree_ = new QTreeWidget(this);
  tree_->setColumnCount(1);
  tree_->setIconSize(QSize(14, 14));
  tree_->setUniformRowHeights(true);
  tree_->setHeaderHidden(true);
  tree_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
  tree_->header()->setStretchLastSection(false);
  v->addWidget(tree_);
  connect(model_, &AnalyzerModel::servicesChanged, this, &ServicePanel::rebuild);
  connect(model_, &AnalyzerModel::transportChanged, this, &ServicePanel::rebuild);
  connect(model_, &AnalyzerModel::cleared, this, &ServicePanel::rebuild);
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](const QString&) {
    structure_.clear();
    rebuild();
  });
  connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur, QTreeWidgetItem*) {
    if (!cur) return;
    if (cur->data(0, kRolePid).isValid()) Q_EMIT pidSelected(cur->data(0, kRolePid).toInt());
    for (QTreeWidgetItem* it = cur; it; it = it->parent())
      if (it->data(0, kRoleProgram).isValid()) {
        Q_EMIT serviceSelected(it->data(0, kRoleProgram).toInt());
        break;
      }
  });
  rebuild();
}

void ServicePanel::expandAll() { tree_->expandToDepth(1); }

namespace {
QString programText(const ServiceInfo& s) {
  return ServicePanel::tr("Program %1 - %2 (%3 / %4%)").arg(s.programNumber).arg(s.name, AnalyzerModel::formatBitrate(s.bitrateBps)).arg(s.percent, 0, 'f', 1);
}
QString esText(const ElementaryStream& es) {
  QString text = ServicePanel::tr("PID: %1 Type: %2 - %3").arg(es.pid).arg(es.streamType, 2, 16, QLatin1Char('0')).arg(es.typeName);
  if (!es.language.isEmpty()) text += QStringLiteral(" (%1)").arg(es.language);
  text += QStringLiteral(" (%1 / %2%)").arg(AnalyzerModel::formatBitrate(es.bitrateBps)).arg(es.percent, 0, 'f', 2);
  return text;
}
}  // namespace

void ServicePanel::rebuild() {
  // Structure unchanged (normal case: bitrate updates): update the labels in place, keeping scroll / selection.
  QStringList sig;
  sig << QString::number(model_->tsId());
  for (const ServiceInfo& s : model_->services()) {
    sig << QStringLiteral("%1/%2/%3/%4/%5").arg(s.programNumber).arg(s.name).arg(s.programDescriptors.size()).arg(s.pmtPid).arg(s.pcrPid);
    for (const ElementaryStream& es : s.streams) sig << QStringLiteral("%1:%2:%3").arg(es.pid).arg(es.streamType).arg(es.descriptors.size());
  }
  const QString signature = sig.join(QLatin1Char('|'));
  QTreeWidgetItem* top = tree_->topLevelItem(0);
  if (top && signature == structure_) {
    const QVector<ServiceInfo>& svcs = model_->services();
    for (int i = 0; i < svcs.size() && i < top->childCount(); ++i) {
      QTreeWidgetItem* prog = top->child(i);
      prog->setText(0, programText(svcs[i]));
      for (int k = 0; k < svcs[i].streams.size() && k < prog->childCount(); ++k) prog->child(k)->setText(0, esText(svcs[i].streams[k]));
    }
    return;
  }
  structure_ = signature;
  QSet<int> expandedPrograms;
  for (int i = 0; tree_->topLevelItem(0) && i < tree_->topLevelItem(0)->childCount(); ++i) {
    QTreeWidgetItem* it = tree_->topLevelItem(0)->child(i);
    if (it->isExpanded()) expandedPrograms.insert(it->data(0, kRoleProgram).toInt());
  }
  const bool firstFill = !top || top->childCount() == 0;
  tree_->clear();
  const ThemeManager& tm = ThemeManager::instance();
  const QVector<ServiceInfo>& svcs = model_->services();
  auto* root = new QTreeWidgetItem(tree_, {tr("Services on Transport Stream ID: %1 (%2)").arg(model_->tsId()).arg(svcs.size())});
  QFont bold = root->font(0);
  bold.setBold(true);
  root->setFont(0, bold);
  for (const ServiceInfo& s : svcs) {
    auto* prog = new QTreeWidgetItem(root, {programText(s)});
    prog->setData(0, kRoleProgram, s.programNumber);
    prog->setIcon(0, serviceIcon(s.isRadio(), s.scrambled ? tm.warning() : tm.ok()));
    prog->setFont(0, bold);
    prog->setToolTip(0, tr("%1 / %2, service_type 0x%3").arg(s.name, s.provider).arg(s.serviceType, 2, 16, QLatin1Char('0')));
    for (const ElementaryStream& es : s.streams) {
      const PidInfo* p = model_->pid(es.pid);
      const PidKind kind = p ? p->kind : PidKind::Unknown;
      auto* e = new QTreeWidgetItem(prog, {esText(es)});
      e->setData(0, kRolePid, es.pid);
      e->setIcon(0, kindIcon(kind));
      if (p && p->hasErrors()) e->setForeground(0, tm.error());
      for (const Descriptor& d : es.descriptors) {
        auto* di = new QTreeWidgetItem(e, {QStringLiteral("%1 (0x%2)").arg(d.name).arg(d.tag, 2, 16, QLatin1Char('0'))});
        for (const Field& f : d.fields) new QTreeWidgetItem(di, {QStringLiteral("%1: %2").arg(f.name, f.value)});
      }
    }
    if (s.programDescriptors.isEmpty()) {
      auto* none = new QTreeWidgetItem(prog, {tr("No program-info descriptors")});
      none->setForeground(0, tm.mutedForeground());
    } else {
      for (const Descriptor& d : s.programDescriptors) new QTreeWidgetItem(prog, {QStringLiteral("%1 (0x%2)").arg(d.name).arg(d.tag, 2, 16, QLatin1Char('0'))});
    }
    auto* pmt = new QTreeWidgetItem(prog, {QStringLiteral("PMT_PID: %1").arg(pidLabel(s.pmtPid))});
    pmt->setData(0, kRolePid, s.pmtPid);
    auto* pcr = new QTreeWidgetItem(prog, {QStringLiteral("PCR_PID: %1").arg(pidLabel(s.pcrPid))});
    pcr->setData(0, kRolePid, s.pcrPid);
    if (expandedPrograms.contains(s.programNumber) || (firstFill && svcs.size() <= 8)) prog->setExpanded(true);
  }
  root->setExpanded(true);
}

}  // namespace mats::gui::sa
