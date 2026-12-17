#include "modules/stream_compare/StreamCompareModule.h"

#include <QAction>
#include <QCoreApplication>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMainWindow>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QScrollArea>
#include <QStatusBar>
#include <QStyle>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>
#include <fstream>
#include <limits>

#include "app/Icons.h"
#include "app/ThemeManager.h"
#include "mats/core/Csv.h"
#include "modules/stream_compare/model/ScDemoData.h"
#include "modules/vq_estimator/panels/VqStreamInfoFill.h"
#include "widgets/JsonTreeView.h"
#include "widgets/VqFrameChart.h"
#include "widgets/VqStreamInfoTree.h"

namespace mats::gui {

using sc::Series;

namespace {

constexpr int kChartHeight = 168;

QIcon swatch(const QColor& c) {
  QPixmap pm(14, 14);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.fillRect(QRect(1, 5, 12, 4), c);
  return QIcon(pm);
}

QString unitOf(Series s) {
  switch (s) {
    case Series::BitAllocation: return QStringLiteral("bits");
    case Series::InstantBitrate: return QStringLiteral("bit/s");
    case Series::Sizes: return QStringLiteral("bytes");
    default: return QString();
  }
}

QString axisBytes(double v) {
  if (v >= 1e6) return QStringLiteral("%1M").arg(v / 1e6, 0, 'f', 1);
  if (v >= 1e4) return QStringLiteral("%1k").arg(v / 1e3, 0, 'f', 0);
  return QString::number(v, 'f', v < 10 ? 1 : 0);
}

}  // namespace

StreamCompareModule::StreamCompareModule(QWidget* parent) : ModuleWidget(parent) {
  for (Series s : {Series::BitAllocation, Series::InstantBitrate, Series::Luminance, Series::Movement, Series::Sizes, Series::Qp})
    seriesMask_ |= 1u << int(s);
  addAction_ = makeAction(QStringLiteral("add"), tr("Add streams..."), tr("Add encoded streams (raw ES or containers)"));
  removeAction_ = makeAction(QStringLiteral("remove"), tr("Remove stream"), tr("Remove the selected stream"));
  clearAction_ = makeAction(QStringLiteral("clear"), tr("Remove all"), tr("Remove every stream"));
  exportAction_ = makeAction(QStringLiteral("export"), tr("Export..."), tr("Export per-frame series (CSV) or a JSON report"));
  buildWorkspace();
  connect(addAction_, &QAction::triggered, this, [this]() {
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, tr("Add streams"), QString(),
        tr("Video streams (*.264 *.h264 *.avc *.265 *.h265 *.hevc *.266 *.vvc *.ivf *.obu *.m2v *.mpv *.avs3 *.mp4 *.mov *.mkv *.webm *.ts *.m2ts *.mpg);;All files (*)"));
    for (const QString& p : paths) addStream(p);
  });
  connect(removeAction_, &QAction::triggered, this, [this]() { removeStream(selected_); });
  connect(clearAction_, &QAction::triggered, this, &StreamCompareModule::clearStreams);
  connect(exportAction_, &QAction::triggered, this, [this]() {
    const QString path = QFileDialog::getSaveFileName(this, tr("Export stream comparison"), QStringLiteral("stream_compare.json"), reportFileFilter());
    if (path.isEmpty()) return;
    QString err;
    if (!exportReport(path, &err)) QMessageBox::warning(this, title(), err);
  });
  updatePlaceholder();
}

StreamCompareModule::~StreamCompareModule() {
  for (Entry& e : streams_)
    if (e.cancel) e.cancel->store(true);
  async_.waitAll();
}

QString StreamCompareModule::description() const {
  return tr("Compare N encoded streams: bit allocation, instant bitrate, luminance, movement, sizes and QP on one time axis.");
}

// ------------------------------------------------------------------------------------------------ construction

void StreamCompareModule::buildWorkspace() {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  workspace_ = new QMainWindow(this);
  workspace_->setWindowFlags(Qt::Widget);
  workspace_->setObjectName(QStringLiteral("scWorkspace"));
  workspace_->setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks);
  layout->addWidget(workspace_);

  scroll_ = new QScrollArea(workspace_);
  scroll_->setWidgetResizable(true);
  scroll_->setFrameShape(QFrame::NoFrame);
  chartHost_ = new QWidget(scroll_);
  chartLayout_ = new QVBoxLayout(chartHost_);
  chartLayout_->setContentsMargins(2, 2, 2, 2);
  chartLayout_->setSpacing(4);
  placeholder_ = new QLabel(tr("Add encoded streams (toolbar: Add streams, or open files with this module).\n\n"
                               "Raw elementary streams (H.264, HEVC, VVC, AV1, VP9, MPEG-2, AVS3) are parsed natively; "
                               "MP4 / MKV / TS containers are demultiplexed with FFmpeg. Luminance and movement need decoding "
                               "and are computed in the background."),
                            chartHost_);
  placeholder_->setWordWrap(true);
  placeholder_->setAlignment(Qt::AlignCenter);
  placeholder_->setObjectName(QStringLiteral("placeholderNote"));
  chartLayout_->addWidget(placeholder_);
  chartLayout_->addStretch(0);
  scroll_->setWidget(chartHost_);
  workspace_->setCentralWidget(scroll_);

  infoTabs_ = new QTabWidget(workspace_);
  infoTabs_->setDocumentMode(true);
  streamInfo_ = new VqStreamInfoTree(infoTabs_);
  streamInfo_->setPlaceholderText(tr("Select a stream"));
  frameInfo_ = new VqStreamInfoTree(infoTabs_);
  frameInfo_->setPlaceholderText(tr("Click a chart to place the cursor"));
  frameInfo_->setColumnHidden(2, true);
  infoTabs_->addTab(streamInfo_, tr("Stream"));
  infoTabs_->addTab(frameInfo_, tr("Frame"));
  auto* streamDock = new QDockWidget(tr("Stream"), workspace_);
  streamDock->setObjectName(QStringLiteral("scStreamDock"));
  streamDock->setWidget(infoTabs_);
  streamDock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
  workspace_->addDockWidget(Qt::LeftDockWidgetArea, streamDock);
  headers_ = new JsonTreeView(workspace_);
  headers_->setAutoExpandDepth(1);
  auto* headersDock = new QDockWidget(tr("Headers"), workspace_);
  headersDock->setObjectName(QStringLiteral("scHeadersDock"));
  headersDock->setWidget(headers_);
  headersDock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
  workspace_->addDockWidget(Qt::LeftDockWidgetArea, headersDock);
  workspace_->splitDockWidget(streamDock, headersDock, Qt::Vertical);
  workspace_->resizeDocks({streamDock}, {380}, Qt::Horizontal);
  connect(headers_, &JsonTreeView::currentChanged, this, [this](const QString& path, const mats::Json& value) {
    showSelection(mats::Json::object().set("path", path.toStdString()).set("value", value));
  });

  buildToolBar();
  progress_ = new QProgressBar(workspace_);
  progress_->setRange(0, 100);
  progress_->setMaximumWidth(240);
  progress_->setVisible(false);
  statusCursor_ = new QLabel(workspace_);
  workspace_->statusBar()->addWidget(statusCursor_, 1);
  workspace_->statusBar()->addPermanentWidget(progress_);
  workspace_->statusBar()->setSizeGripEnabled(false);
}

void StreamCompareModule::buildToolBar() {
  toolbar_ = new QToolBar(tr("Stream Compare"), workspace_);
  toolbar_->setObjectName(QStringLiteral("scToolbar"));
  toolbar_->setIconSize(QSize(18, 18));
  toolbar_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  workspace_->addToolBar(Qt::TopToolBarArea, toolbar_);
  for (QAction* a : {addAction_, removeAction_, clearAction_}) {
    toolbar_->addAction(a);
  }
  toolbar_->addSeparator();
  barsAction_ = new QAction(Icons::icon(QStringLiteral("blocks")), tr("BarChart"), this);
  barsAction_->setCheckable(true);
  barsAction_->setChecked(true);
  barsAction_->setToolTip(tr("Frame-size bars (picture type colours: I red, P blue, B green)"));
  toolbar_->addAction(barsAction_);
  connect(barsAction_, &QAction::toggled, this, [this](bool on) { setSeriesVisible(Series::Sizes, on); });
  for (int i = 0; i < sc::kSeriesCount; ++i) {
    const Series s = Series(i);
    if (s == Series::Sizes) {
      seriesActions_[i] = barsAction_;
      continue;
    }
    QString text = sc::seriesName(s);
    text.replace(QLatin1Char('&'), QStringLiteral("&&"));  // not a mnemonic
    QAction* a = new QAction(swatch(sc::seriesColor(s)), text, this);
    a->setCheckable(true);
    a->setChecked((seriesMask_ & (1u << i)) != 0);
    a->setToolTip(tr("Show %1").arg(sc::seriesName(s)));
    toolbar_->addAction(a);
    seriesActions_[i] = a;
    connect(a, &QAction::toggled, this, [this, s](bool on) { setSeriesVisible(s, on); });
  }
  toolbar_->addSeparator();
  QAction* fit = toolbar_->addAction(Icons::icon(QStringLiteral("zoom_fit")), tr("Fit"));
  QAction* zin = toolbar_->addAction(Icons::icon(QStringLiteral("zoom_in")), tr("Zoom in"));
  QAction* zout = toolbar_->addAction(Icons::icon(QStringLiteral("zoom_out")), tr("Zoom out"));
  connect(fit, &QAction::triggered, this, [this]() {
    view0_ = view1_ = 0;
    for (Entry& e : streams_) e.chart->setView(0, 0);
  });
  auto zoomBy = [this](double f) {
    if (streams_.isEmpty()) return;
    const VqFrameChart* c = streams_.first().chart;
    double x0 = c->viewStart(), x1 = c->viewEnd();
    const double centre = std::isfinite(cursor_) && cursor_ >= x0 && cursor_ <= x1 ? cursor_ : (x0 + x1) / 2;
    x0 = centre - (centre - x0) * f;
    x1 = centre + (x1 - centre) * f;
    view0_ = x0;
    view1_ = x1;
    for (Entry& e : streams_) e.chart->setView(x0, x1);
  };
  connect(zin, &QAction::triggered, this, [zoomBy]() { zoomBy(0.5); });
  connect(zout, &QAction::triggered, this, [zoomBy]() { zoomBy(2.0); });
  toolbar_->addSeparator();
  QAction* first = toolbar_->addAction(style()->standardIcon(QStyle::SP_MediaSkipBackward), tr("First"));
  QAction* prev = toolbar_->addAction(Icons::icon(QStringLiteral("step_back")), tr("Prev"));
  QAction* next = toolbar_->addAction(Icons::icon(QStringLiteral("step_forward")), tr("Next"));
  QAction* last = toolbar_->addAction(style()->standardIcon(QStyle::SP_MediaSkipForward), tr("Last"));
  for (QAction* a : {fit, zin, zout, first, prev, next, last}) a->setProperty("compact", true);
  connect(first, &QAction::triggered, this, [this]() { setCursorTime(0.0); });
  connect(prev, &QAction::triggered, this, [this]() { stepFrame(-1); });
  connect(next, &QAction::triggered, this, [this]() { stepFrame(1); });
  connect(last, &QAction::triggered, this, [this]() {
    const Entry* e = entry(selected_);
    if (e) setCursorTime(double(std::max(0, e->data->frames() - 1)) / e->data->fps());
  });
  toolbar_->addSeparator();
  toolbar_->addAction(exportAction_);
  // compact buttons for navigation / zoom (text only on the series toggles)
  for (QAction* a : toolbar_->actions())
    if (a->property("compact").toBool())
      if (QWidget* w = toolbar_->widgetForAction(a))
        if (auto* b = qobject_cast<QToolButton*>(w)) b->setToolButtonStyle(Qt::ToolButtonIconOnly);
}

// ------------------------------------------------------------------------------------------------ streams

bool StreamCompareModule::acceptsSource(const QString& pathOrUrl) const { return !QFileInfo(pathOrUrl).suffix().isEmpty(); }

bool StreamCompareModule::openSource(const QString& pathOrUrl, QString* error) {
  if (!ModuleWidget::openSource(pathOrUrl, error)) return false;
  // demo content is replaced by the first real stream
  QVector<int> demoIds;
  for (const Entry& e : streams_)
    if (e.data->demo) demoIds << e.data->id;
  for (int id : demoIds) removeStream(id);
  addStream(currentSource());
  return true;
}

void StreamCompareModule::closeSource() {
  clearStreams();
  ModuleWidget::closeSource();
}

StreamCompareModule::Entry* StreamCompareModule::entry(int id) {
  for (Entry& e : streams_)
    if (e.data->id == id) return &e;
  return nullptr;
}

const StreamCompareModule::Entry* StreamCompareModule::entry(int id) const {
  for (const Entry& e : streams_)
    if (e.data->id == id) return &e;
  return nullptr;
}

const sc::StreamData* StreamCompareModule::stream(int id) const {
  const Entry* e = entry(id);
  return e ? e->data.get() : nullptr;
}

int StreamCompareModule::addStream(const QString& path) {
  auto sd = std::make_shared<sc::StreamData>();
  sd->path = path;
  return insertStream(sd, true);
}

int StreamCompareModule::insertStream(std::shared_ptr<sc::StreamData> streamData, bool analyse) {
  Entry e;
  e.data = std::move(streamData);
  e.data->id = nextId_++;
  e.chart = new VqFrameChart(chartHost_);
  e.chart->setHeaderVisible(true);
  e.chart->setXFormat(VqFrameChart::XFormat::Time);
  e.chart->setMinimumHeight(kChartHeight);
  e.chart->setAxisValueFormatter(&axisBytes);
  e.chart->setPlaceholderText(tr("analysing %1 ...").arg(QFileInfo(e.data->path).fileName()));
  const int id = e.data->id;
  connect(e.chart, &VqFrameChart::activated, this, [this, id]() { selectStream(id); });
  connect(e.chart, &VqFrameChart::cursorRequested, this, [this](double x) { setCursorTime(x); });
  connect(e.chart, &VqFrameChart::viewChanged, this, [this](double x0, double x1) {
    view0_ = x0;
    view1_ = x1;
    for (Entry& o : streams_) o.chart->setView(x0, x1);
  });
  chartLayout_->insertWidget(chartLayout_->count() - 1, e.chart, 1);
  streams_.append(e);
  rebuildChart(streams_.last());
  updatePlaceholder();
  if (selected_ < 0) selectStream(id);
  if (analyse) startAnalysis(streams_.last());
  return id;
}

void StreamCompareModule::removeStream(int id) {
  for (int i = 0; i < streams_.size(); ++i) {
    if (streams_[i].data->id != id) continue;
    if (streams_[i].cancel) streams_[i].cancel->store(true);
    streams_[i].chart->deleteLater();
    streams_.removeAt(i);
    break;
  }
  if (selected_ == id) selected_ = -1;
  if (selected_ < 0 && !streams_.isEmpty()) selectStream(streams_.first().data->id);
  syncTimeRange();
  if (streams_.isEmpty()) {
    streamInfo_->clearInfo();
    frameInfo_->clearInfo();
    headers_->clear();
  }
  updatePlaceholder();
  updateBusy();
}

void StreamCompareModule::clearStreams() {
  QVector<int> ids;
  for (const Entry& e : streams_) ids << e.data->id;
  for (int id : ids) removeStream(id);
}

void StreamCompareModule::updatePlaceholder() {
  placeholder_->setVisible(streams_.isEmpty());
  removeAction_->setEnabled(selected_ >= 0);
  clearAction_->setEnabled(!streams_.isEmpty());
  exportAction_->setEnabled(!streams_.isEmpty());
}

void StreamCompareModule::updateBusy() {
  bool busy = false;
  double prog = 0;
  int n = 0;
  for (const Entry& e : streams_) {
    if (!e.data->probeDone || e.data->contentRunning) busy = true;
    if (e.data->contentRunning) {
      prog += e.data->contentProgress;
      ++n;
    }
  }
  progress_->setVisible(busy);
  if (busy) {
    progress_->setValue(n ? int(100 * prog / n) : 0);
    progress_->setFormat(n ? tr("decoding %p%") : tr("analysing..."));
  }
  if (busy != busy_) {
    busy_ = busy;
    Q_EMIT busyChanged(busy);
  }
}

void StreamCompareModule::startAnalysis(Entry& e) {
  e.cancel = std::make_shared<std::atomic<bool>>(false);
  const auto cancel = e.cancel;
  const QString path = e.data->path;
  const int id = e.data->id;
  updateBusy();
  async_.run<vq::EsProbeResult>([path, cancel]() { return vq::probeEncodedStream(path, cancel.get()); },
                                [this, id](const vq::EsProbeResult& r) {
                                  Entry* en = entry(id);
                                  if (!en) return;
                                  en->data->probe = r;
                                  en->data->probeDone = true;
                                  rebuildChart(*en);
                                  if (id == selected_) refreshInfo();
                                  if (!r.ok) {
                                    emitEvent(mats::Severity::Warning, QStringLiteral("compare"), QStringLiteral("analysis_failed"),
                                              tr("%1: %2").arg(en->data->path, r.error));
                                    en->chart->setPlaceholderText(tr("%1: %2").arg(QFileInfo(en->data->path).fileName(), r.error));
                                  } else {
                                    Q_EMIT statusMessage(tr("Stream Compare: %1 - %2 pictures %3").arg(QFileInfo(en->data->path).fileName()).arg(r.pictures.size()).arg(r.summaryLine()));
                                    startContent(id);
                                  }
                                  updateBusy();
                                });
}

void StreamCompareModule::startContent(int id) {
  Entry* e = entry(id);
  if (!e) return;
  e->data->contentRunning = true;
  e->data->contentProgress = 0;
  const auto cancel = e->cancel;
  const QString path = e->data->path;
  auto lastPct = std::make_shared<std::atomic<int>>(-1);
  std::function<void(double)> progress = [this, id, lastPct](double p) {
    const int pct = int(p * 100);
    if (pct == lastPct->exchange(pct)) return;
    QMetaObject::invokeMethod(
        this,
        [this, id, p]() {
          Entry* en = entry(id);
          if (!en || !en->data->contentRunning) return;
          en->data->contentProgress = p;
          en->chart->setHeader(en->data->headerTitle(), en->data->headerDetail());
          updateBusy();
        },
        Qt::QueuedConnection);
  };
  updateBusy();
  async_.run<sc::ContentResult>([path, cancel, progress]() { return sc::analyzeContent(path, cancel.get(), progress); },
                                [this, id](const sc::ContentResult& r) {
                                  Entry* en = entry(id);
                                  if (!en) return;
                                  en->data->content = r;
                                  en->data->contentRunning = false;
                                  en->data->contentDone = true;
                                  rebuildChart(*en);
                                  if (id == selected_) refreshInfo();
                                  refreshFrameInfo();
                                  updateBusy();
                                });
}

void StreamCompareModule::selectStream(int id) {
  if (!entry(id)) return;
  selected_ = id;
  for (Entry& e : streams_) e.chart->setSelected(e.data->id == id);
  refreshInfo();
  refreshFrameInfo();
  updatePlaceholder();
}

// ------------------------------------------------------------------------------------------------ charts

void StreamCompareModule::setSeriesVisible(Series s, bool visible) {
  const unsigned bit = 1u << int(s);
  seriesMask_ = visible ? (seriesMask_ | bit) : (seriesMask_ & ~bit);
  QAction* a = seriesActions_[int(s)];
  if (a && a->isChecked() != visible) {
    const bool b = a->blockSignals(true);
    a->setChecked(visible);
    a->blockSignals(b);
  }
  rebuildAllCharts();
}

bool StreamCompareModule::isSeriesVisible(Series s) const { return (seriesMask_ & (1u << int(s))) != 0; }

void StreamCompareModule::rebuildAllCharts() {
  for (Entry& e : streams_) rebuildChart(e);
}

void StreamCompareModule::syncTimeRange() {
  // common time axis: every chart spans the longest stream
  double end = 0.0;
  for (const Entry& e : streams_)
    if (e.data->probeDone && e.data->probe.ok) end = std::max(end, double(e.data->frames()) / e.data->fps());
  for (Entry& e : streams_) {
    e.chart->setDataRangeOverride(0.0, end > 0 ? end : 0.0);
    e.chart->setView(view0_, view1_);
  }
}

void StreamCompareModule::rebuildChart(Entry& e) {
  const sc::StreamData& d = *e.data;
  e.chart->setHeader(d.headerTitle(), d.headerDetail());
  e.chart->setSlotWidth(1.0 / d.fps());
  QVector<VqFrameChart::BarSeries> bars;
  QVector<VqFrameChart::LineSeries> lines;
  if (d.probeDone && d.probe.ok) {
    if (isSeriesVisible(Series::Sizes)) {
      VqFrameChart::BarSeries b;
      b.name = tr("Sizes (bytes)");
      d.series(Series::Sizes, &b.x, &b.value);
      for (const vq::EsPicture& p : d.probe.pictures) b.type.append(p.type);
      bars.append(b);
    }
    int group = 1;
    for (Series s : {Series::BitAllocation, Series::InstantBitrate, Series::Luminance, Series::Movement, Series::LumaMovement, Series::Qp}) {
      const int g = group++;
      if (!isSeriesVisible(s)) continue;
      if (s == Series::LumaMovement) {
        // both features on one shared 8-bit scale
        for (Series part : {Series::Luminance, Series::Movement}) {
          VqFrameChart::LineSeries l;
          l.name = part == Series::Luminance ? tr("L&M luminance") : tr("L&M movement");
          l.color = part == Series::Luminance ? sc::seriesColor(Series::LumaMovement) : sc::seriesColor(Series::LumaMovement).darker(160);
          l.scaleGroup = g;
          l.decimals = 2;
          d.series(part, &l.x, &l.y);
          if (!l.x.isEmpty()) lines.append(l);
        }
        continue;
      }
      VqFrameChart::LineSeries l;
      l.name = sc::seriesName(s);
      l.color = sc::seriesColor(s);
      l.scaleGroup = g;
      l.unit = unitOf(s);
      l.decimals = s == Series::Luminance || s == Series::Movement || s == Series::Qp ? 2 : 0;
      d.series(s, &l.x, &l.y);
      if (!l.x.isEmpty()) lines.append(l);
    }
  }
  e.chart->setBarSeries(bars);
  e.chart->setLineSeries(lines);
  e.chart->setCursorX(cursor_);
  syncTimeRange();
}

void StreamCompareModule::setCursorTime(double seconds) {
  cursor_ = std::max(0.0, seconds);
  for (Entry& e : streams_) {
    // snap per stream to its own frame slot
    const double fps = e.data->fps();
    e.chart->setCursorX(std::floor(cursor_ * fps + 1e-6) / fps);
  }
  statusCursor_->setText(tr("Cursor: %1").arg(VqFrameChart::formatTime(cursor_)));
  Q_EMIT streamTimeChanged(cursor_);
  refreshFrameInfo();
}

void StreamCompareModule::stepFrame(int delta) {
  const Entry* e = entry(selected_);
  const double fps = e ? e->data->fps() : 25.0;
  const double idx = std::floor(cursor_ * fps + 1e-6) + delta;
  setCursorTime(std::max(0.0, idx) / fps);
}

// ------------------------------------------------------------------------------------------------ info panels

void StreamCompareModule::refreshInfo() {
  const Entry* e = entry(selected_);
  if (!e) {
    streamInfo_->clearInfo();
    headers_->clear();
    return;
  }
  const sc::StreamData& d = *e->data;
  if (!d.probeDone) {
    streamInfo_->clearInfo();
    streamInfo_->addRow(nullptr, tr("file"), QFileInfo(d.path).fileName());
    streamInfo_->addRow(nullptr, tr("status"), tr("analysing..."));
    headers_->clear();
    return;
  }
  vq::fillEncodedInfo(streamInfo_, d.probe, true);
  if (d.probe.ok) {
    QTreeWidgetItem* c = streamInfo_->addSection(tr("content (decoded)"));
    if (d.contentDone && d.content.error.isEmpty()) {
      streamInfo_->addRow(c, tr("luminance avg"), QString::number(d.content.lumaAvg, 'f', 2));
      streamInfo_->addRow(c, tr("movement avg"), QString::number(d.content.movementAvg, 'f', 2));
      streamInfo_->addRow(c, tr("SI max / TI max"), QStringLiteral("%1 / %2").arg(d.content.siMax, 0, 'f', 2).arg(d.content.tiMax, 0, 'f', 2));
      streamInfo_->addRow(c, tr("decoded frames"), QString::number(d.content.luma.size()));
      if (!d.content.decoder.isEmpty()) streamInfo_->addRow(c, tr("decoder"), d.content.decoder);
    } else if (d.contentRunning) {
      streamInfo_->addRow(c, tr("status"), tr("decoding %1%").arg(int(d.contentProgress * 100)));
    } else {
      streamInfo_->addRow(c, tr("status"), d.content.error.isEmpty() ? tr("not available") : d.content.error);
    }
    streamInfo_->addRow(nullptr, tr("input"), d.probe.inputMode);
    streamInfo_->addRow(nullptr, tr("file"), d.path)->setToolTip(1, d.path);
  }
  headers_->setJson(d.probe.headers);
}

void StreamCompareModule::refreshFrameInfo() {
  frameInfo_->clearInfo();
  const Entry* e = entry(selected_);
  if (!e || !e->data->probeDone || !e->data->probe.ok) return;
  const sc::StreamData& d = *e->data;
  const int idx = int(std::floor(cursor_ * d.fps() + 1e-6));
  infoTabs_->setTabText(1, tr("Frame %1").arg(idx));
  if (idx < 0 || idx >= d.frames()) {
    frameInfo_->addRow(nullptr, tr("frame"), tr("%1 (beyond the end of this stream)").arg(idx));
    return;
  }
  const vq::EsPicture& p = d.probe.pictures[size_t(idx)];
  frameInfo_->addRow(nullptr, tr("display index"), QString::number(idx));
  frameInfo_->addRow(nullptr, tr("decode index"), QString::number(p.decodeIndex));
  frameInfo_->addRow(nullptr, tr("time"), VqFrameChart::formatTime(idx / d.fps()));
  frameInfo_->addRow(nullptr, tr("type"), QString(QLatin1Char(p.type)));
  frameInfo_->addRow(nullptr, tr("size (bytes)"), vq::groupDigits(p.bytes));
  frameInfo_->addRow(nullptr, tr("bits"), vq::groupDigits(p.bytes * 8));
  const std::vector<double> ib = d.instantBitrate(1.0);
  if (size_t(idx) < ib.size()) frameInfo_->addRow(nullptr, tr("instant bitrate"), tr("%1 bit/s").arg(vq::groupDigits(qint64(std::llround(ib[size_t(idx)])))));
  if (p.qp >= 0) frameInfo_->addRow(nullptr, tr("qp"), QString::number(p.qp, 'f', 2));
  if (size_t(idx) < d.content.luma.size()) frameInfo_->addRow(nullptr, tr("luminance"), QString::number(d.content.luma[size_t(idx)], 'f', 2));
  if (size_t(idx) < d.content.movement.size()) frameInfo_->addRow(nullptr, tr("movement"), QString::number(d.content.movement[size_t(idx)], 'f', 2));
}

// ------------------------------------------------------------------------------------------------ export / state

QList<QAction*> StreamCompareModule::toolbarActions() const { return {addAction_, exportAction_}; }

QString StreamCompareModule::reportFileFilter() const { return tr("JSON report (*.json);;CSV per-frame series (*.csv)"); }

bool StreamCompareModule::exportReport(const QString& path, QString* error) {
  if (path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) return writeCsv(path, error);
  return writeJson(path, error);
}

bool StreamCompareModule::writeCsv(const QString& path, QString* error) const {
  std::ofstream f(path.toStdString(), std::ios::binary | std::ios::trunc);
  if (!f) {
    if (error) *error = tr("Cannot write %1").arg(path);
    return false;
  }
  mats::CsvWriter csv(f);
  csv.row({"stream", "path", "frame", "time_s", "type", "bytes", "instant_bitrate_bps", "qp", "luminance", "movement"});
  for (const Entry& e : streams_) {
    const sc::StreamData& d = *e.data;
    if (!d.probe.ok) continue;
    const std::vector<double> ib = d.instantBitrate(1.0);
    for (size_t i = 0; i < d.probe.pictures.size(); ++i) {
      const vq::EsPicture& p = d.probe.pictures[i];
      csv.field(int64_t(d.id)).field(d.path.toStdString()).field(int64_t(i)).field(double(i) / d.fps(), 6).field(std::string(1, p.type)).field(p.bytes);
      csv.field(i < ib.size() ? ib[i] : 0.0, 0);
      if (p.qp >= 0)
        csv.field(p.qp, 3);
      else
        csv.field(std::string());
      if (i < d.content.luma.size())
        csv.field(d.content.luma[i], 3);
      else
        csv.field(std::string());
      if (i < d.content.movement.size())
        csv.field(d.content.movement[i], 3);
      else
        csv.field(std::string());
      csv.endRow();
    }
  }
  return bool(f);
}

bool StreamCompareModule::writeJson(const QString& path, QString* error) const {
  mats::Json root = mats::Json::object();
  root.set("module", "stream_compare");
  mats::Json arr = mats::Json::array();
  for (const Entry& e : streams_) {
    const sc::StreamData& d = *e.data;
    mats::Json s = mats::Json::object();
    s.set("path", d.path.toStdString());
    s.set("demo", d.demo);
    s.set("ok", d.probe.ok);
    if (!d.probe.ok) {
      s.set("error", d.probe.error.toStdString());
      arr.push_back(s);
      continue;
    }
    s.set("codec", d.probe.codec.toStdString());
    s.set("profile", d.probe.profile.toStdString());
    s.set("chroma", d.probe.chroma.toStdString());
    s.set("width", d.probe.width);
    s.set("height", d.probe.height);
    s.set("fps", d.probe.fps);
    s.set("pictures", int64_t(d.probe.pictures.size()));
    s.set("stream_stats", d.probe.stats.toJson(false));
    if (std::isfinite(d.probe.ePsnr)) s.set("epsnr_estimate_db", d.probe.ePsnr);
    if (d.contentDone && d.content.error.isEmpty())
      s.set("content", mats::Json::object()
                           .set("luminance_avg", d.content.lumaAvg)
                           .set("movement_avg", d.content.movementAvg)
                           .set("si_max", d.content.siMax)
                           .set("ti_max", d.content.tiMax));
    arr.push_back(s);
  }
  root.set("streams", arr);
  if (!root.writeFile(path.toStdString(), 2)) {
    if (error) *error = tr("Cannot write %1").arg(path);
    return false;
  }
  return true;
}

QJsonObject StreamCompareModule::saveState() const {
  QJsonObject o;
  o.insert(QStringLiteral("series"), int(seriesMask_));
  return o;
}

void StreamCompareModule::restoreState(const QJsonObject& o) {
  if (!o.contains(QStringLiteral("series"))) return;
  const unsigned mask = unsigned(o.value(QStringLiteral("series")).toInt());
  for (int i = 0; i < sc::kSeriesCount; ++i) setSeriesVisible(Series(i), (mask & (1u << i)) != 0);
}

void StreamCompareModule::selfTest() {
  clearStreams();
  async_.waitAll();
  QCoreApplication::processEvents();
  for (const sc::StreamData& d : sc::ScDemoData::streams()) insertStream(std::make_shared<sc::StreamData>(d), false);
  updatePlaceholder();
  if (!streams_.isEmpty()) selectStream(streams_.first().data->id);
  setCursorTime(2.32);
  // exercise every series toggle once
  for (int i = 0; i < sc::kSeriesCount; ++i) {
    const bool was = isSeriesVisible(Series(i));
    setSeriesVisible(Series(i), !was);
    setSeriesVisible(Series(i), was);
  }
  const QString detail = tr("Stream Compare: selftest demo (%1 synthetic streams)").arg(streams_.size());
  setProperty("selfTestDetail", detail);
  Q_EMIT statusMessage(detail);
}

}  // namespace mats::gui
