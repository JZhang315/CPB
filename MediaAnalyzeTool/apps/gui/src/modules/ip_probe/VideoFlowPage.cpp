#include "modules/ip_probe/VideoFlowPage.h"

#if MATS_GUI_HAVE_ST2110
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QProgressBar>
#include <QResizeEvent>
#include <QShowEvent>
#include <QScrollArea>
#include <QVBoxLayout>
#include <cmath>
#include <limits>

#include "app/ThemeManager.h"
#include "modules/ip_probe/IpProbeFormat.h"
#include "widgets/HistogramWidget.h"
#include "widgets/LedIndicator.h"
#include "widgets/TableWidgetBase.h"
#include "widgets/TimelineWidget.h"
#include "widgets/VideoView.h"

namespace mats::gui::ipprobe {

using namespace mats::st2110;

namespace {

QString shortNs(double ns) {
  const double a = std::fabs(ns);
  if (a < 1.0) return QStringLiteral("0");
  if (a < 1000.0) return QString::number(ns, 'f', 0) + QStringLiteral("n");
  if (a < 1e6) return QString::number(ns / 1e3, 'f', a < 1e4 ? 1 : 0) + microSign();
  if (a < 1e9) return QString::number(ns / 1e6, 'f', a < 1e7 ? 1 : 0) + QStringLiteral("m");
  return QString::number(ns / 1e9, 'f', 1) + QStringLiteral("s");
}

// Library log histogram -> widget bins (trimmed to the occupied range, one empty bin of margin on each side).
QVector<HistogramWidget::Bin> toBins(const LogHistogram& h, double highlightNs, const QColor& highlight) {
  QVector<HistogramWidget::Bin> out;
  const std::vector<LogHistogram::Bin> bins = h.bins(false);
  int first = -1, last = -1;
  for (int i = 0; i < int(bins.size()); ++i)
    if (bins[size_t(i)].count) {
      if (first < 0) first = i;
      last = i;
    }
  if (first < 0) return out;
  first = qMax(0, first - 1);
  last = qMin(int(bins.size()) - 1, last + 1);
  for (int i = first; i <= last; ++i) {
    const LogHistogram::Bin& b = bins[size_t(i)];
    HistogramWidget::Bin wb;
    double c;
    if (b.lowNs < 0 && b.highNs > 0)
      c = 0;
    else
      c = (b.lowNs < 0 ? -1.0 : 1.0) * std::sqrt(std::fabs(b.lowNs) * std::fabs(b.highNs));
    wb.label = shortNs(c);
    wb.count = double(b.count);
    wb.tooltip = QStringLiteral("[%1 .. %2): %3 frames/packets").arg(fmtNs(b.lowNs), fmtNs(b.highNs)).arg(qulonglong(b.count));
    if (std::isfinite(highlightNs) && highlightNs >= b.lowNs && highlightNs < b.highNs) {
      wb.color = highlight;
      wb.tooltip += QStringLiteral("\n(contains the nominal value %1)").arg(fmtNs(highlightNs));
    }
    out.push_back(wb);
  }
  return out;
}

QString timeOfDay(int64_t ns) {
  const int64_t day = 86400LL * 1000000000LL;
  int64_t t = ns % day;
  if (t < 0) t += day;
  const int64_t s = t / 1000000000LL;
  return QStringLiteral("%1:%2:%3.%4")
      .arg(int(s / 3600), 2, 10, QLatin1Char('0'))
      .arg(int((s / 60) % 60), 2, 10, QLatin1Char('0'))
      .arg(int(s % 60), 2, 10, QLatin1Char('0'))
      .arg(qlonglong(t % 1000000000LL), 9, 10, QLatin1Char('0'));
}

QGroupBox* box(const QString& title, QWidget* parent) {
  auto* b = new QGroupBox(title, parent);
  b->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  return b;
}

}  // namespace

// ======================================================================================================== recent

RecentPacketsTable::RecentPacketsTable(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(0, 0, 0, 0);
  v->setSpacing(2);
  table_ = new TableWidgetBase({tr("#"), tr("Receive time"), tr("Delta"), tr("RTP timestamp"), tr("Sequence"), tr("M"), tr("Size")}, this);
  table_->setSortingEnabled(false);
  table_->horizontalHeader()->setStretchLastSection(true);
  table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  table_->setColumnWidth(0, 80);
  table_->setColumnWidth(1, 160);
  table_->setColumnWidth(2, 100);
  table_->setColumnWidth(3, 110);
  table_->setColumnWidth(4, 110);
  table_->setColumnWidth(5, 30);
  note_ = new QLabel(this);
  note_->setObjectName(QStringLiteral("placeholderNote"));
  note_->setWordWrap(true);
  v->addWidget(table_, 1);
  v->addWidget(note_);
}

void RecentPacketsTable::clear() { table_->removeAllRows(); }

void RecentPacketsTable::setPackets(const std::vector<RecentPacket>& packets, bool extendedSeq, bool precise) {
  const int n = int(packets.size());
  table_->setRowCount(n);
  for (int row = 0; row < n; ++row) {
    const RecentPacket& p = packets[size_t(n - 1 - row)];  // newest first
    table_->setCellText(row, 0, QString::number(qulonglong(p.index)));
    table_->setCellText(row, 1, timeOfDay(p.timestampNs));
    table_->setCellText(row, 2, p.index > 1 ? fmtNs(double(p.deltaNs), 3) : QStringLiteral("-"));
    table_->setCellText(row, 3, QString::number(p.rtpTimestamp));
    table_->setCellText(row, 4, QString::number(qlonglong(p.sequence)));
    table_->setCellText(row, 5, p.marker ? QStringLiteral("M") : QString());
    table_->setCellText(row, 6, QString::number(p.size));
  }
  const QString seqTitle = extendedSeq ? tr("Ext. sequence") : tr("RTP sequence");
  const QString deltaTitle = precise ? tr("Delta") : tr("Delta (est.)");
  if (!table_->horizontalHeaderItem(4) || table_->horizontalHeaderItem(4)->text() != seqTitle)
    table_->setHorizontalHeaderItem(4, new QTableWidgetItem(seqTitle));
  if (!table_->horizontalHeaderItem(2) || table_->horizontalHeaderItem(2)->text() != deltaTitle)
    table_->setHorizontalHeaderItem(2, new QTableWidgetItem(deltaTitle));
  note_->setText(precise ? tr("Newest first. Delta = receive-time difference to the previous packet of this flow.")
                         : tr("Newest first. Receive times are software timestamps: the deltas include host / scheduler "
                              "jitter and are estimates only."));
}

// ======================================================================================================== page

VideoFlowPage::VideoFlowPage(QWidget* parent) : QWidget(parent) { buildUi(); }

void VideoFlowPage::buildUi() {
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  scroll_ = new QScrollArea(this);
  scroll_->setWidgetResizable(true);
  scroll_->setFrameShape(QFrame::NoFrame);
  content_ = new QWidget(scroll_);
  grid_ = new QGridLayout(content_);
  grid_->setContentsMargins(2, 2, 2, 2);
  grid_->setSpacing(6);
  scroll_->setWidget(content_);
  outer->addWidget(scroll_);
  const ThemeManager& tm = ThemeManager::instance();

  // ---- preview
  {
    QGroupBox* b = box(tr("Video preview"), content_);
    auto* v = new QVBoxLayout(b);
    v->setContentsMargins(4, 4, 4, 4);
    preview_ = new VideoView(b);
    preview_->setMinimumSize(256, 144);
    preview_->setCheckerboardEnabled(false);
    preview_->setPlaceholderText(tr("No reconstructed frame yet"));
    v->addWidget(preview_, 1);
    previewNote_ = new QLabel(b);
    previewNote_->setObjectName(QStringLiteral("placeholderNote"));
    previewNote_->setWordWrap(true);
    v->addWidget(previewNote_);
    smallBoxes_ << b;
  }
  // ---- identity
  {
    QGroupBox* b = box(tr("Stream identity"), content_);
    QFormLayout* f = makeForm(b);
    idName_ = addValueRow(f, tr("Name"));
    idSrc_ = addValueRow(f, tr("Source"));
    idDst_ = addValueRow(f, tr("Destination"));
    idSsrc_ = addValueRow(f, tr("SSRC / PT"));
    idRaster_ = addValueRow(f, tr("Raster"));
    idRate_ = addValueRow(f, tr("Frame rate"), tr("Declared (SDP) / measured from the RTP timestamps"));
    idSampling_ = addValueRow(f, tr("Sampling"));
    idPgroup_ = addValueRow(f, tr("Pixel group"));
    idPacking_ = addValueRow(f, tr("Packing"), tr("Declared (SDP PM=) / detected from the SRD layout"));
    idSender_ = addValueRow(f, tr("Sender type"), tr("ST 2110-21 TP: declared (SDP) / detected from the packet timing"));
    idColor_ = addValueRow(f, tr("Colorimetry"));
    idFormatFrom_ = addValueRow(f, tr("Format from"));
    idBitrate_ = addValueRow(f, tr("Bitrate (L2)"));
    idPktRate_ = addValueRow(f, tr("Packet rate"));
    smallBoxes_ << b;
  }
  // ---- frame analysis + SRD distribution
  {
    QGroupBox* b = box(tr("Frame analysis"), content_);
    auto* v = new QVBoxLayout(b);
    v->setContentsMargins(0, 0, 0, 4);
    QFormLayout* f = makeForm(nullptr);
    faPpf_ = addValueRow(f, tr("Packets / frame"), tr("current / min / max"));
    faSrdLen_ = addValueRow(f, tr("SRD length"), tr("min / max / last (bytes)"));
    faPayload_ = addValueRow(f, tr("Payload"), tr("UDP payload min / max (bytes)"));
    faMulti_ = addValueRow(f, tr("Multi-line packets"));
    faFrames_ = addValueRow(f, tr("Frames"));
    v->addLayout(f);
    auto* t = new QLabel(tr("SRD distribution (sample row data headers per packet)"), b);
    t->setObjectName(QStringLiteral("sectionTitle"));
    v->addWidget(t);
    auto* g = new QGridLayout();
    g->setContentsMargins(6, 0, 6, 0);
    g->setVerticalSpacing(2);
    const QStringList names = {tr("1 SRD"), tr("2 SRD"), tr("3 SRD"), tr("> 3")};
    for (int i = 0; i < 4; ++i) {
      g->addWidget(new QLabel(names[i], b), i, 0);
      srdBars_[i] = new QProgressBar(b);
      srdBars_[i]->setRange(0, 1000);
      srdBars_[i]->setValue(0);
      srdBars_[i]->setTextVisible(true);
      srdBars_[i]->setMaximumHeight(16);
      g->addWidget(srdBars_[i], i, 1);
    }
    g->setColumnStretch(1, 1);
    v->addLayout(g);
    smallBoxes_ << b;
  }
  // ---- sequence analysis
  {
    QGroupBox* b = box(tr("Sequence analysis"), content_);
    auto* g = new QGridLayout(b);
    g->setContentsMargins(6, 4, 6, 4);
    g->setVerticalSpacing(2);
    g->setHorizontalSpacing(12);
    auto* h1 = new QLabel(tr("RTP (16 bit)"), b);
    auto* h2 = new QLabel(tr("Extended (32 bit)"), b);
    h1->setToolTip(tr("RTP header sequence number"));
    h2->setToolTip(tr("RFC 4175 extended sequence number (RTP sequence + 16 high bits in the payload header)"));
    QFont bold = h1->font();
    bold.setBold(true);
    h1->setFont(bold);
    h2->setFont(bold);
    g->addWidget(h1, 0, 1, Qt::AlignRight);
    g->addWidget(h2, 0, 2, Qt::AlignRight);
    const QStringList rows = {tr("Received"), tr("Lost"), tr("Gap events"), tr("Duplicates"), tr("Reordered"), tr("Resets"), tr("Last")};
    for (int r = 0; r < SeqRowCount; ++r) {
      g->addWidget(new QLabel(rows[r], b), r + 1, 0);
      for (int c = 0; c < 2; ++c) {
        seq_[r][c] = new QLabel(QStringLiteral("-"), b);
        seq_[r][c]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        seq_[r][c]->setTextInteractionFlags(Qt::TextSelectableByMouse);
        g->addWidget(seq_[r][c], r + 1, c + 1);
      }
    }
    g->setColumnStretch(0, 1);
    smallBoxes_ << b;
  }
  // ---- frame integrity
  {
    QGroupBox* b = box(tr("Frame integrity"), content_);
    QFormLayout* f = makeForm(b);
    fiLast_ = new QLabel(b);
    f->addRow(tr("Last frame"), fiLast_);
    fiTotal_ = addValueRow(f, tr("Frames"));
    fiComplete_ = addValueRow(f, tr("Complete"));
    fiIncomplete_ = addValueRow(f, tr("Incomplete"));
    fiMissingPkts_ = addValueRow(f, tr("Missing packets"), tr("Packets missing inside frames (sequence span)"));
    fiMissingLines_ = addValueRow(f, tr("Missing lines"), tr("Lines without any sample data / frames affected"));
    fiPartial_ = addValueRow(f, tr("Partial lines"));
    fiOoo_ = addValueRow(f, tr("Out of order"), tr("Frames with reordered packets or SRD positions going backwards"));
    fiMarker_ = addValueRow(f, tr("Marker missing"), tr("Frames ended by an RTP timestamp change instead of the marker bit"));
    fiLate_ = addValueRow(f, tr("Late packets"), tr("Packets that arrived for an already finished frame"));
    smallBoxes_ << b;
  }
  // ---- picture checks
  {
    QGroupBox* b = box(tr("Picture checks"), content_);
    auto* v = new QVBoxLayout(b);
    v->setContentsMargins(6, 4, 6, 4);
    v->setSpacing(3);
    auto addLed = [b, v](const QString& name, LedIndicator** led, QLabel** text) {
      auto* h = new QHBoxLayout();
      *led = new LedIndicator(LedIndicator::State::Off, b);
      h->addWidget(*led);
      h->addWidget(new QLabel(name, b));
      h->addStretch(1);
      *text = new QLabel(QStringLiteral("-"), b);
      h->addWidget(*text);
      v->addLayout(h);
    };
    addLed(tr("Frozen"), &ledFrozen_, &pcFrozen_);
    addLed(tr("Black"), &ledBlack_, &pcBlack_);
    addLed(tr("No signal"), &ledNoSignal_, &pcNoSignal_);
    pcInfo_ = new QLabel(b);
    pcInfo_->setObjectName(QStringLiteral("placeholderNote"));
    pcInfo_->setWordWrap(true);
    v->addWidget(pcInfo_);
    pcWindow_ = new QLabel(b);
    v->addWidget(pcWindow_);
    pcTimeline_ = new TimelineWidget(b);
    pcTimeline_->setLanes({tr("Frozen"), tr("Black"), tr("No signal")});
    pcTimeline_->setLaneHeight(16);
    v->addWidget(pcTimeline_);
    smallBoxes_ << b;
  }
  // ---- ST 2110-21 timing
  {
    timingBox_ = new QGroupBox(tr("ST 2110-21 timing"), content_);
    auto* g = new QGridLayout(timingBox_);
    timingGrid_ = g;
    g->setContentsMargins(6, 4, 6, 4);
    g->setHorizontalSpacing(10);
    auto* left = new QWidget(timingBox_);
    timingLeft_ = left;
    QFormLayout* f = makeForm(left);
    f->setContentsMargins(0, 0, 0, 0);
    auto* badges = new QHBoxLayout();
    tmEstimated_ = new QLabel(left);
    tmCompliance_ = new QLabel(left);
    badges->addWidget(tmCompliance_);
    badges->addWidget(tmEstimated_);
    badges->addStretch(1);
    f->addRow(tr("Result"), badges);
    tmClock_ = addValueRow(f, tr("Clock / timestamps"), tr("Effective clock mode (TAI / UTC / relative) and the receive timestamp source"));
    tmSender_ = addValueRow(f, tr("Sender model"), tr("declared (SDP) / detected / evaluated"));
    tmFrames_ = addValueRow(f, tr("Frames analysed"));
    tmTro_ = addValueRow(f, tr("TRO"), tr("First packet time - frame epoch: avg (min .. max)"));
    tmTroDefault_ = addValueRow(f, tr("TRO default"));
    tmRtpOffset_ = addValueRow(f, tr("RTP TS offset"), tr("RTP timestamp vs. arrival of the first packet (avg, min .. max)"));
    tmPit_ = addValueRow(f, tr("PIT"), tr("Inter-packet time min / avg / max"));
    tmGap_ = addValueRow(f, tr("Inter-frame gap"), tr("Last packet of a frame to the first packet of the next one: avg (max)"));

    auto* right = new QWidget(timingBox_);
    timingRight_ = right;
    auto* rv = new QVBoxLayout(right);
    rv->setContentsMargins(0, 0, 0, 0);
    // rows = metrics, columns = sender models (N / NL / W)
    models_ = new TableWidgetBase({QString(), tr("N"), tr("NL"), tr("W")}, right);
    models_->setSortingEnabled(false);
    models_->setSelectionMode(QAbstractItemView::NoSelection);
    models_->setRowCount(ModelRowCount);
    const QStringList rowNames = {tr("VRX peak / VRX full"), tr("CINST peak / CMAX"), tr("VRX violations"), tr("CINST violations"),
                                  tr("Frames failed / evaluated"), tr("Result")};
    for (int r = 0; r < ModelRowCount; ++r) models_->setCellText(r, 0, rowNames[r]);
    models_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    models_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    models_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    models_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    models_->horizontalHeaderItem(1)->setToolTip(tr("Narrow (gapped) sender"));
    models_->horizontalHeaderItem(2)->setToolTip(tr("Narrow Linear sender"));
    models_->horizontalHeaderItem(3)->setToolTip(tr("Wide sender"));
    const int rowH = models_->verticalHeader()->defaultSectionSize();
    models_->setFixedHeight(models_->horizontalHeader()->sizeHint().height() + ModelRowCount * rowH + 2 * models_->frameWidth() + 2);
    rv->addWidget(models_);
    auto* fillRow = new QHBoxLayout();
    fillRow->addWidget(new QLabel(tr("VRX buffer fill (evaluated model)"), right));
    vrxFill_ = new QProgressBar(right);
    vrxFill_->setRange(0, 1000);
    vrxFill_->setMaximumHeight(16);
    fillRow->addWidget(vrxFill_, 1);
    rv->addLayout(fillRow);
    auto* modelNote = new QLabel(tr("* = evaluated model (declared in the SDP, otherwise detected)."), right);
    modelNote->setObjectName(QStringLiteral("placeholderNote"));
    rv->addWidget(modelNote);
    rv->addStretch(1);

    troHist_ = new HistogramWidget(timingBox_);
    troHist_->setTitle(tr("TRO distribution (frames)"));
    troHist_->setPlaceholderText(tr("No frame timing yet"));
    troHist_->setMinimumHeight(140);
    devHist_ = new HistogramWidget(timingBox_);
    devHist_->setTitle(tr("Packet deviation from the ideal schedule"));
    devHist_->setPlaceholderText(tr("No frame timing yet"));
    devHist_->setMinimumHeight(140);
    devHist_->setLogScale(true);
    devHist_->setBarColor(tm.seriesColor(2));
  }
  // ---- recent packets
  {
    recentBox_ = new QGroupBox(tr("Recent packets (last 100)"), content_);
    auto* v = new QVBoxLayout(recentBox_);
    v->setContentsMargins(4, 4, 4, 4);
    recent_ = new RecentPacketsTable(recentBox_);
    recent_->setMinimumHeight(240);
    v->addWidget(recent_);
  }
  relayout(true);
  clear();
}

void VideoFlowPage::resizeEvent(QResizeEvent* e) {
  QWidget::resizeEvent(e);
  relayout();
}

void VideoFlowPage::showEvent(QShowEvent* e) {
  QWidget::showEvent(e);
  relayout();
}

void VideoFlowPage::relayout(bool force) {
  // The page's own width (the scroll viewport is only resized once the page is shown); keep room for the scroll bar.
  const int w = width() - 24;
  // as many columns (1..3) as fit without clipping the widest box
  int boxMin = 300;
  for (QGroupBox* b : smallBoxes_) boxMin = qMax(boxMin, b->minimumSizeHint().width());
  const int spacing = grid_->horizontalSpacing();
  const int cols = qBound(1, (w + spacing) / (boxMin + spacing), 3);
  // the timing box: side by side when the form and the model table fit next to each other, else stacked
  const bool wideTiming = w >= timingLeft_->minimumSizeHint().width() + timingRight_->minimumSizeHint().width() + 40;
  if (!force && cols == columns_ && wideTiming == wideTiming_) return;
  columns_ = cols;
  wideTiming_ = wideTiming;
  for (QWidget* t : std::initializer_list<QWidget*>{timingLeft_, timingRight_, troHist_, devHist_}) timingGrid_->removeWidget(t);
  if (wideTiming) {
    timingGrid_->addWidget(timingLeft_, 0, 0);
    timingGrid_->addWidget(timingRight_, 0, 1);
    timingGrid_->addWidget(troHist_, 1, 0);
    timingGrid_->addWidget(devHist_, 1, 1);
    timingGrid_->setColumnStretch(1, 1);
  } else {
    timingGrid_->addWidget(timingLeft_, 0, 0);
    timingGrid_->addWidget(timingRight_, 1, 0);
    timingGrid_->addWidget(troHist_, 2, 0);
    timingGrid_->addWidget(devHist_, 3, 0);
    timingGrid_->setColumnStretch(1, 0);
  }
  timingGrid_->setColumnStretch(0, 1);
  for (QGroupBox* b : smallBoxes_) grid_->removeWidget(b);
  grid_->removeWidget(timingBox_);
  grid_->removeWidget(recentBox_);
  int r = 0, c = 0;
  for (QGroupBox* b : smallBoxes_) {
    grid_->addWidget(b, r, c, Qt::AlignTop);
    if (++c >= cols) {
      c = 0;
      ++r;
    }
  }
  if (c != 0) ++r;
  grid_->addWidget(timingBox_, r++, 0, 1, cols);
  grid_->addWidget(recentBox_, r++, 0, 1, cols);
  for (int i = 0; i < 3; ++i) grid_->setColumnStretch(i, i < cols ? 1 : 0);
  grid_->setRowStretch(r, 1);
}

void VideoFlowPage::clear() {
  preview_->clearImage();
  previewNote_->setText(QString());
  for (QLabel* l : {idName_, idSrc_, idDst_, idSsrc_, idRaster_, idRate_, idSampling_, idPgroup_, idPacking_, idSender_, idColor_,
                    idFormatFrom_, idBitrate_, idPktRate_, faPpf_, faSrdLen_, faPayload_, faMulti_, faFrames_, fiTotal_,
                    fiComplete_, fiIncomplete_, fiMissingLines_, fiPartial_, fiOoo_, fiMarker_, fiMissingPkts_, fiLate_, pcFrozen_,
                    pcBlack_, pcNoSignal_, tmClock_, tmSender_, tmTro_, tmTroDefault_, tmRtpOffset_, tmPit_, tmGap_, tmFrames_})
    l->setText(QStringLiteral("-"));
  for (auto& row : seq_)
    for (QLabel* l : row) l->setText(QStringLiteral("-"));
  for (QProgressBar* b : srdBars_) b->setValue(0);
  setBadgeNeutral(fiLast_, tr("n/a"));
  setBadgeNeutral(tmCompliance_, tr("no data"));
  setBadgeNeutral(tmEstimated_, tr("timestamps unknown"));
  troHist_->clear();
  devHist_->clear();
  clearModels();
  vrxFill_->setValue(0);
  pcTimeline_->clearSegments();
  pcInfo_->setText(QString());
  recent_->clear();
}

void VideoFlowPage::clearModels() {
  for (int r = 0; r < ModelRowCount; ++r)
    for (int c = 1; c < 4; ++c) models_->setCellText(r, c, QStringLiteral("-"));
}

void VideoFlowPage::setSnapshot(const FlowSnapshot& s, const QImage& preview) {
  if (!preview.isNull())
    preview_->setImage(preview);
  else
    preview_->clearImage();
  updateIdentity(s);
  if (s.video) {
    const VideoStats& v = *s.video;
    previewNote_->setText(!v.reconstructionSupported
                              ? tr("Preview not available: reconstruction of this sampling / depth is not supported.")
                              : preview.isNull() ? tr("Waiting for the first complete frame.")
                                                 : tr("Last complete frame (reconstructed, downscaled to %1x%2).")
                                                       .arg(preview.width())
                                                       .arg(preview.height()));
    updateFrame(v);
    updateIntegrity(v.integrity);
    updatePicture(v.picture, s.info.lastSeenNs, s.info.firstSeenNs);
  }
  updateSequence(s);
  updateTiming(s);
  recent_->setPackets(s.info.recent, s.video.has_value(), s.info.timestampsPrecise);
  relayout();  // box minimum widths depend on the values shown
}

void VideoFlowPage::updateIdentity(const FlowSnapshot& s) {
  const FlowInfo& i = s.info;
  idName_->setText(QString::fromStdString(i.displayName()));
  idSrc_->setText(QString::fromStdString(i.key.src.toString()));
  idDst_->setText(QString::fromStdString(i.key.dst.toString()) + (i.vlanId >= 0 ? tr("  (VLAN %1)").arg(i.vlanId) : QString()));
  idSsrc_->setText(QStringLiteral("%1 / %2").arg(fmtHex32(i.key.ssrc)).arg(i.payloadType));
  idBitrate_->setText(tr("%1 (payload %2)").arg(fmtBitrate(i.wireBitrate), fmtBitrate(i.payloadBitrate)));
  idPktRate_->setText(tr("%1 pkt/s").arg(QString::number(i.packetRate, 'f', 0)));
  if (!s.video) return;
  const VideoStats& v = *s.video;
  const VideoFormat& f = v.format;
  idRaster_->setText(f.hasRaster() ? QStringLiteral("%1 x %2 %3").arg(f.width).arg(f.height).arg(f.interlaced ? tr("interlaced") : f.segmented ? tr("PsF") : tr("progressive"))
                                   : tr("unknown"));
  QString rate = f.hasRate() ? QString::fromStdString(f.rateString()) + QStringLiteral(" (%1 Hz)").arg(f.frameRate(), 0, 'f', 3) : tr("unknown");
  if (v.measuredFrameRate > 0) rate += tr(" / measured %1").arg(v.measuredFrameRate, 0, 'f', 3);
  idRate_->setText(rate);
  idSampling_->setText(QStringLiteral("%1, %2 bit").arg(QString::fromLatin1(samplingName(f.sampling))).arg(f.depth));
  idPgroup_->setText(v.pgroup.valid() ? tr("%1 bytes / %2 pixels").arg(v.pgroup.bytes).arg(v.pgroup.pixels) : tr("unknown"));
  idPacking_->setText(QStringLiteral("%1 / %2").arg(QString::fromLatin1(packingName(f.packing)), QString::fromLatin1(packingName(v.packingDetected))));
  const SenderType detected = s.timing ? s.timing->detected : SenderType::Unknown;
  idSender_->setText(QStringLiteral("%1 / %2").arg(QString::fromLatin1(senderTypeName(f.senderType)), QString::fromLatin1(senderTypeName(detected))));
  QString col = QString::fromStdString(f.colorimetry);
  if (!f.tcs.empty()) col += QStringLiteral(", TCS ") + QString::fromStdString(f.tcs);
  idColor_->setText(col.isEmpty() ? QStringLiteral("-") : col);
  idFormatFrom_->setText(v.formatFromSdp ? tr("SDP") : QString::fromStdString(f.source.empty() ? std::string("heuristic") : f.source));
}

void VideoFlowPage::updateFrame(const VideoStats& v) {
  faPpf_->setText(QStringLiteral("%1 / %2 / %3").arg(v.packetsPerFrameCur).arg(v.packetsPerFrameMin).arg(v.packetsPerFrameMax));
  faSrdLen_->setText(QStringLiteral("%1 / %2 / %3").arg(v.srdLengthMin).arg(v.srdLengthMax).arg(v.srdLengthLast));
  faPayload_->setText(QStringLiteral("%1 / %2").arg(v.payloadMin).arg(v.payloadMax));
  faMulti_->setText(v.multiLinePackets ? tr("yes") : tr("no"));
  faFrames_->setText(fmtCount(v.integrity.totalFrames));
  const uint64_t tot = v.srdCountHist[1] + v.srdCountHist[2] + v.srdCountHist[3] + v.srdCountHist[4];
  for (int k = 0; k < 4; ++k) {
    const uint64_t n = v.srdCountHist[size_t(k + 1)];
    srdBars_[k]->setValue(tot ? int(1000.0 * double(n) / double(tot)) : 0);
    srdBars_[k]->setFormat(QStringLiteral("%1  (%2)").arg(fmtPercent(double(n), double(tot)), fmtCount(n)));
  }
}

void VideoFlowPage::updateSequence(const FlowSnapshot& s) {
  auto fill = [this](int col, const SeqCounters& c, const QString& last) {
    seq_[SeqReceived][col]->setText(fmtCount(c.received));
    seq_[SeqLost][col]->setText(fmtCount(c.lost));
    seq_[SeqGaps][col]->setText(fmtCount(c.gapEvents));
    seq_[SeqDup][col]->setText(fmtCount(c.duplicates));
    seq_[SeqReorder][col]->setText(fmtCount(c.reordered));
    seq_[SeqResets][col]->setText(fmtCount(c.resets));
    seq_[SeqLast][col]->setText(last);
    const ThemeManager& tm = ThemeManager::instance();
    seq_[SeqLost][col]->setStyleSheet(c.lost ? QStringLiteral("color:%1;font-weight:bold;").arg(tm.error().name()) : QString());
    seq_[SeqDup][col]->setStyleSheet(c.duplicates ? QStringLiteral("color:%1;").arg(tm.warning().name()) : QString());
    seq_[SeqReorder][col]->setStyleSheet(c.reordered ? QStringLiteral("color:%1;").arg(tm.warning().name()) : QString());
  };
  fill(0, s.info.rtpSeq, s.info.rtpSeq.lastSeq >= 0 ? QString::number(qlonglong(s.info.rtpSeq.lastSeq)) : QStringLiteral("-"));
  if (s.video) {
    fill(1, s.video->extSeq, QString::number(s.video->lastExtSeq));
    seq_[SeqLast][1]->setToolTip(fmtHex32(s.video->lastExtSeq));
  }
}

void VideoFlowPage::updateIntegrity(const FrameIntegrity& fi) {
  const ThemeManager& tm = ThemeManager::instance();
  fiTotal_->setText(fmtCount(fi.totalFrames));
  fiComplete_->setText(QStringLiteral("%1 (%2)").arg(fmtCount(fi.completeFrames), fmtPercent(double(fi.completeFrames), double(fi.totalFrames), 2)));
  fiIncomplete_->setText(fmtCount(fi.incompleteFrames));
  fiIncomplete_->setStyleSheet(fi.incompleteFrames ? QStringLiteral("color:%1;font-weight:bold;").arg(tm.error().name()) : QString());
  fiMissingPkts_->setText(fmtCount(fi.missingPackets));
  fiMissingLines_->setText(QStringLiteral("%1 / %2 frames").arg(fmtCount(fi.missingLines), fmtCount(fi.framesWithMissingLines)));
  fiPartial_->setText(fmtCount(fi.partialLines));
  fiOoo_->setText(fmtCount(fi.outOfOrderFrames));
  fiMarker_->setText(fmtCount(fi.markerMissing));
  fiLate_->setText(fmtCount(fi.latePackets));
  if (fi.totalFrames == 0)
    setBadgeNeutral(fiLast_, tr("n/a"));
  else if (fi.lastFrameComplete)
    setBadge(fiLast_, tr("COMPLETE"), tm.ok());
  else
    setBadge(fiLast_, tr("INCOMPLETE (%1 pkts, %2 lines missing)").arg(fi.lastFrameMissingPackets).arg(fi.lastFrameMissingLines), tm.error());
}

void VideoFlowPage::updatePicture(const PictureCheckStats& pc, int64_t nowNs, int64_t firstSeenNs) {
  const ThemeManager& tm = ThemeManager::instance();
  auto led = [](LedIndicator* l, bool enabled, bool active, LedIndicator::State onState) {
    l->setState(!enabled ? LedIndicator::State::Unknown : active ? onState : LedIndicator::State::Ok);
  };
  const bool en = pc.enabled && pc.supported;
  led(ledFrozen_, en, pc.frozenActive, LedIndicator::State::Warning);
  led(ledBlack_, en, pc.blackActive, LedIndicator::State::Warning);
  led(ledNoSignal_, pc.enabled, pc.noSignalActive, LedIndicator::State::Error);
  pcFrozen_->setText(tr("%1 frames, %2 episodes").arg(fmtCount(pc.frozenFrames), fmtCount(pc.frozenEpisodes)));
  pcBlack_->setText(tr("%1 frames, %2 episodes").arg(fmtCount(pc.blackFrames), fmtCount(pc.blackEpisodes)));
  pcNoSignal_->setText(tr("%1 episodes").arg(fmtCount(pc.noSignalEpisodes)));
  if (!pc.enabled)
    pcInfo_->setText(tr("Picture checks disabled."));
  else if (!pc.supported)
    pcInfo_->setText(tr("Frozen / black detection needs frame reconstruction, which is not supported for this format."));
  else
    pcInfo_->setText(tr("%1 frames checked, last mean luma %2 (8-bit scale)").arg(fmtCount(pc.framesChecked)).arg(pc.lastLumaMean8, 0, 'f', 1));
  // history strip: the last 24 h at most, at least one minute
  const int64_t day = 24LL * 3600 * 1000000000LL;
  int64_t span = qMax<int64_t>(10LL * 1000000000LL, nowNs - firstSeenNs);  // >= 10 s keeps the axis labels readable
  span = qMin(span, day);
  const int64_t start = nowNs - span;
  const double dur = double(span) / 1e9;
  pcTimeline_->setDuration(dur);
  pcTimeline_->clearSegments();
  for (const Episode& e : pc.episodes) {
    const int64_t end = e.ongoing() ? nowNs : e.endNs;
    if (end < start) continue;
    const double t0 = double(qMax(e.startNs, start) - start) / 1e9;
    const double t1 = qMax(t0 + 0.05, double(end - start) / 1e9);
    const QColor c = e.kind == EpisodeKind::NoSignal ? tm.error() : tm.warning();
    pcTimeline_->addSegment(int(e.kind), t0, t1, c,
                            tr("%1: %2 s%3, %4 frames").arg(QString::fromLatin1(episodeKindName(e.kind)))
                                .arg(double(end - e.startNs) / 1e9, 0, 'f', 2)
                                .arg(e.ongoing() ? tr(" (ongoing)") : QString())
                                .arg(qulonglong(e.frames)));
  }
  pcTimeline_->setPosition(dur);
  const QString spanText = span >= 3600LL * 1000000000LL ? tr("%1 h").arg(double(span) / 3.6e12, 0, 'f', 1)
                           : span >= 60LL * 1000000000LL  ? tr("%1 min").arg(double(span) / 6e10, 0, 'f', 1)
                                                          : tr("%1 s").arg(double(span) / 1e9, 0, 'f', 1);
  pcWindow_->setText(tr("History: last %1 (max 24 h)").arg(spanText));
}

void VideoFlowPage::updateTiming(const FlowSnapshot& s) {
  const ThemeManager& tm = ThemeManager::instance();
  const FlowInfo& i = s.info;
  tmPit_->setText(i.pitNs.count() ? QStringLiteral("%1 / %2 / %3").arg(fmtNs(i.pitNs.min()), fmtNs(i.pitNs.mean()), fmtNs(i.pitNs.max())) : QStringLiteral("-"));
  if (!s.timing || !s.timing->valid) {
    timingBox_->setTitle(tr("ST 2110-21 timing"));
    setBadgeNeutral(tmCompliance_, s.timing ? tr("waiting for frames") : tr("not evaluated (frame rate unknown)"));
    if (i.timestampsPrecise)
      setBadgeNeutral(tmEstimated_, tr("precise timestamps"));
    else
      setBadge(tmEstimated_, tr("ESTIMATED"), tm.warning());
    troHist_->clear();
    devHist_->clear();
    clearModels();
    vrxFill_->setValue(0);
    return;
  }
  const TimingStats& t = *s.timing;
  timingBox_->setTitle(t.estimated ? tr("ST 2110-21 timing - ESTIMATED (software timestamps or relative clock)") : tr("ST 2110-21 timing"));
  if (t.estimated)
    setBadge(tmEstimated_, tr("ESTIMATED"), tm.warning());
  else
    setBadge(tmEstimated_, tr("PRECISE TIMESTAMPS"), tm.info());
  setBadge(tmCompliance_, t.compliant ? tr("PASS (%1)").arg(QString::fromLatin1(senderTypeName(t.evaluated)))
                                      : tr("FAIL (%1)").arg(QString::fromLatin1(senderTypeName(t.evaluated))),
           t.compliant ? tm.ok() : tm.error());
  tmClock_->setText(QStringLiteral("%1 / %2").arg(QString::fromStdString(t.clockMode), QString::fromLatin1(timestampSourceName(t.tsSource))));
  tmSender_->setText(QStringLiteral("%1 / %2 / %3").arg(QString::fromLatin1(senderTypeName(t.declared)), QString::fromLatin1(senderTypeName(t.detected)),
                                                        QString::fromLatin1(senderTypeName(t.evaluated))));
  tmFrames_->setText(fmtCount(t.framesAnalyzed));
  tmTro_->setText(t.troNs.count() ? QStringLiteral("%1 (%2 .. %3)").arg(fmtNs(t.troNs.mean()), fmtNs(t.troNs.min()), fmtNs(t.troNs.max())) : QStringLiteral("-"));
  tmTroDefault_->setText(fmtNs(t.troDefaultNs));
  tmRtpOffset_->setText(t.rtpOffsetUs.count() ? QStringLiteral("%1 (%2 .. %3)").arg(fmtNs(t.rtpOffsetUs.mean() * 1e3), fmtNs(t.rtpOffsetUs.min() * 1e3),
                                                                                    fmtNs(t.rtpOffsetUs.max() * 1e3))
                                              : QStringLiteral("-"));
  if (t.pitNs.count())
    tmPit_->setText(QStringLiteral("%1 / %2 / %3").arg(fmtNs(t.pitNs.min()), fmtNs(t.pitNs.mean()), fmtNs(t.pitNs.max())));
  tmGap_->setText(t.interFrameGapNs.count() ? QStringLiteral("%1 (max %2)").arg(fmtNs(t.interFrameGapNs.mean()), fmtNs(t.interFrameGapNs.max())) : QStringLiteral("-"));

  const SenderType types[3] = {SenderType::N, SenderType::NL, SenderType::W};
  const char* const shortNames[3] = {"N", "NL", "W"};
  for (int m = 0; m < 3; ++m) {
    const VrxModelResult& r = t.models[size_t(m)];
    const int col = m + 1;
    const bool evaluated = r.framesEvaluated > 0;
    if (QTableWidgetItem* h = models_->horizontalHeaderItem(col)) {
      // the evaluated (declared or detected) model is marked with a '*' and a bold header
      const QString head = QString::fromLatin1(shortNames[m]) + (types[m] == t.evaluated ? QStringLiteral(" *") : QString());
      if (h->text() != head) {
        h->setText(head);
        QFont f = h->font();
        f.setBold(types[m] == t.evaluated);
        h->setFont(f);
      }
    }
    models_->setCellText(0, col, evaluated ? QStringLiteral("%1 / %2").arg(r.vrxPeak).arg(r.params.vrxFull) : QStringLiteral("-"));
    models_->setCellText(1, col, evaluated ? QStringLiteral("%1 / %2").arg(r.cinstPeak).arg(r.params.cmax) : QStringLiteral("-"));
    models_->setCellText(2, col, evaluated ? fmtCount(r.vrxViolations) : QStringLiteral("-"));
    models_->setCellText(3, col, evaluated ? fmtCount(r.cinstViolations) : QStringLiteral("-"));
    models_->setCellText(4, col, evaluated ? QStringLiteral("%1 / %2").arg(fmtCount(r.framesFailed), fmtCount(r.framesEvaluated)) : QStringLiteral("-"));
    models_->setCellText(5, col, evaluated ? (r.pass ? tr("PASS") : tr("FAIL")) : tr("n/a"));
    if (QTableWidgetItem* it = models_->item(5, col)) {
      it->setForeground(evaluated ? (r.pass ? tm.ok() : tm.error()) : tm.mutedForeground());
      QFont f = it->font();
      f.setBold(true);
      it->setFont(f);
    }
    for (int row = 0; row < ModelRowCount; ++row)
      if (QTableWidgetItem* it = models_->item(row, col)) it->setTextAlignment(Qt::AlignCenter);
  }
  vrxFill_->setValue(int(qBound(0.0, t.vrxFillPercent, 100.0) * 10.0));
  vrxFill_->setStyleSheet(t.vrxFillPercent > 100.0 ? QStringLiteral("QProgressBar::chunk{background:%1;}").arg(tm.error().name()) : QString());
  vrxFill_->setFormat(QStringLiteral("%1 / %2 packets (%3%)").arg(t.vrxPeak).arg(t.vrxLimit).arg(t.vrxFillPercent, 0, 'f', 1));
  troHist_->setBins(toBins(t.troHist, t.troDefaultNs, tm.ok()));
  devHist_->setBins(toBins(t.deviationHist, std::numeric_limits<double>::quiet_NaN(), QColor()));
}

}  // namespace mats::gui::ipprobe
#endif  // MATS_GUI_HAVE_ST2110
