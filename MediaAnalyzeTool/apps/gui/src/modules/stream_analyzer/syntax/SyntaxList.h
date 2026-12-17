// Syntax list of the Stream Analyzer "Syntax" workspace: a virtual table over mats::ts::StreamIndex (millions of TS /
// PSI / PES / ES items) with offset, colour bar, description (StreamIndex::describe) and packet index columns.
//
// SyntaxListModel never copies the index: rows map 1:1 to index positions (unfiltered) or to a position vector produced
// by StreamIndex::filter() on a worker thread (QtConcurrent) when PID/layer checkboxes, a text filter or "errors only"
// are active. Display rows are fetched lazily in blocks and cached per index revision(); a timer follows revision()
// while the analysis runs.
#pragma once
#include <QAbstractTableModel>
#include <QFutureWatcher>
#include <QHash>
#include <QWidget>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#include "mats/ts/StreamIndex.h"

class QLabel;
class QLineEdit;
class QTableView;
class QToolButton;
class QTimer;

namespace mats::gui::sa {

class SyntaxListModel : public QAbstractTableModel {
  Q_OBJECT
 public:
  enum Column { ColOffset = 0, ColColor, ColDescription, ColPacket, ColCount };

  explicit SyntaxListModel(QObject* parent = nullptr);
  ~SyntaxListModel() override;

  void setIndex(std::shared_ptr<mats::ts::StreamIndex> index);
  std::shared_ptr<mats::ts::StreamIndex> streamIndex() const { return index_; }
  // PID -> layer mask (empty = all), free text, errors only.
  void setFilter(const std::map<uint16_t, uint8_t>& pidLayers, const QString& text, bool errorsOnly);
  bool isFiltered() const { return filterActive_; }
  bool isFiltering() const { return watcher_ != nullptr && watcher_->isRunning(); }
  // Re-reads revision(); resets the model when the index changed. `force` ignores the throttle.
  void refresh(bool force = false);

  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

  bool itemAt(int row, mats::ts::IndexItem* out) const;
  QString descriptionAt(int row) const;
  int64_t positionOfRow(int row) const;     // index position, -1 when invalid
  int rowOfPosition(int64_t pos) const;     // first row with position >= pos (rowCount() if none)
  int rowForOffset(int64_t offset) const;   // first row with offset >= offset
  uint64_t revision() const { return revision_; }
  size_t totalItems() const;

  static QColor colorFor(mats::ts::IndexColor c, bool dark);

 signals:
  void filteringChanged(bool busy);
  void rowsReloaded();

 private:
  struct Row {
    mats::ts::IndexItem item;
    QString text;
  };
  const Row* row(int r) const;
  void startFilter();

  std::shared_ptr<mats::ts::StreamIndex> index_;
  uint64_t revision_ = 0;
  int rows_ = 0;
  bool filterActive_ = false;
  mats::ts::IndexFilter filter_;
  std::vector<uint32_t> filtered_;
  QFutureWatcher<std::vector<uint32_t>>* watcher_ = nullptr;
  bool filterPending_ = false;
  qint64 lastRefreshMs_ = 0;
  qint64 lastFilterMs_ = 0;
  mutable QHash<int, Row> cache_;
};

// Central page: toolbar (go to offset, find text + next/previous, filter, errors only, follow) + the virtual table.
class SyntaxView : public QWidget {
  Q_OBJECT
 public:
  explicit SyntaxView(QWidget* parent = nullptr);
  SyntaxListModel* model() const { return model_; }
  QTableView* table() const { return table_; }
  void setIndex(std::shared_ptr<mats::ts::StreamIndex> index);
  void setLayerFilter(const std::map<uint16_t, uint8_t>& pidLayers);
  bool jumpToOffset(int64_t offset);
  void refresh();
  bool currentItem(mats::ts::IndexItem* out) const;
  bool findNext(bool forward);

 signals:
  void itemSelected(const mats::ts::IndexItem& item, const QString& description);
  void statusText(const QString& text);

 private:
  void applyFilter();
  void updateInfo();
  void restoreAfterReset();

  SyntaxListModel* model_ = nullptr;
  QTableView* table_ = nullptr;
  QLineEdit* offsetEdit_ = nullptr;
  QLineEdit* findEdit_ = nullptr;
  QToolButton* filterButton_ = nullptr;
  QToolButton* errorsButton_ = nullptr;
  QToolButton* followButton_ = nullptr;
  QLabel* info_ = nullptr;
  std::map<uint16_t, uint8_t> layers_;
  int64_t keepOffset_ = -1;
  uint32_t keepSeq_ = 0;
  int64_t keepTopOffset_ = -1;
  // find: positions of items matching the find text (computed asynchronously, per text + revision)
  QString findText_;
  uint64_t findRevision_ = 0;
  std::vector<uint32_t> findHits_;
  QFutureWatcher<std::vector<uint32_t>>* findWatcher_ = nullptr;
  bool findForwardPending_ = true;
};

}  // namespace mats::gui::sa

Q_DECLARE_METATYPE(mats::ts::IndexItem)
