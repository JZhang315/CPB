#include "modules/vq_estimator/VqEstimatorModule.h"

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QProgressBar>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QTabWidget>
#include <QTableView>
#include <QTextStream>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <mutex>

#include "app/Icons.h"
#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "mats/core/Csv.h"
#include "mats/yuv/YuvDiff.h"
#include "modules/vq_estimator/model/VqDemoData.h"
#include "modules/vq_estimator/panels/VqFrameTableModel.h"
#include "modules/vq_estimator/panels/VqStreamInfoFill.h"
#include "widgets/TableWidgetBase.h"
#include "widgets/VqFrameChart.h"
#include "widgets/VqStreamInfoTree.h"
#include "widgets/YuvFormatDialog.h"
#include "widgets/YuvImageView.h"

namespace mats::gui {

using vq::Metric;

namespace {

constexpr int kViewA = 0, kViewDiff = 1, kViewB = 2, kViewRaw = 3;
const QColor kLineColors[] = {QColor(0x7c, 0xb3, 0x42), QColor(0xef, 0x8a, 0x3c), QColor(0x4f, 0xa3, 0xe0)};

QString fileFilter() {
  return QObject::tr("Video files (*.yuv *.y4m *.raw *.nv12 *.264 *.h264 *.avc *.265 *.h265 *.hevc *.266 *.vvc *.ivf *.obu *.m2v *.mp4 *.mov *.mkv *.webm *.ts *.m2ts *.mpg *.avi);;All files (*)");
}

QString fmtValue(double v, Metric m) {
  if (std::isnan(v)) return QStringLiteral("-");
  if (std::isinf(v)) return QStringLiteral("inf");
  return QString::number(v, 'f', vq::metricDecimals(m));
}

}  // namespace

VqEstimatorModule::VqEstimatorModule(QWidget* parent) : ModuleWidget(parent) {
  for (int m = 0; m < vq::kMetricCount; ++m)
    if (Metric(m) != Metric::Vmaf) metricMask_ |= 1u << m;
  runAction_ = makeAction(QStringLiteral("run"), tr("Run"), tr("Compute the selected metrics (worker thread)"));
  cancelAction_ = makeAction(QStringLiteral("stop"), tr("Cancel"), tr("Cancel the running computation"));
  exportAction_ = makeAction(QStringLiteral("export"), tr("Export..."), tr("Export per-frame results (CSV) or a JSON report"));
  openA_ = makeAction(QStringLiteral("open"), tr("Open A..."), tr("Open Stream A (encoded, decoded or raw YUV)"));
  openB_ = makeAction(QStringLiteral("open"), tr("Open B..."), tr("Open Stream B (optional)"));
  openRaw_ = makeAction(QStringLiteral("folder"), tr("Open RAW..."), tr("Open the RAW reference (raw YUV / Y4M or any decodable file)"));
  playTimer_ = new QTimer(this);
  autoRunTimer_ = new QTimer(this);
  autoRunTimer_->setSingleShot(true);
  autoRunTimer_->setInterval(60);
  connect(autoRunTimer_, &QTimer::timeout, this, [this]() {
    if (!canRun()) return;
    if (running_) {
      // inputs / ROI changed during a run: stop it and start again once it has returned
      restartPending_ = true;
      if (cancel_) cancel_->store(true);
      return;
    }
    startRun();
  });
  connect(playTimer_, &QTimer::timeout, this, [this]() {
    if (loading_) return;
    if (current_ + 1 >= frameCount_) {
      playAction_->setChecked(false);
      return;
    }
    navigate(current_ + 1);
  });
  buildWorkspace();
  connect(runAction_, &QAction::triggered, this, &VqEstimatorModule::startRun);
  connect(cancelAction_, &QAction::triggered, this, &VqEstimatorModule::cancelRun);
  connect(exportAction_, &QAction::triggered, this, [this]() {
    const QString path = QFileDialog::getSaveFileName(this, tr("Export VQ results"), QStringLiteral("vq_results.csv"), reportFileFilter());
    if (path.isEmpty()) return;
    QString err;
    if (!exportReport(path, &err)) QMessageBox::warning(this, title(), err);
  });
  connect(openA_, &QAction::triggered, this, [this]() { openDialog(SlotA); });
  connect(openB_, &QAction::triggered, this, [this]() { openDialog(SlotB); });
  connect(openRaw_, &QAction::triggered, this, [this]() { openDialog(SlotRaw); });
  updateActions();
}

VqEstimatorModule::~VqEstimatorModule() {
  if (cancel_) cancel_->store(true);
  for (auto& c : probeCancel_)
    if (c) c->store(true);
  async_.waitAll();
}

QString VqEstimatorModule::description() const {
  return tr("Full-reference video quality: A / B vs RAW, PSNR, SSIM, MS-SSIM, MSE, MSAD, VQM, NQI, VMAF, ROI, diff heatmaps, per-frame graphs.");
}

QString VqEstimatorModule::slotName(int slot) const {
  return slot == SlotA ? QStringLiteral("A") : slot == SlotB ? QStringLiteral("B") : QStringLiteral("RAW");
}

// ------------------------------------------------------------------------------------------------ construction

QDockWidget* VqEstimatorModule::addDock(const QString& objectName, const QString& title, QWidget* w, Qt::DockWidgetArea area) {
  auto* d = new QDockWidget(title, workspace_);
  d->setObjectName(objectName);
  d->setWidget(w);
  d->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
  workspace_->addDockWidget(area, d);
  docks_.append(d);
  return d;
}

void VqEstimatorModule::buildWorkspace() {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  workspace_ = new QMainWindow(this);
  workspace_->setWindowFlags(Qt::Widget);
  workspace_->setObjectName(QStringLiteral("vqWorkspace"));
  workspace_->setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks);
  layout->addWidget(workspace_);

  // central views
  auto* central = new QWidget(workspace_);
  auto* ch = new QHBoxLayout(central);
  ch->setContentsMargins(0, 0, 0, 0);
  ch->setSpacing(4);
  leftTabs_ = new QTabWidget(central);
  rightTabs_ = new QTabWidget(central);
  for (QTabWidget* t : {leftTabs_, rightTabs_}) t->setDocumentMode(true);
  ch->addWidget(leftTabs_, 1);
  ch->addWidget(rightTabs_, 1);
  viewGroup_ = new YuvViewGroup(this);
  for (int i = 0; i < 4; ++i) {
    views_[i] = new YuvImageView(central);
    viewGroup_->add(views_[i]);
    connect(views_[i], &YuvImageView::pixelHovered, this, &VqEstimatorModule::updateStatus);
    connect(views_[i], &YuvImageView::roiEdited, this, [this](const QRect& r) {
      setRoi(r);
      if (!result_.names.isEmpty()) scheduleAutoRun();
    });
  }
  views_[kViewA]->setPlaceholderText(tr("Stream A\n\nOpen an encoded / decoded file or a raw YUV file (toolbar: Open A)"));
  views_[kViewB]->setPlaceholderText(tr("Stream B (optional)\n\nOpen B to compare two encodings against the reference"));
  views_[kViewRaw]->setPlaceholderText(tr("RAW reference\n\nOpen the uncompressed source (raw YUV / Y4M or any decodable file)"));
  views_[kViewDiff]->setPlaceholderText(tr("Difference picture\n\nSelect a diff mode in the toolbar"));
  workspace_->setCentralWidget(central);
  setSideBySide(true);

  // docks
  for (int s = 0; s < 2; ++s) {
    infoTree_[s] = new VqStreamInfoTree(workspace_);
    infoTree_[s]->setPlaceholderText(s == 0 ? tr("Stream A not set") : tr("Stream B not set"));
  }
  QDockWidget* dockA = addDock(QStringLiteral("vqStreamADock"), tr("Stream A"), infoTree_[0], Qt::LeftDockWidgetArea);
  QDockWidget* dockB = addDock(QStringLiteral("vqStreamBDock"), tr("Stream B"), infoTree_[1], Qt::RightDockWidgetArea);
  QDockWidget* graphics = addDock(QStringLiteral("vqGraphicsDock"), tr("Graphics"), buildGraphicsPanel(), Qt::BottomDockWidgetArea);

  tableModel_ = new vq::VqFrameTableModel(this);
  tableModel_->setSource(&result_);
  table_ = new QTableView(workspace_);
  table_->setModel(tableModel_);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->verticalHeader()->setVisible(false);
  table_->verticalHeader()->setDefaultSectionSize(table_->fontMetrics().height() + 4);
  table_->horizontalHeader()->setDefaultSectionSize(92);
  table_->setAlternatingRowColors(false);
  QDockWidget* frames = addDock(QStringLiteral("vqFramesDock"), tr("Frames"), table_, Qt::BottomDockWidgetArea);
  connect(table_->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this](const QModelIndex& idx) {
    if (idx.isValid() && idx.row() != current_) navigate(idx.row());
  });

  auto* summaryPanel = new QWidget(workspace_);
  auto* sv = new QVBoxLayout(summaryPanel);
  sv->setContentsMargins(2, 2, 2, 2);
  summaryNote_ = new QLabel(summaryPanel);
  summaryNote_->setWordWrap(true);
  summaryNote_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  summary_ = new TableWidgetBase(summaryPanel);
  summary_->setSortingEnabled(false);
  sv->addWidget(summaryNote_);
  sv->addWidget(summary_, 1);
  QDockWidget* summaryDock = addDock(QStringLiteral("vqSummaryDock"), tr("Summary"), summaryPanel, Qt::BottomDockWidgetArea);
  workspace_->tabifyDockWidget(graphics, frames);
  workspace_->tabifyDockWidget(frames, summaryDock);
  graphics->raise();
  workspace_->resizeDocks({dockA, dockB}, {250, 250}, Qt::Horizontal);
  workspace_->resizeDocks({graphics}, {300}, Qt::Vertical);

  buildToolBar();

  // status strip
  statusFrame_ = new QLabel(workspace_);
  statusPos_ = new QLabel(workspace_);
  statusValues_ = new QLabel(workspace_);
  statusDiff_ = new QLabel(workspace_);
  progress_ = new QProgressBar(workspace_);
  progress_->setRange(0, 100);
  progress_->setMaximumWidth(220);
  progress_->setTextVisible(true);
  progress_->setVisible(false);
  workspace_->statusBar()->addWidget(statusValues_, 1);
  workspace_->statusBar()->addPermanentWidget(progress_);
  workspace_->statusBar()->addPermanentWidget(statusDiff_);
  workspace_->statusBar()->addPermanentWidget(statusFrame_);
  workspace_->statusBar()->addPermanentWidget(statusPos_);
  workspace_->statusBar()->setSizeGripEnabled(false);
}

void VqEstimatorModule::buildToolBar() {
  toolbar_ = new QToolBar(tr("VQ"), workspace_);
  toolbar_->setObjectName(QStringLiteral("vqToolbar"));
  toolbar_->setIconSize(QSize(18, 18));
  workspace_->addToolBar(Qt::TopToolBarArea, toolbar_);

  for (QAction* a : {openA_, openB_, openRaw_}) toolbar_->addAction(a);
  auto* fmtButton = new QToolButton(toolbar_);
  fmtButton->setIcon(Icons::icon(QStringLiteral("settings")));
  fmtButton->setToolTip(tr("Raw input format / start offset"));
  fmtButton->setPopupMode(QToolButton::InstantPopup);
  auto* fmtMenu = new QMenu(fmtButton);
  for (int s : {int(SlotA), int(SlotB), int(SlotRaw)})
    connect(fmtMenu->addAction(tr("Format of %1...").arg(slotName(s))), &QAction::triggered, this, [this, s]() { formatDialog(s); });
  fmtMenu->addSeparator();
  for (int s : {int(SlotA), int(SlotB), int(SlotRaw)})
    connect(fmtMenu->addAction(tr("Close %1").arg(slotName(s))), &QAction::triggered, this, [this, s]() { clearInput(s); });
  fmtButton->setMenu(fmtMenu);
  toolbar_->addWidget(fmtButton);
  toolbar_->addSeparator();
  toolbar_->addAction(runAction_);
  toolbar_->addAction(cancelAction_);
  autoRunAction_ = new QAction(tr("Auto"), this);
  autoRunAction_->setCheckable(true);
  autoRunAction_->setChecked(true);
  autoRunAction_->setToolTip(tr("Recompute automatically when the inputs or the ROI change"));
  toolbar_->addAction(autoRunAction_);
  toolbar_->addSeparator();

  zoomCombo_ = new QComboBox(toolbar_);
  zoomCombo_->addItem(tr("Fit"), 0.0);
  for (double z : YuvImageView::zoomSteps()) zoomCombo_->addItem(QStringLiteral("x%1").arg(z), z);
  zoomCombo_->setToolTip(tr("Zoom (synchronised between the views; wheel / drag in the picture)"));
  toolbar_->addWidget(zoomCombo_);
  connect(zoomCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int i) { viewGroup_->setZoom(zoomCombo_->itemData(i).toDouble()); });
  connect(viewGroup_, &YuvViewGroup::zoomChanged, this, [this](double z) {
    int best = 0;
    for (int i = 1; i < zoomCombo_->count(); ++i)
      if (std::fabs(zoomCombo_->itemData(i).toDouble() - z) < 1e-6) best = i;
    const bool b = zoomCombo_->blockSignals(true);
    zoomCombo_->setCurrentIndex(z > 0 ? best : 0);
    zoomCombo_->blockSignals(b);
  });
  gridCombo_ = new QComboBox(toolbar_);
  gridCombo_->addItem(tr("No grid"), 0);
  for (int g : {4, 8, 16, 32, 64, 128}) gridCombo_->addItem(tr("Grid %1").arg(g), g);
  gridCombo_->setToolTip(tr("Block grid overlay"));
  toolbar_->addWidget(gridCombo_);
  connect(gridCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) { viewGroup_->setGridSize(gridCombo_->itemData(i).toInt()); });
  sideBySideAction_ = new QAction(Icons::icon(QStringLiteral("compare")), tr("Side by side"), this);
  sideBySideAction_->setCheckable(true);
  sideBySideAction_->setChecked(true);
  sideBySideAction_->setToolTip(tr("Side by side ([A | Diff] [B | RAW]) or one tab set"));
  toolbar_->addAction(sideBySideAction_);
  connect(sideBySideAction_, &QAction::toggled, this, &VqEstimatorModule::setSideBySide);
  toolbar_->addSeparator();

  toolbar_->addWidget(new QLabel(tr(" Diff "), toolbar_));
  diffMode_ = new QComboBox(toolbar_);
  diffMode_->addItems({tr("none"), tr("absolute"), tr("amplified"), tr("temperature")});
  diffMode_->setCurrentIndex(int(vq::DiffView::Heatmap));
  diffPair_ = new QComboBox(toolbar_);
  diffPair_->addItems({QStringLiteral("A - RAW"), QStringLiteral("B - RAW"), QStringLiteral("A - B")});
  diffComp_ = new QComboBox(toolbar_);
  diffComp_->addItems({QStringLiteral("Y"), QStringLiteral("U"), QStringLiteral("V")});
  diffAmp_ = new QComboBox(toolbar_);
  for (int a : {2, 4, 8, 16, 32}) diffAmp_->addItem(QStringLiteral("x%1").arg(a), a);
  diffAmp_->setCurrentIndex(1);
  diffMode_->setToolTip(tr("Difference mode"));
  diffPair_->setToolTip(tr("Pictures compared in the Diff view"));
  diffComp_->setToolTip(tr("Component of the difference"));
  diffAmp_->setToolTip(tr("Amplification (amplified / temperature)"));
  for (QComboBox* c : {diffMode_, diffPair_, diffComp_, diffAmp_}) {
    toolbar_->addWidget(c);
    connect(c, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
      refreshTabTitles();
      requestFrame();
    });
  }
  toolbar_->addSeparator();

  roiAction_ = new QAction(Icons::icon(QStringLiteral("blocks")), tr("ROI"), this);
  roiAction_->setCheckable(true);
  roiAction_->setToolTip(tr("Draw a region of interest with the mouse; metrics are computed on the ROI only"));
  toolbar_->addAction(roiAction_);
  connect(roiAction_, &QAction::toggled, viewGroup_, &YuvViewGroup::setRoiMode);
  roiEdit_ = new QLineEdit(toolbar_);
  roiEdit_->setPlaceholderText(QStringLiteral("x;y;w;h"));
  roiEdit_->setToolTip(tr("ROI as x;y;w;h in reference pixels (empty = full frame)"));
  roiEdit_->setMaximumWidth(130);
  toolbar_->addWidget(roiEdit_);
  connect(roiEdit_, &QLineEdit::editingFinished, this, [this]() {
    const QStringList p = roiEdit_->text().split(QLatin1Char(';'), compat::skipEmptyParts());
    QRect r;
    if (p.size() == 4) r = QRect(p[0].trimmed().toInt(), p[1].trimmed().toInt(), p[2].trimmed().toInt(), p[3].trimmed().toInt());
    if (r != roi_) {
      setRoi(r);
      if (!result_.names.isEmpty()) scheduleAutoRun();
    }
  });
  clearRoiAction_ = new QAction(Icons::icon(QStringLiteral("clear")), tr("Clear ROI"), this);
  toolbar_->addAction(clearRoiAction_);
  connect(clearRoiAction_, &QAction::triggered, this, [this]() {
    setRoi(QRect());
    if (!result_.names.isEmpty()) scheduleAutoRun();
  });
  toolbar_->addSeparator();

  QAction* first = toolbar_->addAction(style()->standardIcon(QStyle::SP_MediaSkipBackward), tr("First frame"));
  QAction* prev = toolbar_->addAction(Icons::icon(QStringLiteral("step_back")), tr("Previous frame"));
  playAction_ = toolbar_->addAction(Icons::icon(QStringLiteral("run")), tr("Play"));
  playAction_->setCheckable(true);
  QAction* next = toolbar_->addAction(Icons::icon(QStringLiteral("step_forward")), tr("Next frame"));
  QAction* last = toolbar_->addAction(style()->standardIcon(QStyle::SP_MediaSkipForward), tr("Last frame"));
  connect(first, &QAction::triggered, this, [this]() { navigate(0); });
  connect(prev, &QAction::triggered, this, [this]() { navigate(current_ - 1); });
  connect(next, &QAction::triggered, this, [this]() { navigate(current_ + 1); });
  connect(last, &QAction::triggered, this, [this]() { navigate(frameCount_ - 1); });
  connect(playAction_, &QAction::toggled, this, [this](bool on) {
    playAction_->setIcon(Icons::icon(on ? QStringLiteral("pause") : QStringLiteral("run")));
    if (on) {
      const double fps = display_ ? display_->fps() : 25.0;
      playTimer_->start(int(1000.0 / std::max(1.0, fps)));
    } else {
      playTimer_->stop();
    }
  });
  frameSpin_ = new QSpinBox(toolbar_);
  frameSpin_->setRange(0, 0);
  frameSpin_->setToolTip(tr("Displayed frame"));
  toolbar_->addWidget(frameSpin_);
  frameLabel_ = new QLabel(QStringLiteral(" / 0 "), toolbar_);
  toolbar_->addWidget(frameLabel_);
  connect(frameSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
    if (v != current_) navigate(v);
  });
  toolbar_->addSeparator();
  toolbar_->addAction(exportAction_);
}

QWidget* VqEstimatorModule::buildGraphicsPanel() {
  auto* panel = new QWidget(workspace_);
  auto* v = new QVBoxLayout(panel);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  auto* bar = new QHBoxLayout();
  metricCombo_ = new QComboBox(panel);
  for (int m = 0; m < vq::kMetricCount; ++m) metricCombo_->addItem(vq::metricName(Metric(m)), m);
  metricCombo_->setToolTip(tr("Metric shown in the graph and the Frames table"));
  graphComp_ = new QComboBox(panel);
  graphComp_->addItem(QStringLiteral("YUV"), 3);
  graphComp_->addItem(QStringLiteral("Y"), 0);
  graphComp_->addItem(QStringLiteral("U"), 1);
  graphComp_->addItem(QStringLiteral("V"), 2);
  graphComp_->setToolTip(tr("Component (YUV = plane-size weighted average)"));
  auto* metricsButton = new QToolButton(panel);
  metricsButton->setText(tr("Computed metrics"));
  metricsButton->setPopupMode(QToolButton::InstantPopup);
  auto* menu = new QMenu(metricsButton);
  for (int m = 0; m < vq::kMetricCount; ++m) {
    QAction* a = menu->addAction(vq::metricName(Metric(m)));
    a->setCheckable(true);
    a->setChecked((metricMask_ & (1u << m)) != 0);
    if (Metric(m) == Metric::Vmaf && !vq::vmafAvailable()) {
      a->setEnabled(false);
      a->setChecked(false);
      a->setText(tr("VMAF (not available in this build)"));
    }
    metricActions_[m] = a;
    connect(a, &QAction::toggled, this, [this, m](bool on) {
      if (on)
        metricMask_ |= 1u << m;
      else
        metricMask_ &= ~(1u << m);
      resultsStale_ = true;
      updateActions();
    });
  }
  metricsButton->setMenu(menu);
  barsAction_ = new QAction(Icons::icon(QStringLiteral("blocks")), tr("Frame sizes"), this);
  barsAction_->setCheckable(true);
  barsAction_->setChecked(true);
  barsAction_->setToolTip(tr("Show the frame-size bars of A and B (encoded inputs)"));
  auto* barsButton = new QToolButton(panel);
  barsButton->setDefaultAction(barsAction_);
  auto* fitButton = new QToolButton(panel);
  fitButton->setIcon(Icons::icon(QStringLiteral("zoom_fit")));
  fitButton->setToolTip(tr("Show all frames"));
  bar->addWidget(new QLabel(tr("Metric:"), panel));
  bar->addWidget(metricCombo_);
  bar->addWidget(graphComp_);
  bar->addWidget(barsButton);
  bar->addWidget(fitButton);
  bar->addWidget(metricsButton);
  bar->addStretch(1);
  v->addLayout(bar);

  auto* split = new QSplitter(Qt::Horizontal, panel);
  valueTabs_ = new QTabWidget(split);
  valueTabs_->setDocumentMode(true);
  streamValues_ = new VqStreamInfoTree(valueTabs_);
  frameValues_ = new VqStreamInfoTree(valueTabs_);
  for (VqStreamInfoTree* t : {streamValues_, frameValues_}) {
    t->setPlaceholderText(tr("Run the comparison to see values"));
    t->setColumnHidden(2, true);
  }
  valueTabs_->addTab(streamValues_, tr("stream"));
  valueTabs_->addTab(frameValues_, tr("frame"));
  chart_ = new VqFrameChart(split);
  chart_->setXFormat(VqFrameChart::XFormat::Index);
  chart_->setPlaceholderText(tr("Open a RAW reference and Stream A (and/or B), then Run"));
  split->addWidget(valueTabs_);
  split->addWidget(chart_);
  split->setStretchFactor(0, 0);
  split->setStretchFactor(1, 1);
  split->setSizes({230, 900});
  v->addWidget(split, 1);

  connect(metricCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
    tableModel_->setMetric(graphMetric());
    refreshChart();
    refreshValueTrees();
  });
  connect(graphComp_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { refreshChart(); });
  connect(barsAction_, &QAction::toggled, chart_, &VqFrameChart::setBarsVisible);
  connect(fitButton, &QToolButton::clicked, this, [this]() { chart_->setView(0, 0); });
  connect(chart_, &VqFrameChart::cursorRequested, this, [this](double x) { navigate(qint64(std::llround(x))); });
  return panel;
}

void VqEstimatorModule::setSideBySide(bool on) {
  if (sideBySideAction_ && sideBySideAction_->isChecked() != on) {
    sideBySideAction_->setChecked(on);
    return;
  }
  const int curLeft = leftTabs_->currentIndex();
  leftTabs_->clear();
  rightTabs_->clear();
  if (on) {
    leftTabs_->addTab(views_[kViewA], QString());
    leftTabs_->addTab(views_[kViewDiff], QString());
    rightTabs_->addTab(views_[kViewB], QString());
    rightTabs_->addTab(views_[kViewRaw], QString());
    rightTabs_->setVisible(true);
  } else {
    for (int i : {kViewA, kViewDiff, kViewB, kViewRaw}) leftTabs_->addTab(views_[i], QString());
    rightTabs_->setVisible(false);
    leftTabs_->setCurrentIndex(qMax(0, curLeft));
  }
  refreshTabTitles();
}

void VqEstimatorModule::refreshTabTitles() {
  if (!leftTabs_) return;
  auto label = [this](int view) -> QString {
    switch (view) {
      case kViewA:
        return QStringLiteral("A : %1").arg(inputs_[SlotA].isSet() ? QFileInfo(inputs_[SlotA].path).fileName() : tr("(none)"));
      case kViewB:
        return QStringLiteral("B : %1").arg(inputs_[SlotB].isSet() ? QFileInfo(inputs_[SlotB].path).fileName() : tr("(none)"));
      case kViewRaw:
        return QStringLiteral("RAW : %1").arg(inputs_[SlotRaw].isSet() ? QFileInfo(inputs_[SlotRaw].path).fileName() : tr("(none)"));
      default:
        return QStringLiteral("Diff : %1").arg(diffMode_ ? diffMode_->currentText() : QString());
    }
  };
  for (QTabWidget* t : {leftTabs_, rightTabs_})
    for (int i = 0; i < t->count(); ++i)
      for (int v = 0; v < 4; ++v)
        if (t->widget(i) == views_[v]) t->setTabText(i, label(v));
}

// ------------------------------------------------------------------------------------------------ inputs

bool VqEstimatorModule::acceptsSource(const QString& pathOrUrl) const {
  const QString ext = QFileInfo(pathOrUrl).suffix().toLower();
  return vq::looksLikeRawVideo(pathOrUrl) || !ext.isEmpty();
}

bool VqEstimatorModule::openSource(const QString& pathOrUrl, QString* error) {
  if (!ModuleWidget::openSource(pathOrUrl, error)) return false;
  if (demo_) {
    for (int s = 0; s < vq::SlotCount; ++s) inputs_[s] = vq::InputSpec();
    probeValid_[0] = probeValid_[1] = false;
    result_ = vq::RunResult();
    tableModel_->setSource(&result_);
    demo_ = false;
  }
  const QString path = currentSource();
  vq::InputSpec spec = vq::makeInputSpec(path);
  int slot = -1;
  if (spec.raw && !inputs_[SlotRaw].isSet())
    slot = SlotRaw;
  else if (!inputs_[SlotA].isSet())
    slot = SlotA;
  else if (!inputs_[SlotB].isSet())
    slot = SlotB;
  else
    slot = SlotB;  // replace B
  return setInput(slot, spec, error);
}

void VqEstimatorModule::closeSource() {
  cancelRun();
  for (int s = 0; s < vq::SlotCount; ++s) inputs_[s] = vq::InputSpec();
  probeValid_[0] = probeValid_[1] = false;
  result_ = vq::RunResult();
  tableModel_->setSource(&result_);
  reopenDisplay();
  updateInfoPanel(SlotA);
  updateInfoPanel(SlotB);
  refreshResultViews();
  ModuleWidget::closeSource();
}

vq::InputSpec VqEstimatorModule::input(int slot) const { return slot >= 0 && slot < vq::SlotCount ? inputs_[slot] : vq::InputSpec(); }

void VqEstimatorModule::clearInput(int slot) {
  if (slot < 0 || slot >= vq::SlotCount) return;
  inputs_[slot] = vq::InputSpec();
  if (slot != SlotRaw) probeValid_[slot] = false;
  reopenDisplay();
  if (slot != SlotRaw) updateInfoPanel(slot);
  resultsStale_ = true;
  refreshChart();
  updateActions();
}

bool VqEstimatorModule::setInput(int slot, const vq::InputSpec& spec, QString* error) {
  if (slot < 0 || slot >= vq::SlotCount) return false;
  if (!spec.raw && !vq::mediaDecodingAvailable()) {
    if (error) *error = tr("%1: FFmpeg decoding is not available in this build; use raw YUV inputs").arg(spec.path);
    return false;
  }
  const vq::InputSpec previous = inputs_[slot];
  inputs_[slot] = spec;
  // validate the input with a reader of its own (cheap: raw = header/size, decoded = first frame)
  {
    vq::FrameReader probe;
    const mats::Status s = probe.open(spec);
    if (!s.ok()) {
      inputs_[slot] = previous;
      const QString msg = tr("%1 (%2): %3").arg(slotName(slot), spec.path, QString::fromStdString(s.message()));
      if (error) *error = msg;
      emitEvent(mats::Severity::Warning, QStringLiteral("vq"), QStringLiteral("input_error"), msg);
      return false;
    }
  }
  if (slot != SlotRaw) probeValid_[slot] = false;
  reopenDisplay();
  if (slot != SlotRaw) {
    updateInfoPanel(slot);
    if (!spec.raw) startProbe(slot);
  }
  resultsStale_ = true;
  Q_EMIT statusMessage(tr("VQ Estimator: %1 = %2 (%3)").arg(slotName(slot), spec.path, spec.describe()));
  updateActions();
  scheduleAutoRun();
  return true;
}

void VqEstimatorModule::openDialog(int slot) {
  const QString path = QFileDialog::getOpenFileName(this, tr("Open %1").arg(slotName(slot)), inputs_[slot].path, fileFilter());
  if (path.isEmpty()) return;
  vq::InputSpec spec = vq::makeInputSpec(path);
  if (spec.raw && !spec.yuv.y4m) {
    YuvFormatDialog dlg(path, spec.yuv, 0, this);
    if (dlg.exec() != QDialog::Accepted) return;
    spec.yuv = dlg.format();
    spec.frameOffset = dlg.frameOffset();
  }
  if (demo_) {
    for (int s = 0; s < vq::SlotCount; ++s) inputs_[s] = vq::InputSpec();
    probeValid_[0] = probeValid_[1] = false;
    demo_ = false;
  }
  QString err;
  if (!setInput(slot, spec, &err)) QMessageBox::warning(this, title(), err);
}

void VqEstimatorModule::formatDialog(int slot) {
  vq::InputSpec spec = inputs_[slot];
  if (!spec.isSet()) {
    openDialog(slot);
    return;
  }
  mats::yuv::YuvFormat fmt = spec.yuv;
  if (!spec.raw) fmt = vq::makeInputSpec(spec.path + QStringLiteral(".yuv")).yuv;
  YuvFormatDialog dlg(spec.path, fmt, spec.frameOffset, this);
  if (dlg.exec() != QDialog::Accepted) return;
  if (spec.raw) spec.yuv = dlg.format();
  spec.frameOffset = dlg.frameOffset();
  QString err;
  if (!setInput(slot, spec, &err)) QMessageBox::warning(this, title(), err);
}

void VqEstimatorModule::reopenDisplay() {
  ++displayGeneration_;
  display_ = std::make_shared<vq::DisplaySources>();
  const QString errors = display_->open(inputs_);
  if (!errors.isEmpty()) Q_EMIT statusMessage(errors);
  const qint64 n = display_->frameCount();
  frameCount_ = n > 0 ? n : 0;
  current_ = qBound<qint64>(0, current_, qMax<qint64>(0, frameCount_ - 1));
  const bool b = frameSpin_->blockSignals(true);
  frameSpin_->setRange(0, int(qMax<qint64>(0, frameCount_ - 1)));
  frameSpin_->setValue(int(current_));
  frameSpin_->blockSignals(b);
  frameLabel_->setText(QStringLiteral(" / %1 ").arg(frameCount_));
  for (int s = 0; s < vq::SlotCount; ++s) {
    const int view = s == SlotA ? kViewA : s == SlotB ? kViewB : kViewRaw;
    if (!inputs_[s].isSet()) views_[view]->clearImage();
  }
  // show something useful in each pane: B when set, else RAW; A when set, else Diff
  if (rightTabs_->isVisible()) {
    if (inputs_[SlotB].isSet())
      rightTabs_->setCurrentWidget(views_[kViewB]);
    else if (inputs_[SlotRaw].isSet())
      rightTabs_->setCurrentWidget(views_[kViewRaw]);
  }
  refreshTabTitles();
  requestFrame();
}

void VqEstimatorModule::updateInfoPanel(int slot) {
  if (slot != SlotA && slot != SlotB) return;
  VqStreamInfoTree* tree = infoTree_[slot];
  const vq::InputSpec& spec = inputs_[slot];
  if (!spec.isSet()) {
    tree->clearInfo();
    return;
  }
  if (probeValid_[slot] && probes_[slot].ok) {
    vq::fillEncodedInfo(tree, probes_[slot], true);
    return;
  }
  vq::FrameReader r;
  if (!r.open(spec).ok()) {
    tree->clearInfo();
    tree->addRow(nullptr, tr("error"), tr("cannot open %1").arg(spec.path));
    return;
  }
  const mats::StreamDescriptor* v = r.descriptor().firstVideo();
  vq::fillPlainInfo(tree, spec, r.width(), r.height(), r.pixelFormat(), r.fps(), r.frameCount(), v ? QString::fromStdString(v->codec) : QString());
  if (!spec.raw) {
    if (probeValid_[slot] && !probes_[slot].ok)
      tree->addRow(nullptr, tr("bitstream"), probes_[slot].error);
    else
      tree->addRow(nullptr, tr("bitstream"), tr("analysing..."));
  }
}

void VqEstimatorModule::startProbe(int slot) {
  if (probeCancel_[slot]) probeCancel_[slot]->store(true);
  auto cancel = std::make_shared<std::atomic<bool>>(false);
  probeCancel_[slot] = cancel;
  const int gen = ++probeGeneration_[slot];
  const QString path = inputs_[slot].path;
  setBusy(true);
  async_.run<vq::EsProbeResult>([path, cancel]() { return vq::probeEncodedStream(path, cancel.get()); },
                                [this, slot, gen](const vq::EsProbeResult& r) {
                                  setBusy(false);
                                  if (gen != probeGeneration_[slot]) return;
                                  probes_[slot] = r;
                                  probeValid_[slot] = true;
                                  updateInfoPanel(slot);
                                  refreshChart();
                                  QVector<char> types[2];
                                  for (int s = 0; s < 2; ++s)
                                    if (probeValid_[s] && probes_[s].ok)
                                      for (const vq::EsPicture& p : probes_[s].pictures)
                                        if (p.displayIndex >= inputs_[s].frameOffset) types[s].append(p.type);
                                  tableModel_->setFrameTypes(types[0], types[1]);
                                  if (!r.ok && r.error != QLatin1String("cancelled"))
                                    emitEvent(mats::Severity::Info, QStringLiteral("vq"), QStringLiteral("bitstream_analysis"),
                                              tr("%1: no bitstream statistics (%2)").arg(slotName(slot), r.error));
                                });
}

// ------------------------------------------------------------------------------------------------ display

vq::DisplayRequest VqEstimatorModule::displayRequest() const {
  vq::DisplayRequest req;
  req.index = current_;
  req.diff = vq::DiffView(diffMode_->currentIndex());
  req.pair = vq::DiffPair(diffPair_->currentIndex());
  if (!inputs_[SlotRaw].isSet() && req.pair != vq::DiffPair::AB) req.pair = vq::DiffPair::AB;
  req.plane = diffComp_->currentIndex();
  req.amplification = diffAmp_->currentData().toDouble();
  return req;
}

void VqEstimatorModule::requestFrame() {
  if (!display_) return;
  if (loading_) {
    reloadPending_ = true;
    return;
  }
  loading_ = true;
  reloadPending_ = false;
  const std::shared_ptr<vq::DisplaySources> src = display_;
  const vq::DisplayRequest req = displayRequest();
  const int gen = displayGeneration_;
  async_.run<vq::DisplayResult>([src, req]() { return src->load(req); }, [this, gen](const vq::DisplayResult& r) {
    loading_ = false;
    if (gen == displayGeneration_) applyDisplay(r);
    if (reloadPending_ || gen != displayGeneration_ || r.index != current_) requestFrame();
  });
}

void VqEstimatorModule::applyDisplay(const vq::DisplayResult& r) {
  shown_ = r;
  const int viewOf[3] = {kViewA, kViewB, kViewRaw};
  for (int s = 0; s < vq::SlotCount; ++s) {
    YuvImageView* v = views_[viewOf[s]];
    if (!r.image[s].isNull())
      v->setImage(r.image[s]);
    else if (inputs_[s].isSet()) {
      v->clearImage();
      v->setPlaceholderText(r.error[s].isEmpty() ? tr("no picture") : r.error[s]);
    }
  }
  if (!r.diff.isNull()) {
    views_[kViewDiff]->setImage(r.diff);
  } else {
    views_[kViewDiff]->clearImage();
    views_[kViewDiff]->setPlaceholderText(tr("Diff: %1").arg(r.diffLabel.isEmpty() ? tr("none") : r.diffLabel));
  }
  views_[kViewDiff]->setCaption(r.diff.isNull() ? QString() : r.diffLabel);
  statusDiff_->setText(r.diffMeanAbs >= 0 ? tr("Diff mean |d|: %1").arg(r.diffMeanAbs, 0, 'f', 3) : QString());
  statusFrame_->setText(tr("Disp: %1").arg(r.index));
}

void VqEstimatorModule::navigate(qint64 index) {
  if (frameCount_ <= 0) return;
  index = qBound<qint64>(0, index, frameCount_ - 1);
  current_ = index;
  const bool b = frameSpin_->blockSignals(true);
  frameSpin_->setValue(int(index));
  frameSpin_->blockSignals(b);
  chart_->setCursorX(double(index));
  if (table_->currentIndex().row() != index && index < tableModel_->rowCount()) {
    const bool tb = table_->selectionModel()->blockSignals(true);
    table_->selectRow(int(index));
    table_->selectionModel()->blockSignals(tb);
  }
  refreshValueTrees();
  requestFrame();
  Q_EMIT streamTimeChanged(display_ ? double(index) / std::max(1.0, display_->fps()) : -1.0);
}

void VqEstimatorModule::setCurrentFrame(qint64 index) { navigate(index); }

void VqEstimatorModule::updateStatus(int x, int y) {
  if (x < 0) {
    statusPos_->clear();
    return;
  }
  statusPos_->setText(tr("Pos: %1x%2").arg(x).arg(y));
  QStringList parts;
  static const char* names[] = {"A", "B", "RAW"};
  for (int s = 0; s < vq::SlotCount; ++s) {
    const auto& f = shown_.frame[s];
    if (!f || x >= f->width || y >= f->height) continue;
    const mats::yuv::PixelValues pv = mats::yuv::pixelValues(*f, x, y);
    parts << QStringLiteral("%1: %2 %3 %4").arg(QLatin1String(names[s])).arg(pv.yv).arg(pv.u).arg(pv.v);
  }
  statusValues_->setText(parts.join(QStringLiteral("   ")));
}

void VqEstimatorModule::setRoi(const QRect& roi) {
  roi_ = roi.isValid() && roi.width() > 0 && roi.height() > 0 ? roi : QRect();
  viewGroup_->setRoi(roi_);
  roiEdit_->setText(roi_.isNull() ? QString() : QStringLiteral("%1;%2;%3;%4").arg(roi_.x()).arg(roi_.y()).arg(roi_.width()).arg(roi_.height()));
  resultsStale_ = true;
  updateActions();
}

// ------------------------------------------------------------------------------------------------ run

bool VqEstimatorModule::canRun() const {
  const bool haveRaw = inputs_[SlotRaw].isSet();
  if (haveRaw) return inputs_[SlotA].isSet() || inputs_[SlotB].isSet();
  return inputs_[SlotA].isSet() && inputs_[SlotB].isSet();
}

void VqEstimatorModule::setAutoRun(bool on) { autoRunAction_->setChecked(on); }

void VqEstimatorModule::scheduleAutoRun() {
  if (autoRunAction_ && autoRunAction_->isChecked() && canRun()) autoRunTimer_->start();
}

void VqEstimatorModule::setBusy(bool on) {
  const bool was = busyCount_ > 0;
  busyCount_ = qMax(0, busyCount_ + (on ? 1 : -1));
  const bool now = busyCount_ > 0;
  if (was != now) Q_EMIT busyChanged(now);
}

void VqEstimatorModule::startRun() {
  if (running_) {
    restartPending_ = true;  // restart once the running job has returned
    if (cancel_) cancel_->store(true);
    return;
  }
  if (!canRun()) {
    Q_EMIT statusMessage(tr("VQ Estimator: open a RAW reference and Stream A/B (or A and B without RAW) first"));
    return;
  }
  vq::RunConfig cfg;
  cfg.raw = inputs_[SlotRaw];
  cfg.a = inputs_[SlotA];
  cfg.b = inputs_[SlotB];
  cfg.metrics = metricMask_;
  cfg.roi = roi_;
  if (cfg.metrics == 0) cfg.metrics = 1u << int(Metric::Psnr);
  // live result skeleton (same comparison naming as runComparison)
  live_ = vq::RunResult();
  if (cfg.raw.isSet()) {
    if (cfg.a.isSet()) live_.names << QStringLiteral("A - RAW");
    if (cfg.b.isSet()) live_.names << QStringLiteral("B - RAW");
  } else {
    live_.names << QStringLiteral("B - A");
  }
  live_.frames.assign(size_t(live_.names.size()), {});
  live_.metrics = cfg.metrics;
  tableModel_->setSource(&live_);
  cancel_ = std::make_shared<std::atomic<bool>>(false);
  running_ = true;
  resultsStale_ = false;
  progress_->setValue(0);
  progress_->setVisible(true);
  setBusy(true);
  updateActions();
  Q_EMIT statusMessage(tr("VQ Estimator: computing %1...").arg(live_.names.join(QStringLiteral(", "))));

  struct Outcome {
    vq::RunResult result;
    QString error;
  };
  struct Throttle {
    std::mutex mutex;
    std::vector<std::vector<mats::quality::FrameMetrics>> buffer;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
  };
  auto throttle = std::make_shared<Throttle>();
  auto cancel = cancel_;
  vq::FrameCallback onFrame = [this, throttle](int64_t index, int64_t total, const std::vector<mats::quality::FrameMetrics>& f) {
    std::vector<std::vector<mats::quality::FrameMetrics>> batch;
    {
      std::lock_guard<std::mutex> lock(throttle->mutex);
      throttle->buffer.push_back(f);
      const auto now = std::chrono::steady_clock::now();
      if (now - throttle->last < std::chrono::milliseconds(120) && index + 1 != total) return;
      throttle->last = now;
      batch.swap(throttle->buffer);
    }
    const qint64 t = total;
    QMetaObject::invokeMethod(this, [this, batch, t]() { onRunBatch(batch, t); }, Qt::QueuedConnection);
  };
  async_.run<Outcome>(
      [cfg, cancel, onFrame]() {
        Outcome o;
        const mats::Status s = vq::runComparison(cfg, cancel.get(), onFrame, &o.result);
        if (!s.ok()) o.error = QString::fromStdString(s.message());
        return o;
      },
      [this](const Outcome& o) { onRunFinished(o.result, o.error); });
}

void VqEstimatorModule::cancelRun() {
  restartPending_ = false;
  if (cancel_) cancel_->store(true);
  autoRunTimer_->stop();
}

void VqEstimatorModule::onRunBatch(const std::vector<std::vector<mats::quality::FrameMetrics>>& batch, qint64 total) {
  if (!running_) return;
  const int oldRows = tableModel_->rowCount();
  for (const auto& perComparison : batch)
    for (size_t k = 0; k < perComparison.size() && k < live_.frames.size(); ++k) live_.frames[k].push_back(perComparison[k]);
  tableModel_->rowsAppended(oldRows);
  const qint64 done = live_.frames.empty() ? 0 : qint64(live_.frames.front().size());
  progress_->setValue(total > 0 ? int(100 * done / total) : 0);
  progress_->setFormat(total > 0 ? QStringLiteral("%1 / %2").arg(done).arg(total) : QString::number(done));
  refreshChart();
}

void VqEstimatorModule::onRunFinished(const vq::RunResult& r, const QString& error) {
  running_ = false;
  progress_->setVisible(false);
  setBusy(false);
  if (restartPending_) {
    restartPending_ = false;
    tableModel_->setSource(&result_);
    startRun();
    return;
  }
  if (!error.isEmpty()) {
    emitEvent(mats::Severity::Error, QStringLiteral("vq"), QStringLiteral("run_failed"), error);
    Q_EMIT statusMessage(tr("VQ Estimator: %1").arg(error));
    tableModel_->setSource(&result_);
    updateActions();
    Q_EMIT runFinished(false);
    return;
  }
  result_ = r;
  tableModel_->setSource(&result_);
  refreshResultViews();
  QStringList parts;
  for (int k = 0; k < result_.names.size(); ++k) {
    const double ap = vq::sequenceValue(result_.sequence[size_t(k)], Metric::Psnr, 0, true);
    if (std::isfinite(ap)) parts << tr("%1 APSNR(Y) %2 dB").arg(result_.names[k]).arg(ap, 0, 'f', 3);
  }
  const QString msg = tr("VQ Estimator: %1 frames compared%2%3")
                          .arg(result_.framesCompared)
                          .arg(result_.cancelled ? tr(" (cancelled)") : QString())
                          .arg(parts.isEmpty() ? QString() : QStringLiteral(" - ") + parts.join(QStringLiteral(", ")));
  Q_EMIT statusMessage(msg);
  emitEvent(mats::Severity::Info, QStringLiteral("vq"), QStringLiteral("run_done"), msg);
  updateActions();
  Q_EMIT runFinished(!result_.cancelled);
}

// ------------------------------------------------------------------------------------------------ result views

vq::Metric VqEstimatorModule::graphMetric() const { return Metric(metricCombo_->currentData().toInt()); }
int VqEstimatorModule::graphComponent() const { return graphComp_->currentData().toInt(); }

void VqEstimatorModule::setGraphMetric(vq::Metric m) { metricCombo_->setCurrentIndex(metricCombo_->findData(int(m))); }

void VqEstimatorModule::refreshResultViews() {
  tableModel_->setMetric(graphMetric());
  refreshChart();
  refreshValueTrees();
  refreshSummary();
}

void VqEstimatorModule::refreshChart() {
  const vq::RunResult& r = running_ ? live_ : result_;
  const Metric m = graphMetric();
  const int comp = vq::hasPlanes(m) ? graphComponent() : 0;
  static const char* compNames[] = {"Y", "U", "V", "YUV"};
  QVector<VqFrameChart::LineSeries> lines;
  for (int k = 0; k < r.names.size() && size_t(k) < r.frames.size(); ++k) {
    VqFrameChart::LineSeries l;
    l.name = QStringLiteral("%1: %2").arg(QLatin1String(compNames[comp]), r.names[k]);
    l.color = kLineColors[k % 3];
    l.decimals = vq::metricDecimals(m);
    l.scaleGroup = 0;
    const auto& fr = r.frames[size_t(k)];
    l.x.reserve(int(fr.size()));
    l.y.reserve(int(fr.size()));
    for (size_t i = 0; i < fr.size(); ++i) {
      double v = vq::metricValue(fr[i], m, comp, r.chromaWeight);
      if (std::isinf(v)) v = 100.0;  // identical frames: PSNR capped for plotting
      l.x.append(double(i));
      l.y.append(v);
    }
    lines.append(l);
  }
  QVector<VqFrameChart::BarSeries> bars;
  for (int s = 0; s < 2; ++s) {
    if (!inputs_[s].isSet() || !probeValid_[s] || !probes_[s].ok) continue;
    VqFrameChart::BarSeries b;
    b.name = tr("%1 size").arg(slotName(s));
    b.light = s == 1;
    const int off = inputs_[s].frameOffset;
    for (const vq::EsPicture& p : probes_[s].pictures) {
      if (p.displayIndex < off) continue;
      b.x.append(double(p.displayIndex - off));
      b.value.append(double(p.bytes));
      b.type.append(p.type);
    }
    bars.append(b);
  }
  chart_->setLineSeries(lines);
  chart_->setBarSeries(bars);
  chart_->setCursorX(frameCount_ > 0 ? double(current_) : std::numeric_limits<double>::quiet_NaN());
}

void VqEstimatorModule::refreshValueTrees() {
  const vq::RunResult& r = running_ ? live_ : result_;
  const Metric m = graphMetric();
  static const char* comps[] = {"Y", "U", "V", "Avg"};
  const bool dark = ThemeManager::instance().isDark();
  // per comparison min / max over frames for the tint
  streamValues_->clearInfo();
  frameValues_->clearInfo();
  valueTabs_->setTabText(1, tr("frame %1").arg(current_));
  for (int k = 0; k < r.names.size() && size_t(k) < r.frames.size(); ++k) {
    QTreeWidgetItem* ss = streamValues_->addSection(r.names[k]);
    QTreeWidgetItem* fs = frameValues_->addSection(r.names[k]);
    const auto& fr = r.frames[size_t(k)];
    for (int c = 0; c < 4; ++c) {
      if (!vq::hasPlanes(m) && c > 0 && c < 3) continue;
      double lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest(), sum = 0;
      int n = 0;
      for (const auto& fm : fr) {
        const double v = vq::metricValue(fm, m, c, r.chromaWeight);
        if (!std::isfinite(v)) continue;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
        sum += v;
        ++n;
      }
      const double mean = n ? sum / n : std::numeric_limits<double>::quiet_NaN();
      auto tint = [&](double v) {
        if (!std::isfinite(v) || hi <= lo) return vq::VqFrameTableModel::scaleColor(0.75, dark);
        double t = (v - lo) / (hi - lo);
        if (!vq::higherIsBetter(m)) t = 1.0 - t;
        return vq::VqFrameTableModel::scaleColor(t, dark);
      };
      QTreeWidgetItem* it = streamValues_->addRow(ss, QLatin1String(comps[c]), fmtValue(mean, m));
      VqStreamInfoTree::setValueTint(it, vq::VqFrameTableModel::scaleColor(k == 0 ? 0.8 : 0.35, dark));
      if (current_ >= 0 && size_t(current_) < fr.size()) {
        const double v = vq::metricValue(fr[size_t(current_)], m, c, r.chromaWeight);
        VqStreamInfoTree::setValueTint(frameValues_->addRow(fs, QLatin1String(comps[c]), fmtValue(v, m)), tint(v));
      }
    }
    if (m == Metric::Psnr && size_t(k) < r.sequence.size()) {
      for (int c = 0; c < 4; ++c)
        streamValues_->addRow(ss, QStringLiteral("APSNR %1").arg(QLatin1String(comps[c])), fmtValue(vq::sequenceValue(r.sequence[size_t(k)], m, c, true), m));
    }
  }
  streamValues_->expandAll();
  frameValues_->expandAll();
}

void VqEstimatorModule::refreshSummary() {
  const vq::RunResult& r = result_;
  QStringList headers{tr("Metric")};
  static const char* comps[] = {"Y", "U", "V", "Avg"};
  for (const QString& n : r.names)
    for (const char* c : comps) headers << QStringLiteral("%1 %2").arg(n, QLatin1String(c));
  summary_->setHeaders(headers);
  summary_->removeAllRows();
  QList<int> right;
  for (int i = 1; i < headers.size(); ++i) right << i;
  for (int mi = 0; mi < vq::kMetricCount; ++mi) {
    if (!(r.metrics & (1u << mi))) continue;
    const Metric m = Metric(mi);
    QStringList row{vq::metricName(m)};
    for (size_t k = 0; k < r.sequence.size(); ++k)
      for (int c = 0; c < 4; ++c) row << (!vq::hasPlanes(m) && c > 0 && c < 3 ? QStringLiteral("-") : fmtValue(vq::sequenceValue(r.sequence[k], m, c, false, r.chromaWeight), m));
    summary_->appendRow(row, right);
    if (m == Metric::Psnr) {
      QStringList ap{tr("APSNR")};
      for (size_t k = 0; k < r.sequence.size(); ++k)
        for (int c = 0; c < 4; ++c) ap << fmtValue(vq::sequenceValue(r.sequence[k], m, c, true), m);
      summary_->appendRow(ap, right);
      QStringList mn{tr("PSNR min")}, mx{tr("PSNR max")};
      for (size_t k = 0; k < r.sequence.size(); ++k)
        for (int c = 0; c < 4; ++c) {
          const RunningStats& st = c < 3 ? r.sequence[k].psnr[c] : r.sequence[k].psnrAvg;
          mn << (st.count() ? fmtValue(st.min(), m) : QStringLiteral("-"));
          mx << (st.count() ? fmtValue(st.max(), m) : QStringLiteral("-"));
        }
      summary_->appendRow(mn, right);
      summary_->appendRow(mx, right);
    }
  }
  QStringList note;
  if (r.names.isEmpty()) {
    note << tr("No results yet.");
  } else {
    note << tr("%1 frames compared at %2x%3%4").arg(r.framesCompared).arg(r.refWidth).arg(r.refHeight).arg(r.cancelled ? tr(" (cancelled)") : QString());
    note << (r.roi.isNull() ? tr("ROI: full frame") : tr("ROI: %1;%2;%3;%4").arg(r.roi.x()).arg(r.roi.y()).arg(r.roi.width()).arg(r.roi.height()));
    note << r.notes;
    if (!r.vmafStatus.isEmpty()) note << r.vmafStatus;
    note << tr("APSNR = PSNR of the mean MSE over all frames; averages exclude nothing (identical frames count as 100 dB).");
  }
  summaryNote_->setText(note.join(QLatin1Char('\n')));
}

void VqEstimatorModule::updateActions() {
  runAction_->setEnabled(canRun());
  cancelAction_->setEnabled(running_);
  exportAction_->setEnabled(!result_.names.isEmpty());
  clearRoiAction_->setEnabled(!roi_.isNull());
  diffPair_->setEnabled(inputs_[SlotRaw].isSet());
  runAction_->setToolTip(resultsStale_ && !result_.names.isEmpty() ? tr("Inputs / ROI / metrics changed: run again") : tr("Compute the selected metrics"));
}

// ------------------------------------------------------------------------------------------------ export

QString VqEstimatorModule::reportFileFilter() const { return tr("CSV per-frame results (*.csv);;JSON report (*.json)"); }

bool VqEstimatorModule::exportReport(const QString& path, QString* error) {
  if (path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) return writeCsv(path, error);
  return writeJson(path, error);
}

bool VqEstimatorModule::writeCsv(const QString& path, QString* error) const {
  std::ofstream f(path.toStdString(), std::ios::binary | std::ios::trunc);
  if (!f) {
    if (error) *error = tr("Cannot write %1").arg(path);
    return false;
  }
  mats::CsvWriter csv(f);
  static const char* comps[] = {"y", "u", "v", "avg"};
  std::vector<std::string> header{"frame"};
  std::vector<std::pair<int, int>> cols;  // metric, comp
  for (int mi = 0; mi < vq::kMetricCount; ++mi) {
    if (!(result_.metrics & (1u << mi))) continue;
    for (int c = 0; c < 4; ++c) {
      if (!vq::hasPlanes(Metric(mi)) && c != 0) continue;
      cols.emplace_back(mi, c);
    }
  }
  for (const QString& n : result_.names) {
    const std::string prefix = QString(n).remove(QLatin1Char(' ')).toStdString();
    for (const auto& mc : cols)
      header.push_back(prefix + "_" + vq::metricName(Metric(mc.first)).toLower().remove(QLatin1Char('-')).toStdString() + "_" + comps[mc.second]);
  }
  csv.row(header);
  const size_t frames = result_.frames.empty() ? 0 : result_.frames.front().size();
  for (size_t i = 0; i < frames; ++i) {
    csv.field(int64_t(i));
    for (size_t k = 0; k < result_.frames.size(); ++k)
      for (const auto& mc : cols) {
        const double v = vq::metricValue(result_.frames[k][i], Metric(mc.first), mc.second, result_.chromaWeight);
        if (std::isnan(v))
          csv.field(std::string());
        else if (std::isinf(v))
          csv.field(std::string("inf"));
        else
          csv.field(v, 6);
      }
    csv.endRow();
  }
  return bool(f);
}

bool VqEstimatorModule::writeJson(const QString& path, QString* error) const {
  mats::Json root = mats::Json::object();
  root.set("module", "vq_estimator");
  mats::Json inputs = mats::Json::object();
  static const char* names[] = {"A", "B", "RAW"};
  for (int s = 0; s < vq::SlotCount; ++s) {
    if (!inputs_[s].isSet()) continue;
    mats::Json in = mats::Json::object();
    in.set("path", inputs_[s].path.toStdString());
    in.set("type", inputs_[s].raw ? "raw" : "decoded");
    if (inputs_[s].raw) in.set("format", inputs_[s].yuv.describe());
    in.set("frame_offset", inputs_[s].frameOffset);
    if (s < 2 && probeValid_[s] && probes_[s].ok) {
      in.set("codec", probes_[s].codec.toStdString());
      in.set("stream_stats", probes_[s].stats.toJson(false));
      if (std::isfinite(probes_[s].ePsnr)) in.set("epsnr_estimate_db", probes_[s].ePsnr);
    }
    inputs.set(names[s], in);
  }
  root.set("inputs", inputs);
  if (!result_.roi.isNull())
    root.set("roi", mats::Json::object().set("x", result_.roi.x()).set("y", result_.roi.y()).set("w", result_.roi.width()).set("h", result_.roi.height()));
  root.set("frames_compared", mats::Json(double(result_.framesCompared)));
  mats::quality::MetricSet set = mats::quality::MetricSet::None;
  for (int mi = 0; mi < vq::kMetricCount; ++mi)
    if (result_.metrics & (1u << mi)) set = set | vq::metricFlag(Metric(mi));
  mats::Json comps = mats::Json::array();
  for (int k = 0; k < result_.names.size(); ++k) {
    mats::Json c = mats::Json::object();
    c.set("name", result_.names[k].toStdString());
    c.set("sequence", result_.sequence[size_t(k)].toJson(set));
    c.set("frames", mats::quality::toJson(result_.frames[size_t(k)], set));
    comps.push_back(c);
  }
  root.set("comparisons", comps);
  if (!result_.vmafStatus.isEmpty()) root.set("vmaf", result_.vmafStatus.toStdString());
  if (!root.writeFile(path.toStdString(), 2)) {
    if (error) *error = tr("Cannot write %1").arg(path);
    return false;
  }
  return true;
}

// ------------------------------------------------------------------------------------------------ state

QList<QAction*> VqEstimatorModule::toolbarActions() const { return {runAction_, cancelAction_, exportAction_}; }

QJsonObject VqEstimatorModule::saveState() const {
  QJsonObject o;
  o.insert(QStringLiteral("metrics"), int(metricMask_));
  o.insert(QStringLiteral("graphMetric"), metricCombo_->currentIndex());
  o.insert(QStringLiteral("graphComponent"), graphComp_->currentIndex());
  o.insert(QStringLiteral("diffMode"), diffMode_->currentIndex());
  o.insert(QStringLiteral("diffComponent"), diffComp_->currentIndex());
  o.insert(QStringLiteral("diffAmplification"), diffAmp_->currentIndex());
  o.insert(QStringLiteral("grid"), gridCombo_->currentIndex());
  o.insert(QStringLiteral("sideBySide"), sideBySideAction_->isChecked());
  o.insert(QStringLiteral("autoRun"), autoRunAction_->isChecked());
  o.insert(QStringLiteral("bars"), barsAction_->isChecked());
  return o;
}

void VqEstimatorModule::restoreState(const QJsonObject& o) {
  if (o.contains(QStringLiteral("metrics"))) {
    const unsigned mask = unsigned(o.value(QStringLiteral("metrics")).toInt());
    for (int m = 0; m < vq::kMetricCount; ++m)
      if (metricActions_[m] && metricActions_[m]->isEnabled()) metricActions_[m]->setChecked((mask & (1u << m)) != 0);
  }
  auto setIdx = [&o](QComboBox* c, const char* key) {
    const int i = o.value(QLatin1String(key)).toInt(-1);
    if (i >= 0 && i < c->count()) c->setCurrentIndex(i);
  };
  setIdx(metricCombo_, "graphMetric");
  setIdx(graphComp_, "graphComponent");
  setIdx(diffMode_, "diffMode");
  setIdx(diffComp_, "diffComponent");
  setIdx(diffAmp_, "diffAmplification");
  setIdx(gridCombo_, "grid");
  if (o.contains(QStringLiteral("sideBySide"))) setSideBySide(o.value(QStringLiteral("sideBySide")).toBool());
  if (o.contains(QStringLiteral("autoRun"))) autoRunAction_->setChecked(o.value(QStringLiteral("autoRun")).toBool());
  if (o.contains(QStringLiteral("bars"))) barsAction_->setChecked(o.value(QStringLiteral("bars")).toBool());
}

// ------------------------------------------------------------------------------------------------ selftest / demo

void VqEstimatorModule::loadDemo() {
  cancelRun();
  async_.waitAll();
  QCoreApplication::processEvents();
  vq::DemoFiles files;
  QString err;
  if (!vq::VqDemoData::writeFiles(&files, &err)) {
    Q_EMIT statusMessage(tr("VQ Estimator demo: %1").arg(err));
    return;
  }
  inputs_[SlotRaw] = vq::makeInputSpec(files.raw);
  inputs_[SlotA] = vq::makeInputSpec(files.a);
  inputs_[SlotB] = vq::makeInputSpec(files.b);
  for (int s = 0; s < 2; ++s) {
    ++probeGeneration_[s];
    probes_[s] = vq::VqDemoData::probe(s, files.frames, files.width, files.height);
    probeValid_[s] = true;
    vq::fillEncodedInfo(infoTree_[s], probes_[s], true);
  }
  reopenDisplay();
  // synchronous run (small demo) so the selftest shows complete results
  vq::RunConfig cfg;
  cfg.raw = inputs_[SlotRaw];
  cfg.a = inputs_[SlotA];
  cfg.b = inputs_[SlotB];
  cfg.metrics = metricMask_ ? metricMask_ : 1u;
  const mats::Status s = vq::runComparison(cfg, nullptr, vq::FrameCallback(), &result_);
  if (!s.ok()) Q_EMIT statusMessage(tr("VQ Estimator demo: %1").arg(QString::fromStdString(s.message())));
  tableModel_->setSource(&result_);
  QVector<char> types[2];
  for (int st = 0; st < 2; ++st)
    for (const vq::EsPicture& p : probes_[st].pictures) types[st].append(p.type);
  tableModel_->setFrameTypes(types[0], types[1]);
  refreshResultViews();
  demo_ = true;
  current_ = 5;
  navigate(5);
  async_.waitAll();
  QCoreApplication::processEvents();
  applyDisplay(display_->load(displayRequest()));
  updateActions();
}

void VqEstimatorModule::selfTest() {
  loadDemo();
  // exercise both layouts, the ROI path and the metric selector
  setSideBySide(false);
  setSideBySide(true);
  setGraphMetric(Metric::Ssim);
  setGraphMetric(Metric::Psnr);
  QString csvErr;
  const QString tmp = QDir::temp().filePath(QStringLiteral("mats_vq_selftest.csv"));
  if (!writeCsv(tmp, &csvErr)) Q_EMIT statusMessage(csvErr);
  QFile::remove(tmp);
  double apsnr = std::numeric_limits<double>::quiet_NaN();
  if (!result_.sequence.empty()) apsnr = vq::sequenceValue(result_.sequence.front(), Metric::Psnr, 0, true);
  const QString detail = tr("VQ Estimator: selftest demo (synthetic %1 frames, A - RAW APSNR(Y) %2 dB)").arg(result_.framesCompared).arg(apsnr, 0, 'f', 3);
  setProperty("selfTestDetail", detail);
  setProperty("selfTestError", result_.framesCompared > 0 && std::isfinite(apsnr) ? QString() : tr("VQ demo comparison produced no result"));
  Q_EMIT statusMessage(detail);
}

}  // namespace mats::gui
