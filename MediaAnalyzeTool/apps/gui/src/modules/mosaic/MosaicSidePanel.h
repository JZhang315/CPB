// Mosaic side panel: tile properties (type, source, text/logo, cell geometry), detection thresholds (global or per tile)
// and the alarm log.
#pragma once
#include <QWidget>

#include "modules/mosaic/model/MosaicModel.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;

namespace mats::gui {
class EventLogWidget;
}

namespace mats::gui::mosaic {

class TilePropertiesPanel : public QWidget {
  Q_OBJECT
 public:
  explicit TilePropertiesPanel(QWidget* parent = nullptr);
  void setChannels(const MosaicModel* model);
  void setTile(const TileConfig* tile, int gridColumns, int gridRows);  // nullptr = no selection

 signals:
  void tileEdited(const mats::gui::mosaic::TileConfig& tile);

 private:
  void apply();
  TileConfig tile_;
  bool hasTile_ = false;
  QLabel* header_ = nullptr;
  QComboBox* type_ = nullptr;
  QComboBox* source_ = nullptr;
  QLineEdit* text_ = nullptr;
  QLineEdit* image_ = nullptr;
  QSpinBox* x_ = nullptr;
  QSpinBox* y_ = nullptr;
  QSpinBox* w_ = nullptr;
  QSpinBox* h_ = nullptr;
  QPushButton* applyButton_ = nullptr;
  QLabel* status_ = nullptr;
};

class DetectionPanel : public QWidget {
  Q_OBJECT
 public:
  enum class Scope { Global = 0, SelectedTile };
  explicit DetectionPanel(QWidget* parent = nullptr);
  // Shows `settings`; `tileAvailable` enables the per-tile scope, `overrideOn` reflects the tile's override flag.
  void setSettings(const DetectionSettings& settings, Scope scope, bool tileAvailable, bool overrideOn);
  DetectionSettings settings() const;
  Scope scope() const;
  bool overrideEnabled() const;

 signals:
  void scopeChanged(mats::gui::mosaic::DetectionPanel::Scope scope);
  void settingsEdited();

 private:
  QComboBox* scope_ = nullptr;
  QCheckBox* override_ = nullptr;
  QCheckBox* enabled_[DetectionSettings::RuleCount] = {};
  QDoubleSpinBox* duration_[DetectionSettings::RuleCount] = {};
  QDoubleSpinBox* threshold_[DetectionSettings::RuleCount] = {};
  bool loading_ = false;
};

class MosaicSidePanel : public QWidget {
  Q_OBJECT
 public:
  explicit MosaicSidePanel(QWidget* parent = nullptr);
  TilePropertiesPanel* tilePanel() const { return tile_; }
  DetectionPanel* detectionPanel() const { return detection_; }
  EventLogWidget* alarmLog() const { return log_; }
  QTabWidget* tabs() const { return tabs_; }

 signals:
  void acknowledgeAllRequested();

 private:
  QTabWidget* tabs_ = nullptr;
  TilePropertiesPanel* tile_ = nullptr;
  DetectionPanel* detection_ = nullptr;
  EventLogWidget* log_ = nullptr;
};

}  // namespace mats::gui::mosaic

Q_DECLARE_METATYPE(mats::gui::mosaic::TileConfig)
