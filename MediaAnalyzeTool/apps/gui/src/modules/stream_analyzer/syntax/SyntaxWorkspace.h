// "Syntax" workspace of the Stream Analyzer: a second dock arrangement on the same inner QMainWindow.
//
//   left           Explorer (TS / PSI / programs / ES with TS-PES-ES layer checkboxes)
//   centre         syntax list (StreamIndex, virtual)
//   right          Property (field tree of the selected item) over TR 101 290 (check tree + occurrence list)
//   bottom left    tabs: Hex Viewer | Messages | Graphics | Comments | EPG
//   bottom right   Time Dynamics
//
// The workspace attaches to StreamAnalyzerController::analyzer() / index() when an analysis starts and refreshes on
// the controller's updateApplied() signal (throttled).
#pragma once
#include <QList>
#include <QObject>
#include <QString>
#include <memory>

class QDockWidget;
class QMainWindow;
class QWidget;

namespace mats {
namespace ts {
class TsAnalyzer;
class StreamIndex;
class FileByteSource;
struct IndexItem;
}  // namespace ts
}  // namespace mats

namespace mats::gui {
class EventLogWidget;
}

namespace mats::gui::sa {

class AnalyzerModel;
class StreamAnalyzerController;
class SyntaxView;
class ExplorerPanel;
class PropertyPanel;
class Tr101290Panel;
class SyntaxHexPanel;
class SyntaxEpgPanel;
class CommentsPanel;
class GraphicsPanel;
class TimeDynamicsPanel;

class SyntaxWorkspace : public QObject {
  Q_OBJECT
 public:
  SyntaxWorkspace(QMainWindow* window, AnalyzerModel* model, StreamAnalyzerController* controller, QObject* parent = nullptr);
  ~SyntaxWorkspace() override;

  QWidget* centralPage() const;
  QList<QDockWidget*> docks() const { return docks_; }
  // Arranges the syntax docks (all docks must have been removed by the caller); returns the visible ones.
  QList<QDockWidget*> arrange();
  // Takes the analyzer / index of the controller (call after start()); `source` keys the comments.
  void attach(const QString& source);
  void detach();
  void refresh(bool force = false);
  bool jumpToOffset(qint64 offset);
  void selfTest();

  SyntaxView* view() const { return view_; }
  Tr101290Panel* tr101290() const { return tr290_; }
  GraphicsPanel* graphics() const { return graphics_; }
  TimeDynamicsPanel* timeDynamics() const { return dynamics_; }
  ExplorerPanel* explorer() const { return explorer_; }

 signals:
  void statusMessage(const QString& text);

 private:
  QDockWidget* makeDock(const char* objectName, const QString& title, QWidget* w);
  void showItem(const mats::ts::IndexItem& item, const QString& description);

  QMainWindow* window_;
  AnalyzerModel* model_;
  StreamAnalyzerController* controller_;
  std::shared_ptr<mats::ts::TsAnalyzer> analyzer_;
  std::shared_ptr<mats::ts::StreamIndex> index_;
  std::unique_ptr<mats::ts::FileByteSource> bytes_;
  QList<QDockWidget*> docks_;
  SyntaxView* view_ = nullptr;
  ExplorerPanel* explorer_ = nullptr;
  PropertyPanel* property_ = nullptr;
  Tr101290Panel* tr290_ = nullptr;
  SyntaxHexPanel* hex_ = nullptr;
  EventLogWidget* messages_ = nullptr;
  GraphicsPanel* graphics_ = nullptr;
  CommentsPanel* comments_ = nullptr;
  SyntaxEpgPanel* epg_ = nullptr;
  TimeDynamicsPanel* dynamics_ = nullptr;
  QDockWidget *dExplorer_ = nullptr, *dProperty_ = nullptr, *dTr290_ = nullptr, *dHex_ = nullptr, *dMessages_ = nullptr, *dGraphics_ = nullptr,
              *dComments_ = nullptr, *dEpg_ = nullptr, *dDynamics_ = nullptr;
  qint64 lastRefreshMs_ = 0;
  qint64 lastSeriesRefreshMs_ = 0;
  bool graphicsSeeded_ = false;
};

}  // namespace mats::gui::sa
