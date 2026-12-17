#include "engine/ChannelHub.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QUrl>

#if defined(MATS_GUI_HAVE_MEDIA)
#include "mats/media/FfmpegLog.h"
#endif

namespace mats::gui::engine {

ChannelHub& ChannelHub::instance() {
  static ChannelHub* hub = nullptr;
  if (!hub) {
    hub = new ChannelHub(QCoreApplication::instance());
    if (QCoreApplication::instance())
      QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, hub, &ChannelHub::shutdown);
  }
  return *hub;
}

ChannelHub::ChannelHub(QObject* parent) : QObject(parent) {
  registerMetaTypes();
#if defined(MATS_GUI_HAVE_MEDIA)
  // Decoders joining a live stream mid-GOP log "non-existing PPS" etc.: route av_log to the mats log (Log dock)
  // instead of stderr. Decode errors are counted per service anyway.
  mats::media::installFfmpegLogRouting(mats::LogLevel::Error);
#endif
}

ChannelHub::~ChannelHub() { shutdown(); }

QString ChannelHub::normalize(const QString& url) {
  QString u = url.trimmed();
  const QString scheme = QUrl(u).scheme().toLower();
  if (scheme == QLatin1String("file")) u = QUrl(u).toLocalFile();
  if (scheme.isEmpty() || scheme == QLatin1String("file") || scheme.size() == 1) u = QDir::cleanPath(QFileInfo(u).absoluteFilePath());
  return u;
}

ChannelProcessor* ChannelHub::acquire(const QString& url, QObject* owner) {
  const QString key = normalize(url);
  if (key.isEmpty()) return nullptr;
  Entry& e = entries_[key];
  const bool created = e.processor == nullptr;
  if (created) {
    e.processor = new ChannelProcessor(key, this);
    e.processor->start();
  }
  if (!e.owners.contains(owner)) {
    e.owners.insert(owner);
    connect(owner, &QObject::destroyed, this, [this, owner]() { releaseAll(owner); }, Qt::UniqueConnection);
  }
  if (created) Q_EMIT processorCreated(key);
  return e.processor;
}

void ChannelHub::release(const QString& url, QObject* owner) {
  const QString key = normalize(url);
  auto it = entries_.find(key);
  if (it == entries_.end()) return;
  // The owner may be in its destructor: no further signal may reach it (stop() below still emits stateChanged).
  QObject::disconnect(it->processor, nullptr, owner, nullptr);
  it->processor->removeOwner(ownerId(owner));
  it->owners.remove(owner);
  if (!it->owners.isEmpty()) return;
  ChannelProcessor* p = it->processor;
  entries_.erase(it);
  p->stop();
  p->deleteLater();
  Q_EMIT processorRemoved(key);
}

void ChannelHub::releaseAll(QObject* owner) {
  const QStringList keys = entries_.keys();
  for (const QString& k : keys)
    if (entries_.value(k).owners.contains(owner)) release(k, owner);
}

ChannelProcessor* ChannelHub::find(const QString& url) const {
  auto it = entries_.constFind(normalize(url));
  return it == entries_.constEnd() ? nullptr : it->processor;
}

QStringList ChannelHub::urls() const { return entries_.keys(); }

void ChannelHub::shutdown() {
  for (auto it = entries_.begin(); it != entries_.end(); ++it) {
    it->processor->stop();
    delete it->processor;
  }
  entries_.clear();
}

}  // namespace mats::gui::engine
