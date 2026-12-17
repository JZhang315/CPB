// Docks of the Stream Analyzer "Syntax" workspace (besides the central syntax list):
//   ExplorerPanel    TS -> PSI tables / other PIDs / programs -> elementary streams, with TS / PES / ES (PSI) layer
//                    checkboxes that drive the StreamIndex filter of the syntax list
//   PropertyPanel    field tree of the selected item (StreamIndex::details via FileByteSource)
//   Tr101290Panel    check tree (priority groups, enable checkboxes -> TsAnalyzer::setEtr290CheckEnabled, counts) and
//                    the occurrence list (offset, colour dot, message; lazily fetched, double click jumps)
//   SyntaxHexPanel   raw bytes of the selected item
//   SyntaxEpgPanel   flat list of all EIT events
//   CommentsPanel    free text notes per source (stored in QSettings)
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
class QPlainTextEdit;
class QTableView;
class QTreeWidget;
class QTreeWidgetItem;

namespace mats {
namespace ts {
class TsAnalyzer;
}
}  // namespace mats

namespace mats::gui {
class HexViewWidget;
class TableWidgetBase;
}  // namespace mats::gui

namespace mats::gui::sa {

class AnalyzerModel;

// ------------------------------------------------------------------------------------------------ explorer

class ExplorerPanel : public QWidget {
  Q_OBJECT
 public:
  ExplorerPanel(AnalyzerModel* model, QWidget* parent = nullptr);
  // PID -> enabled layer mask (all PIDs that appear in the tree).
  std::map<uint16_t, uint8_t> layerMasks() const;
  void setCounts(const std::map<uint16_t, mats::ts::IndexPidCounts>& counts);
  void rebuild(bool force = false);

 signals:
  void layersChanged(const std::map<uint16_t, uint8_t>& pidLayers);
  void pidActivated(int pid);

 private:
  QTreeWidgetItem* addPid(QTreeWidgetItem* parent, int pid, const QString& label, bool pes, bool section);
  AnalyzerModel* model_;
  QTreeWidget* tree_ = nullptr;
  QString signature_;
  std::map<uint16_t, uint8_t> saved_;  // masks survive rebuilds
  bool building_ = false;
};

// ------------------------------------------------------------------------------------------------ property

class PropertyPanel : public QWidget {
  Q_OBJECT
 public:
  explicit PropertyPanel(QWidget* parent = nullptr);
  void showDetails(const QString& title, const mats::ts::FieldNode& tree);
  void showMessage(const QString& title, const QString& message);
  void clear();

 private:
  QLabel* title_ = nullptr;
  QTreeWidget* tree_ = nullptr;
};

// ------------------------------------------------------------------------------------------------ TR 101 290

class Etr290OccurrenceModel : public QAbstractTableModel {
  Q_OBJECT
 public:
  enum Column { ColOffset = 0, ColMessage, ColCount };
  explicit Etr290OccurrenceModel(QObject* parent = nullptr);
  void setAnalyzer(std::shared_ptr<mats::ts::TsAnalyzer> analyzer);
  void setCheckFilter(int check);  // -1 = all checks
  void refresh();
  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  int columnCount(const QModelIndex& parent = QModelIndex()) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
  int64_t offsetAt(int row) const;
  size_t total() const { return total_; }

 private:
  struct Row {
    int64_t offset = -1;
    int64_t packet = -1;
    int priority = 1;
    int pid = -1;
    QString code, message;
    double streamSec = -1;
  };
  const Row* row(int r) const;
  size_t occurrenceIndex(int r) const;
  void startScan();

  std::shared_ptr<mats::ts::TsAnalyzer> analyzer_;
  size_t total_ = 0;
  int rows_ = 0;
  int check_ = -1;
  std::vector<uint32_t> filtered_;  // occurrence indices of check_
  size_t scanned_ = 0;              // occurrences scanned for check_
  mutable QHash<int, Row> cache_;
};

class Tr101290Panel : public QWidget {
  Q_OBJECT
 public:
  Tr101290Panel(AnalyzerModel* model, QWidget* parent = nullptr);
  void setAnalyzer(std::shared_ptr<mats::ts::TsAnalyzer> analyzer);
  void refresh();
  Etr290OccurrenceModel* occurrences() const { return occ_; }

 signals:
  void jumpToOffset(qint64 offset);

 private:
  void buildTree();
  void updateCounts();

  AnalyzerModel* model_;
  std::shared_ptr<mats::ts::TsAnalyzer> analyzer_;
  QTreeWidget* tree_ = nullptr;
  QTableView* list_ = nullptr;
  QLabel* info_ = nullptr;
  Etr290OccurrenceModel* occ_ = nullptr;
  bool updating_ = false;
};

// ------------------------------------------------------------------------------------------------ hex / epg / comments

class SyntaxHexPanel : public QWidget {
  Q_OBJECT
 public:
  explicit SyntaxHexPanel(QWidget* parent = nullptr);
  void showBytes(const QString& title, const std::vector<uint8_t>& raw, int64_t baseOffset);
  void clear(const QString& message);
  HexViewWidget* hex() const { return hex_; }

 private:
  QLabel* title_ = nullptr;
  HexViewWidget* hex_ = nullptr;
};

class SyntaxEpgPanel : public QWidget {
  Q_OBJECT
 public:
  SyntaxEpgPanel(AnalyzerModel* model, QWidget* parent = nullptr);
  int rowCount() const;

 private:
  void rebuild();
  AnalyzerModel* model_;
  TableWidgetBase* table_ = nullptr;
};

class CommentsPanel : public QWidget {
  Q_OBJECT
 public:
  explicit CommentsPanel(QWidget* parent = nullptr);
  void setSource(const QString& source);  // saves the notes of the previous source, loads the new one

 private:
  void save();
  QLabel* label_ = nullptr;
  QPlainTextEdit* edit_ = nullptr;
  QString source_;
};

}  // namespace mats::gui::sa
