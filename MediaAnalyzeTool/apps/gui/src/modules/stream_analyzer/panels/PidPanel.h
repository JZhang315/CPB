// PIDs dock: filter (All / Video / Audio / Data / SI / Unreferenced / Errors) + tree "PID info (N/M PIDs)" with one row
// per PID ("0x0100 (256) [PES -> AVC Video stream] (German)") and expandable details.
#pragma once
#include <QSet>
#include <QVector>
#include <QWidget>

class QComboBox;
class QTreeWidget;

namespace mats::gui::sa {

class AnalyzerModel;

class PidPanel : public QWidget {
  Q_OBJECT
 public:
  enum class Filter { All = 0, Video, Audio, Data, Si, Unreferenced, Errors };
  PidPanel(AnalyzerModel* model, QWidget* parent = nullptr);
  void setFilter(Filter f);
  int visiblePidCount() const;

 signals:
  void pidSelected(int pid);

 private:
  void rebuild();
  bool passes(int index) const;

  AnalyzerModel* model_;
  QComboBox* filter_ = nullptr;
  QTreeWidget* tree_ = nullptr;
  QSet<int> expanded_;
  QVector<int> shownPidList_;  // PIDs of the current rows (in-place updates when unchanged)
};

}  // namespace mats::gui::sa
