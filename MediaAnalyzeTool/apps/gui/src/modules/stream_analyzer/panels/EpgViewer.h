// EPG viewer: timeline grid per service with event blocks (EIT p/f + schedule), filters (EIT PID, TS ID, table type,
// language) and the description of the selected event.
#pragma once
#include <QWidget>

class QComboBox;
class QLabel;
class QScrollArea;
class QSlider;

namespace mats::gui::sa {

class AnalyzerModel;
class EpgCanvas;
struct EpgEvent;

class EpgViewer : public QWidget {
  Q_OBJECT
 public:
  EpgViewer(AnalyzerModel* model, QWidget* parent = nullptr);
  // Selects an event (by service and event id) and shows its description; returns false if not shown.
  bool selectEvent(int serviceId, int eventId);

 private:
  void refreshFilters();
  void applyFilters();
  void showEventDetails(const EpgEvent* e);

  AnalyzerModel* model_;
  QComboBox* pidCombo_ = nullptr;
  QComboBox* tsCombo_ = nullptr;
  QComboBox* typeCombo_ = nullptr;
  QComboBox* langCombo_ = nullptr;
  QSlider* zoom_ = nullptr;
  QScrollArea* scroll_ = nullptr;
  EpgCanvas* canvas_ = nullptr;
  QLabel* details_ = nullptr;
};

}  // namespace mats::gui::sa
