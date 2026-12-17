// Marshals mats::Event objects produced on any thread (analysers, network readers, monitoring engine)
// to the GUI thread as a Qt signal. Usage: give the bridge (an EventSink*) to a library component; connect
// eventReceived() to EventLogWidget::addEvent / ModuleWidget::eventEmitted.
#pragma once
#include <QObject>
#include <QMetaType>
#include <atomic>

#include "mats/core/Event.h"

Q_DECLARE_METATYPE(mats::Event)
Q_DECLARE_METATYPE(mats::Json)
Q_DECLARE_METATYPE(mats::Severity)

namespace mats::gui {

class QtEventBridge : public QObject, public mats::EventSink {
  Q_OBJECT
 public:
  explicit QtEventBridge(QObject* parent = nullptr);
  ~QtEventBridge() override;

  // mats::EventSink - thread-safe, never blocks the caller (queued to the bridge's thread).
  void onEvent(const mats::Event& e) override;

  // Number of events forwarded so far (all severities).
  qint64 forwardedCount() const { return forwarded_.load(); }
  // Optional source name override applied when the incoming event has an empty source.
  void setDefaultSource(const QString& source);

  // Registers the mats metatypes with Qt's meta-object system. Called once by Application; safe to repeat.
  static void registerMetaTypes();

 signals:
  void eventReceived(const mats::Event& event);

 private:
  std::atomic<qint64> forwarded_{0};
  std::string defaultSource_;
};

}  // namespace mats::gui
