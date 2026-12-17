// QTableWidget with the behaviour every MATS table wants: header list, read-only, sorting, copy selection,
// CSV export and a context menu. Modules use it for PIDs, services, SCTE-35, alarms, inputs...
#pragma once
#include <QStringList>
#include <QTableWidget>

namespace mats::gui {

class TableWidgetBase : public QTableWidget {
  Q_OBJECT
 public:
  explicit TableWidgetBase(QWidget* parent = nullptr);
  explicit TableWidgetBase(const QStringList& headers, QWidget* parent = nullptr);

  void setHeaders(const QStringList& headers);
  // Appends a row of display strings (optionally with per-cell alignment for numeric columns). Returns row index.
  int appendRow(const QStringList& values, const QList<int>& rightAlignedColumns = {});
  void setRowValues(int row, const QStringList& values);
  void setCellText(int row, int column, const QString& text);
  QStringList rowValues(int row) const;
  void removeAllRows();
  void setStretchColumn(int column);  // -1: last section stretches

 public slots:
  void copySelection();
  void copyAll();
  bool exportCsv(const QString& path, QString* error = nullptr) const;
  void exportCsvDialog();

 protected:
  void keyPressEvent(QKeyEvent* e) override;
  void contextMenuEvent(QContextMenuEvent* e) override;

 private:
  void init();
  QString toCsv(bool selectionOnly) const;
};

}  // namespace mats::gui
