// Services dock: "Services on Transport Stream ID x (n)" -> "Program 11150 - name (15.5 Mbps / 36.4%)" -> component PIDs
// with stream type, language and bitrate -> descriptors; plus PMT_PID / PCR_PID rows.
#pragma once
#include <QString>
#include <QWidget>

class QTreeWidget;

namespace mats::gui::sa {

class AnalyzerModel;

class ServicePanel : public QWidget {
  Q_OBJECT
 public:
  ServicePanel(AnalyzerModel* model, QWidget* parent = nullptr);
  void expandAll();

 signals:
  void serviceSelected(int programNumber);
  void pidSelected(int pid);

 private:
  void rebuild();
  AnalyzerModel* model_;
  QTreeWidget* tree_ = nullptr;
  QString structure_;
};

}  // namespace mats::gui::sa
