#include "modules/streameye/StreamEyeModule.h"

#include <QAction>
#include <QComboBox>
#include <QDateTime>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QSaveFile>
#include <QSettings>
#include <QStatusBar>
#include <QTabBar>
#include <QTimer>
#include <QToolBar>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <cmath>

#include "app/Icons.h"
#include "modules/streameye/model/DemoData.h"
#include "modules/streameye/model/StreamEyeController.h"
#include "modules/streameye/model/StreamEyeModel.h"
#include "modules/streameye/panels/SeBottomPanels.h"
#include "modules/streameye/panels/SeCharts.h"
#include "modules/streameye/panels/SeHexPanel.h"
#include "modules/streameye/panels/SeInfoPanels.h"
#include "modules/streameye/panels/SePictureView.h"
#include "modules/streameye/panels/SeStreamViewer.h"
#include "modules/streameye/panels/SeUtil.h"

namespace mats::gui {

using namespace se;

namespace {
constexpr int kStateVersion = 2;
const char* kLayoutGroup = "streamEye/layouts";
const char* kDockBar = "seBarChartDock";
const char* kDockThumbs = "seThumbnailsDock";
const char* kDockArea = "seAreaChartDock";
const char* kDockStream = "seStreamDock";
const char* kDockPicture = "sePictureDock";
const char* kDockPixels = "sePixelsDock";
const char* kDockHeaders = "seHeadersDock";
const char* kDockStats = "seStatisticsDock";
const char* kDockOverlay = "seOverlayDock";
const char* kDockPresenter = "seBlockPresenterDock";
const char* kDockBlockInfo = "seBlockInfoDock";
const char* kDockViewer = "seStreamViewerDock";
const char* kDockHex = "seHexDock";
const char* kDockDpb = "seDpbDock";
const char* kDockMessage = "seMessageDock";
const char* kDockBuffer = "seBufferDock";
const char* kDockComments = "seCommentsDock";

const QStringList& elementaryExtensions() {
  static const QStringList l = {QStringLiteral("264"), QStringLiteral("h264"), QStringLiteral("avc"), QStringLiteral("jsv"), QStringLiteral("265"),
                                QStringLiteral("h265"), QStringLiteral("hevc"), QStringLiteral("bit"), QStringLiteral("266"), QStringLiteral("h266"),
                                QStringLiteral("vvc"), QStringLiteral("m2v"), QStringLiteral("m1v"), QStringLiteral("mpv"), QStringLiteral("ivf"),
                                QStringLiteral("obu"), QStringLiteral("av1"), QStringLiteral("avs3")};
  return l;
}
const QStringList& containerExtensions() {
  static const QStringList l = {QStringLiteral("mp4"), QStringLiteral("m4v"), QStringLiteral("mov"), QStringLiteral("mkv"), QStringLiteral("webm"),
                                QStringLiteral("ts"),  QStringLiteral("m2ts"), QStringLiteral("mts"), QStringLiteral("mpg"), QStringLiteral("mpeg"),
                                QStringLiteral("avi")};
  return l;
}
}  // namespace

StreamEyeModule::StreamEyeModule(QWidget* parent) : ModuleWidget(parent) {
  model_ = new StreamEyeModel(this);
  controller_ = new StreamEyeController(model_, this);
  playTimer_ = new QTimer(this);
  connect(playTimer_, &QTimer::timeout, this, [this]() {
    const int n = model_->pictureCount();
    if (n == 0) return;
    const bool disp = model_->displayOrderMode();
    const int cur = model_->currentPicture();
    const int pos = disp ? model_->displayPositionOf(cur) : cur;
    if (pos + 1 >= n) {
      setPlaying(false);
      return;
    }
    model_->setCurrentPicture(disp ? model_->decodeIndexAtDisplay(pos + 1) : pos + 1);
  });
  buildWorkspace();

  connect(controller_, &StreamEyeController::started, this, [this]() {
    Q_EMIT busyChanged(true);
    statusStrip_->setMessage(tr("analysing %1 ...").arg(QFileInfo(currentSource()).fileName()));
  });
  connect(controller_, &StreamEyeController::finished, this, [this](bool ok, const QString& msg) {
    Q_EMIT busyChanged(false);
    statusStrip_->setMessage(msg);
    Q_EMIT statusMessage(tr("StreamEye: %1").arg(msg));
    emitEvent(ok ? mats::Severity::Info : mats::Severity::Warning, QStringLiteral("Video"), ok ? QStringLiteral("es_analysis") : QStringLiteral("es_analysis_failed"),
              QStringLiteral("%1: %2").arg(QFileInfo(currentSource()).fileName(), msg));
  });
  connect(model_, &StreamEyeModel::streamsChanged, this, &StreamEyeModule::refreshStreams);
  connect(model_, &StreamEyeModel::summaryChanged, this, [this]() {
    const StreamSummary& s = model_->summary();
    if (model_->selectedBlock().x() < 0 && s.width > 0) model_->setSelectedBlock(QPoint(s.width / 2, s.height / 2));
    if (isActive() && s.avgBitrateBps > 0) Q_EMIT bitrateChanged(s.avgBitrateBps);
  });
  connect(model_, &StreamEyeModel::commentsChanged, this, &StreamEyeModule::saveComments);
  connect(model_, &StreamEyeModel::overlayChanged, this, &StreamEyeModule::syncOverlayActions);
  connect(model_, &StreamEyeModel::currentPictureChanged, this, [this](int d) {
    const PictureEntry* p = model_->picture(d);
    if (!p || !isActive()) return;
    Q_EMIT streamTimeChanged(p->timeSec);
    showSelection(mats::Json::object()
                      .set("strm", p->decodeIndex)
                      .set("disp", p->displayIndex)
                      .set("poc", p->poc)
                      .set("type", pictureTypeName(*p).toStdString())
                      .set("size_bytes", qint64(p->sizeBytes))
                      .set("offset", qint64(p->offset))
                      .set("qp", p->qp)
                      .set("nal_type", p->codecType.toStdString()));
  });
  applyLayout(builtinLayouts().first());
}

StreamEyeModule::~StreamEyeModule() { controller_->cancel(); }

QString StreamEyeModule::description() const {
  return tr("Codec analysis workspace: per picture bars, thumbnails, headers, stream viewer + hex, DPB, CPB buffer, CU/PU/TU and MV overlays, "
            "block info and statistics.");
}

// ------------------------------------------------------------------------------------------------ construction

QDockWidget* StreamEyeModule::addDock(const QString& objectName, const QString& title, QWidget* w) {
  auto* d = new QDockWidget(title, workspace_);
  d->setObjectName(objectName);
  d->setWidget(w);
  d->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
  docks_.append(d);
  dockByName_.insert(objectName, d);
  workspace_->addDockWidget(Qt::LeftDockWidgetArea, d);
  return d;
}

void StreamEyeModule::buildWorkspace() {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  workspace_ = new QMainWindow(this);
  workspace_->setWindowFlags(Qt::Widget);
  workspace_->setObjectName(QStringLiteral("streamEyeWorkspace"));
  workspace_->setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks);
  workspace_->setDockNestingEnabled(true);
  workspace_->setCorner(Qt::TopLeftCorner, Qt::TopDockWidgetArea);
  workspace_->setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
  workspace_->setCorner(Qt::TopRightCorner, Qt::RightDockWidgetArea);
  workspace_->setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
  layout->addWidget(workspace_);

  pictureView_ = new PictureView(model_, workspace_);
  workspace_->setCentralWidget(pictureView_);

  barChart_ = new BarChartView(model_, workspace_);
  thumbnails_ = new ThumbnailsView(model_, workspace_);
  areaChart_ = new AreaChartPanel(model_, workspace_);
  streamPanel_ = new StreamInfoPanel(model_, workspace_);
  picturePanel_ = new PictureInfoPanel(model_, workspace_);
  pixelsPanel_ = new PixelsPanel(model_, workspace_);
  headersPanel_ = new HeadersPanel(model_, workspace_);
  statisticsPanel_ = new StatisticsPanel(model_, workspace_);
  overlayPanel_ = new OverlayPanel(model_, workspace_);
  blockPresenter_ = new BlockPresenter(model_, workspace_);
  blockInfo_ = new BlockInfoPanel(model_, workspace_);
  streamViewer_ = new StreamViewerPanel(model_, workspace_);
  hexPanel_ = new HexPanel(model_, workspace_);
  dpbPanel_ = new DpbPanel(model_, workspace_);
  messagePanel_ = new MessagePanel(model_, workspace_);
  bufferPanel_ = new BufferPanel(model_, workspace_);
  commentsPanel_ = new CommentsPanel(model_, workspace_);

  addDock(QLatin1String(kDockBar), tr("BarChart"), barChart_);
  addDock(QLatin1String(kDockThumbs), tr("Thumbnails"), thumbnails_);
  addDock(QLatin1String(kDockArea), tr("AreaChart"), areaChart_);
  addDock(QLatin1String(kDockStream), tr("Stream"), streamPanel_);
  addDock(QLatin1String(kDockPicture), tr("Picture"), picturePanel_);
  addDock(QLatin1String(kDockPixels), tr("Pixels"), pixelsPanel_);
  addDock(QLatin1String(kDockHeaders), tr("Headers"), headersPanel_);
  addDock(QLatin1String(kDockStats), tr("Statistics"), statisticsPanel_);
  addDock(QLatin1String(kDockOverlay), tr("Overlay"), overlayPanel_);
  addDock(QLatin1String(kDockPresenter), tr("Block Presenter"), blockPresenter_);
  addDock(QLatin1String(kDockBlockInfo), tr("Block Info"), blockInfo_);
  addDock(QLatin1String(kDockViewer), tr("Stream Viewer"), streamViewer_);
  addDock(QLatin1String(kDockHex), tr("HEX Viewer"), hexPanel_);
  addDock(QLatin1String(kDockDpb), tr("DPB"), dpbPanel_);
  addDock(QLatin1String(kDockMessage), tr("Message"), messagePanel_);
  addDock(QLatin1String(kDockBuffer), tr("Buffer"), bufferPanel_);
  addDock(QLatin1String(kDockComments), tr("Comments"), commentsPanel_);

  buildToolBar();
  statusStrip_ = new SeStatusStrip(model_, workspace_);
  workspace_->statusBar()->addPermanentWidget(statusStrip_, 1);
  workspace_->statusBar()->setSizeGripEnabled(false);
  connect(statusStrip_, &SeStatusStrip::cancelRequested, controller_, &StreamEyeController::cancel);
  connect(pictureView_->canvas(), &PictureCanvas::zoomChanged, this, [this](double z) {
    if (syncing_) return;
    syncing_ = true;
    const int idx = zoomCombo_->findData(z);
    if (z <= 0) zoomCombo_->setCurrentIndex(0);
    else if (idx >= 0) zoomCombo_->setCurrentIndex(idx);
    else zoomCombo_->setEditText(QStringLiteral("x%1").arg(z, 0, 'f', 2));
    syncing_ = false;
  });
}

void StreamEyeModule::buildToolBar() {
  toolbar_ = new QToolBar(tr("StreamEye"), workspace_);
  toolbar_->setObjectName(QStringLiteral("seToolbar"));
  toolbar_->setIconSize(QSize(18, 18));
  workspace_->addToolBar(Qt::TopToolBarArea, toolbar_);

  openAction_ = makeAction(QStringLiteral("open"), tr("Open..."), tr("Open an elementary stream or container file"));
  toolbar_->addAction(openAction_);
  connect(openAction_, &QAction::triggered, this, [this]() {
    const QString filter = tr("Video streams (*.264 *.h264 *.avc *.265 *.h265 *.hevc *.266 *.vvc *.m2v *.mpv *.ivf *.obu *.mp4 *.mov *.mkv *.webm *.ts *.m2ts *.mpg);;All files (*)");
    const QString path = QFileDialog::getOpenFileName(this, tr("Open video stream"), QFileInfo(currentSource()).absolutePath(), filter);
    if (!path.isEmpty()) Q_EMIT openSourceRequested(moduleId(), path);
  });
  toolbar_->addSeparator();

  auto nav = [this](const QString& icon, const QString& text, const QKeySequence& key) {
    QAction* a = new QAction(seIcon(icon), text, this);
    a->setToolTip(QStringLiteral("%1 (%2)").arg(text, key.toString(QKeySequence::NativeText)));
    a->setShortcut(key);
    a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(a);
    toolbar_->addAction(a);
    return a;
  };
  firstAction_ = nav(QStringLiteral("first"), tr("First picture"), QKeySequence(Qt::ALT | Qt::Key_Home));
  prevAction_ = nav(QStringLiteral("prev"), tr("Previous picture"), QKeySequence(Qt::ALT | Qt::Key_Left));
  playAction_ = nav(QStringLiteral("play"), tr("Play"), QKeySequence(Qt::ALT | Qt::Key_P));
  playAction_->setCheckable(true);
  nextAction_ = nav(QStringLiteral("next"), tr("Next picture"), QKeySequence(Qt::ALT | Qt::Key_Right));
  lastAction_ = nav(QStringLiteral("last"), tr("Last picture"), QKeySequence(Qt::ALT | Qt::Key_End));
  connect(firstAction_, &QAction::triggered, this, &StreamEyeModule::goFirst);
  connect(prevAction_, &QAction::triggered, this, &StreamEyeModule::goPrevious);
  connect(nextAction_, &QAction::triggered, this, &StreamEyeModule::goNext);
  connect(lastAction_, &QAction::triggered, this, &StreamEyeModule::goLast);
  connect(playAction_, &QAction::toggled, this, &StreamEyeModule::setPlaying);
  toolbar_->addSeparator();

  orderCombo_ = new QComboBox(toolbar_);
  orderCombo_->addItems({tr("Decode order"), tr("Display order")});
  orderCombo_->setToolTip(tr("Picture order of the bar chart, thumbnails and navigation"));
  toolbar_->addWidget(orderCombo_);
  connect(orderCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) { model_->setDisplayOrderMode(i == 1); });
  connect(model_, &StreamEyeModel::displayOrderModeChanged, this, [this](bool d) { orderCombo_->setCurrentIndex(d ? 1 : 0); });

  zoomCombo_ = new QComboBox(toolbar_);
  zoomCombo_->setEditable(true);
  zoomCombo_->lineEdit()->setReadOnly(true);
  zoomCombo_->addItem(tr("Fit"), 0.0);
  for (double z : {0.5, 1.0, 2.0, 4.0, 8.0}) zoomCombo_->addItem(QStringLiteral("x%1").arg(z), z);
  zoomCombo_->setToolTip(tr("Picture zoom (mouse wheel zooms, drag pans, double click toggles fit / 1:1)"));
  zoomCombo_->setMinimumContentsLength(5);
  toolbar_->addWidget(zoomCombo_);
  connect(zoomCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int i) {
    if (syncing_) return;
    syncing_ = true;
    pictureView_->canvas()->setZoom(zoomCombo_->itemData(i).toDouble());
    syncing_ = false;
  });
  toolbar_->addSeparator();

  const QList<QPair<QString, QString>> overlays = {{QStringLiteral("pred"), tr("Prediction type fill")}, {QStringLiteral("grid"), tr("CU / MB grid")},
                                                   {QStringLiteral("ctu"), tr("CTU grid")},          {QStringLiteral("tu"), tr("TU boundaries")},
                                                   {QStringLiteral("mv"), tr("Motion vectors (L0 green, L1 red)")},
                                                   {QStringLiteral("qp"), tr("QP heat map")},        {QStringLiteral("slices"), tr("Slice / tile boundaries")}};
  for (const auto& o : overlays) {
    QAction* a = new QAction(seIcon(o.first), o.second, this);
    a->setCheckable(true);
    toolbar_->addAction(a);
    overlayActions_.insert(o.first, a);
    connect(a, &QAction::toggled, this, [this, key = o.first](bool on) {
      if (syncing_) return;
      OverlayOptions opt = model_->overlay();
      if (key == QLatin1String("pred")) opt.predFill = on;
      else if (key == QLatin1String("grid")) opt.cuGrid = on;
      else if (key == QLatin1String("ctu")) opt.ctuGrid = on;
      else if (key == QLatin1String("tu")) opt.tuGrid = on;
      else if (key == QLatin1String("mv")) opt.mvL0 = opt.mvL1 = on;
      else if (key == QLatin1String("qp")) opt.qpMap = on;
      else if (key == QLatin1String("slices")) opt.slices = on;
      model_->setOverlay(opt);
    });
  }
  syncOverlayActions();
  toolbar_->addSeparator();

  toolbar_->addWidget(new QLabel(tr(" Stream "), toolbar_));
  streamCombo_ = new QComboBox(toolbar_);
  streamCombo_->setToolTip(tr("Video stream of a multi-stream file"));
  streamCombo_->setMinimumContentsLength(14);
  streamCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  toolbar_->addWidget(streamCombo_);
  connect(streamCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int i) {
    if (syncing_ || !hasSource() || model_->isDemo() || i == model_->currentStream()) return;
    const QString name = streamCombo_->itemText(i);
    const int idx = name.startsWith(QLatin1Char('#')) ? name.mid(1).section(QLatin1Char(' '), 0, 0).toInt() : -1;
    QString err;
    model_->clear();
    model_->setSourceInfo(currentSource(), false);
    loadComments();
    if (!controller_->open(currentSource(), idx, &err)) statusStrip_->setMessage(err);
  });

  searchEdit_ = new QLineEdit(toolbar_);
  searchEdit_->setPlaceholderText(tr("Search: 25, d25, poc 37, SPS, TRAIL_R ..."));
  searchEdit_->setToolTip(tr("Go to a picture (Strm number, 'd' + display number, 'poc N') or find the next syntax unit by name"));
  searchEdit_->setClearButtonEnabled(true);
  searchEdit_->setMaximumWidth(230);
  searchEdit_->addAction(seIcon(QStringLiteral("find")), QLineEdit::LeadingPosition);
  toolbar_->addWidget(searchEdit_);
  connect(searchEdit_, &QLineEdit::returnPressed, this, [this]() { search(searchEdit_->text()); });

  auto* spacer = new QWidget(toolbar_);
  spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  toolbar_->addWidget(spacer);
  layoutCombo_ = new QComboBox(toolbar_);
  layoutCombo_->setToolTip(tr("Workspace layout"));
  layoutCombo_->setMinimumContentsLength(9);
  toolbar_->addWidget(layoutCombo_);
  saveLayoutAction_ = makeAction(QStringLiteral("save"), tr("Save layout..."), tr("Save the current dock arrangement as a named layout"));
  deleteLayoutAction_ = makeAction(QStringLiteral("remove"), tr("Delete layout"), tr("Delete the selected user layout"));
  toolbar_->addAction(saveLayoutAction_);
  toolbar_->addAction(deleteLayoutAction_);
  connect(layoutCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int) { applyLayout(layoutCombo_->currentText()); });
  connect(saveLayoutAction_, &QAction::triggered, this, [this]() {
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save layout"), tr("Layout name:"), QLineEdit::Normal,
                                               builtinLayouts().contains(currentLayout_) ? QString() : currentLayout_, &ok)
                             .trimmed();
    if (!ok || name.isEmpty()) return;
    if (!saveLayout(name)) QMessageBox::warning(this, tr("Save layout"), tr("'%1' is a built-in layout name.").arg(name));
  });
  connect(deleteLayoutAction_, &QAction::triggered, this, [this]() { deleteLayout(layoutCombo_->currentText()); });
  connect(layoutCombo_, &QComboBox::currentTextChanged, this, [this](const QString& name) { deleteLayoutAction_->setEnabled(!builtinLayouts().contains(name)); });
  refreshLayoutCombo();
}

void StreamEyeModule::syncOverlayActions() {
  const OverlayOptions& o = model_->overlay();
  syncing_ = true;
  overlayActions_.value(QStringLiteral("pred"))->setChecked(o.predFill);
  overlayActions_.value(QStringLiteral("grid"))->setChecked(o.cuGrid);
  overlayActions_.value(QStringLiteral("ctu"))->setChecked(o.ctuGrid);
  overlayActions_.value(QStringLiteral("tu"))->setChecked(o.tuGrid);
  overlayActions_.value(QStringLiteral("mv"))->setChecked(o.mvL0 || o.mvL1);
  overlayActions_.value(QStringLiteral("qp"))->setChecked(o.qpMap);
  overlayActions_.value(QStringLiteral("slices"))->setChecked(o.slices);
  syncing_ = false;
}

void StreamEyeModule::refreshStreams() {
  syncing_ = true;
  streamCombo_->clear();
  streamCombo_->addItems(model_->streams());
  streamCombo_->setCurrentIndex(model_->currentStream());
  streamCombo_->setEnabled(model_->streams().size() > 1);
  syncing_ = false;
}

// ------------------------------------------------------------------------------------------------ layouts

QStringList StreamEyeModule::builtinLayouts() { return {tr("StreamEye"), tr("Syntax"), tr("Charts"), tr("Picture")}; }

QStringList StreamEyeModule::userLayouts() const {
  QSettings s;
  s.beginGroup(QLatin1String(kLayoutGroup));
  QStringList names;
  for (const QString& k : s.childKeys()) names << QString::fromUtf8(QByteArray::fromPercentEncoding(k.toUtf8()));
  s.endGroup();
  names.sort(Qt::CaseInsensitive);
  return names;
}

void StreamEyeModule::refreshLayoutCombo() {
  layoutCombo_->blockSignals(true);
  layoutCombo_->clear();
  for (const QString& n : builtinLayouts()) layoutCombo_->addItem(Icons::icon(QStringLiteral("grid")), n);
  const QStringList user = userLayouts();
  if (!user.isEmpty()) layoutCombo_->insertSeparator(layoutCombo_->count());
  for (const QString& n : user) layoutCombo_->addItem(Icons::icon(QStringLiteral("save")), n);
  const int idx = layoutCombo_->findText(currentLayout_);
  layoutCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
  layoutCombo_->blockSignals(false);
  deleteLayoutAction_->setEnabled(!builtinLayouts().contains(layoutCombo_->currentText()));
}

bool StreamEyeModule::saveLayout(const QString& name) {
  if (name.isEmpty() || builtinLayouts().contains(name)) return false;
  QSettings s;
  s.beginGroup(QLatin1String(kLayoutGroup));
  s.setValue(QString::fromLatin1(name.toUtf8().toPercentEncoding()), workspace_->saveState(kStateVersion));
  s.endGroup();
  currentLayout_ = name;
  refreshLayoutCombo();
  Q_EMIT statusMessage(tr("StreamEye: layout '%1' saved").arg(name));
  return true;
}

bool StreamEyeModule::deleteLayout(const QString& name) {
  if (builtinLayouts().contains(name)) return false;
  QSettings s;
  s.beginGroup(QLatin1String(kLayoutGroup));
  const QString key = QString::fromLatin1(name.toUtf8().toPercentEncoding());
  const bool existed = s.contains(key);
  s.remove(key);
  s.endGroup();
  if (currentLayout_ == name) currentLayout_ = builtinLayouts().first();
  refreshLayoutCombo();
  return existed;
}

bool StreamEyeModule::applyLayout(const QString& name) {
  if (builtinLayouts().contains(name)) {
    applyBuiltinLayout(name);
  } else {
    QSettings s;
    s.beginGroup(QLatin1String(kLayoutGroup));
    const QByteArray state = s.value(QString::fromLatin1(name.toUtf8().toPercentEncoding())).toByteArray();
    s.endGroup();
    if (state.isEmpty() || !workspace_->restoreState(state, kStateVersion)) return false;
  }
  currentLayout_ = name;
  refreshLayoutCombo();
  return true;
}

void StreamEyeModule::applyBuiltinLayout(const QString& name) {
  QMainWindow* w = workspace_;
  auto d = [this](const char* n) { return dockByName_.value(QLatin1String(n)); };
  for (QDockWidget* dock : docks_) {
    dock->setFloating(false);
    w->removeDockWidget(dock);
  }
  toolbar_->show();
  QList<QDockWidget*> visible;
  QList<QDockWidget*> raised;
  // Note: splitDockWidget() on a dock that is already tabified adds a tab instead of a neighbour, so every group is
  // split first and tabified afterwards.
  auto place = [w, &d, &visible](Qt::DockWidgetArea area, const char* first) {
    w->addDockWidget(area, d(first));
    visible.append(d(first));
  };
  auto split = [w, &d, &visible](const char* first, const char* second, Qt::Orientation o) {
    w->splitDockWidget(d(first), d(second), o);
    visible.append(d(second));
  };
  auto tabify = [w, &d, &visible](const char* first, std::initializer_list<const char*> others) {
    for (const char* n : others) {
      w->tabifyDockWidget(d(first), d(n));
      visible.append(d(n));
    }
  };
  const QStringList names = builtinLayouts();
  const int W = qMax(1000, width()), H = qMax(640, height());
  const int leftW = qBound(300, W * 26 / 100, 430), rightW = qBound(280, W * 23 / 100, 420);
  if (name == names.value(1)) {  // Syntax: thumbnails on top, statistics left, presenter + stream viewer right, hex bottom
    place(Qt::TopDockWidgetArea, kDockThumbs);
    tabify(kDockThumbs, {kDockBar, kDockArea});
    place(Qt::LeftDockWidgetArea, kDockStats);
    tabify(kDockStats, {kDockStream, kDockPicture, kDockHeaders});
    place(Qt::RightDockWidgetArea, kDockPresenter);
    split(kDockPresenter, kDockViewer, Qt::Vertical);
    tabify(kDockViewer, {kDockBlockInfo});
    place(Qt::BottomDockWidgetArea, kDockHex);
    tabify(kDockHex, {kDockDpb, kDockMessage, kDockBuffer, kDockComments});
    w->resizeDocks({d(kDockThumbs)}, {qMin(270, H * 30 / 100)}, Qt::Vertical);
    w->resizeDocks({d(kDockHex)}, {qMin(230, H * 25 / 100)}, Qt::Vertical);
    w->resizeDocks({d(kDockStats), d(kDockPresenter)}, {leftW, qBound(320, W * 28 / 100, 480)}, Qt::Horizontal);
    w->resizeDocks({d(kDockPresenter), d(kDockViewer)}, {H * 32 / 100, H * 50 / 100}, Qt::Vertical);
    raised = {d(kDockThumbs), d(kDockStats), d(kDockViewer), d(kDockHex)};
  } else if (name == names.value(2)) {  // Charts: large bar chart, area chart + buffer at the bottom, stream info left
    place(Qt::TopDockWidgetArea, kDockBar);
    tabify(kDockBar, {kDockThumbs});
    place(Qt::LeftDockWidgetArea, kDockStream);
    tabify(kDockStream, {kDockPicture, kDockStats, kDockHeaders});
    place(Qt::BottomDockWidgetArea, kDockArea);
    split(kDockArea, kDockBuffer, Qt::Horizontal);
    tabify(kDockBuffer, {kDockMessage});
    w->resizeDocks({d(kDockBar)}, {H * 38 / 100}, Qt::Vertical);
    w->resizeDocks({d(kDockArea)}, {H * 27 / 100}, Qt::Vertical);
    w->resizeDocks({d(kDockStream)}, {leftW}, Qt::Horizontal);
    w->resizeDocks({d(kDockArea), d(kDockBuffer)}, {W * 40 / 100, W * 34 / 100}, Qt::Horizontal);
    raised = {d(kDockBar), d(kDockStream), d(kDockBuffer)};
  } else if (name == names.value(3)) {  // Picture: maximise the picture, block panels on the right
    place(Qt::TopDockWidgetArea, kDockBar);
    tabify(kDockBar, {kDockThumbs});
    place(Qt::RightDockWidgetArea, kDockPresenter);
    split(kDockPresenter, kDockBlockInfo, Qt::Vertical);
    tabify(kDockBlockInfo, {kDockPixels, kDockOverlay});
    w->resizeDocks({d(kDockBar)}, {qMin(170, H * 20 / 100)}, Qt::Vertical);
    w->resizeDocks({d(kDockPresenter)}, {qBound(300, W * 26 / 100, 460)}, Qt::Horizontal);
    w->resizeDocks({d(kDockPresenter), d(kDockBlockInfo)}, {H * 38 / 100, H * 50 / 100}, Qt::Vertical);
    raised = {d(kDockBar), d(kDockBlockInfo)};
  } else {  // StreamEye (default, as the reference screenshot)
    place(Qt::TopDockWidgetArea, kDockBar);
    tabify(kDockBar, {kDockThumbs, kDockArea});
    place(Qt::LeftDockWidgetArea, kDockStream);
    split(kDockStream, kDockViewer, Qt::Vertical);
    tabify(kDockStream, {kDockPicture, kDockHeaders, kDockStats});
    place(Qt::RightDockWidgetArea, kDockPresenter);
    split(kDockPresenter, kDockBlockInfo, Qt::Vertical);
    tabify(kDockBlockInfo, {kDockPixels, kDockOverlay});
    place(Qt::BottomDockWidgetArea, kDockHex);
    tabify(kDockHex, {kDockDpb, kDockMessage, kDockBuffer, kDockComments});
    w->resizeDocks({d(kDockBar)}, {qMin(230, H * 27 / 100)}, Qt::Vertical);
    w->resizeDocks({d(kDockHex)}, {qMin(220, H * 26 / 100)}, Qt::Vertical);
    w->resizeDocks({d(kDockStream), d(kDockPresenter)}, {leftW, rightW}, Qt::Horizontal);
    w->resizeDocks({d(kDockStream), d(kDockViewer)}, {H * 40 / 100, H * 30 / 100}, Qt::Vertical);
    w->resizeDocks({d(kDockPresenter), d(kDockBlockInfo)}, {H * 46 / 100, H * 46 / 100}, Qt::Vertical);
    raised = {d(kDockBar), d(kDockStream), d(kDockBlockInfo), d(kDockDpb)};
  }
  for (QDockWidget* dock : docks_) dock->setVisible(visible.contains(dock));
  for (QDockWidget* dock : raised) dock->raise();
  // dock tab titles: never elide (scroll buttons appear instead when a group gets too narrow)
  for (QTabBar* tb : w->findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
    tb->setElideMode(Qt::ElideNone);
    tb->setUsesScrollButtons(true);
  }
}

// ------------------------------------------------------------------------------------------------ navigation

void StreamEyeModule::stepBy(int delta) {
  const int n = model_->pictureCount();
  if (n == 0) return;
  const bool disp = model_->displayOrderMode();
  const int cur = qMax(0, model_->currentPicture());
  const int pos = qBound(0, (disp ? model_->displayPositionOf(cur) : cur) + delta, n - 1);
  model_->setCurrentPicture(disp ? model_->decodeIndexAtDisplay(pos) : pos);
}

void StreamEyeModule::goFirst() { stepBy(-model_->pictureCount()); }
void StreamEyeModule::goPrevious() { stepBy(-1); }
void StreamEyeModule::goNext() { stepBy(1); }
void StreamEyeModule::goLast() { stepBy(model_->pictureCount()); }

void StreamEyeModule::setPlaying(bool playing) {
  if (playAction_->isChecked() != playing) {
    playAction_->setChecked(playing);
    return;
  }
  playAction_->setIcon(seIcon(playing ? QStringLiteral("pause") : QStringLiteral("play")));
  playAction_->setText(playing ? tr("Pause") : tr("Play"));
  if (playing) {
    const double fps = model_->summary().frameRate > 0 ? model_->summary().frameRate : 25.0;
    playTimer_->start(qMax(30, int(1000.0 / fps)));
  } else {
    playTimer_->stop();
  }
}

bool StreamEyeModule::search(const QString& text) {
  const QString t = text.trimmed();
  if (t.isEmpty()) return false;
  bool ok = false;
  const int num = t.toInt(&ok);
  if (ok) {
    model_->setCurrentPicture(num);
    return num >= 0 && num < model_->pictureCount();
  }
  const QString lower = t.toLower();
  if (lower.startsWith(QLatin1Char('d'))) {
    const int disp = lower.mid(lower.startsWith(QLatin1String("disp")) ? 4 : 1).trimmed().toInt(&ok);
    if (ok) {
      for (const PictureEntry& p : model_->pictures())
        if (p.displayIndex == disp) {
          model_->setCurrentPicture(p.decodeIndex);
          return true;
        }
    }
  }
  if (lower.startsWith(QLatin1String("poc"))) {
    const int poc = lower.mid(3).trimmed().toInt(&ok);
    if (ok) {
      // nearest picture after the current one with this POC (POCs restart at IDRs)
      const int start = qMax(0, model_->currentPicture());
      for (int k = 1; k <= model_->pictureCount(); ++k) {
        const int i = (start + k) % model_->pictureCount();
        if (model_->pictures()[i].poc == poc) {
          model_->setCurrentPicture(i);
          return true;
        }
      }
    }
  }
  // syntax unit by name
  const QVector<SyntaxUnitEntry>& units = model_->units();
  const int start = qMax(-1, model_->selectedUnit());
  for (int k = 1; k <= units.size(); ++k) {
    const int u = (start + k) % int(units.size());
    if (units[u].name.contains(t, Qt::CaseInsensitive) || units[u].typeName.contains(t, Qt::CaseInsensitive)) {
      model_->setSelectedUnit(u);
      if (QDockWidget* dk = dockByName_.value(QLatin1String(kDockViewer))) {
        dk->show();
        dk->raise();
      }
      statusStrip_->setMessage(tr("unit #%1: %2").arg(u).arg(units[u].name));
      return true;
    }
  }
  statusStrip_->setMessage(tr("'%1' not found").arg(t));
  return false;
}

// ------------------------------------------------------------------------------------------------ comments sidecar

QString StreamEyeModule::sidecarPath(const QString& source) { return source.isEmpty() ? QString() : source + QStringLiteral(".mats-comments.json"); }

void StreamEyeModule::loadComments() {
  loadingComments_ = true;
  QMap<int, QString> comments;
  const QString path = sidecarPath(currentSource());
  QFile f(path);
  if (!path.isEmpty() && f.open(QIODevice::ReadOnly)) {
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    for (const QJsonValue& v : o.value(QStringLiteral("comments")).toArray()) {
      const QJsonObject c = v.toObject();
      comments.insert(c.value(QStringLiteral("strm")).toInt(), c.value(QStringLiteral("text")).toString());
    }
  }
  model_->setComments(comments);
  commentsPanel_->setSidecarPath(path);
  loadingComments_ = false;
}

void StreamEyeModule::saveComments() {
  if (loadingComments_ || model_->isDemo() || !hasSource()) return;
  const QString path = sidecarPath(currentSource());
  const QMap<int, QString> comments = model_->comments();
  if (comments.isEmpty() && !QFile::exists(path)) return;
  QJsonArray arr;
  for (auto it = comments.constBegin(); it != comments.constEnd(); ++it) {
    QJsonObject c;
    c.insert(QStringLiteral("strm"), it.key());
    if (const PictureEntry* p = model_->picture(it.key())) {
      c.insert(QStringLiteral("disp"), p->displayIndex);
      c.insert(QStringLiteral("poc"), p->poc);
      c.insert(QStringLiteral("type"), QString(QLatin1Char(p->type)));
    }
    c.insert(QStringLiteral("text"), it.value());
    arr.append(c);
  }
  QJsonObject root;
  root.insert(QStringLiteral("source"), QFileInfo(currentSource()).fileName());
  root.insert(QStringLiteral("generator"), QStringLiteral("MediaAnalyzeTool StreamEye"));
  root.insert(QStringLiteral("saved"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
  root.insert(QStringLiteral("comments"), arr);
  QSaveFile f(path);
  if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(root).toJson(QJsonDocument::Indented)) < 0 || !f.commit())
    statusStrip_->setMessage(tr("cannot save comments to %1").arg(path));
}

// ------------------------------------------------------------------------------------------------ ModuleWidget

void StreamEyeModule::loadDemo() {
  controller_->cancel();
  DemoData::populate(model_);
  commentsPanel_->setSidecarPath(QString());
  statusStrip_->setMessage(tr("Demo data: synthetic HEVC 3840x2160 stream (open a file to analyse real data)"));
}

bool StreamEyeModule::acceptsSource(const QString& pathOrUrl) const {
  const QString ext = QFileInfo(pathOrUrl).suffix().toLower();
  return elementaryExtensions().contains(ext) || containerExtensions().contains(ext);
}

bool StreamEyeModule::openSource(const QString& pathOrUrl, QString* error) {
  setPlaying(false);
  controller_->cancel();
  if (!StreamEyeController::analysisAvailable()) {
    if (error) *error = tr("mats_codec is not linked into this build");
    return false;
  }
  if (!QFileInfo(pathOrUrl).isFile()) {
    if (error) *error = tr("StreamEye analyses local files only");
    return false;
  }
  if (!ModuleWidget::openSource(pathOrUrl, error)) return false;
  model_->clear();
  model_->setSourceInfo(currentSource(), false);
  loadComments();
  QString err;
  if (!controller_->open(currentSource(), -1, &err)) {
    if (error) *error = err;
    loadDemo();
    return false;
  }
  return true;
}

void StreamEyeModule::closeSource() {
  setPlaying(false);
  controller_->cancel();
  ModuleWidget::closeSource();
  loadDemo();
}

QList<QAction*> StreamEyeModule::toolbarActions() const { return {}; }

void StreamEyeModule::activated() {
  ModuleWidget::activated();
  if (layoutPending_) {
    // the built-in layouts size the docks relative to the module: re-apply once the real size is known
    layoutPending_ = false;
    QTimer::singleShot(0, this, [this]() { applyLayout(currentLayout_); });
  }
  if (model_->pictureCount() == 0 && !hasSource() && !controller_->isRunning()) loadDemo();
  if (model_->summary().avgBitrateBps > 0) Q_EMIT bitrateChanged(model_->summary().avgBitrateBps);
}

void StreamEyeModule::deactivated() {
  setPlaying(false);
  ModuleWidget::deactivated();
}

QJsonObject StreamEyeModule::saveState() const {
  QJsonObject o;
  o.insert(QStringLiteral("layout"), currentLayout_);
  o.insert(QStringLiteral("workspace"), QString::fromLatin1(workspace_->saveState(kStateVersion).toBase64()));
  o.insert(QStringLiteral("displayOrder"), model_->displayOrderMode());
  const OverlayOptions& ov = model_->overlay();
  QJsonObject ovj;
  ovj.insert(QStringLiteral("cuGrid"), ov.cuGrid);
  ovj.insert(QStringLiteral("predFill"), ov.predFill);
  ovj.insert(QStringLiteral("mvL0"), ov.mvL0);
  ovj.insert(QStringLiteral("mvL1"), ov.mvL1);
  ovj.insert(QStringLiteral("qpMap"), ov.qpMap);
  ovj.insert(QStringLiteral("tuGrid"), ov.tuGrid);
  ovj.insert(QStringLiteral("ctuGrid"), ov.ctuGrid);
  ovj.insert(QStringLiteral("slices"), ov.slices);
  ovj.insert(QStringLiteral("numbers"), ov.numbers);
  ovj.insert(QStringLiteral("fillAlpha"), ov.fillAlpha);
  o.insert(QStringLiteral("overlay"), ovj);
  o.insert(QStringLiteral("barWidth"), barChart_->cellWidth());
  o.insert(QStringLiteral("thumbWidth"), thumbnails_->cellWidth());
  o.insert(QStringLiteral("barAlloc"), barChart_->showBitAllocation());
  o.insert(QStringLiteral("barInstant"), barChart_->showInstantBitrate());
  o.insert(QStringLiteral("barQp"), barChart_->showQp());
  return o;
}

void StreamEyeModule::restoreState(const QJsonObject& o) {
  model_->setDisplayOrderMode(o.value(QStringLiteral("displayOrder")).toBool(false));
  if (o.contains(QStringLiteral("overlay"))) {
    const QJsonObject j = o.value(QStringLiteral("overlay")).toObject();
    OverlayOptions ov;
    ov.cuGrid = j.value(QStringLiteral("cuGrid")).toBool(ov.cuGrid);
    ov.predFill = j.value(QStringLiteral("predFill")).toBool(ov.predFill);
    ov.mvL0 = j.value(QStringLiteral("mvL0")).toBool(ov.mvL0);
    ov.mvL1 = j.value(QStringLiteral("mvL1")).toBool(ov.mvL1);
    ov.qpMap = j.value(QStringLiteral("qpMap")).toBool(ov.qpMap);
    ov.tuGrid = j.value(QStringLiteral("tuGrid")).toBool(ov.tuGrid);
    ov.ctuGrid = j.value(QStringLiteral("ctuGrid")).toBool(ov.ctuGrid);
    ov.slices = j.value(QStringLiteral("slices")).toBool(ov.slices);
    ov.numbers = j.value(QStringLiteral("numbers")).toBool(ov.numbers);
    ov.fillAlpha = qBound(10, j.value(QStringLiteral("fillAlpha")).toInt(ov.fillAlpha), 230);
    model_->setOverlay(ov);
  }
  if (o.contains(QStringLiteral("barWidth"))) barChart_->setCellWidth(o.value(QStringLiteral("barWidth")).toInt(10));
  if (o.contains(QStringLiteral("thumbWidth"))) thumbnails_->setCellWidth(o.value(QStringLiteral("thumbWidth")).toInt(92));
  barChart_->setShowBitAllocation(o.value(QStringLiteral("barAlloc")).toBool(true));
  barChart_->setShowInstantBitrate(o.value(QStringLiteral("barInstant")).toBool(true));
  barChart_->setShowQp(o.value(QStringLiteral("barQp")).toBool(true));
  const QString layout = o.value(QStringLiteral("layout")).toString();
  const QByteArray state = QByteArray::fromBase64(o.value(QStringLiteral("workspace")).toString().toLatin1());
  if (!state.isEmpty() && workspace_->restoreState(state, kStateVersion)) {
    layoutPending_ = false;
    currentLayout_ = layout.isEmpty() ? builtinLayouts().first() : layout;
    refreshLayoutCombo();
  } else if (!layout.isEmpty()) {
    applyLayout(layout);
  }
}

QString StreamEyeModule::reportFileFilter() const { return tr("JSON report (*.json);;Picture table CSV (*.csv)"); }

bool StreamEyeModule::exportReport(const QString& path, QString* error) {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  if (path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) {
    QByteArray out("strm,disp,poc,type,nal_type,size_bytes,offset,qp,qp_min,qp_max,pts,dts,time_sec,refs_l0,refs_l1,comment\n");
    for (const PictureEntry& p : model_->pictures()) {
      QStringList r0, r1;
      for (int r : p.refs0) r0 << QString::number(r);
      for (int r : p.refs1) r1 << QString::number(r);
      QString c = model_->comment(p.decodeIndex);
      c.replace(QLatin1Char('"'), QStringLiteral("\"\""));
      out += QStringLiteral("%1,%2,%3,%4,%5,%6,%7,%8,%9,%10,%11,%12,%13,%14,%15,\"%16\"\n")
                 .arg(p.decodeIndex)
                 .arg(p.displayIndex)
                 .arg(p.poc)
                 .arg(QLatin1Char(p.type))
                 .arg(p.codecType)
                 .arg(p.sizeBytes)
                 .arg(p.offset)
                 .arg(p.qp)
                 .arg(p.qpMin)
                 .arg(p.qpMax)
                 .arg(p.pts == INT64_MIN ? QString() : QString::number(p.pts))
                 .arg(p.dts == INT64_MIN ? QString() : QString::number(p.dts))
                 .arg(p.timeSec, 0, 'f', 6)
                 .arg(r0.join(QLatin1Char(' ')), r1.join(QLatin1Char(' ')), c)
                 .toUtf8();
    }
    f.write(out);
    return true;
  }
  const StreamSummary& s = model_->summary();
  mats::Json root = mats::Json::object();
  root.set("module", moduleId().toStdString());
  root.set("source", (model_->isDemo() ? model_->sourcePath() : currentSource()).toStdString());
  root.set("demo", model_->isDemo());
  root.set("generated", QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString());
  mats::Json sj = mats::Json::object();
  sj.set("stream_type", s.streamType.toStdString())
      .set("profile", s.profile.toStdString())
      .set("level_tier", s.levelTier.toStdString())
      .set("chroma_format", s.chromaFormat.toStdString())
      .set("width", s.width)
      .set("height", s.height)
      .set("frame_rate", s.frameRate)
      .set("duration_sec", s.durationSec)
      .set("avg_bitrate_bps", s.avgBitrateBps)
      .set("declared_bitrate_bps", s.declaredBitrateBps)
      .set("pictures", qint64(s.all.count))
      .set("i", qint64(s.i.count))
      .set("p", qint64(s.p.count))
      .set("b", qint64(s.b.count))
      .set("qp_min", s.qpMin)
      .set("qp_max", s.qpMax)
      .set("qp_avg", s.qpAvg)
      .set("encoder", s.encoder.toStdString())
      .set("gop", s.gopStructure.toStdString());
  root.set("summary", sj);
  mats::Json pics = mats::Json::array();
  for (const PictureEntry& p : model_->pictures()) {
    mats::Json refs0 = mats::Json::array(), refs1 = mats::Json::array();
    for (int r : p.refs0) refs0.push_back(r);
    for (int r : p.refs1) refs1.push_back(r);
    pics.push_back(mats::Json::object()
                       .set("strm", p.decodeIndex)
                       .set("disp", p.displayIndex)
                       .set("poc", p.poc)
                       .set("type", std::string(1, p.type))
                       .set("nal_type", p.codecType.toStdString())
                       .set("size_bytes", qint64(p.sizeBytes))
                       .set("offset", qint64(p.offset))
                       .set("qp", p.qp)
                       .set("time_sec", p.timeSec)
                       .set("refs_l0", refs0)
                       .set("refs_l1", refs1));
  }
  root.set("pictures", pics);
  const BufferSeries& b = model_->buffer();
  root.set("buffer", mats::Json::object()
                         .set("description", b.description.toStdString())
                         .set("overflows", b.overflows)
                         .set("underflows", b.underflows));
  mats::Json comments = mats::Json::array();
  const QMap<int, QString> cm = model_->comments();
  for (auto it = cm.constBegin(); it != cm.constEnd(); ++it)
    comments.push_back(mats::Json::object().set("strm", it.key()).set("text", it.value().toStdString()));
  root.set("comments", comments);
  int errors = 0, warnings = 0;
  for (const Message& m : model_->messages()) {
    if (m.severity == Message::Severity::Error) ++errors;
    if (m.severity == Message::Severity::Warning) ++warnings;
  }
  root.set("messages", mats::Json::object().set("errors", errors).set("warnings", warnings));
  f.write(QByteArray::fromStdString(root.dump(2)));
  return true;
}

void StreamEyeModule::selfTest() {
  loadDemo();
  // exercise the panels once: picture / block selection, statistics categories, stream viewer tree, hex search
  model_->setCurrentPicture(37);
  model_->setSelectedBlock(QPoint(1810, 1100));
  for (int c = 0; c < int(StatCategory::Count); ++c) statisticsPanel_->setSelection(StatScope::Picture, StatCategory(c), c % 2 == 1);
  statisticsPanel_->setSelection(StatScope::Picture, StatCategory::PuInter, false);
  areaChart_->view()->setMode(AreaChartView::Mode::SyntaxGroup);
  areaChart_->view()->grab();
  areaChart_->view()->setMode(AreaChartView::Mode::FrameType);
  const int unit = model_->firstUnitOfPicture(37);
  streamViewer_->selectUnit(unit >= 0 ? unit + 0 : 0, true);
  hexPanel_->find(QStringLiteral("00 00 01"));
  search(QStringLiteral("poc 30"));
  search(QStringLiteral("SPS"));
  model_->setCurrentPicture(26);
  model_->setSelectedBlock(QPoint(1090, 1150));
  for (const QString& l : builtinLayouts()) {
    applyLayout(l);
    for (QDockWidget* d : docks_)
      if (d->isVisible()) d->widget()->grab();
  }
  applyLayout(builtinLayouts().first());
  dpbPanel_->refresh();
  Q_EMIT statusMessage(tr("StreamEye: selftest demo loaded (%1 pictures, %2 syntax units)").arg(model_->pictureCount()).arg(model_->units().size()));
}

}  // namespace mats::gui
