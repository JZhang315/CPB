#include "modules/stream_analyzer/panels/TeletextViewer.h"

#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

#include "app/ThemeManager.h"

namespace mats::gui::sa {

// ------------------------------------------------------------------------------------------- page widget

TeletextPageWidget::TeletextPageWidget(QWidget* parent) : QWidget(parent) {
  setMinimumSize(320, 250);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

QColor TeletextPageWidget::paletteColor(int index) {
  static const QColor pal[8] = {QColor(0, 0, 0),     QColor(255, 0, 0),   QColor(0, 255, 0),   QColor(255, 255, 0),
                                QColor(0, 0, 255),   QColor(255, 0, 255), QColor(0, 255, 255), QColor(255, 255, 255)};
  return pal[qBound(0, index, 7)];
}

void TeletextPageWidget::setPage(const TeletextPage& page) {
  page_ = page;
  message_.clear();
  update();
}

void TeletextPageWidget::clearPage(const QString& message) {
  page_ = TeletextPage();
  message_ = message;
  update();
}

void TeletextPageWidget::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.fillRect(rect(), ThemeManager::instance().background());
  // 40 x 25 cells, cell aspect ~ 12:20 (approximately the 4:3 teletext raster)
  const double cw = qMin(width() / 40.0, height() / 25.0 * 0.6);
  const double ch = cw / 0.6;
  const QRectF page((width() - 40 * cw) / 2.0, (height() - 25 * ch) / 2.0, 40 * cw, 25 * ch);
  p.fillRect(page, Qt::black);
  if (page_.rows.isEmpty()) {
    p.setPen(paletteColor(7));
    p.drawText(page, Qt::AlignCenter, message_);
    return;
  }
  QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  f.setPixelSize(qMax(6, int(ch * 0.82)));
  f.setBold(true);
  QFont tall = f;
  tall.setPixelSize(qMax(8, int(ch * 1.64)));
  bool skipNext = false;
  for (int row = 0; row < qMin(25, int(page_.rows.size())); ++row) {
    if (skipNext) {
      skipNext = false;
      continue;
    }
    const QString& text = page_.rows[row];
    int fg = 7, bg = 0;
    bool dbl = false;
    for (int col = 0; col < 40; ++col) {
      const ushort code = col < text.size() ? text.at(col).unicode() : ushort(' ');
      const QRectF cell(page.left() + col * cw, page.top() + row * ch, cw + 0.5, (dbl ? 2 : 1) * ch + 0.5);
      if (code < 0x20) {
        // Spacing attributes: drawn as a space in the current background; "set-after" for colours.
        if (code == 0x1C) bg = 0;
        if (code == 0x1D) bg = fg;
        if (code == 0x0D) {
          dbl = true;
          skipNext = row < 24;
        }
        if (code == 0x0C) dbl = false;
        p.fillRect(QRectF(cell.left(), cell.top(), cell.width(), (dbl ? 2 : 1) * ch + 0.5), paletteColor(bg));
        if (code <= 0x07) fg = code;
        if (code >= 0x10 && code <= 0x17) fg = code - 0x10;  // mosaic colours (mosaics arrive as block characters)
        continue;
      }
      p.fillRect(QRectF(cell.left(), cell.top(), cell.width(), (dbl ? 2 : 1) * ch + 0.5), paletteColor(bg));
      if (code == ' ') continue;
      p.setFont(dbl ? tall : f);
      p.setPen(paletteColor(fg));
      p.drawText(cell, Qt::AlignCenter, QString(QChar(code)));
    }
  }
}

// ------------------------------------------------------------------------------------------- viewer

TeletextViewer::TeletextViewer(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  auto* top = new QHBoxLayout();
  top->addWidget(new QLabel(tr("Teletext PIDs:"), this));
  pidCombo_ = new QComboBox(this);
  pidCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  top->addWidget(pidCombo_);
  top->addStretch(1);
  v->addLayout(top);
  pageWidget_ = new TeletextPageWidget(this);
  v->addWidget(pageWidget_, 1);
  auto* nav = new QHBoxLayout();
  nav->addStretch(1);
  auto button = [this, nav](const QString& text, const QString& tip) {
    auto* b = new QToolButton(this);
    b->setText(text);
    b->setToolTip(tip);
    b->setMinimumWidth(30);
    nav->addWidget(b);
    return b;
  };
  QToolButton* firstB = button(QStringLiteral("|<"), tr("First page"));
  QToolButton* prevB = button(QStringLiteral("<"), tr("Previous page"));
  pageEdit_ = new QLineEdit(QStringLiteral("100"), this);
  pageEdit_->setMaximumWidth(48);
  pageEdit_->setAlignment(Qt::AlignCenter);
  pageEdit_->setInputMask(QStringLiteral("HHH"));
  nav->addWidget(pageEdit_);
  auto* get = new QPushButton(tr("Get"), this);
  nav->addWidget(get);
  QToolButton* nextB = button(QStringLiteral(">"), tr("Next page"));
  QToolButton* lastB = button(QStringLiteral(">|"), tr("Last page"));
  nav->addSpacing(12);
  QToolButton* subPrev = button(QStringLiteral("-"), tr("Previous subpage"));
  subLabel_ = new QLabel(this);
  nav->addWidget(subLabel_);
  QToolButton* subNext = button(QStringLiteral("+"), tr("Next subpage"));
  nav->addSpacing(12);
  countLabel_ = new QLabel(this);
  countLabel_->setObjectName(QStringLiteral("statusLabel"));
  nav->addWidget(countLabel_);
  nav->addStretch(1);
  v->addLayout(nav);
  connect(firstB, &QToolButton::clicked, this, &TeletextViewer::first);
  connect(lastB, &QToolButton::clicked, this, &TeletextViewer::last);
  connect(prevB, &QToolButton::clicked, this, [this]() { step(-1); });
  connect(nextB, &QToolButton::clicked, this, [this]() { step(+1); });
  connect(subPrev, &QToolButton::clicked, this, [this]() { stepSub(-1); });
  connect(subNext, &QToolButton::clicked, this, [this]() { stepSub(+1); });
  auto go = [this]() {
    bool ok = false;
    const int pg = pageEdit_->text().toInt(&ok, 16);
    if (ok) showPage(currentPid(), pg, 0);
  };
  connect(get, &QPushButton::clicked, this, go);
  connect(pageEdit_, &QLineEdit::returnPressed, this, go);
  connect(pidCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { first(); });
  connect(model_, &AnalyzerModel::teletextChanged, this, &TeletextViewer::refreshPids);
  connect(model_, &AnalyzerModel::cleared, this, &TeletextViewer::refreshPids);
  refreshPids();
}

int TeletextViewer::currentPid() const { return pidCombo_->currentData().isValid() ? pidCombo_->currentData().toInt() : -1; }

void TeletextViewer::refreshPids() {
  const int prev = currentPid();
  QVector<int> pids;
  for (const TeletextPage& pg : model_->teletextPages())
    if (!pids.contains(pg.pid)) pids.append(pg.pid);
  pidCombo_->blockSignals(true);
  pidCombo_->clear();
  for (int pid : pids) {
    QString svc;
    for (const ServiceInfo& s : model_->services())
      for (const ElementaryStream& es : s.streams)
        if (es.pid == pid) svc = s.name;
    pidCombo_->addItem(QStringLiteral("%1 PID:%2").arg(svc).arg(pid), pid);
  }
  const int idx = pidCombo_->findData(prev);
  pidCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
  pidCombo_->blockSignals(false);
  refreshPage();
}

QVector<int> TeletextViewer::pagesForPid(int pid) const {
  QVector<int> pages;
  for (const TeletextPage& pg : model_->teletextPages())
    if (pg.pid == pid && !pages.contains(pg.magazinePage)) pages.append(pg.magazinePage);
  std::sort(pages.begin(), pages.end());
  return pages;
}

bool TeletextViewer::showPage(int pid, int magazinePage, int subpage) {
  const int idx = pidCombo_->findData(pid);
  if (idx >= 0 && idx != pidCombo_->currentIndex()) {
    pidCombo_->blockSignals(true);
    pidCombo_->setCurrentIndex(idx);
    pidCombo_->blockSignals(false);
  }
  page_ = magazinePage;
  subpage_ = subpage;
  refreshPage();
  for (const TeletextPage& pg : model_->teletextPages())
    if (pg.pid == pid && pg.magazinePage == magazinePage && pg.subpage == subpage) return true;
  return false;
}

void TeletextViewer::refreshPage() {
  const int pid = currentPid();
  const QVector<int> pages = pagesForPid(pid);
  pageEdit_->setText(QString::number(page_, 16));
  countLabel_->setText(tr("%1 pages").arg(pages.size()));
  const TeletextPage* found = nullptr;
  int subCount = 0;
  for (const TeletextPage& pg : model_->teletextPages()) {
    if (pg.pid != pid || pg.magazinePage != page_) continue;
    subCount = qMax(subCount, pg.subpageCount);
    if (pg.subpage == subpage_) found = &pg;
  }
  subLabel_->setText(subCount > 0 ? tr("sub %1/%2").arg(subpage_ + 1).arg(subCount) : tr("sub -"));
  if (found)
    pageWidget_->setPage(*found);
  else
    pageWidget_->clearPage(pid < 0 ? tr("No teletext PID") : tr("Page %1 not received").arg(QString::number(page_, 16)));
}

void TeletextViewer::step(int direction) {
  const QVector<int> pages = pagesForPid(currentPid());
  if (pages.isEmpty()) return;
  int i = int(std::lower_bound(pages.begin(), pages.end(), page_) - pages.begin());
  if (direction > 0)
    i = (i < pages.size() && pages[i] == page_) ? i + 1 : i;
  else
    i = i - 1;
  i = qBound(0, i, int(pages.size()) - 1);
  page_ = pages[i];
  subpage_ = 0;
  refreshPage();
}

void TeletextViewer::stepSub(int direction) {
  int count = 0;
  for (const TeletextPage& pg : model_->teletextPages())
    if (pg.pid == currentPid() && pg.magazinePage == page_) count = qMax(count, pg.subpageCount);
  if (count <= 0) return;
  subpage_ = (subpage_ + direction + count) % count;
  refreshPage();
}

void TeletextViewer::first() {
  const QVector<int> pages = pagesForPid(currentPid());
  page_ = pages.isEmpty() ? 0x100 : pages.first();
  subpage_ = 0;
  refreshPage();
}

void TeletextViewer::last() {
  const QVector<int> pages = pagesForPid(currentPid());
  page_ = pages.isEmpty() ? 0x100 : pages.last();
  subpage_ = 0;
  refreshPage();
}

}  // namespace mats::gui::sa
