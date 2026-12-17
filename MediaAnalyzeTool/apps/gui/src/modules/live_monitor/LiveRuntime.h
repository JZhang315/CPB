// Real inputs for the Live Monitor: one engine::ChannelProcessor per URL (shared through ChannelHub with the Mosaic and
// the DVB Monitor). QoS comes from InputSource::qosSnapshot() (RTP RFC 3550 jitter/loss, MDI DF:MLR, IAT, SRT
// statistics), the protocol tree is the source description + InputStats + QoS JSON, the thumbnail is the first service
// decoded in KeyFrames mode. QoE: state, startup time (start -> first picture), stalls (receiving -> no data
// transitions) and rebuffering ratio are measured; a MOS estimate is NOT computed (shown as "-").
#pragma once
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QStringList>

#include "engine/EngineTypes.h"

namespace mats::gui {

class LiveMonitorModule;

class LiveRuntime : public QObject {
  Q_OBJECT
 public:
  explicit LiveRuntime(LiveMonitorModule* module);
  ~LiveRuntime() override;

  void sync(const QStringList& urls);  // attach new URLs, release removed ones
  void stop();
  bool isRunning() const { return !inputs_.isEmpty(); }

 private:
  struct Input {
    QString url;
    QElapsedTimer started;
    qint64 startupMs = -1;
    int stalls = 0;
    bool receiving = false;
    double noDataSec = 0;
    double lastQosSec = -1;
    int firstService = -1;
  };
  int indexOf(const QString& url) const;
  void onQos(const QString& url, const engine::QosInfo& q);
  void onServices(const QString& url, const QVector<engine::ServiceDesc>& services);

  LiveMonitorModule* module_;
  QHash<QString, Input> inputs_;  // normalised url
};

}  // namespace mats::gui
