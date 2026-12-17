// ChannelHub: process-wide registry of ChannelProcessors keyed by input URL, so the Mosaic, the DVB Monitor and the
// Live Monitor share ONE reader/analyzer per input (a UDP port can only be received once; decoding twice would double
// the CPU load). Modules acquire a processor as an "owner"; the processor stops when its last owner releases it.
// GUI thread only.
#pragma once
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

#include "engine/ChannelProcessor.h"

namespace mats::gui::engine {

class ChannelHub : public QObject {
  Q_OBJECT
 public:
  static ChannelHub& instance();

  // Returns the (started) processor for `url`, creating it on first use. `owner` is released automatically when it is
  // destroyed.
  ChannelProcessor* acquire(const QString& url, QObject* owner);
  void release(const QString& url, QObject* owner);
  void releaseAll(QObject* owner);
  ChannelProcessor* find(const QString& url) const;
  QStringList urls() const;
  static ChannelProcessor::OwnerId ownerId(const QObject* owner) { return reinterpret_cast<ChannelProcessor::OwnerId>(owner); }
  // Normalised key: trims, makes local files absolute.
  static QString normalize(const QString& url);

  void shutdown();  // stops everything (application exit)

 signals:
  void processorCreated(const QString& url);
  void processorRemoved(const QString& url);

 private:
  explicit ChannelHub(QObject* parent = nullptr);
  ~ChannelHub() override;
  struct Entry {
    ChannelProcessor* processor = nullptr;
    QSet<const QObject*> owners;
  };
  QHash<QString, Entry> entries_;
};

}  // namespace mats::gui::engine
