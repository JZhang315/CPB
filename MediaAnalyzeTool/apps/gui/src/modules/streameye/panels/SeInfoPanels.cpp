#include "modules/streameye/panels/SeInfoPanels.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLinearGradient>
#include <QPainter>
#include <QScrollArea>
#include <QSlider>
#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <cmath>

#include "app/ThemeManager.h"
#include "modules/streameye/panels/SeUtil.h"

namespace mats::gui::se {

namespace {

QTreeWidget* makeTree(QWidget* parent, const QStringList& headers) {
  auto* t = new QTreeWidget(parent);
  t->setColumnCount(int(headers.size()));
  t->setHeaderLabels(headers);
  t->setUniformRowHeights(true);
  t->setAlternatingRowColors(true);
  t->setRootIsDecorated(true);
  t->setIndentation(12);
  t->header()->setStretchLastSection(true);
  t->header()->setSectionResizeMode(QHeaderView::Interactive);
  t->setItemDelegate(new PercentBarDelegate(t));
  return t;
}

QString kbps(double bps) {
  if (bps <= 0) return QStringLiteral("Undefined");
  return QStringLiteral("%1 kbit/s").arg(formatThousands(qint64(std::llround(bps / 1000.0))));
}

QString pctText(double share) { return QString::number(share * 100.0, 'f', 2) + QLatin1Char('%'); }

StatRow mk(const QString& n, const QString& v, double pct = -1, int level = 0, const QColor& c = QColor(), bool section = false) {
  StatRow r;
  r.name = n;
  r.value = v;
  r.percent = pct;
  r.level = level;
  r.color = c;
  r.section = section;
  return r;
}

}  // namespace

// ================================================================================================= Stream

StreamInfoPanel::StreamInfoPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(2);
  scope_ = new QComboBox(this);
  scope_->addItems({tr("Full stream"), tr("Current GOP")});
  auto* top = new QHBoxLayout;
  top->setContentsMargins(4, 2, 4, 0);
  top->addWidget(scope_);
  top->addStretch(1);
  l->addLayout(top);
  tree_ = makeTree(this, {tr("name"), tr("value"), tr("%")});
  tree_->setColumnWidth(0, 150);
  tree_->setColumnWidth(1, 112);
  l->addWidget(tree_, 1);
  connect(scope_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &StreamInfoPanel::refresh);
  connect(model_, &StreamEyeModel::summaryChanged, this, &StreamInfoPanel::refresh);
  connect(model_, &StreamEyeModel::picturesChanged, this, &StreamInfoPanel::refresh);
  connect(model_, &StreamEyeModel::currentPictureChanged, this, [this]() {
    if (scope_->currentIndex() == 1) refresh();
  });
}

void StreamInfoPanel::refresh() {
  const StreamSummary& s = model_->summary();
  QVector<StatRow> rows;
  const bool gop = scope_->currentIndex() == 1;
  TypeSummary all = s.all, ti = s.i, tp = s.p, tb = s.b;
  qint64 bitsMax = s.bitsMax, bitsMaxIdx = s.bitsMaxIndex, bitsMin = s.bitsMin, bitsMinIdx = s.bitsMinIndex;
  double bitsAvg = s.bitsAvg, qpMin = s.qpMin, qpMax = s.qpMax, qpAvg = s.qpAvg;
  if (gop && model_->pictureCount() > 0) {
    // GOP of the current picture: from the last key picture (decode order) to the picture before the next one
    const int cur = qMax(0, model_->currentPicture());
    int start = cur;
    while (start > 0 && !model_->pictures()[start].isKey()) --start;
    int end = cur + 1;
    while (end < model_->pictureCount() && !model_->pictures()[end].isKey()) ++end;
    all = ti = tp = tb = TypeSummary();
    bitsMax = 0;
    bitsMin = LLONG_MAX;
    double qsum = 0;
    int qn = 0;
    qpMin = 1e9;
    qpMax = -1;
    const double raw = double(s.width) * s.height * 1.5;
    for (int i = start; i < end; ++i) {
      const PictureEntry& e = model_->pictures()[i];
      TypeSummary* t = e.type == 'I' ? &ti : e.type == 'P' ? &tp : &tb;
      for (TypeSummary* x : {t, &all}) {
        ++x->count;
        x->bytes += e.sizeBytes;
      }
      if (e.bits() > bitsMax) {
        bitsMax = e.bits();
        bitsMaxIdx = i;
      }
      if (e.bits() < bitsMin) {
        bitsMin = e.bits();
        bitsMinIdx = i;
      }
      if (e.qp >= 0) {
        qsum += e.qp;
        ++qn;
        qpMin = qMin(qpMin, e.qp);
        qpMax = qMax(qpMax, e.qp);
      }
    }
    for (TypeSummary* x : {&ti, &tp, &tb, &all}) {
      x->countShare = all.count ? double(x->count) / double(all.count) : 0.0;
      x->sizeAvg = x->count ? double(x->bytes) / double(x->count) : 0.0;
      x->avgBits = x->sizeAvg * 8;
      x->encodeRatio = x->sizeAvg > 0 ? raw / x->sizeAvg : 0.0;
    }
    for (TypeSummary* x : {&ti, &tp, &tb}) x->bitsShare = all.bytes ? double(x->bytes) / double(all.bytes) : 0.0;
    bitsAvg = all.avgBits;
    qpAvg = qn ? qsum / qn : -1;
    if (qn == 0) qpMin = qpMax = -1;
    rows << mk(tr("GOP"), tr("Strm %1 .. %2").arg(start).arg(end - 1));
  } else {
    rows << mk(tr("stream type"), s.streamType.isEmpty() ? QStringLiteral("-") : s.streamType);
    rows << mk(tr("profile"), s.profile);
    if (!s.compatibility.isEmpty()) rows << mk(tr("compatibility"), s.compatibility);
    rows << mk(tr("level / tier"), s.levelTier);
    rows << mk(tr("chroma format"), s.chromaFormat);
    rows << mk(tr("resolution"), s.width > 0 ? QStringLiteral("%1 x %2").arg(s.width).arg(s.height) : QStringLiteral("-"));
    rows << mk(tr("frame rate"), s.frameRate > 0 ? QString::number(s.frameRate, 'f', 2) : QStringLiteral("-"));
    if (!s.codingMode.isEmpty()) rows << mk(tr("coding mode"), s.codingMode);
    rows << mk(tr("declared bitrate"), kbps(s.declaredBitrateBps));
    rows << mk(tr("average bitrate"), kbps(s.avgBitrateBps));
    rows << mk(tr("duration"), formatTime(s.durationSec));
    rows << mk(tr("mux duration"), formatTime(s.muxDurationSec));
    if (!s.container.isEmpty()) rows << mk(tr("container"), s.container);
    if (s.ctuSize > 0) rows << mk(tr("ctu size"), QStringLiteral("%1x%1").arg(s.ctuSize));
    if (!s.gopStructure.isEmpty()) rows << mk(tr("gop"), s.gopStructure);
    if (!s.encoder.isEmpty()) rows << mk(tr("encoder"), s.encoder);
  }
  const QColor ci = pictureTypeColor('I'), cp = pictureTypeColor('P'), cb = pictureTypeColor('B');
  rows << mk(tr("frames"), QString(), -1, 0, QColor(), true);
  rows << mk(tr("count"), QString::number(all.count), -1, 1);
  rows << mk(QStringLiteral("I"), QStringLiteral("%1 (%2)").arg(ti.count).arg(pctText(ti.countShare)), ti.countShare * 100, 1, ci);
  rows << mk(QStringLiteral("P"), QStringLiteral("%1 (%2)").arg(tp.count).arg(pctText(tp.countShare)), tp.countShare * 100, 1, cp);
  rows << mk(QStringLiteral("B"), QStringLiteral("%1 (%2)").arg(tb.count).arg(pctText(tb.countShare)), tb.countShare * 100, 1, cb);
  rows << mk(tr("size (byte) / encode ratio (avg)"), QStringLiteral("%1 / %2").arg(formatThousands(qint64(all.sizeAvg))).arg(all.encodeRatio, 0, 'f', 0), -1, 0,
             QColor(), true);
  const double maxAvg = qMax(1.0, qMax(ti.sizeAvg, qMax(tp.sizeAvg, tb.sizeAvg)));
  rows << mk(QStringLiteral("I"), QStringLiteral("%1 / %2").arg(formatThousands(qint64(ti.sizeAvg))).arg(ti.encodeRatio, 0, 'f', 0), 100.0 * ti.sizeAvg / maxAvg, 1, ci);
  rows << mk(QStringLiteral("P"), QStringLiteral("%1 / %2").arg(formatThousands(qint64(tp.sizeAvg))).arg(tp.encodeRatio, 0, 'f', 0), 100.0 * tp.sizeAvg / maxAvg, 1, cp);
  rows << mk(QStringLiteral("B"), QStringLiteral("%1 / %2").arg(formatThousands(qint64(tb.sizeAvg))).arg(tb.encodeRatio, 0, 'f', 0), 100.0 * tb.sizeAvg / maxAvg, 1, cb);
  rows << mk(tr("bit allocation"), QString(), -1, 0, QColor(), true);
  rows << mk(tr("max"), QStringLiteral("%1 [%2]").arg(formatThousands(bitsMax)).arg(bitsMaxIdx), -1, 1);
  rows << mk(tr("avg"), formatThousands(qint64(bitsAvg)), -1, 1);
  rows << mk(tr("min"), bitsMinIdx >= 0 ? QStringLiteral("%1 [%2]").arg(formatThousands(bitsMin)).arg(bitsMinIdx) : QStringLiteral("-"), -1, 1);
  if (!gop) {
    rows << mk(tr("instant bitrate"), QString(), -1, 0, QColor(), true);
    rows << mk(tr("max / min"), QStringLiteral("%1 / %2").arg(formatThousands(qint64(s.instantMax))).arg(formatThousands(qint64(s.instantMin))), -1, 1);
    rows << mk(tr("max / min at"), QStringLiteral("[%1] / [%2]").arg(s.instantMaxIndex).arg(s.instantMinIndex), -1, 1);
  }
  rows << mk(tr("qp"), QString(), -1, 0, QColor(), true);
  rows << mk(tr("qp max / min"), qpMax >= 0 ? QStringLiteral("%1 / %2").arg(qpMax, 0, 'f', 0).arg(qpMin, 0, 'f', 0) : QStringLiteral("-"), -1, 1);
  rows << mk(tr("qp avg"), qpAvg >= 0 ? QString::number(qpAvg, 'f', 2) : QStringLiteral("-"), -1, 1);
  if (!gop) {
    for (const auto& t : {qMakePair(QStringLiteral("qp avg I"), ti), qMakePair(QStringLiteral("qp avg P"), tp), qMakePair(QStringLiteral("qp avg B"), tb)})
      if (t.second.qpAvg >= 0) rows << mk(t.first, QString::number(t.second.qpAvg, 'f', 2), -1, 1);
  }
  rows << mk(tr("distribution (avg bits per frame)"), QString(), -1, 0, QColor(), true);
  rows << mk(QStringLiteral("I"), QStringLiteral("%1 (%2 of bits)").arg(formatThousands(qint64(ti.avgBits))).arg(pctText(ti.bitsShare)), ti.bitsShare * 100, 1, ci);
  rows << mk(QStringLiteral("P"), QStringLiteral("%1 (%2 of bits)").arg(formatThousands(qint64(tp.avgBits))).arg(pctText(tp.bitsShare)), tp.bitsShare * 100, 1, cp);
  rows << mk(QStringLiteral("B"), QStringLiteral("%1 (%2 of bits)").arg(formatThousands(qint64(tb.avgBits))).arg(pctText(tb.bitsShare)), tb.bitsShare * 100, 1, cb);
  fillStatTree(tree_, rows, -1, 2);
  if (!gop && !s.parameters.isEmpty()) {
    auto* sec = new QTreeWidgetItem(tree_, {tr("encoder parameters")});
    sec->setForeground(0, sectionColor());
    for (const auto& kv : s.parameters) {
      auto* it = new QTreeWidgetItem(sec, {kv.first, kv.second});
      it->setToolTip(1, kv.second);
    }
    sec->setExpanded(false);
  }
}

// ================================================================================================= Picture

PictureInfoPanel::PictureInfoPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  tree_ = makeTree(this, {tr("name"), tr("value"), tr("%")});
  tree_->setColumnWidth(0, 140);
  tree_->setColumnWidth(1, 120);
  l->addWidget(tree_);
  timer_ = new QTimer(this);
  timer_->setSingleShot(true);
  timer_->setInterval(30);
  connect(timer_, &QTimer::timeout, this, &PictureInfoPanel::refresh);
  for (auto sig : {&StreamEyeModel::picturesChanged, &StreamEyeModel::commentsChanged, &StreamEyeModel::unitsChanged})
    connect(model_, sig, timer_, QOverload<>::of(&QTimer::start));
  connect(model_, &StreamEyeModel::currentPictureChanged, timer_, QOverload<>::of(&QTimer::start));
  connect(model_, &StreamEyeModel::blocksChanged, this, [this](int d) {
    if (d < 0 || d == model_->currentPicture()) timer_->start();
  });
}

void PictureInfoPanel::refresh() {
  const int d = model_->currentPicture();
  const PictureEntry* e = model_->picture(d);
  QVector<StatRow> rows;
  if (!e) {
    rows << mk(tr("no picture selected"), QString());
    fillStatTree(tree_, rows, -1, 2);
    return;
  }
  const StreamSummary& s = model_->summary();
  rows << mk(tr("strm idx / disp idx"), QStringLiteral("%1 / %2").arg(e->decodeIndex).arg(e->displayIndex));
  rows << mk(tr("poc"), QString::number(e->poc));
  rows << mk(tr("type"), pictureTypeName(*e), -1, 0, pictureTypeColor(e->type));
  rows << mk(tr("nal unit type"), e->codecType.isEmpty() ? QStringLiteral("-") : e->codecType);
  rows << mk(tr("temporal id"), QString::number(e->temporalId));
  rows << mk(tr("reference"), e->isReference() ? tr("yes") : tr("no"));
  rows << mk(tr("size (byte)"), formatThousands(e->sizeBytes), model_->maxPictureBits() > 0 ? 100.0 * double(e->bits()) / double(model_->maxPictureBits()) : -1, 0,
             pictureTypeColor(e->type));
  rows << mk(tr("size (bit)"), formatThousands(e->bits()));
  const double raw = double(s.width) * s.height * 1.5 * (s.bitDepth > 8 ? 2.0 : 1.0);
  if (raw > 0 && e->sizeBytes > 0) rows << mk(tr("encode ratio"), QString::number(raw / double(e->sizeBytes), 'f', 1));
  rows << mk(tr("offset"), e->offset >= 0 ? hexOffset(e->offset) : QStringLiteral("-"));
  rows << mk(tr("slices / nal units"), QStringLiteral("%1 / %2").arg(e->slices).arg(e->nalCount));
  rows << mk(tr("qp"), QString(), -1, 0, QColor(), true);
  rows << mk(tr("qp avg"), e->qp >= 0 ? QString::number(e->qp, 'f', 2) : QStringLiteral("-"), -1, 1);
  rows << mk(tr("qp min / max"), e->qpMin >= 0 ? QStringLiteral("%1 / %2").arg(e->qpMin, 0, 'f', 0).arg(e->qpMax, 0, 'f', 0) : QStringLiteral("-"), -1, 1);
  rows << mk(tr("timing"), QString(), -1, 0, QColor(), true);
  rows << mk(QStringLiteral("pts"), e->pts != INT64_MIN ? QString::number(e->pts) : QStringLiteral("-"), -1, 1);
  rows << mk(QStringLiteral("dts"), e->dts != INT64_MIN ? QString::number(e->dts) : QStringLiteral("-"), -1, 1);
  rows << mk(tr("time"), formatTime(e->timeSec), -1, 1);
  rows << mk(tr("instant bitrate"), e->instantBitrate > 0 ? kbps(e->instantBitrate) : QStringLiteral("-"), -1, 1);
  auto refText = [this](const QVector<int>& refs) {
    QStringList l;
    for (int r : refs) {
      const PictureEntry* re = model_->picture(r);
      l << (re ? QStringLiteral("poc %1 [%2]").arg(re->poc).arg(r) : QStringLiteral("missing"));
    }
    return l.isEmpty() ? QStringLiteral("-") : l.join(QStringLiteral(", "));
  };
  rows << mk(tr("references"), QString(), -1, 0, QColor(), true);
  rows << mk(QStringLiteral("RefPicList0"), refText(e->refs0), -1, 1, QColor(0xe0, 0x30, 0x30));
  rows << mk(QStringLiteral("RefPicList1"), refText(e->refs1), -1, 1, QColor(0x20, 0xb0, 0x40));
  if (std::shared_ptr<const PictureBlocks> b = model_->blocks(d)) {
    double area[int(BlockCat::Count)] = {};
    double total = 0;
    for (const Block& cu : b->cus) {
      const double a = double(cu.r.width()) * cu.r.height();
      area[int(cu.cat)] += a;
      total += a;
    }
    rows << mk(tr("blocks (by area)"), QStringLiteral("%1 %2").arg(b->cus.size()).arg(b->macroblocks ? tr("MBs") : tr("CUs")), -1, 0, QColor(), true);
    for (int c = 0; c < int(BlockCat::Count); ++c)
      if (area[c] > 0) rows << mk(blockCatName(BlockCat(c)), QString::number(100.0 * area[c] / total, 'f', 2) + QLatin1Char('%'), 100.0 * area[c] / total, 1,
                                  blockCatColor(BlockCat(c)));
    rows << mk(tr("motion vectors"), QString::number(b->mvs.size()), -1, 1);
    rows << mk(tr("source"), b->source, -1, 1);
    if (!b->note.isEmpty()) rows << mk(tr("note"), b->note, -1, 1);
  }
  const QString c = model_->comment(d);
  if (!c.isEmpty()) rows << mk(tr("comment"), c);
  fillStatTree(tree_, rows, -1, 2);
  // syntax units of the picture
  const int first = model_->firstUnitOfPicture(d);
  if (first >= 0) {
    auto* sec = new QTreeWidgetItem(tree_, {tr("syntax units")});
    sec->setForeground(0, sectionColor());
    const QVector<SyntaxUnitEntry>& units = model_->units();
    for (int u = first; u < units.size() && units[u].picture == d; ++u)
      new QTreeWidgetItem(sec, {units[u].name, QStringLiteral("%1 bytes @ %2").arg(units[u].size).arg(hexOffset(units[u].offset))});
    sec->setExpanded(false);
  }
}

// ================================================================================================= Pixels

PixelsPanel::PixelsPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(2, 2, 2, 2);
  l->setSpacing(2);
  auto* top = new QHBoxLayout;
  component_ = new QComboBox(this);
  component_->addItems({tr("Y (luma)"), tr("R"), tr("G"), tr("B")});
  top->addWidget(component_);
  info_ = new QLabel(this);
  makeClippingLabel(info_);
  top->addWidget(info_, 1);
  l->addLayout(top);
  table_ = new QTableWidget(16, 16, this);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->horizontalHeader()->setDefaultSectionSize(30);
  table_->verticalHeader()->setDefaultSectionSize(18);
  table_->horizontalHeader()->setMinimumSectionSize(20);
  QFont f = table_->font();
  f.setPointSizeF(qMax(6.0, f.pointSizeF() - 1));
  table_->setFont(f);
  l->addWidget(table_, 1);
  connect(component_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &PixelsPanel::refresh);
  connect(model_, &StreamEyeModel::currentPictureChanged, this, &PixelsPanel::refresh);
  connect(model_, &StreamEyeModel::selectedBlockChanged, this, &PixelsPanel::refresh);
  connect(model_, &StreamEyeModel::imageChanged, this, [this](int d) {
    if (d < 0 || d == model_->currentPicture()) refresh();
  });
}

void PixelsPanel::showEvent(QShowEvent* e) {
  QWidget::showEvent(e);
  refresh();
}

void PixelsPanel::refresh() {
  if (!isVisible()) return;
  const int d = model_->currentPicture();
  const QPoint sel = model_->selectedBlock();
  const QImage luma = model_->luma(d);
  const QImage img = model_->image(d);
  const int comp = component_->currentIndex();
  const StreamSummary& s = model_->summary();
  const int pw = s.width > 0 ? s.width : (luma.isNull() ? img.width() : luma.width());
  const int ph = s.height > 0 ? s.height : (luma.isNull() ? img.height() : luma.height());
  table_->clearContents();
  if (d < 0 || pw <= 0) {
    info_->setText(tr("no picture"));
    return;
  }
  // window: 16x16 starting at the selected block (CU top-left when known)
  QPoint origin = sel.x() >= 0 ? sel : QPoint(0, 0);
  if (std::shared_ptr<const PictureBlocks> b = model_->blocks(d)) {
    const int cu = b->cuIndexAt(sel);
    if (cu >= 0) origin = b->cus[cu].r.topLeft();
  }
  origin.setX(qBound(0, origin.x(), qMax(0, pw - 16)));
  origin.setY(qBound(0, origin.y(), qMax(0, ph - 16)));
  QStringList hh, vh;
  for (int i = 0; i < 16; ++i) {
    hh << QString::number(origin.x() + i);
    vh << QString::number(origin.y() + i);
  }
  table_->setHorizontalHeaderLabels(hh);
  table_->setVerticalHeaderLabels(vh);
  const bool useLuma = comp == 0 && !luma.isNull();
  if (comp == 0 && luma.isNull() && img.isNull()) {
    info_->setText(tr("decoded picture not available"));
    return;
  }
  const int maxVal = useLuma ? (1 << model_->lumaBitDepth()) - 1 : 255;
  const double sx = img.isNull() ? 1.0 : double(img.width()) / pw, sy = img.isNull() ? 1.0 : double(img.height()) / ph;
  for (int y = 0; y < 16; ++y)
    for (int x = 0; x < 16; ++x) {
      const int px = origin.x() + x, py = origin.y() + y;
      int v = 0;
      if (useLuma) {
        if (px >= luma.width() || py >= luma.height()) continue;
        if (luma.format() == QImage::Format_Grayscale16)
          v = reinterpret_cast<const quint16*>(luma.constScanLine(py))[px];
        else
          v = luma.constScanLine(py)[px];
      } else {
        if (img.isNull()) continue;
        const int ix = qMin(img.width() - 1, int(px * sx)), iy = qMin(img.height() - 1, int(py * sy));
        const QRgb rgb = img.pixel(ix, iy);
        v = comp == 1 ? qRed(rgb) : comp == 2 ? qGreen(rgb) : comp == 3 ? qBlue(rgb) : qGray(rgb);
      }
      auto* it = new QTableWidgetItem(QString::number(v));
      it->setTextAlignment(Qt::AlignCenter);
      const int g = maxVal > 0 ? v * 255 / maxVal : 0;
      it->setBackground(QColor(g, g, g));
      it->setForeground(g > 128 ? Qt::black : Qt::white);
      table_->setItem(y, x, it);
    }
  QString src = useLuma ? tr("decoded luma (%1 bit)").arg(model_->lumaBitDepth()) : tr("RGB preview");
  if (comp == 0 && !useLuma) src = tr("approximate luma from the RGB preview (luma plane not stored)");
  if (!useLuma && !img.isNull() && (img.width() != pw)) src += tr(", scaled preview");
  info_->setText(QStringLiteral("x %1  y %2  -  %3").arg(origin.x()).arg(origin.y()).arg(src));
}

// ================================================================================================= Headers

HeadersPanel::HeadersPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  tree_ = makeTree(this, {tr("name"), tr("value")});
  tree_->setColumnWidth(0, 260);
  l->addWidget(tree_);
  connect(model_, &StreamEyeModel::headersChanged, this, &HeadersPanel::refresh);
}

void HeadersPanel::refresh() {
  fillTree(tree_, model_->headers(), 0);
  if (tree_->topLevelItemCount() > 0) tree_->topLevelItem(0)->setExpanded(true);
}

// ================================================================================================= Statistics

StatisticsPanel::StatisticsPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(2);
  auto* top = new QHBoxLayout;
  top->setContentsMargins(4, 2, 4, 0);
  scope_ = new QComboBox(this);
  scope_->addItems({tr("Picture"), tr("Stream")});
  category_ = new QComboBox(this);
  for (int c = 0; c < int(StatCategory::Count); ++c) category_->addItem(statCategoryName(StatCategory(c)));
  measure_ = new QComboBox(this);
  measure_->addItems({tr("by count"), tr("by area")});
  top->addWidget(scope_);
  top->addWidget(category_);
  top->addWidget(measure_);
  top->addStretch(1);
  l->addLayout(top);
  tree_ = makeTree(this, {tr("name"), tr("value"), tr("%"), tr("%")});
  tree_->setColumnWidth(0, 130);
  tree_->setColumnWidth(1, 78);
  tree_->setColumnWidth(2, 50);
  l->addWidget(tree_, 1);
  timer_ = new QTimer(this);
  timer_->setSingleShot(true);
  timer_->setInterval(60);
  connect(timer_, &QTimer::timeout, this, &StatisticsPanel::refresh);
  for (QComboBox* cb : {scope_, category_, measure_}) connect(cb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &StatisticsPanel::refresh);
  connect(model_, &StreamEyeModel::currentPictureChanged, this, [this]() {
    if (scope_->currentIndex() == 0) scheduleRefresh();
  });
  connect(model_, &StreamEyeModel::blocksChanged, this, &StatisticsPanel::scheduleRefresh);
  connect(model_, &StreamEyeModel::cleared, this, &StatisticsPanel::scheduleRefresh);
}

void StatisticsPanel::showEvent(QShowEvent* e) {
  QWidget::showEvent(e);
  scheduleRefresh();
}

void StatisticsPanel::scheduleRefresh() {
  if (!timer_->isActive()) timer_->start(scope_->currentIndex() == 1 ? 600 : 60);
}

void StatisticsPanel::setSelection(StatScope scope, StatCategory category, bool byArea) {
  scope_->setCurrentIndex(int(scope));
  category_->setCurrentIndex(int(category));
  measure_->setCurrentIndex(byArea ? 1 : 0);
  refresh();
}

void StatisticsPanel::refresh() {
  if (!isVisible() && tree_->topLevelItemCount() > 0) return;
  const QVector<StatRow> rows = model_->statistics(StatScope(scope_->currentIndex()), StatCategory(category_->currentIndex()), measure_->currentIndex() == 1);
  fillStatTree(tree_, rows, 2, 3);
}

// ================================================================================================= Overlay

namespace {
class LegendSwatch : public QWidget {
 public:
  LegendSwatch(const QColor& c, bool line, QWidget* parent) : QWidget(parent), color_(c), line_(line) { setFixedSize(26, 14); }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    if (line_) {
      p.setRenderHint(QPainter::Antialiasing, true);
      p.setPen(QPen(color_, 2));
      p.drawLine(QPointF(2, 11), QPointF(22, 3));
    } else {
      QColor f = color_;
      f.setAlpha(170);
      p.fillRect(rect().adjusted(2, 1, -2, -1), f);
      p.setPen(color_.darker(140));
      p.drawRect(rect().adjusted(2, 1, -3, -2));
    }
  }

 private:
  QColor color_;
  bool line_;
};

class QpGradient : public QWidget {
 public:
  explicit QpGradient(QWidget* parent) : QWidget(parent) { setFixedHeight(14); }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    QLinearGradient g(0, 0, width(), 0);
    g.setColorAt(0, QColor(0x20, 0x50, 0xff));
    g.setColorAt(0.5, QColor(0x30, 0xd0, 0x40));
    g.setColorAt(1, QColor(0xff, 0x30, 0x20));
    p.fillRect(rect(), g);
  }
};
}  // namespace

OverlayPanel::OverlayPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  auto* scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* content = new QWidget(scroll);
  auto* l = new QVBoxLayout(content);
  l->setContentsMargins(6, 6, 6, 6);
  auto* g = new QGroupBox(tr("Picture overlays"), content);
  auto* gl = new QVBoxLayout(g);
  const QList<QPair<QString, QString>> items = {
      {QStringLiteral("predFill"), tr("Prediction type fill (intra / inter L0 / L1 / Bi / skip)")},
      {QStringLiteral("cuGrid"), tr("CU / MB boundaries")},
      {QStringLiteral("ctuGrid"), tr("CTU grid")},
      {QStringLiteral("tuGrid"), tr("TU boundaries")},
      {QStringLiteral("mvL0"), tr("Motion vectors L0 (forward)")},
      {QStringLiteral("mvL1"), tr("Motion vectors L1 (backward)")},
      {QStringLiteral("qpMap"), tr("QP heat map")},
      {QStringLiteral("slices"), tr("Slice / tile boundaries")},
      {QStringLiteral("numbers"), tr("QP / size numbers (Block Presenter)")},
  };
  for (const auto& it : items) {
    auto* cb = new QCheckBox(it.second, g);
    boxes_.insert(it.first, cb);
    gl->addWidget(cb);
    connect(cb, &QCheckBox::toggled, this, &OverlayPanel::apply);
  }
  auto* al = new QHBoxLayout;
  al->addWidget(new QLabel(tr("Fill opacity"), g));
  alpha_ = new QSlider(Qt::Horizontal, g);
  alpha_->setRange(10, 230);
  al->addWidget(alpha_, 1);
  gl->addLayout(al);
  connect(alpha_, &QSlider::valueChanged, this, &OverlayPanel::apply);
  l->addWidget(g);
  auto* legend = new QGroupBox(tr("Legend"), content);
  auto* ll = new QGridLayout(legend);
  int row = 0;
  for (int c = 0; c < int(BlockCat::Unknown); ++c) {
    ll->addWidget(new LegendSwatch(blockCatColor(BlockCat(c)), false, legend), row, 0);
    ll->addWidget(new QLabel(blockCatName(BlockCat(c)), legend), row, 1);
    ++row;
  }
  ll->addWidget(new LegendSwatch(QColor(0x30, 0xd0, 0x40), true, legend), row, 0);
  ll->addWidget(new QLabel(tr("MV L0"), legend), row++, 1);
  ll->addWidget(new LegendSwatch(QColor(0xe8, 0x30, 0x30), true, legend), row, 0);
  ll->addWidget(new QLabel(tr("MV L1"), legend), row++, 1);
  ll->addWidget(new QLabel(tr("QP low"), legend), row, 0);
  ll->addWidget(new QpGradient(legend), row, 1);
  ll->addWidget(new QLabel(tr("high"), legend), row, 2);
  ll->setColumnStretch(1, 1);
  l->addWidget(legend);
  l->addStretch(1);
  scroll->setWidget(content);
  outer->addWidget(scroll);
  connect(model_, &StreamEyeModel::overlayChanged, this, &OverlayPanel::syncFromModel);
  syncFromModel();
}

void OverlayPanel::syncFromModel() {
  syncing_ = true;
  const OverlayOptions& o = model_->overlay();
  boxes_.value(QStringLiteral("predFill"))->setChecked(o.predFill);
  boxes_.value(QStringLiteral("cuGrid"))->setChecked(o.cuGrid);
  boxes_.value(QStringLiteral("ctuGrid"))->setChecked(o.ctuGrid);
  boxes_.value(QStringLiteral("tuGrid"))->setChecked(o.tuGrid);
  boxes_.value(QStringLiteral("mvL0"))->setChecked(o.mvL0);
  boxes_.value(QStringLiteral("mvL1"))->setChecked(o.mvL1);
  boxes_.value(QStringLiteral("qpMap"))->setChecked(o.qpMap);
  boxes_.value(QStringLiteral("slices"))->setChecked(o.slices);
  boxes_.value(QStringLiteral("numbers"))->setChecked(o.numbers);
  alpha_->setValue(o.fillAlpha);
  syncing_ = false;
}

void OverlayPanel::apply() {
  if (syncing_) return;
  OverlayOptions o = model_->overlay();
  o.predFill = boxes_.value(QStringLiteral("predFill"))->isChecked();
  o.cuGrid = boxes_.value(QStringLiteral("cuGrid"))->isChecked();
  o.ctuGrid = boxes_.value(QStringLiteral("ctuGrid"))->isChecked();
  o.tuGrid = boxes_.value(QStringLiteral("tuGrid"))->isChecked();
  o.mvL0 = boxes_.value(QStringLiteral("mvL0"))->isChecked();
  o.mvL1 = boxes_.value(QStringLiteral("mvL1"))->isChecked();
  o.qpMap = boxes_.value(QStringLiteral("qpMap"))->isChecked();
  o.slices = boxes_.value(QStringLiteral("slices"))->isChecked();
  o.numbers = boxes_.value(QStringLiteral("numbers"))->isChecked();
  o.fillAlpha = alpha_->value();
  model_->setOverlay(o);
}

}  // namespace mats::gui::se
