#include "app/ModuleWidget.h"

#include <QAction>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLabel>
#include <QUrl>

#include "app/Icons.h"
#include "mats/core/Time.h"

namespace mats::gui {

ModuleWidget::ModuleWidget(QWidget* parent) : QWidget(parent), bridge_(new QtEventBridge(this)) {
  connect(bridge_, &QtEventBridge::eventReceived, this, &ModuleWidget::eventEmitted);
}

ModuleWidget::~ModuleWidget() = default;

QIcon ModuleWidget::icon() const { return Icons::icon(moduleId()); }

QString ModuleWidget::description() const { return QString(); }

bool ModuleWidget::openSource(const QString& pathOrUrl, QString* error) {
  const QString trimmed = pathOrUrl.trimmed();
  if (trimmed.isEmpty()) {
    if (error) *error = tr("Empty source");
    return false;
  }
  const QUrl url(trimmed);
  const bool isUrl = url.isValid() && !url.scheme().isEmpty() && url.scheme().size() > 1 &&
                     url.scheme() != QLatin1String("file");
  if (!isUrl) {
    const QString path = url.scheme() == QLatin1String("file") ? url.toLocalFile() : trimmed;
    if (!QFileInfo::exists(path)) {
      if (error) *error = tr("File not found: %1").arg(path);
      return false;
    }
    setSourceInternal(QFileInfo(path).absoluteFilePath());
  } else {
    setSourceInternal(trimmed);
  }
  bridge_->setDefaultSource(source_);
  Q_EMIT statusMessage(tr("%1: opened %2").arg(title(), source_));
  return true;
}

void ModuleWidget::closeSource() {
  if (source_.isEmpty()) return;
  setSourceInternal(QString());
  Q_EMIT bitrateChanged(0.0);
  Q_EMIT streamTimeChanged(-1.0);
  Q_EMIT statusMessage(tr("%1: source closed").arg(title()));
}

bool ModuleWidget::acceptsSource(const QString& pathOrUrl) const {
  Q_UNUSED(pathOrUrl);
  return true;
}

QList<QAction*> ModuleWidget::toolbarActions() const { return {}; }

QString ModuleWidget::reportFileFilter() const { return tr("JSON report (*.json)"); }

bool ModuleWidget::exportReport(const QString& path, QString* error) {
  QJsonObject root;
  root.insert(QStringLiteral("module"), moduleId());
  root.insert(QStringLiteral("title"), title());
  root.insert(QStringLiteral("source"), source_);
  root.insert(QStringLiteral("generated"), QString::fromStdString(mats::formatIso8601(mats::nowWallNs())));
  root.insert(QStringLiteral("state"), saveState());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = tr("Cannot write %1: %2").arg(path, f.errorString());
    return false;
  }
  f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
  return true;
}

QJsonObject ModuleWidget::saveState() const { return QJsonObject(); }

void ModuleWidget::restoreState(const QJsonObject& state) { Q_UNUSED(state); }

void ModuleWidget::selfTest() {}

void ModuleWidget::activated() { active_ = true; }

void ModuleWidget::deactivated() { active_ = false; }

bool ModuleWidget::handleFullScreenRequest() { return false; }

mats::EventSink* ModuleWidget::eventSink() const { return bridge_; }

void ModuleWidget::setSourceInternal(const QString& source) {
  if (source_ == source) return;
  source_ = source;
  Q_EMIT sourceChanged(source_);
}

void ModuleWidget::emitEvent(mats::Severity sev, const QString& category, const QString& code,
                             const QString& message, int pid, int serviceId) {
  mats::Event e;
  e.wallTimeNs = mats::nowWallNs();
  e.source = source_.isEmpty() ? moduleId().toStdString() : source_.toStdString();
  e.category = category.toStdString();
  e.code = code.toStdString();
  e.severity = sev;
  e.pid = pid;
  e.serviceId = serviceId;
  e.message = message.toStdString();
  Q_EMIT eventEmitted(e);
}

QAction* ModuleWidget::makeAction(const QString& iconName, const QString& text, const QString& tooltip) {
  auto* a = new QAction(Icons::icon(iconName), text, this);
  a->setToolTip(tooltip.isEmpty() ? text : tooltip);
  a->setProperty("iconName", iconName);
  return a;
}

QWidget* ModuleWidget::placeholderNote(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setObjectName(QStringLiteral("placeholderNote"));
  l->setWordWrap(true);
  return l;
}

QWidget* ModuleWidget::sectionTitle(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setObjectName(QStringLiteral("sectionTitle"));
  return l;
}

}  // namespace mats::gui
