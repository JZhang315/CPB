// SI/PSI/PSIP dock (table tree: PAT, CAT, PMT, NIT, SDT, BAT, EIT, TDT, TOT, AIT, DSM-CC, SCTE-35, ATSC PSIP...) and the
// Section Hex dock showing the raw section of the selected node.
#pragma once
#include <QWidget>

class QLabel;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

namespace mats::gui {
class HexViewWidget;
}

namespace mats::gui::sa {

class AnalyzerModel;
struct SiNode;

class SiTablePanel : public QWidget {
  Q_OBJECT
 public:
  SiTablePanel(AnalyzerModel* model, QWidget* parent = nullptr);
  // Selects the first node whose label starts with `label` (e.g. "PAT"); returns false if not found.
  bool selectTable(const QString& label);

 signals:
  void sectionSelected(const QByteArray& section, const QString& title);

 private:
  void rebuild();
  void addNode(QTreeWidgetItem* parent, const SiNode& n);
  AnalyzerModel* model_;
  QLineEdit* search_ = nullptr;
  QTreeWidget* tree_ = nullptr;
};

class SectionHexPanel : public QWidget {
  Q_OBJECT
 public:
  explicit SectionHexPanel(QWidget* parent = nullptr);
  void showSection(const QByteArray& section, const QString& title);

 private:
  QLabel* title_ = nullptr;
  HexViewWidget* hex_ = nullptr;
};

}  // namespace mats::gui::sa
