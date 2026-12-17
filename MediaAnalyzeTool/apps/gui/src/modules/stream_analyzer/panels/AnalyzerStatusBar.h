// Status strip of the Stream Analyzer workspace (shown in the inner QMainWindow's status bar): input address, packets/s,
// TS bitrate with a utilisation gauge, PCR OK indicator, running state and wall-clock time.
#pragma once
#include <QWidget>

class QLabel;
class QProgressBar;
class QTimer;

namespace mats::gui {
class LedIndicator;
}

namespace mats::gui::sa {

class AnalyzerModel;

class AnalyzerStatusBar : public QWidget {
  Q_OBJECT
 public:
  AnalyzerStatusBar(AnalyzerModel* model, QWidget* parent = nullptr);

 private:
  void refresh();
  AnalyzerModel* model_;
  QLabel* state_ = nullptr;
  QLabel* input_ = nullptr;
  QLabel* packets_ = nullptr;
  QProgressBar* gauge_ = nullptr;
  QLabel* bitrate_ = nullptr;
  LedIndicator* pcrLed_ = nullptr;
  QLabel* clock_ = nullptr;
  QTimer* clockTimer_ = nullptr;
};

}  // namespace mats::gui::sa
