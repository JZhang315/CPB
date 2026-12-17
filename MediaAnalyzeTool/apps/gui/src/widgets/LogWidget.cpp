#include "widgets/LogWidget.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QToolButton>
#include <QVBoxLayout>

#include "app/Icons.h"
#include "mats/core/Log.h"

namespace mats::gui {

LogWidget::LogWidget(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(2, 2, 2, 2);
  layout->setSpacing(2);
  auto* bar = new QHBoxLayout();
  bar->addWidget(new QLabel(tr("Level:"), this));
  levelCombo_ = new QComboBox(this);
  for (int l = int(mats::LogLevel::Trace); l <= int(mats::LogLevel::Error); ++l)
    levelCombo_->addItem(QString::fromLatin1(mats::logLevelName(mats::LogLevel(l))), l);
  levelCombo_->setCurrentIndex(0);
  bar->addWidget(levelCombo_);
  bar->addStretch(1);
  auto* copyBtn = new QToolButton(this);
  copyBtn->setIcon(Icons::icon(QStringLiteral("copy")));
  copyBtn->setToolTip(tr("Copy log to clipboard"));
  copyBtn->setAutoRaise(true);
  bar->addWidget(copyBtn);
  auto* clearBtn = new QToolButton(this);
  clearBtn->setIcon(Icons::icon(QStringLiteral("clear")));
  clearBtn->setToolTip(tr("Clear log"));
  clearBtn->setAutoRaise(true);
  bar->addWidget(clearBtn);
  layout->addLayout(bar);

  view_ = new QPlainTextEdit(this);
  view_->setReadOnly(true);
  view_->setMaximumBlockCount(maxLines_);
  view_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  view_->setLineWrapMode(QPlainTextEdit::NoWrap);
  layout->addWidget(view_, 1);

  connect(levelCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int idx) { setMinimumLevel(levelCombo_->itemData(idx).toInt()); });
  connect(copyBtn, &QToolButton::clicked, this, &LogWidget::copyAll);
  connect(clearBtn, &QToolButton::clicked, this, &LogWidget::clear);
}

void LogWidget::setMaxLines(int lines) {
  maxLines_ = qMax(100, lines);
  view_->setMaximumBlockCount(maxLines_);
  while (int(entries_.size()) > maxLines_) entries_.pop_front();
}

QString LogWidget::format(const Entry& e) const {
  const QString lvl = QString::fromLatin1(mats::logLevelName(mats::LogLevel(qBound(0, e.level, int(mats::LogLevel::Off)))));
  return QStringLiteral("%1 [%2] %3: %4")
      .arg(QDateTime::fromMSecsSinceEpoch(e.timeMs).toString(QStringLiteral("HH:mm:ss.zzz")), lvl.leftJustified(7), e.component,
           e.message);
}

void LogWidget::appendMessage(int level, const QString& component, const QString& message) {
  Entry e{QDateTime::currentMSecsSinceEpoch(), level, component, message};
  entries_.push_back(e);
  while (int(entries_.size()) > maxLines_) entries_.pop_front();
  if (passes(e)) view_->appendPlainText(format(e));
}

void LogWidget::setMinimumLevel(int level) {
  if (minLevel_ == level) return;
  minLevel_ = level;
  const int idx = levelCombo_->findData(level);
  if (idx >= 0 && levelCombo_->currentIndex() != idx) levelCombo_->setCurrentIndex(idx);
  rebuild();
}

void LogWidget::rebuild() {
  view_->clear();
  QStringList lines;
  for (const auto& e : entries_)
    if (passes(e)) lines << format(e);
  view_->setPlainText(lines.join(QLatin1Char('\n')));
  view_->moveCursor(QTextCursor::End);
}

void LogWidget::clear() {
  entries_.clear();
  view_->clear();
}

void LogWidget::copyAll() { QApplication::clipboard()->setText(view_->toPlainText()); }

}  // namespace mats::gui
