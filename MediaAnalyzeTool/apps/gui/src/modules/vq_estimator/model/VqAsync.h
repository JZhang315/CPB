// Small QtConcurrent helper used by the VQ Estimator, YUV Viewer and Stream Compare modules: runs a callable on the
// global thread pool and delivers its result on the owner's (GUI) thread. Owners call waitAll() in their
// destructor so no job outlives the data it references.
#pragma once
#include <QFutureWatcher>
#include <QList>
#include <QObject>
#include <QtConcurrent>
#include <utility>

namespace mats::gui::vq {

class AsyncTracker {
 public:
  explicit AsyncTracker(QObject* owner) : owner_(owner) {}
  AsyncTracker(const AsyncTracker&) = delete;
  AsyncTracker& operator=(const AsyncTracker&) = delete;

  template <typename T, typename Fn, typename Done>
  void run(Fn fn, Done done) {
    auto* w = new QFutureWatcher<T>(owner_);
    watchers_.append(w);
    QObject::connect(w, &QFutureWatcherBase::finished, owner_, [this, w, done]() {
      watchers_.removeOne(w);
      done(w->result());
      w->deleteLater();
    });
    w->setFuture(QtConcurrent::run(std::move(fn)));
  }

  void waitAll() {
    const QList<QFutureWatcherBase*> copy = watchers_;
    for (QFutureWatcherBase* w : copy) w->waitForFinished();
  }
  int pending() const { return int(watchers_.size()); }

 private:
  QObject* owner_;
  QList<QFutureWatcherBase*> watchers_;
};

}  // namespace mats::gui::vq
