#include "modules/stream_analyzer/syntax/SyntaxWorkspace.h"

#include <QDateTime>
#include <QDockWidget>
#include <QMainWindow>
#include <QTableView>

#include "mats/ts/StreamIndex.h"
#include "mats/ts/TsAnalyzer.h"
#include "modules/stream_analyzer/engine/SaController.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"
#include "modules/stream_analyzer/syntax/OffsetGraphPanels.h"
#include "modules/stream_analyzer/syntax/SyntaxList.h"
#include "modules/stream_analyzer/syntax/SyntaxPanels.h"
#include "widgets/EventLogWidget.h"

namespace mats::gui::sa {

SyntaxWorkspace::SyntaxWorkspace(QMainWindow* window, AnalyzerModel* model, StreamAnalyzerController* controller, QObject* parent)
    : QObject(parent), window_(window), model_(model), controller_(controller) {
  view_ = new SyntaxView(window_);
  view_->setObjectName(QStringLiteral("saSyntaxView"));
  explorer_ = new ExplorerPanel(model_, window_);
  property_ = new PropertyPanel(window_);
  tr290_ = new Tr101290Panel(model_, window_);
  hex_ = new SyntaxHexPanel(window_);
  messages_ = new EventLogWidget(window_);
  graphics_ = new GraphicsPanel(window_);
  comments_ = new CommentsPanel(window_);
  epg_ = new SyntaxEpgPanel(model_, window_);
  dynamics_ = new TimeDynamicsPanel(window_);
  dExplorer_ = makeDock("saSynExplorerDock", tr("Explorer"), explorer_);
  dProperty_ = makeDock("saSynPropertyDock", tr("Property"), property_);
  dTr290_ = makeDock("saSynTr290Dock", tr("TR 101 290"), tr290_);
  dHex_ = makeDock("saSynHexDock", tr("Hex Viewer"), hex_);
  dMessages_ = makeDock("saSynMessagesDock", tr("Messages"), messages_);
  dGraphics_ = makeDock("saSynGraphicsDock", tr("Graphics"), graphics_);
  dComments_ = makeDock("saSynCommentsDock", tr("Comments"), comments_);
  dEpg_ = makeDock("saSynEpgDock", tr("EPG"), epg_);
  dDynamics_ = makeDock("saSynDynamicsDock", tr("Time Dynamics"), dynamics_);
  explorer_->setMinimumWidth(180);
  property_->setMinimumWidth(200);

  connect(view_, &SyntaxView::itemSelected, this, [this](const mats::ts::IndexItem& it, const QString& d) { showItem(it, d); });
  connect(view_, &SyntaxView::statusText, this, &SyntaxWorkspace::statusMessage);
  connect(explorer_, &ExplorerPanel::layersChanged, this, [this](const std::map<uint16_t, uint8_t>& m) { view_->setLayerFilter(m); });
  connect(explorer_, &ExplorerPanel::pidActivated, this, [this](int pid) { dynamics_->selectPid(pid); });
  connect(tr290_, &Tr101290Panel::jumpToOffset, this, [this](qint64 off) { jumpToOffset(off); });
  connect(graphics_, &GraphicsPanel::offsetClicked, this, [this](qint64 off) { jumpToOffset(off); });
  connect(dynamics_, &TimeDynamicsPanel::offsetClicked, this, [this](qint64 off) { jumpToOffset(off); });
  connect(model_, &AnalyzerModel::eventAdded, messages_, &EventLogWidget::addEvent);
  connect(model_, &AnalyzerModel::cleared, messages_, &EventLogWidget::clear);
  connect(controller_, &StreamAnalyzerController::updateApplied, this, [this]() { refresh(false); });
  connect(controller_, &StreamAnalyzerController::finished, this, [this](bool, const QString&) { refresh(true); });
}

SyntaxWorkspace::~SyntaxWorkspace() = default;

QWidget* SyntaxWorkspace::centralPage() const { return view_; }

QDockWidget* SyntaxWorkspace::makeDock(const char* objectName, const QString& title, QWidget* w) {
  auto* d = new QDockWidget(title, window_);
  d->setObjectName(QLatin1String(objectName));
  d->setWidget(w);
  d->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
  window_->addDockWidget(Qt::LeftDockWidgetArea, d);
  d->hide();
  docks_.append(d);
  return d;
}

QList<QDockWidget*> SyntaxWorkspace::arrange() {
  QMainWindow* w = window_;
  w->addDockWidget(Qt::LeftDockWidgetArea, dExplorer_);
  w->addDockWidget(Qt::RightDockWidgetArea, dProperty_);
  w->splitDockWidget(dProperty_, dTr290_, Qt::Vertical);
  w->addDockWidget(Qt::BottomDockWidgetArea, dHex_);
  w->splitDockWidget(dHex_, dDynamics_, Qt::Horizontal);
  w->tabifyDockWidget(dHex_, dMessages_);
  w->tabifyDockWidget(dHex_, dGraphics_);
  w->tabifyDockWidget(dHex_, dComments_);
  w->tabifyDockWidget(dHex_, dEpg_);
  const QList<QDockWidget*> visible = {dExplorer_, dProperty_, dTr290_, dHex_, dMessages_, dGraphics_, dComments_, dEpg_, dDynamics_};
  for (QDockWidget* d : visible) d->show();
  w->resizeDocks({dProperty_}, {420}, Qt::Horizontal);
  w->resizeDocks({dExplorer_}, {270}, Qt::Horizontal);
  w->resizeDocks({dProperty_, dTr290_}, {330, 300}, Qt::Vertical);
  w->resizeDocks({dHex_}, {290}, Qt::Vertical);
  w->resizeDocks({dHex_, dDynamics_}, {700, 800}, Qt::Horizontal);
  dGraphics_->raise();
  return visible;
}

void SyntaxWorkspace::attach(const QString& source) {
  analyzer_ = controller_->analyzer();
  index_ = controller_->index();
  bytes_.reset();
  const QString path = controller_->filePath();
  if (!path.isEmpty()) {
    bytes_.reset(new mats::ts::FileByteSource());
    if (!bytes_->open(path.toStdString()).ok()) bytes_.reset();
  }
  view_->setIndex(index_);
  view_->setLayerFilter(explorer_->layerMasks());
  tr290_->setAnalyzer(analyzer_);
  graphics_->setAnalyzer(analyzer_);
  dynamics_->setAnalyzer(analyzer_);
  comments_->setSource(source);
  property_->clear();
  hex_->clear(tr("Select an item in the syntax list"));
  graphicsSeeded_ = false;
  lastRefreshMs_ = lastSeriesRefreshMs_ = 0;
}

void SyntaxWorkspace::detach() {
  analyzer_.reset();
  index_.reset();
  bytes_.reset();
  view_->setIndex(nullptr);
  tr290_->setAnalyzer(nullptr);
  graphics_->setAnalyzer(nullptr);
  dynamics_->setAnalyzer(nullptr);
  property_->clear();
}

void SyntaxWorkspace::refresh(bool force) {
  if (!analyzer_) return;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (!force && now - lastRefreshMs_ < 500) return;
  lastRefreshMs_ = now;
  view_->model()->refresh(force);
  view_->refresh();
  tr290_->refresh();
  if (index_) explorer_->setCounts(index_->pidCounts());
  // offset series copies are larger: refresh them less often (only when visible)
  if (force || now - lastSeriesRefreshMs_ > 2000) {
    lastSeriesRefreshMs_ = now;
    if (!graphicsSeeded_) {
      graphics_->addDefaultSeries();
      graphicsSeeded_ = graphics_->seriesCount() > 0;
    }
    if (dGraphics_->isVisible() || force) graphics_->refresh();
    if (dDynamics_->isVisible() || force) dynamics_->refresh();
  }
}

bool SyntaxWorkspace::jumpToOffset(qint64 offset) { return view_->jumpToOffset(offset); }

void SyntaxWorkspace::showItem(const mats::ts::IndexItem& item, const QString& description) {
  if (!index_) return;
  const QString where = QStringLiteral("0x%1  PID 0x%2  packet %3")
                            .arg(qulonglong(item.offset), 8, 16, QLatin1Char('0'))
                            .arg(item.pid, 4, 16, QLatin1Char('0'))
                            .arg(qlonglong(item.packetIndex));
  if (!bytes_) {
    // live input: no random access to the bytes -> show what the index knows
    mats::ts::FieldNode n(description.toStdString());
    n.addHex("offset", uint64_t(std::max<int64_t>(0, item.offset)), 8);
    n.addHex("pid", item.pid, 4);
    n.add("layer", mats::ts::indexLayerName(item.layer));
    n.add("kind", mats::ts::indexKindName(item.kind));
    n.addInt("packet_index", item.packetIndex);
    if (item.kind == mats::ts::IndexKind::PesPacket && item.value != mats::kInvalidTimestamp) n.add("PTS", mats::ts::formatPtsValue(item.value));
    if (item.kind == mats::ts::IndexKind::TsPacket && item.value != mats::kInvalidTimestamp) n.add("PCR", mats::ts::formatPcrValue(item.value));
    property_->showDetails(description + QStringLiteral("  (") + where + QLatin1Char(')'), n);
    hex_->clear(tr("Raw bytes are only available for files (live input)"));
    return;
  }
  const mats::ts::IndexItemDetails d = index_->details(item, *bytes_);
  if (!d.ok) {
    property_->showMessage(description, tr("cannot decode: %1").arg(QString::fromStdString(d.error)));
    hex_->clear(tr("no bytes"));
    return;
  }
  property_->showDetails(QString::fromStdString(d.title) + QStringLiteral("  (") + where + QLatin1Char(')'), d.tree);
  hex_->showBytes(QString::fromStdString(d.title), d.raw, d.rawOffset);
}

void SyntaxWorkspace::selfTest() {
  // Without an analysis every panel must render its empty state.
  view_->grab();
  tr290_->grab();
  graphics_->grab();
  dynamics_->grab();
  explorer_->grab();
}

}  // namespace mats::gui::sa
