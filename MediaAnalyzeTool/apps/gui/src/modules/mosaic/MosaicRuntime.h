// Real analysis behind the mosaic wall: one engine::ChannelProcessor per input URL (shared through ChannelHub), one
// mosaic channel per service ("<url>#<service id>"), pictures / audio levels / EIT / flags / ETR 290 / alarms written
// into MosaicModel. Decode policy (CPU budget):
//   - services on a video tile: Reduced (B pictures skipped, no loop filter, ~8-12 fps, 480x270 pictures);
//   - more than kEconomyTiles decoded video services: non-solo tiles fall back to KeyFrames (I pictures only);
//   - soloed tile: Full decoding at up to 1280x720;
//   - radio services in a radio list tile: audio only; services that are not on the wall: PSI/SI, ETR 290, QoS only.
// Audio is monitored with meters only: the GUI is built without QtMultimedia, so "Listen" cannot play sound.
#pragma once
#include <QHash>
#include <QObject>
#include <QStringList>

#include "engine/EngineTypes.h"
#include "modules/mosaic/model/MosaicModel.h"

namespace mats::gui {
class MosaicModule;
}

namespace mats::gui::engine {
class ChannelProcessor;
}

namespace mats::gui::mosaic {

class MosaicRuntime : public QObject {
  Q_OBJECT
 public:
  static constexpr int kEconomyTiles = 16;  // ~0.2 core per 1080p H.264 tile in Reduced mode (see docs/FEATURES.md)

  MosaicRuntime(MosaicModule* module, MosaicModel* model);
  ~MosaicRuntime() override;

  // Inputs (URLs or file paths). Channels appear once PAT/PMT/SDT have been received.
  QString addInput(const QString& url);  // returns the normalised URL
  void removeInput(const QString& url);
  QStringList inputs() const { return inputs_; }
  bool hasInputs() const { return !inputs_.isEmpty(); }
  static QString channelId(const QString& url, int serviceId);
  static bool parseChannelId(const QString& id, QString* url, int* serviceId);
  // Placeholder channel for a tile assignment "url + service id" before the service has been seen.
  QString ensureChannel(const QString& url, int serviceId);

  void start();
  void stop();
  bool isRunning() const { return running_; }

  // Re-evaluates decode modes / picture sizes / detection thresholds (layout, solo or detection changes).
  void applyRequirements();
  // Totals for the status line.
  int decodedVideoServices() const { return decodedVideo_; }

 signals:
  void inputsChanged();
  void statusMessage(const QString& message);

 private:
  void attach(const QString& url);
  void onServices(const QString& url, const QVector<engine::ServiceDesc>& services);
  void onStatus(const QString& url, const QVector<engine::ServiceStatus>& status);
  void onAlarm(const QString& url, int serviceId, const QString& code, bool active);
  void onEtr(const QString& url, const QVector<engine::EtrCheck>& checks);
  void autoAssign(const QStringList& newChannels);
  engine::DetectionConfig detectionFor(const QString& channelId) const;
  QString inputLabel(const QString& url) const;

  MosaicModule* module_;
  MosaicModel* model_;
  QStringList inputs_;
  QHash<QString, engine::ChannelProcessor*> processors_;
  bool running_ = false;
  int decodedVideo_ = 0;
};

}  // namespace mats::gui::mosaic
