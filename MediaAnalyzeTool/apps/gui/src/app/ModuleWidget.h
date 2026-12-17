// Base class of every analysis module hosted in the MainWindow's central QStackedWidget.
//
// Modules are plain QWidgets with a stable id (see ModuleRegistry for the list), a title/icon for the sidebar,
// optional toolbar actions merged into the main toolbar while active, and a small set of signals that the
// MainWindow routes to the Events dock, the Properties dock and the status bar.
//
// Next phase: each module owns its analysis objects (mats_ts / mats_media / ...) and hands them
// eventSink() (a QtEventBridge) so library events reach the GUI thread automatically.
#pragma once
#include <QIcon>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QWidget>

#include "app/QtEventBridge.h"
#include "mats/core/Event.h"
#include "mats/core/Json.h"

class QAction;

namespace mats::gui {

class ModuleWidget : public QWidget {
  Q_OBJECT
 public:
  explicit ModuleWidget(QWidget* parent = nullptr);
  ~ModuleWidget() override;

  // Identity ---------------------------------------------------------------------------------
  virtual QString moduleId() const = 0;         // e.g. "stream_analyzer"
  virtual QString title() const = 0;            // e.g. "Stream Analyzer"
  virtual QIcon icon() const;                   // default: Icons::icon(moduleId())
  virtual QString description() const;          // one line for the About / module overview

  // Sources ----------------------------------------------------------------------------------
  // Opens a file path or URL. Returns false and fills *error on failure. Default stores the source and
  // emits sourceChanged(); subclasses call the base implementation first.
  virtual bool openSource(const QString& pathOrUrl, QString* error = nullptr);
  virtual void closeSource();
  // Whether the module makes sense for this source (used to pick a module for --open / drag&drop).
  virtual bool acceptsSource(const QString& pathOrUrl) const;
  QString currentSource() const { return source_; }
  bool hasSource() const { return !source_.isEmpty(); }

  // Integration with the main window ---------------------------------------------------------
  // Actions appended to the main toolbar while this module is active (owned by the module).
  virtual QList<QAction*> toolbarActions() const;
  // Writes a report for the current analysis; the default writes {"module":id,"state":saveState()} as JSON.
  // Suggested filters are returned by reportFileFilter() (e.g. "JSON report (*.json);;HTML (*.html)").
  virtual bool exportReport(const QString& path, QString* error = nullptr);
  virtual QString reportFileFilter() const;
  // Module state persisted in QSettings between runs (layout choices, last options...).
  virtual QJsonObject saveState() const;
  virtual void restoreState(const QJsonObject& state);
  // Fills the module with deterministic dummy data; used by --selftest and as a demo.
  virtual void selfTest();
  // Called by MainWindow when the module becomes (in)active in the stacked widget.
  virtual void activated();
  virtual void deactivated();
  // View > Full Screen (F11) is offered to the active module first (e.g. the mosaic wall mode). Return true if handled.
  virtual bool handleFullScreenRequest();
  bool isActive() const { return active_; }

  // Event plumbing ---------------------------------------------------------------------------
  // Thread-safe sink to hand to library components; events are re-emitted as eventEmitted() on the GUI thread.
  mats::EventSink* eventSink() const;
  QtEventBridge* eventBridge() const { return bridge_; }

 signals:
  void statusMessage(const QString& message);             // transient status bar text
  void sourceChanged(const QString& pathOrUrl);          // "" when closed
  void selectionJson(const mats::Json& json);             // shown in the Properties dock
  void eventEmitted(const mats::Event& event);            // shown in the Events dock
  void bitrateChanged(double bitsPerSecond);              // status bar bitrate (<= 0 clears)
  void streamTimeChanged(double seconds);                 // status bar stream time (< 0 clears)
  void toolbarActionsChanged();                           // ask MainWindow to rebuild the toolbar
  void busyChanged(bool busy);                            // long running operation in progress
  // Ask the main window to open `source` in another module (e.g. mosaic tile -> "Open in Stream Analyzer").
  void openSourceRequested(const QString& moduleId, const QString& source);

 protected:
  // Helpers for subclasses
  void setSourceInternal(const QString& source);          // updates source_ + emits sourceChanged
  void emitEvent(mats::Severity sev, const QString& category, const QString& code, const QString& message,
                 int pid = -1, int serviceId = -1);
  void showSelection(const mats::Json& json) { Q_EMIT selectionJson(json); }
  // Creates a QAction owned by this module with a themed icon.
  QAction* makeAction(const QString& iconName, const QString& text, const QString& tooltip = QString());
  // Convenience: a QLabel styled as placeholder note ("real data arrives from mats_xxx").
  static QWidget* placeholderNote(const QString& text, QWidget* parent = nullptr);
  static QWidget* sectionTitle(const QString& text, QWidget* parent = nullptr);

 private:
  QString source_;
  bool active_ = false;
  QtEventBridge* bridge_ = nullptr;
};

}  // namespace mats::gui
