#include "app/QtEventBridge.h"

#include <QCoreApplication>
#include <QThread>

namespace mats::gui {

QtEventBridge::QtEventBridge(QObject* parent) : QObject(parent) { registerMetaTypes(); }

QtEventBridge::~QtEventBridge() = default;

void QtEventBridge::registerMetaTypes() {
  static bool done = false;
  if (done) return;
  done = true;
  qRegisterMetaType<mats::Event>("mats::Event");
  qRegisterMetaType<mats::Json>("mats::Json");
  qRegisterMetaType<mats::Severity>("mats::Severity");
}

void QtEventBridge::setDefaultSource(const QString& source) { defaultSource_ = source.toStdString(); }

void QtEventBridge::onEvent(const mats::Event& e) {
  mats::Event copy = e;
  if (copy.source.empty() && !defaultSource_.empty()) copy.source = defaultSource_;
  ++forwarded_;
  // Always queue, even from the GUI thread: this keeps re-entrancy out of the analysers' call stacks.
  QMetaObject::invokeMethod(
      this, [this, copy]() { Q_EMIT eventReceived(copy); }, Qt::QueuedConnection);
}

}  // namespace mats::gui
