#include "widgets/TableWidgetBase.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFile>
#include <QFileDialog>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>

#include "app/Icons.h"

namespace mats::gui {

TableWidgetBase::TableWidgetBase(QWidget* parent) : QTableWidget(parent) { init(); }

TableWidgetBase::TableWidgetBase(const QStringList& headers, QWidget* parent) : QTableWidget(parent) {
  init();
  setHeaders(headers);
}

void TableWidgetBase::init() {
  setEditTriggers(QAbstractItemView::NoEditTriggers);
  setSelectionBehavior(QAbstractItemView::SelectRows);
  setSelectionMode(QAbstractItemView::ExtendedSelection);
  setAlternatingRowColors(true);
  setSortingEnabled(true);
  setWordWrap(false);
  verticalHeader()->setVisible(false);
  verticalHeader()->setDefaultSectionSize(20);
  horizontalHeader()->setStretchLastSection(true);
  horizontalHeader()->setHighlightSections(false);
  horizontalHeader()->setSectionsMovable(true);
}

void TableWidgetBase::setHeaders(const QStringList& headers) {
  setColumnCount(headers.size());
  setHorizontalHeaderLabels(headers);
}

int TableWidgetBase::appendRow(const QStringList& values, const QList<int>& rightAlignedColumns) {
  const bool sorting = isSortingEnabled();
  setSortingEnabled(false);
  const int row = rowCount();
  insertRow(row);
  for (int c = 0; c < columnCount(); ++c) {
    auto* item = new QTableWidgetItem(c < values.size() ? values[c] : QString());
    if (rightAlignedColumns.contains(c)) item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    setItem(row, c, item);
  }
  setSortingEnabled(sorting);
  return row;
}

void TableWidgetBase::setRowValues(int row, const QStringList& values) {
  if (row < 0 || row >= rowCount()) return;
  for (int c = 0; c < columnCount() && c < values.size(); ++c) setCellText(row, c, values[c]);
}

void TableWidgetBase::setCellText(int row, int column, const QString& text) {
  if (row < 0 || row >= rowCount() || column < 0 || column >= columnCount()) return;
  if (QTableWidgetItem* it = item(row, column))
    it->setText(text);
  else
    setItem(row, column, new QTableWidgetItem(text));
}

QStringList TableWidgetBase::rowValues(int row) const {
  QStringList out;
  for (int c = 0; c < columnCount(); ++c) {
    const QTableWidgetItem* it = item(row, c);
    out << (it ? it->text() : QString());
  }
  return out;
}

void TableWidgetBase::removeAllRows() { setRowCount(0); }

void TableWidgetBase::setStretchColumn(int column) {
  horizontalHeader()->setStretchLastSection(column < 0);
  if (column >= 0 && column < columnCount()) horizontalHeader()->setSectionResizeMode(column, QHeaderView::Stretch);
}

QString TableWidgetBase::toCsv(bool selectionOnly) const {
  auto esc = [](const QString& s) {
    QString out = s;
    if (out.contains(QLatin1Char(',')) || out.contains(QLatin1Char('"')) || out.contains(QLatin1Char('\n'))) {
      out.replace(QLatin1Char('"'), QStringLiteral("\"\""));
      out = QLatin1Char('"') + out + QLatin1Char('"');
    }
    return out;
  };
  QString out;
  QStringList headers;
  for (int c = 0; c < columnCount(); ++c) {
    const QTableWidgetItem* h = horizontalHeaderItem(c);
    headers << esc(h ? h->text() : QString::number(c));
  }
  out += headers.join(QLatin1Char(',')) + QLatin1Char('\n');
  for (int r = 0; r < rowCount(); ++r) {
    if (selectionOnly) {
      bool selected = false;
      for (int c = 0; c < columnCount(); ++c)
        if (item(r, c) && item(r, c)->isSelected()) selected = true;
      if (!selected) continue;
    }
    QStringList vals = rowValues(r);
    for (auto& v : vals) v = esc(v);
    out += vals.join(QLatin1Char(',')) + QLatin1Char('\n');
  }
  return out;
}

void TableWidgetBase::copySelection() { QApplication::clipboard()->setText(toCsv(true)); }

void TableWidgetBase::copyAll() { QApplication::clipboard()->setText(toCsv(false)); }

bool TableWidgetBase::exportCsv(const QString& path, QString* error) const {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  f.write(toCsv(false).toUtf8());
  return true;
}

void TableWidgetBase::exportCsvDialog() {
  const QString path = QFileDialog::getSaveFileName(this, tr("Export table"), QString(), tr("CSV (*.csv)"));
  if (path.isEmpty()) return;
  QString err;
  if (!exportCsv(path, &err)) QMessageBox::warning(this, tr("Export failed"), err);
}

void TableWidgetBase::keyPressEvent(QKeyEvent* e) {
  if (e->matches(QKeySequence::Copy)) {
    copySelection();
    e->accept();
    return;
  }
  QTableWidget::keyPressEvent(e);
}

void TableWidgetBase::contextMenuEvent(QContextMenuEvent* e) {
  QMenu menu(this);
  menu.addAction(Icons::icon(QStringLiteral("copy")), tr("Copy selection"), this, &TableWidgetBase::copySelection);
  menu.addAction(tr("Copy all"), this, &TableWidgetBase::copyAll);
  menu.addSeparator();
  menu.addAction(Icons::icon(QStringLiteral("export")), tr("Export CSV..."), this, &TableWidgetBase::exportCsvDialog);
  menu.exec(e->globalPos());
}

}  // namespace mats::gui
