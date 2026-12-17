#include "modules/streameye/panels/SeBottomPanels.h"

#include <QComboBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHelpEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTableWidget>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "modules/streameye/panels/SeUtil.h"

namespace mats::gui::se {

// ================================================================================================= DPB

DpbPanel::DpbPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(2);
  header_ = new QLabel(this);
  header_->setContentsMargins(6, 2, 6, 0);
  makeClippingLabel(header_);
  l->addWidget(header_);
  table_ = new QTableWidget(0, 3, this);
  table_->setHorizontalHeaderLabels({tr("decoded picture buffer"), tr("RefList0"), tr("RefList1")});
  table_->horizontalHeaderItem(0)->setToolTip(tr("[entry] Strm/Disp, marking"));
  table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  table_->verticalHeader()->setVisible(false);
  table_->verticalHeader()->setDefaultSectionSize(58);
  table_->setIconSize(QSize(80, 45));
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->setWordWrap(true);
  table_->setShowGrid(false);
  l->addWidget(table_, 1);
  connect(model_, &StreamEyeModel::currentPictureChanged, this, &DpbPanel::refresh);
  connect(model_, &StreamEyeModel::dpbChanged, this, &DpbPanel::refresh);
  connect(model_, &StreamEyeModel::imageChanged, this, [this](int d) {
    if (d < 0) refresh();
  });
  connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int col) {
    if (QTableWidgetItem* it = table_->item(row, col)) {
      const int d = it->data(kRolePicture).toInt();
      if (d >= 0) model_->setCurrentPicture(d);
    }
  });
}

void DpbPanel::refresh() {
  const int cur = model_->currentPicture();
  const DpbView* v = model_->dpb(cur);
  table_->setRowCount(0);
  if (!v) {
    header_->setText(model_->hasDpb() ? tr("No DPB snapshot for this picture") : tr("DPB model not available for this stream"));
    return;
  }
  const PictureEntry* pe = model_->picture(cur);
  header_->setText(tr("Strm %1%2: %3 entries, capacity %4%5")
                       .arg(cur)
                       .arg(pe ? QStringLiteral(" (poc %1, %2)").arg(pe->poc).arg(pictureTypeName(*pe)) : QString())
                       .arg(v->entries.size())
                       .arg(v->capacity)
                       .arg(v->note.isEmpty() ? QString() : QStringLiteral("  -  ") + v->note));
  const int rows = int(qMax(v->entries.size(), qMax(v->list0.size(), v->list1.size())));
  table_->setRowCount(rows);
  auto icon = [this](int d) {
    const QImage t = model_->thumbnail(d);
    return t.isNull() ? QIcon() : QIcon(QPixmap::fromImage(t));
  };
  for (int i = 0; i < v->entries.size(); ++i) {
    const DpbEntryView& e = v->entries[i];
    QString txt = QStringLiteral("[%1] %2/%3  %4\n").arg(i).arg(e.decodeIndex).arg(e.displayIndex).arg(QLatin1Char(e.type));
    txt += QString(e.marking).replace(QStringLiteral(", "), QStringLiteral("\n"));
    if (!e.label.isEmpty()) txt += QLatin1Char('\n') + e.label;
    auto* it = new QTableWidgetItem(icon(e.decodeIndex), txt);
    it->setData(kRolePicture, e.decodeIndex);
    it->setToolTip(txt);
    if (e.usedByCurrent) it->setForeground(sectionColor());
    table_->setItem(i, 0, it);
  }
  auto list = [&](const QVector<RefEntryView>& refs, int col) {
    for (int i = 0; i < refs.size(); ++i) {
      const RefEntryView& r = refs[i];
      QString txt = r.missing ? QStringLiteral("[%1] missing").arg(i) : QStringLiteral("[%1] %2/%3\npoc %4").arg(i).arg(r.decodeIndex).arg(r.displayIndex).arg(r.poc);
      if (r.longTerm) txt += tr("\nlong term");
      if (!r.name.isEmpty()) txt += QLatin1Char('\n') + r.name;
      auto* it = new QTableWidgetItem(r.missing ? QIcon() : icon(r.decodeIndex), txt);
      it->setData(kRolePicture, r.decodeIndex);
      it->setForeground(sectionColor());
      table_->setItem(i, col, it);
    }
  };
  list(v->list0, 1);
  list(v->list1, 2);
}

// ================================================================================================= messages

MessagePanel::MessagePanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(2);
  auto* bar = new QHBoxLayout;
  bar->setContentsMargins(4, 2, 4, 0);
  filter_ = new QComboBox(this);
  filter_->addItems({tr("All messages"), tr("Warnings and errors"), tr("Errors only")});
  bar->addWidget(filter_);
  counts_ = new QLabel(this);
  makeClippingLabel(counts_);
  bar->addWidget(counts_, 1);
  l->addLayout(bar);
  tree_ = new QTreeWidget(this);
  tree_->setColumnCount(5);
  tree_->setHeaderLabels({tr("severity"), tr("picture"), tr("offset"), tr("category"), tr("message")});
  tree_->setRootIsDecorated(false);
  tree_->setUniformRowHeights(true);
  tree_->setAlternatingRowColors(true);
  tree_->setColumnWidth(0, 70);
  tree_->setColumnWidth(1, 60);
  tree_->setColumnWidth(2, 90);
  tree_->setColumnWidth(3, 110);
  l->addWidget(tree_, 1);
  connect(filter_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MessagePanel::refresh);
  connect(model_, &StreamEyeModel::messagesChanged, this, &MessagePanel::refresh);
  connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* it) {
    const int pic = it->data(0, kRolePicture).toInt();
    const qint64 off = it->data(0, kRoleBitOffset).toLongLong();
    if (pic >= 0) model_->setCurrentPicture(pic);
    if (off >= 0) model_->setHexHighlight(off, 0, 8);
  });
}

void MessagePanel::refresh() {
  const int f = filter_->currentIndex();
  tree_->setUpdatesEnabled(false);
  tree_->clear();
  int counts[3] = {0, 0, 0};
  const ThemeManager& th = ThemeManager::instance();
  QList<QTreeWidgetItem*> items;
  for (const Message& m : model_->messages()) {
    ++counts[int(m.severity)];
    if (f == 1 && m.severity == Message::Severity::Info) continue;
    if (f == 2 && m.severity != Message::Severity::Error) continue;
    static const char* names[] = {"info", "warning", "error"};
    auto* it = new QTreeWidgetItem({QLatin1String(names[int(m.severity)]), m.picture >= 0 ? QString::number(m.picture) : QString(),
                                    m.offset >= 0 ? hexOffset(m.offset) : QString(), m.category, m.text});
    it->setForeground(0, m.severity == Message::Severity::Error ? th.error() : m.severity == Message::Severity::Warning ? th.warning() : th.info());
    it->setData(0, kRolePicture, m.picture);
    it->setData(0, kRoleBitOffset, m.offset);
    it->setToolTip(4, m.text);
    items.append(it);
  }
  tree_->addTopLevelItems(items);
  tree_->setUpdatesEnabled(true);
  counts_->setText(tr("%1 errors, %2 warnings, %3 info").arg(counts[2]).arg(counts[1]).arg(counts[0]));
}

// ================================================================================================= buffer

BufferChart::BufferChart(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  setMouseTracking(true);
  connect(model_, &StreamEyeModel::bufferChanged, this, QOverload<>::of(&QWidget::update));
  connect(model_, &StreamEyeModel::currentPictureChanged, this, QOverload<>::of(&QWidget::update));
}

QRect BufferChart::plotRect() const { return rect().adjusted(70, 10, -12, -22); }

int BufferChart::sampleAtX(double x) const {
  const QVector<BufferSample>& s = model_->buffer().samples;
  const QRect pr = plotRect();
  if (s.isEmpty() || pr.width() <= 0) return -1;
  return qBound(0, int((x - pr.left()) / pr.width() * s.size()), int(s.size()) - 1);
}

void BufferChart::paintEvent(QPaintEvent*) {
  QPainter p(this);
  const ThemeManager& th = ThemeManager::instance();
  p.fillRect(rect(), th.background());
  QFont small = font();
  small.setPixelSize(10);
  p.setFont(small);
  const BufferSeries& b = model_->buffer();
  const QRect pr = plotRect();
  if (b.samples.isEmpty() || pr.width() < 10 || pr.height() < 10) {
    p.setPen(th.mutedForeground());
    p.drawText(rect(), Qt::AlignCenter, tr("no buffer simulation"));
    return;
  }
  double maxV = qMax(1.0, b.bufferSizeBits);
  double minV = 0;
  for (const BufferSample& s : b.samples) {
    maxV = qMax(maxV, s.before);
    minV = qMin(minV, s.after);
  }
  maxV *= 1.05;
  const double span = maxV - minV;
  auto yOf = [&](double v) { return pr.bottom() - (v - minV) / span * pr.height(); };
  const int n = int(b.samples.size());
  auto xOf = [&](int i) { return pr.left() + double(i) * pr.width() / n; };
  p.setPen(th.grid());
  for (int g = 0; g <= 4; ++g) {
    const double v = minV + span * g / 4.0;
    const double y = yOf(v);
    p.drawLine(QPointF(pr.left(), y), QPointF(pr.right(), y));
    p.setPen(th.mutedForeground());
    p.drawText(QRectF(0, y - 7, pr.left() - 4, 14), Qt::AlignRight | Qt::AlignVCenter, formatThousands(qint64(v)));
    p.setPen(th.grid());
  }
  // buffer size + zero
  QPen sizePen(th.warning(), 1, Qt::DashLine);
  p.setPen(sizePen);
  p.drawLine(QPointF(pr.left(), yOf(b.bufferSizeBits)), QPointF(pr.right(), yOf(b.bufferSizeBits)));
  p.setPen(QPen(th.mutedForeground(), 1));
  p.drawLine(QPointF(pr.left(), yOf(0)), QPointF(pr.right(), yOf(0)));
  // fullness sawtooth
  QPainterPath path;
  path.moveTo(xOf(0), yOf(b.samples[0].before));
  for (int i = 0; i < n; ++i) {
    const BufferSample& s = b.samples[i];
    path.lineTo(xOf(i), yOf(s.before));
    path.lineTo(xOf(i), yOf(s.after));
    if (i + 1 < n) path.lineTo(xOf(i + 1), yOf(b.samples[i + 1].before));
  }
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen(th.accent(), 1.2));
  p.drawPath(path);
  // markers
  for (int i = 0; i < n; ++i) {
    const BufferSample& s = b.samples[i];
    if (!s.overflow && !s.underflow) continue;
    QPainterPath tri;
    const double x = xOf(i);
    if (s.overflow) {
      tri.moveTo(x, pr.top());
      tri.lineTo(x - 4, pr.top() + 7);
      tri.lineTo(x + 4, pr.top() + 7);
    } else {
      tri.moveTo(x, pr.bottom());
      tri.lineTo(x - 4, pr.bottom() - 7);
      tri.lineTo(x + 4, pr.bottom() - 7);
    }
    tri.closeSubpath();
    p.fillPath(tri, th.error());
  }
  p.setRenderHint(QPainter::Antialiasing, false);
  // cursor
  const int cur = model_->currentPicture();
  for (int i = 0; i < n; ++i) {
    if (b.samples[i].decodeIndex != cur) continue;
    p.setPen(QPen(th.foreground(), 2));
    p.drawLine(QPointF(xOf(i), pr.top()), QPointF(xOf(i), pr.bottom()));
    break;
  }
  p.setPen(th.mutedForeground());
  p.drawText(QRect(pr.left(), pr.bottom() + 4, pr.width(), 14), Qt::AlignLeft, tr("decode order (removal %1 s .. %2 s)")
                                                                                   .arg(b.samples.first().removalSec, 0, 'f', 2)
                                                                                   .arg(b.samples.last().removalSec, 0, 'f', 2));
  p.drawText(QRect(pr.left(), pr.bottom() + 4, pr.width(), 14), Qt::AlignRight, tr("bits; dashed: buffer size"));
}

void BufferChart::mousePressEvent(QMouseEvent* e) {
  const int i = sampleAtX(compat::pos(e).x());
  if (i >= 0) model_->setCurrentPicture(model_->buffer().samples[i].decodeIndex);
}

bool BufferChart::event(QEvent* e) {
  if (e->type() == QEvent::ToolTip) {
    auto* he = static_cast<QHelpEvent*>(e);
    const int i = sampleAtX(he->pos().x());
    if (i >= 0) {
      const BufferSample& s = model_->buffer().samples[i];
      QToolTip::showText(he->globalPos(), tr("Strm %1 (%2), %3 bits\nremoval %4 s\nfullness %5 -> %6 bits%7%8")
                                              .arg(s.decodeIndex)
                                              .arg(QLatin1Char(s.type))
                                              .arg(s.bits)
                                              .arg(s.removalSec, 0, 'f', 3)
                                              .arg(qint64(s.before))
                                              .arg(qint64(s.after))
                                              .arg(s.overflow ? tr("\nOVERFLOW") : QString())
                                              .arg(s.underflow ? tr("\nUNDERFLOW") : QString()),
                         this);
    }
    return true;
  }
  return QWidget::event(e);
}

BufferPanel::BufferPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(2);
  header_ = new QLabel(this);
  header_->setContentsMargins(6, 2, 6, 0);
  header_->setWordWrap(true);
  makeClippingLabel(header_);
  l->addWidget(header_);
  chart_ = new BufferChart(model, this);
  l->addWidget(chart_, 1);
  auto upd = [this]() {
    const BufferSeries& b = model_->buffer();
    header_->setText(b.samples.isEmpty() ? tr("CPB / VBV: no data")
                                         : tr("CPB / VBV (%1): %2  -  %3 overflow, %4 underflow").arg(b.source, b.description).arg(b.overflows).arg(b.underflows));
  };
  connect(model_, &StreamEyeModel::bufferChanged, this, upd);
  upd();
}

// ================================================================================================= comments

CommentsPanel::CommentsPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QHBoxLayout(this);
  l->setContentsMargins(4, 4, 4, 4);
  auto* left = new QVBoxLayout;
  current_ = new QLabel(this);
  makeClippingLabel(current_);
  left->addWidget(current_);
  edit_ = new QPlainTextEdit(this);
  edit_->setPlaceholderText(tr("Note for the selected picture"));
  left->addWidget(edit_, 1);
  auto* row = new QHBoxLayout;
  apply_ = new QPushButton(tr("Save note"), this);
  auto* clear = new QPushButton(tr("Delete note"), this);
  row->addWidget(apply_);
  row->addWidget(clear);
  row->addStretch(1);
  left->addLayout(row);
  sidecar_ = new QLabel(this);
  sidecar_->setWordWrap(true);
  makeClippingLabel(sidecar_);
  QFont sf = sidecar_->font();
  sf.setPointSizeF(qMax(6.0, sf.pointSizeF() - 1));
  sidecar_->setFont(sf);
  left->addWidget(sidecar_);
  l->addLayout(left, 2);
  list_ = new QTableWidget(0, 4, this);
  list_->setHorizontalHeaderLabels({tr("Strm"), tr("Disp"), tr("Type"), tr("Comment")});
  list_->horizontalHeader()->setStretchLastSection(true);
  list_->verticalHeader()->setVisible(false);
  list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  list_->setSelectionBehavior(QAbstractItemView::SelectRows);
  list_->setColumnWidth(0, 50);
  list_->setColumnWidth(1, 50);
  list_->setColumnWidth(2, 50);
  l->addWidget(list_, 3);
  connect(apply_, &QPushButton::clicked, this, [this]() {
    if (model_->currentPicture() >= 0) model_->setComment(model_->currentPicture(), edit_->toPlainText());
  });
  connect(clear, &QPushButton::clicked, this, [this]() {
    if (model_->currentPicture() >= 0) model_->setComment(model_->currentPicture(), QString());
  });
  connect(list_, &QTableWidget::cellClicked, this, [this](int r, int) {
    if (QTableWidgetItem* it = list_->item(r, 0)) model_->setCurrentPicture(it->text().toInt());
  });
  connect(model_, &StreamEyeModel::currentPictureChanged, this, &CommentsPanel::refresh);
  connect(model_, &StreamEyeModel::commentsChanged, this, &CommentsPanel::refresh);
  setSidecarPath(QString());
}

void CommentsPanel::setSidecarPath(const QString& path) {
  sidecar_->setText(path.isEmpty() ? tr("Notes are not saved (no file open)") : tr("Saved to %1").arg(QFileInfo(path).fileName()));
  sidecar_->setToolTip(path);
}

void CommentsPanel::refresh() {
  const int d = model_->currentPicture();
  current_->setText(d >= 0 ? tr("Picture Strm %1").arg(d) : tr("No picture"));
  edit_->setEnabled(d >= 0);
  apply_->setEnabled(d >= 0);
  if (!edit_->hasFocus()) edit_->setPlainText(model_->comment(d));
  const QMap<int, QString> c = model_->comments();
  list_->setRowCount(int(c.size()));
  int row = 0;
  for (auto it = c.constBegin(); it != c.constEnd(); ++it, ++row) {
    const PictureEntry* p = model_->picture(it.key());
    list_->setItem(row, 0, new QTableWidgetItem(QString::number(it.key())));
    list_->setItem(row, 1, new QTableWidgetItem(p ? QString::number(p->displayIndex) : QString()));
    list_->setItem(row, 2, new QTableWidgetItem(p ? QString(QLatin1Char(p->type)) : QString()));
    auto* ci = new QTableWidgetItem(it.value());
    ci->setToolTip(it.value());
    list_->setItem(row, 3, ci);
  }
}

// ================================================================================================= status strip

SeStatusStrip::SeStatusStrip(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QHBoxLayout(this);
  l->setContentsMargins(4, 0, 4, 0);
  l->setSpacing(14);
  message_ = new QLabel(this);
  makeClippingLabel(message_);
  l->addWidget(message_, 1);
  progress_ = new QProgressBar(this);
  progress_->setRange(0, 1000);
  progress_->setMaximumWidth(220);
  progress_->setMaximumHeight(16);
  progress_->setTextVisible(true);
  progress_->hide();
  l->addWidget(progress_);
  cancel_ = new QToolButton(this);
  cancel_->setIcon(seIcon(QStringLiteral("cancel")));
  cancel_->setToolTip(tr("Cancel the analysis"));
  cancel_->setAutoRaise(true);
  cancel_->hide();
  l->addWidget(cancel_);
  for (QLabel*& f : fields_) {
    f = new QLabel(this);
    l->addWidget(f);
  }
  connect(cancel_, &QToolButton::clicked, this, &SeStatusStrip::cancelRequested);
  connect(model_, &StreamEyeModel::currentPictureChanged, this, &SeStatusStrip::refresh);
  connect(model_, &StreamEyeModel::picturesChanged, this, &SeStatusStrip::refresh);
  connect(model_, &StreamEyeModel::progressChanged, this, [this](const QString& stage, double f) {
    const bool on = f >= 0;
    progress_->setVisible(on);
    cancel_->setVisible(on);
    if (on) {
      progress_->setValue(int(f * 1000));
      progress_->setFormat(QStringLiteral("%1 %p%").arg(stage));
    }
  });
  refresh();
}

void SeStatusStrip::setMessage(const QString& text) { message_->setText(text); }

void SeStatusStrip::refresh() {
  const PictureEntry* p = model_->picture(model_->currentPicture());
  fields_[0]->setText(tr("Strm %1").arg(p ? QString::number(p->decodeIndex) : QStringLiteral("-")));
  fields_[1]->setText(tr("Disp %1").arg(p ? QString::number(p->displayIndex) : QStringLiteral("-")));
  fields_[2]->setText(tr("Type %1").arg(p ? QString(QLatin1Char(p->type)) : QStringLiteral("-")));
  fields_[3]->setText(tr("Size %1").arg(p ? QString::number(p->sizeBytes) : QStringLiteral("-")));
  fields_[4]->setText(tr("Offset %1").arg(p && p->offset >= 0 ? hexOffset(p->offset) : QStringLiteral("-")));
}

}  // namespace mats::gui::se
