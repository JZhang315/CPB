#include "modules/yuv_viewer/YuvViewerModule.h"

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMessageBox>
#include <QSpinBox>
#include <QStatusBar>
#include <QStyle>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

#include "app/Icons.h"
#include "modules/vq_estimator/model/VqDemoData.h"
#include "widgets/YuvFormatDialog.h"
#include "widgets/YuvImageView.h"
#include "widgets/YuvPixelGrid.h"
#include "widgets/YuvThumbnailStrip.h"

namespace mats::gui {

namespace {
QString yuvFilter() { return QObject::tr("Raw video (*.yuv *.y4m *.raw *.nv12 *.nv21 *.i420 *.yuyv *.uyvy *.p010 *.rgb *.bgr *.gray);;All files (*)"); }
}  // namespace

YuvViewerModule::YuvViewerModule(QWidget* parent) : ModuleWidget(parent) {
  lastFormat_.width = 1920;
  lastFormat_.height = 1080;
  lastFormat_.format = mats::PixelFormat::YUV420P;
  lastFormat_.fps = 25.0;
  openAction_ = makeAction(QStringLiteral("open"), tr("Open A..."), tr("Open a raw YUV / Y4M file"));
  openBAction_ = makeAction(QStringLiteral("compare"), tr("Open B..."), tr("Open a second file to compare (B tab, Diff tab)"));
  formatAction_ = makeAction(QStringLiteral("settings"), tr("Format..."), tr("Size / pixel format / frame rate of A"));
  playTimer_ = new QTimer(this);
  connect(playTimer_, &QTimer::timeout, this, [this]() {
    if (loading_) return;  // frame dropping when conversion is slower than the frame rate
    if (current_ + 1 >= frameCount_) {
      setPlaying(false);
      return;
    }
    navigate(current_ + 1);
  });
  buildWorkspace();
  connect(openAction_, &QAction::triggered, this, [this]() { openDialog(false); });
  connect(openBAction_, &QAction::triggered, this, [this]() { openDialog(true); });
  connect(formatAction_, &QAction::triggered, this, [this]() { formatDialog(false); });
}

YuvViewerModule::~YuvViewerModule() {
  playTimer_->stop();
  async_.waitAll();
  if (strip_) strip_->waitForJobs();
}

QString YuvViewerModule::description() const {
  return tr("Raw YUV / Y4M viewer: thumbnails, pixel value grid, component output, block grid, A/B/difference compare.");
}

// ------------------------------------------------------------------------------------------------ construction

void YuvViewerModule::buildWorkspace() {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  workspace_ = new QMainWindow(this);
  workspace_->setWindowFlags(Qt::Widget);
  workspace_->setObjectName(QStringLiteral("yuvWorkspace"));
  workspace_->setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks);
  layout->addWidget(workspace_);

  tabs_ = new QTabWidget(workspace_);
  tabs_->setDocumentMode(true);
  group_ = new YuvViewGroup(this);
  viewA_ = new YuvImageView(tabs_);
  viewB_ = new YuvImageView(tabs_);
  viewDiff_ = new YuvImageView(tabs_);
  viewA_->setPlaceholderText(tr("Open a raw YUV / Y4M file (toolbar: Open A, or drop a file)"));
  viewB_->setPlaceholderText(tr("Open a second file (toolbar: Open B) to compare"));
  viewDiff_->setPlaceholderText(tr("Difference A - B\n\nOpen B and select a diff mode"));
  for (YuvImageView* v : {viewA_, viewB_, viewDiff_}) {
    group_->add(v);
    connect(v, &YuvImageView::pixelHovered, this, [this](int x, int y) {
      hover_ = QPoint(x, y);
      updatePixelInfo(x, y);
      if (followAction_->isChecked() && x >= 0) {
        grid_->setCenter(QPoint(x, y));
        gridInfo_->setText(grid_->centerText());
      }
    });
    connect(v, &YuvImageView::pixelClicked, this, [this](int x, int y, Qt::MouseButton button) {
      if (button != Qt::LeftButton) return;
      // click locks the zoom panel position (click again on the same pixel to follow the mouse)
      if (locked_ == QPoint(x, y)) {
        locked_ = QPoint(-1, -1);
        followAction_->setChecked(true);
      } else {
        locked_ = QPoint(x, y);
        followAction_->setChecked(false);
        grid_->setCenter(locked_);
      }
      group_->setMarker(locked_);
      gridInfo_->setText(grid_->centerText());
    });
  }
  tabs_->addTab(viewA_, tr("A"));
  tabs_->addTab(viewB_, tr("B"));
  tabs_->addTab(viewDiff_, tr("Diff"));
  connect(tabs_, &QTabWidget::currentChanged, this, [this]() { updateZoomPanel(); });
  workspace_->setCentralWidget(tabs_);

  // navigation strip
  strip_ = new YuvThumbnailStrip(workspace_);
  auto* nav = new QDockWidget(tr("Navigation"), workspace_);
  nav->setObjectName(QStringLiteral("yuvNavigationDock"));
  nav->setWidget(strip_);
  nav->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
  workspace_->addDockWidget(Qt::TopDockWidgetArea, nav);
  connect(strip_, &YuvThumbnailStrip::frameActivated, this, [this](int i) { navigate(i); });

  // zoom panel
  auto* zoomPanel = new QWidget(workspace_);
  auto* zv = new QVBoxLayout(zoomPanel);
  zv->setContentsMargins(2, 2, 2, 2);
  zv->setSpacing(2);
  auto* zbar = new QToolBar(zoomPanel);
  zbar->setIconSize(QSize(16, 16));
  zoomComponents_ = new QComboBox(zbar);
  zoomComponents_->addItem(QStringLiteral("YUV"), int(YuvPixelGrid::CompAll));
  zoomComponents_->addItem(QStringLiteral("Y"), int(YuvPixelGrid::CompY));
  zoomComponents_->addItem(QStringLiteral("U"), int(YuvPixelGrid::CompU));
  zoomComponents_->addItem(QStringLiteral("V"), int(YuvPixelGrid::CompV));
  zoomComponents_->setToolTip(tr("Components shown in the value grid"));
  zbar->addWidget(zoomComponents_);
  hexAction_ = zbar->addAction(tr("FF"));
  hexAction_->setCheckable(true);
  hexAction_->setToolTip(tr("Hexadecimal values"));
  followAction_ = zbar->addAction(Icons::icon(QStringLiteral("search")), tr("Follow mouse"));
  followAction_->setCheckable(true);
  followAction_->setChecked(true);
  followAction_->setToolTip(tr("Follow the mouse (click a pixel in the picture to lock the position)"));
  zv->addWidget(zbar);
  grid_ = new YuvPixelGrid(zoomPanel);
  zv->addWidget(grid_, 1);
  gridInfo_ = new QLabel(zoomPanel);
  gridInfo_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  zv->addWidget(gridInfo_);
  auto* zoomDock = new QDockWidget(tr("Zoom"), workspace_);
  zoomDock->setObjectName(QStringLiteral("yuvZoomDock"));
  zoomDock->setWidget(zoomPanel);
  zoomDock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
  workspace_->addDockWidget(Qt::LeftDockWidgetArea, zoomDock);
  workspace_->resizeDocks({zoomDock}, {360}, Qt::Horizontal);
  workspace_->resizeDocks({nav}, {118}, Qt::Vertical);
  connect(zoomComponents_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int i) { grid_->setComponents(zoomComponents_->itemData(i).toInt()); });
  connect(hexAction_, &QAction::toggled, grid_, &YuvPixelGrid::setHex);
  connect(followAction_, &QAction::toggled, this, [this](bool on) {
    if (on) {
      locked_ = QPoint(-1, -1);
      group_->setMarker(locked_);
    }
  });
  connect(grid_, &YuvPixelGrid::pixelClicked, this, [this](const QPoint& p) {
    locked_ = p;
    followAction_->setChecked(false);
    group_->setMarker(p);
    gridInfo_->setText(grid_->centerText());
  });

  buildToolBar();

  statusFrame_ = new QLabel(workspace_);
  statusPos_ = new QLabel(workspace_);
  statusPixel_ = new QLabel(workspace_);
  statusFormat_ = new QLabel(workspace_);
  statusDiff_ = new QLabel(workspace_);
  workspace_->statusBar()->addWidget(statusPixel_, 1);
  workspace_->statusBar()->addPermanentWidget(statusDiff_);
  workspace_->statusBar()->addPermanentWidget(statusFormat_);
  workspace_->statusBar()->addPermanentWidget(statusFrame_);
  workspace_->statusBar()->addPermanentWidget(statusPos_);
  workspace_->statusBar()->setSizeGripEnabled(false);
}

void YuvViewerModule::buildToolBar() {
  toolbar_ = new QToolBar(tr("YUV"), workspace_);
  toolbar_->setObjectName(QStringLiteral("yuvToolbar"));
  toolbar_->setIconSize(QSize(18, 18));
  workspace_->addToolBar(Qt::TopToolBarArea, toolbar_);
  toolbar_->addAction(openAction_);
  toolbar_->addAction(openBAction_);
  closeBAction_ = toolbar_->addAction(Icons::icon(QStringLiteral("remove")), tr("Close B"));
  closeBAction_->setToolTip(tr("Close the comparison file B"));
  closeBAction_->setEnabled(false);
  connect(closeBAction_, &QAction::triggered, this, &YuvViewerModule::closeB);
  toolbar_->addAction(formatAction_);
  toolbar_->addSeparator();

  zoomCombo_ = new QComboBox(toolbar_);
  zoomCombo_->addItem(tr("Fit"), 0.0);
  for (double z : YuvImageView::zoomSteps()) zoomCombo_->addItem(QStringLiteral("x%1").arg(z), z);
  zoomCombo_->setToolTip(tr("Zoom (nearest neighbour when magnified)"));
  toolbar_->addWidget(zoomCombo_);
  connect(zoomCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int i) { group_->setZoom(zoomCombo_->itemData(i).toDouble()); });
  connect(group_, &YuvViewGroup::zoomChanged, this, [this](double z) {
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
  connect(gridCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) { group_->setGridSize(gridCombo_->itemData(i).toInt()); });
  outputCombo_ = new QComboBox(toolbar_);
  outputCombo_->addItems({tr("Output Y"), tr("Output U"), tr("Output V"), tr("Output RGB")});
  outputCombo_->setCurrentIndex(OutRgb);
  outputCombo_->setToolTip(tr("Displayed component"));
  toolbar_->addWidget(outputCombo_);
  connect(outputCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { requestFrame(); });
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
  connect(playAction_, &QAction::toggled, this, [this](bool on) { setPlaying(on); });
  speedCombo_ = new QComboBox(toolbar_);
  for (double s : {0.25, 0.5, 1.0, 2.0, 4.0}) speedCombo_->addItem(QStringLiteral("x%1").arg(s), s);
  speedCombo_->setCurrentIndex(2);
  speedCombo_->setToolTip(tr("Play speed (relative to the file frame rate)"));
  toolbar_->addWidget(speedCombo_);
  connect(speedCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { updatePlayInterval(); });
  frameSpin_ = new QSpinBox(toolbar_);
  frameSpin_->setRange(0, 0);
  frameSpin_->setToolTip(tr("Frame index"));
  toolbar_->addWidget(frameSpin_);
  frameTotal_ = new QLabel(QStringLiteral(" / 0 "), toolbar_);
  toolbar_->addWidget(frameTotal_);
  connect(frameSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
    if (v != current_) navigate(v);
  });
  toolbar_->addSeparator();
  toolbar_->addWidget(new QLabel(tr(" Diff "), toolbar_));
  diffCombo_ = new QComboBox(toolbar_);
  diffCombo_->addItems({tr("none"), tr("absolute"), tr("signed"), tr("heatmap")});
  diffCombo_->setCurrentIndex(int(yuvv::DiffMode::Heatmap));
  diffPlane_ = new QComboBox(toolbar_);
  diffPlane_->addItems({QStringLiteral("Y"), QStringLiteral("U"), QStringLiteral("V")});
  diffAmp_ = new QComboBox(toolbar_);
  for (int a : {1, 2, 4, 8, 16, 32}) diffAmp_->addItem(QStringLiteral("x%1").arg(a), a);
  diffAmp_->setCurrentIndex(2);
  for (QComboBox* c : {diffCombo_, diffPlane_, diffAmp_}) {
    toolbar_->addWidget(c);
    connect(c, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
      tabs_->setTabText(2, tr("Diff : %1").arg(diffCombo_->currentText()));
      requestFrame();
    });
  }
  tabs_->setTabText(2, tr("Diff : %1").arg(diffCombo_->currentText()));
}

// ------------------------------------------------------------------------------------------------ sources

bool YuvViewerModule::acceptsSource(const QString& pathOrUrl) const {
  static const QStringList ext = {QStringLiteral("yuv"), QStringLiteral("y4m"), QStringLiteral("raw"), QStringLiteral("nv12"),
                                  QStringLiteral("nv21"), QStringLiteral("i420"), QStringLiteral("yuyv"), QStringLiteral("uyvy"),
                                  QStringLiteral("p010"), QStringLiteral("rgb"), QStringLiteral("bgr"), QStringLiteral("gray")};
  return ext.contains(QFileInfo(pathOrUrl).suffix().toLower());
}

mats::yuv::YuvFormat YuvViewerModule::guessFormat(const QString& path) const {
  mats::yuv::YuvFormat f = lastFormat_;
  YuvFormatDialog::guess(path, &f);
  if (path.endsWith(QLatin1String(".y4m"), Qt::CaseInsensitive)) f.y4m = true;
  return f;
}

mats::yuv::YuvFormat YuvViewerModule::formatA() const { return a_ ? a_->format() : lastFormat_; }

bool YuvViewerModule::openInto(std::shared_ptr<yuvv::YuvViewerSource>* slot, const QString& path, const mats::yuv::YuvFormat& format, int offset,
                               QString* error) {
  auto src = std::make_shared<yuvv::YuvViewerSource>();
  const mats::Status s = src->open(path, format, offset);
  if (!s.ok()) {
    if (error) *error = tr("%1: %2").arg(path, QString::fromStdString(s.message()));
    emitEvent(mats::Severity::Warning, QStringLiteral("yuv"), QStringLiteral("open_failed"), tr("%1: %2").arg(path, QString::fromStdString(s.message())));
    return false;
  }
  if (src->frameCount() <= 0) {
    if (error) *error = tr("%1: the file is smaller than one frame of %2").arg(path, QString::fromStdString(src->format().describe()));
    return false;
  }
  *slot = src;
  return true;
}

bool YuvViewerModule::openA(const QString& path, const mats::yuv::YuvFormat& format, int frameOffset, QString* error) {
  if (demo_) {
    b_.reset();
    demo_ = false;
  }
  if (!openInto(&a_, path, format, frameOffset, error)) return false;
  if (!a_->format().y4m) lastFormat_ = a_->format();
  // zoom panel starts at the picture centre (until the mouse moves / a position is locked)
  locked_ = QPoint(-1, -1);
  group_->setMarker(locked_);
  followAction_->setChecked(true);
  grid_->setCenter(QPoint(a_->format().width / 2, a_->format().height / 2));
  afterSourcesChanged();
  Q_EMIT statusMessage(tr("YUV Viewer: %1 (%2, %3 frames)").arg(path, QString::fromStdString(a_->format().describe())).arg(a_->frameCount()));
  return true;
}

bool YuvViewerModule::openB(const QString& path, const mats::yuv::YuvFormat& format, int frameOffset, QString* error) {
  if (!openInto(&b_, path, format, frameOffset, error)) return false;
  afterSourcesChanged();
  return true;
}

void YuvViewerModule::closeB() {
  b_.reset();
  afterSourcesChanged();
}

bool YuvViewerModule::openSource(const QString& pathOrUrl, QString* error) {
  if (!ModuleWidget::openSource(pathOrUrl, error)) return false;
  return openA(currentSource(), guessFormat(currentSource()), 0, error);
}

void YuvViewerModule::closeSource() {
  setPlaying(false);
  a_.reset();
  b_.reset();
  afterSourcesChanged();
  ModuleWidget::closeSource();
}

void YuvViewerModule::openDialog(bool b) {
  const QString path = QFileDialog::getOpenFileName(this, b ? tr("Open B") : tr("Open YUV file"), b && b_ ? b_->path() : (a_ ? a_->path() : QString()), yuvFilter());
  if (path.isEmpty()) return;
  mats::yuv::YuvFormat f = guessFormat(path);
  if (b && a_ && !YuvFormatDialog::guess(path, &f)) f = a_->format();
  int offset = 0;
  if (!f.y4m) {
    YuvFormatDialog dlg(path, f, 0, this);
    if (dlg.exec() != QDialog::Accepted) return;
    f = dlg.format();
    offset = dlg.frameOffset();
  }
  QString err;
  const bool ok = b ? openB(path, f, offset, &err) : openA(path, f, offset, &err);
  if (!ok) QMessageBox::warning(this, title(), err);
  else if (!b) setSourceInternal(path);
}

void YuvViewerModule::formatDialog(bool b) {
  std::shared_ptr<yuvv::YuvViewerSource> src = b ? b_ : a_;
  if (!src) {
    openDialog(b);
    return;
  }
  YuvFormatDialog dlg(src->path(), src->format(), src->frameOffset(), this);
  if (dlg.exec() != QDialog::Accepted) return;
  QString err;
  const bool ok = b ? openB(src->path(), dlg.format(), dlg.frameOffset(), &err) : openA(src->path(), dlg.format(), dlg.frameOffset(), &err);
  if (!ok) QMessageBox::warning(this, title(), err);
}

void YuvViewerModule::afterSourcesChanged() {
  ++generation_;
  frameCount_ = a_ ? a_->frameCount() : (b_ ? b_->frameCount() : 0);
  if (a_ && b_) frameCount_ = std::min(a_->frameCount(), b_->frameCount());
  current_ = qBound<qint64>(0, current_, qMax<qint64>(0, frameCount_ - 1));
  const bool blocked = frameSpin_->blockSignals(true);
  frameSpin_->setRange(0, int(qMax<qint64>(0, frameCount_ - 1)));
  frameSpin_->setValue(int(current_));
  frameSpin_->blockSignals(blocked);
  frameTotal_->setText(QStringLiteral(" / %1 ").arg(frameCount_));
  tabs_->setTabText(0, a_ ? tr("A : %1").arg(QFileInfo(a_->path()).fileName()) : tr("A"));
  tabs_->setTabText(1, b_ ? tr("B : %1").arg(QFileInfo(b_->path()).fileName()) : tr("B :"));
  statusFormat_->setText(a_ ? QString::fromStdString(a_->format().describe()) : QString());
  closeBAction_->setEnabled(b_ != nullptr);
  if (a_) {
    const std::shared_ptr<yuvv::YuvViewerSource> src = a_;
    const double aspect = double(a_->format().width) / std::max(1, a_->format().height);
    strip_->setSource(int(a_->frameCount()), [src](int index, int w, int h) { return src->thumbnail(index, w, h); }, aspect);
    strip_->setCurrent(int(current_));
  } else {
    strip_->clear();
  }
  if (!a_) viewA_->clearImage();
  if (!b_) {
    viewB_->clearImage();
    viewDiff_->clearImage();
  }
  updatePlayInterval();
  requestFrame();
}

// ------------------------------------------------------------------------------------------------ display

yuvv::ViewRequest YuvViewerModule::viewRequest() const {
  yuvv::ViewRequest r;
  r.index = current_;
  static const mats::yuv::ComponentView views[] = {mats::yuv::ComponentView::YOnly, mats::yuv::ComponentView::UOnly, mats::yuv::ComponentView::VOnly,
                                                   mats::yuv::ComponentView::Color};
  r.view = views[qBound(0, outputCombo_->currentIndex(), 3)];
  r.diff = yuvv::DiffMode(diffCombo_->currentIndex());
  r.diffPlane = diffPlane_->currentIndex();
  r.amplification = diffAmp_->currentData().toDouble();
  return r;
}

void YuvViewerModule::requestFrame() {
  if (!a_ && !b_) return;
  if (loading_) {
    reloadPending_ = true;
    return;
  }
  loading_ = true;
  reloadPending_ = false;
  const auto a = a_;
  const auto b = b_;
  const yuvv::ViewRequest req = viewRequest();
  const int gen = generation_;
  async_.run<yuvv::ViewResult>([a, b, req]() { return yuvv::renderView(a, b, req); }, [this, gen](const yuvv::ViewResult& r) {
    loading_ = false;
    if (gen == generation_) applyView(r);
    if (reloadPending_ || gen != generation_ || r.index != current_) requestFrame();
  });
}

void YuvViewerModule::applyView(const yuvv::ViewResult& r) {
  shown_ = r;
  if (!r.imageA.isNull())
    viewA_->setImage(r.imageA);
  else if (a_) {
    viewA_->clearImage();
    viewA_->setPlaceholderText(r.errorA);
  }
  if (!r.imageB.isNull())
    viewB_->setImage(r.imageB);
  else if (b_) {
    viewB_->clearImage();
    viewB_->setPlaceholderText(r.errorB);
  }
  if (!r.diff.isNull()) {
    viewDiff_->setImage(r.diff);
  } else {
    viewDiff_->clearImage();
    viewDiff_->setPlaceholderText(b_ ? tr("Diff: %1").arg(diffCombo_->currentText()) : tr("Open B to compare"));
  }
  statusFrame_->setText(tr("Frame %1 / %2").arg(r.index).arg(frameCount_));
  if (r.diffMeanAbs >= 0)
    statusDiff_->setText(tr("|A-B| %1: mean %2, max %3%4%5")
                             .arg(diffPlane_->currentText())
                             .arg(r.diffMeanAbs, 0, 'f', 3)
                             .arg(r.diffMaxAbs)
                             .arg(r.psnrY >= 0 ? tr(", PSNR-Y %1 dB").arg(r.psnrY, 0, 'f', 2) : QString())
                             .arg(r.bScaled ? tr(" (B scaled)") : QString()));
  else
    statusDiff_->clear();
  updateZoomPanel();
  if (hover_.x() >= 0) updatePixelInfo(hover_.x(), hover_.y());
}

void YuvViewerModule::updateZoomPanel() {
  const int tab = tabs_->currentIndex();
  if (tab == 2 && shown_.a && shown_.b)
    grid_->setDifference(shown_.a, shown_.b);
  else if (tab == 1 && shown_.b)
    grid_->setFrame(shown_.b, shown_.colourB);
  else if (shown_.a)
    grid_->setFrame(shown_.a, shown_.colourA);
  else
    grid_->clearFrames();
  gridInfo_->setText(grid_->centerText());
}

void YuvViewerModule::navigate(qint64 index) {
  if (frameCount_ <= 0) return;
  index = qBound<qint64>(0, index, frameCount_ - 1);
  current_ = index;
  const bool b = frameSpin_->blockSignals(true);
  frameSpin_->setValue(int(index));
  frameSpin_->blockSignals(b);
  strip_->setCurrent(int(index));
  requestFrame();
  const double fps = a_ ? a_->format().fps : 25.0;
  Q_EMIT streamTimeChanged(double(index) / std::max(0.1, fps));
}

void YuvViewerModule::setCurrentFrame(qint64 index) { navigate(index); }

void YuvViewerModule::updatePixelInfo(int x, int y) {
  if (x < 0) {
    statusPos_->clear();
    return;
  }
  statusPos_->setText(tr("Pos: %1, %2").arg(x).arg(y));
  QStringList parts;
  const struct {
    const char* name;
    std::shared_ptr<const mats::VideoFrame> f;
  } frames[] = {{"A", shown_.a}, {"B", shown_.b}};
  for (const auto& e : frames) {
    if (!e.f || x >= e.f->width || y >= e.f->height) continue;
    const mats::yuv::PixelValues pv = mats::yuv::pixelValues(*e.f, x, y);
    parts << QStringLiteral("%1: Y %2 U %3 V %4  RGB %5").arg(QLatin1String(e.name)).arg(pv.yv).arg(pv.u).arg(pv.v).arg(QString::fromStdString(pv.hex));
  }
  statusPixel_->setText(parts.join(QStringLiteral("    ")));
}

void YuvViewerModule::updatePlayInterval() {
  const double fps = a_ ? std::max(0.1, a_->format().fps) : 25.0;
  const double speed = speedCombo_->currentData().toDouble();
  playTimer_->setInterval(std::max(1, int(1000.0 / (fps * std::max(0.05, speed)))));
}

void YuvViewerModule::setPlaying(bool on) {
  if (playAction_->isChecked() != on) {
    playAction_->setChecked(on);  // re-enters through toggled()
    return;
  }
  playAction_->setIcon(Icons::icon(on ? QStringLiteral("pause") : QStringLiteral("run")));
  if (on && frameCount_ > 0) {
    if (current_ + 1 >= frameCount_) navigate(0);
    updatePlayInterval();
    playTimer_->start();
  } else {
    playTimer_->stop();
  }
}

void YuvViewerModule::setZoom(double zoom) { group_->setZoom(zoom); }

void YuvViewerModule::setGridSize(int pixels) {
  const int i = gridCombo_->findData(pixels);
  gridCombo_->setCurrentIndex(i >= 0 ? i : 0);
}

void YuvViewerModule::setOutput(Output o) { outputCombo_->setCurrentIndex(int(o)); }

// ------------------------------------------------------------------------------------------------ state

QList<QAction*> YuvViewerModule::toolbarActions() const { return {openAction_, openBAction_, formatAction_}; }

QJsonObject YuvViewerModule::saveState() const {
  QJsonObject o;
  o.insert(QStringLiteral("grid"), gridCombo_->currentIndex());
  o.insert(QStringLiteral("output"), outputCombo_->currentIndex());
  o.insert(QStringLiteral("speed"), speedCombo_->currentIndex());
  o.insert(QStringLiteral("diff"), diffCombo_->currentIndex());
  o.insert(QStringLiteral("diffPlane"), diffPlane_->currentIndex());
  o.insert(QStringLiteral("diffAmp"), diffAmp_->currentIndex());
  o.insert(QStringLiteral("hex"), hexAction_->isChecked());
  o.insert(QStringLiteral("width"), lastFormat_.width);
  o.insert(QStringLiteral("height"), lastFormat_.height);
  o.insert(QStringLiteral("format"), QString::fromLatin1(mats::pixelFormatInfo(lastFormat_.format).name));
  o.insert(QStringLiteral("fps"), lastFormat_.fps);
  return o;
}

void YuvViewerModule::restoreState(const QJsonObject& o) {
  auto setIdx = [&o](QComboBox* c, const char* key) {
    const int i = o.value(QLatin1String(key)).toInt(-1);
    if (i >= 0 && i < c->count()) c->setCurrentIndex(i);
  };
  setIdx(gridCombo_, "grid");
  setIdx(outputCombo_, "output");
  setIdx(speedCombo_, "speed");
  setIdx(diffCombo_, "diff");
  setIdx(diffPlane_, "diffPlane");
  setIdx(diffAmp_, "diffAmp");
  hexAction_->setChecked(o.value(QStringLiteral("hex")).toBool());
  if (o.value(QStringLiteral("width")).toInt() > 0) {
    lastFormat_.width = o.value(QStringLiteral("width")).toInt();
    lastFormat_.height = o.value(QStringLiteral("height")).toInt();
    const mats::PixelFormat pf = mats::pixelFormatFromName(o.value(QStringLiteral("format")).toString().toStdString());
    if (pf != mats::PixelFormat::Unknown) lastFormat_.format = pf;
    if (o.value(QStringLiteral("fps")).toDouble() > 0) lastFormat_.fps = o.value(QStringLiteral("fps")).toDouble();
  }
}

void YuvViewerModule::selfTest() {
  setPlaying(false);
  vq::DemoFiles files;
  QString err;
  if (!vq::VqDemoData::writeFiles(&files, &err)) {
    Q_EMIT statusMessage(tr("YUV Viewer demo: %1").arg(err));
    return;
  }
  // real reader / conversion / diff paths on small synthetic files (reference + distorted copy)
  if (!openA(files.raw, guessFormat(files.raw), 0, &err) || !openB(files.a, guessFormat(files.a), 0, &err)) {
    Q_EMIT statusMessage(tr("YUV Viewer demo: %1").arg(err));
    return;
  }
  demo_ = true;
  navigate(4);
  async_.waitAll();
  QCoreApplication::processEvents();
  applyView(yuvv::renderView(a_, b_, viewRequest()));
  // locked zoom position inside the moving disc, x4 zoom, 8x8 grid
  locked_ = QPoint(60, 50);
  followAction_->setChecked(false);
  grid_->setCenter(locked_);
  group_->setMarker(locked_);
  setGridSize(8);
  setZoom(3.0);
  for (QWidget* v : {static_cast<QWidget*>(viewB_), static_cast<QWidget*>(viewDiff_)}) v->grab();
  updateZoomPanel();
  const QString detail = tr("YUV Viewer: selftest demo (%1 frames %2x%3, A = reference, B = distorted, mean |A-B| Y %4)")
                             .arg(frameCount_)
                             .arg(files.width)
                             .arg(files.height)
                             .arg(shown_.diffMeanAbs, 0, 'f', 3);
  setProperty("selfTestDetail", detail);
  setProperty("selfTestError", frameCount_ == files.frames && shown_.a && shown_.b && !shown_.diff.isNull() ? QString() : tr("YUV demo frames not rendered"));
  Q_EMIT statusMessage(detail);
}

}  // namespace mats::gui
