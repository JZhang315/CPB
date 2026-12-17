// Real monitoring behind the DVB Monitor module: mats::monitor::MonitorEngine (alarm rules, SNMP traps, heartbeats)
// and mats::monitor::WebDashboard (HTTP UI on port 1570) run inside the GUI; every input is an engine::ChannelProcessor
// shared through ChannelHub (KeyFrames decoding of all services: thumbnails + no-reference VQ, loudness per audio PID).
// Processor events (TS analyzer / ETR 290, input QoS, black/freeze/silence/aspect detectors, VQ threshold events)
// feed the engine; engine alarms come back into MonitorModel's alarm log.
#pragma once
#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QStringList>
#include <memory>

#include "engine/EngineTypes.h"
#include "modules/monitor/pages/MonitorPages.h"

namespace mats::monitor {
class MonitorEngine;
class WebDashboard;
}  // namespace mats::monitor

namespace mats::gui::monitor {

class MonitorModel;

class MonitorRuntime : public QObject {
  Q_OBJECT
 public:
  explicit MonitorRuntime(MonitorModel* model, QObject* parent = nullptr);
  ~MonitorRuntime() override;

  static bool available();  // built with mats_monitor + engine libraries

  // Starts the engine, the web dashboard (if enabled) and one processor per input of the model.
  bool start(const MonitorSettings& settings, QString* error = nullptr);
  void stop();
  bool isRunning() const { return running_; }
  void applySettings(const MonitorSettings& settings);  // live: SNMP targets, thresholds, web dashboard on/off/port
  void inputAdded(const QString& inputId);              // model input added while running
  void inputRemoved(const QString& inputId);
  bool sendTestTrap(const MonitorSettings& settings, QString* result);
  bool webRunning() const;
  quint16 webPort() const;

 signals:
  void statusMessage(const QString& message);

 private:
  struct Input;
  void attach(const QString& inputId);
  void onServices(const QString& inputId, const QVector<engine::ServiceDesc>& services);
  void onStatus(const QString& inputId, const QVector<engine::ServiceStatus>& status);
  void onVq(const QString& inputId, const engine::VqInfo& vq);
  void onLoudness(const QString& inputId, const engine::LoudnessInfo& l);
  void onEtr(const QString& inputId, const QVector<engine::EtrCheck>& checks);
  void onQos(const QString& inputId, const engine::QosInfo& q);
  void onPicture(const QString& inputId, int serviceId, const QImage& image);
  void onEngineAlarm(qint64 engineId, const QString& code, const QString& source, int severity, int change, const QString& message, int pid,
                     int serviceId, qint64 whenMs);
  void refreshStates();
  void configureEngine();
  void applyWeb();
  QString inputIdForSource(const QString& source) const;

  MonitorModel* model_;
  MonitorSettings settings_;
  // shared_ptr: the deleter is bound at construction, so builds without mats_monitor never need the complete types
  std::shared_ptr<mats::monitor::MonitorEngine> engine_;
  std::shared_ptr<mats::monitor::WebDashboard> web_;
  int alarmListener_ = 0;
  QHash<QString, std::shared_ptr<Input>> inputs_;  // input id
  QHash<qint64, qint64> engineToModel_;           // engine alarm id -> model alarm id
  QHash<qint64, qint64> modelToEngine_;
  bool running_ = false;
  qint64 startedMs_ = 0;
};

}  // namespace mats::gui::monitor
