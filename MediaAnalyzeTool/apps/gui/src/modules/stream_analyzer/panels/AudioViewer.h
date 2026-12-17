// Audio viewer: for the selected service, every audio PID with codec / sample rate / bitrate badges, RUNNING/STOPPED
// state, loudness (M/S/I LUFS) and horizontal per-channel level meters (L/R/C/LFE/Ls/Rs) with dBFS value + peak hold.
#pragma once
#include <QWidget>

class QComboBox;
class QScrollArea;

namespace mats::gui::sa {

class AnalyzerModel;
class AudioCanvas;

class AudioViewer : public QWidget {
  Q_OBJECT
 public:
  AudioViewer(AnalyzerModel* model, QWidget* parent = nullptr);
  void setService(int programNumber);
  int service() const;

 signals:
  void serviceChanged(int programNumber);  // selection in the combo (also the first service after a reload)

 private:
  void refreshServices();

 protected:
  void showEvent(QShowEvent* e) override;

 private:
  AnalyzerModel* model_;
  QComboBox* serviceCombo_ = nullptr;
  QScrollArea* scroll_ = nullptr;
  AudioCanvas* canvas_ = nullptr;
};

}  // namespace mats::gui::sa
