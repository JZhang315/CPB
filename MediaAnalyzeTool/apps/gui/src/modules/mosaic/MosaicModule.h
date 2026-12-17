// DVB Mosaic (multiviewer): free-form wall of video / clock / radio / teletext / subtitle / ETR 290 / text / alarm tiles
// on a cell grid with a layout editor, JSON layouts (file + QSettings) and built-in presets, solo + audio monitoring,
// per-tile or global detection thresholds, alarm log and a chrome-less full-screen wall mode (F11).
//
// Model seam: mosaic::MosaicModel (model/MosaicModel.h). Real inputs (Add input / File > Open URL / "Assign input")
// are analysed by mosaic::MosaicRuntime (engine::ChannelProcessor per input: mats_net + mats_ts + mats_media + mats_qc)
// which writes into model(). Without inputs, Start runs a clearly labelled simulation (model/MosaicDemo).
#pragma once
#include <QStringList>

#include "app/ModuleWidget.h"
#include "modules/mosaic/model/MosaicModel.h"

class QComboBox;
class QLabel;
class QSplitter;
class QTimer;
class QToolBar;

namespace mats::gui {

namespace mosaic {
class MosaicDemo;
class MosaicRuntime;
class MosaicSidePanel;
class MosaicWall;
}  // namespace mosaic

class MosaicModule : public ModuleWidget {
  Q_OBJECT
 public:
  explicit MosaicModule(QWidget* parent = nullptr);
  ~MosaicModule() override;

  QString moduleId() const override { return QStringLiteral("mosaic"); }
  QString title() const override { return tr("DVB Mosaic"); }
  QString description() const override;
  bool openSource(const QString& pathOrUrl, QString* error = nullptr) override;  // adds a channel + video tile
  QList<QAction*> toolbarActions() const override;
  QJsonObject saveState() const override;
  void restoreState(const QJsonObject& state) override;
  QString reportFileFilter() const override;
  bool exportReport(const QString& path, QString* error = nullptr) override;
  void selfTest() override;
  void activated() override;
  void deactivated() override;
  bool handleFullScreenRequest() override;

  // ---- model seam ----
  mosaic::MosaicModel* model() const { return model_; }
  mosaic::MosaicWall* wall() const { return wall_; }
  mosaic::MosaicRuntime* runtime() const { return runtime_; }
  // ---- real inputs ----
  QString addInput(const QString& url);  // URL or file path; services appear as channels and fill free video tiles
  bool assignInput(int tileId, const QString& url, int serviceId);  // serviceId 0 = first service of the input
  // Detection settings for a tile (its override if enabled, else the global settings); tileId < 0 = global.
  mosaic::DetectionSettings detectionSettings(int tileId = -1) const;
  void setGlobalDetectionSettings(const mosaic::DetectionSettings& settings);

  // ---- control ----
  void startMonitoring();
  void stopMonitoring();
  bool isRunning() const { return running_; }

  // ---- layouts ----
  static QStringList presetNames();
  QStringList userLayoutNames() const;
  bool applyLayout(const QString& name);              // preset or user layout
  bool saveUserLayout(const QString& name);           // QSettings
  bool deleteUserLayout(const QString& name);
  bool loadLayoutFile(const QString& path, QString* error = nullptr);
  bool saveLayoutFile(const QString& path, QString* error = nullptr) const;
  QString currentLayoutName() const;

  // ---- wall mode / solo / audio ----
  void setWallMode(bool on);
  bool isWallMode() const { return wallWindow_ != nullptr; }
  void soloTile(int tileId);     // toggles
  void listenTile(int tileId);   // audio monitoring of a tile (-1 = off)

 signals:
  // The analysis layer connects here (next phase): one entry per distinct source of the current layout.
  void startRequested(const QStringList& sources);
  void stopRequested();
  void listenRequested(const QString& channelId);  // audio output of this channel ("" = mute)
  void detectionSettingsChanged();

 private:
  void buildUi();
  void refreshPresetCombo();
  void onSelectionChanged(int tileId);
  void refreshDetectionPanel();
  void showContextMenu(int tileId, const QPoint& globalPos);
  void onAlarm(const QString& channelId, mosaic::AlarmType alarm, bool raised);
  void simulateTick();
  void updateInfo();
  void promptAddInput(int tileId);

  mosaic::MosaicModel* model_ = nullptr;
  mosaic::MosaicRuntime* runtime_ = nullptr;
  bool demoPopulated_ = false;
  mosaic::MosaicWall* wall_ = nullptr;
  mosaic::MosaicSidePanel* side_ = nullptr;
  mosaic::MosaicDemo* demo_ = nullptr;
  mosaic::DetectionSettings global_;
  QSplitter* splitter_ = nullptr;
  QToolBar* toolbar_ = nullptr;
  QComboBox* presetCombo_ = nullptr;
  QLabel* info_ = nullptr;
  QWidget* wallWindow_ = nullptr;
  QTimer* simTimer_ = nullptr;
  int simFrame_ = 0;
  bool running_ = false;
  bool simulating_ = false;
  QString layoutName_;

  QAction* startAction_ = nullptr;
  QAction* stopAction_ = nullptr;
  QAction* editAction_ = nullptr;
  QAction* addAction_ = nullptr;
  QAction* removeAction_ = nullptr;
  QAction* wallModeAction_ = nullptr;
  QAction* blinkAction_ = nullptr;
  QAction* sidePanelAction_ = nullptr;
  QAction* loadAction_ = nullptr;
  QAction* saveFileAction_ = nullptr;
  QAction* savePresetAction_ = nullptr;
  QAction* deletePresetAction_ = nullptr;
  QAction* addInputAction_ = nullptr;
  QAction* addFileAction_ = nullptr;
  QAction* removeInputAction_ = nullptr;
};

}  // namespace mats::gui
