// StreamEye: dockable codec analysis workspace for video elementary streams (H.264, HEVC, VVC, MPEG-2, AV1, VP9 ...,
// raw or inside MP4 / MKV / TS containers).
//
// An inner QMainWindow hosts dockable panels around the central picture view:
//   top     BarChart / Thumbnails / AreaChart
//   left    Stream / Picture / Pixels / Headers / Statistics / Overlay, Stream Viewer
//   right   Block Presenter, Block Info
//   bottom  HEX Viewer / DPB / Message / Buffer / Comments
// plus a toolbar (open, navigation + play, order, zoom, overlay toggles, stream selector, search, layouts) and a status
// strip (Strm / Disp / Type / Size / Offset, progress). Built-in and user layouts are QMainWindow::saveState blobs.
//
// Model seam: every panel reads se::StreamEyeModel (model/StreamEyeModel.h). se::StreamEyeController fills it from
// mats_codec / mats_media in a worker thread; without a file the model holds se::DemoData (synthetic HEVC 4K stream).
// Per picture comments are stored next to the analysed file in "<file>.mats-comments.json".
#pragma once
#include <QHash>
#include <QStringList>

#include "app/ModuleWidget.h"

class QComboBox;
class QDockWidget;
class QLineEdit;
class QMainWindow;
class QTimer;
class QToolBar;

namespace mats::gui {

namespace se {
class StreamEyeModel;
class StreamEyeController;
class BarChartView;
class ThumbnailsView;
class AreaChartPanel;
class StreamInfoPanel;
class PictureInfoPanel;
class PixelsPanel;
class HeadersPanel;
class StatisticsPanel;
class OverlayPanel;
class PictureView;
class BlockPresenter;
class BlockInfoPanel;
class StreamViewerPanel;
class HexPanel;
class DpbPanel;
class MessagePanel;
class BufferPanel;
class CommentsPanel;
class SeStatusStrip;
}  // namespace se

class StreamEyeModule : public ModuleWidget {
  Q_OBJECT
 public:
  explicit StreamEyeModule(QWidget* parent = nullptr);
  ~StreamEyeModule() override;

  QString moduleId() const override { return QStringLiteral("streameye"); }
  QString title() const override { return tr("StreamEye"); }
  QString description() const override;
  bool openSource(const QString& pathOrUrl, QString* error = nullptr) override;
  void closeSource() override;
  bool acceptsSource(const QString& pathOrUrl) const override;
  QList<QAction*> toolbarActions() const override;
  QJsonObject saveState() const override;
  void restoreState(const QJsonObject& state) override;
  QString reportFileFilter() const override;
  bool exportReport(const QString& path, QString* error = nullptr) override;
  void selfTest() override;
  void activated() override;
  void deactivated() override;

  // ---- model seam ----
  se::StreamEyeModel* model() const { return model_; }
  se::StreamEyeController* controller() const { return controller_; }
  // Shows the synthetic demo stream (no file).
  void loadDemo();

  // ---- navigation ----
  void goFirst();
  void goPrevious();
  void goNext();
  void goLast();
  void setPlaying(bool playing);
  bool search(const QString& text);

  // ---- workspace ----
  QMainWindow* workspace() const { return workspace_; }
  QList<QDockWidget*> docks() const { return docks_; }
  QDockWidget* dock(const QString& objectName) const { return dockByName_.value(objectName); }
  static QStringList builtinLayouts();
  QStringList userLayouts() const;
  bool applyLayout(const QString& name);
  bool saveLayout(const QString& name);
  bool deleteLayout(const QString& name);
  QString currentLayout() const { return currentLayout_; }
  static QString sidecarPath(const QString& source);

 private:
  void buildWorkspace();
  void buildToolBar();
  QDockWidget* addDock(const QString& objectName, const QString& title, QWidget* w);
  void applyBuiltinLayout(const QString& name);
  void refreshLayoutCombo();
  void syncOverlayActions();
  void refreshStreams();
  void loadComments();
  void saveComments();
  void stepBy(int delta);

  se::StreamEyeModel* model_ = nullptr;
  se::StreamEyeController* controller_ = nullptr;
  QMainWindow* workspace_ = nullptr;
  QToolBar* toolbar_ = nullptr;
  QList<QDockWidget*> docks_;
  QHash<QString, QDockWidget*> dockByName_;

  se::BarChartView* barChart_ = nullptr;
  se::ThumbnailsView* thumbnails_ = nullptr;
  se::AreaChartPanel* areaChart_ = nullptr;
  se::StreamInfoPanel* streamPanel_ = nullptr;
  se::PictureInfoPanel* picturePanel_ = nullptr;
  se::PixelsPanel* pixelsPanel_ = nullptr;
  se::HeadersPanel* headersPanel_ = nullptr;
  se::StatisticsPanel* statisticsPanel_ = nullptr;
  se::OverlayPanel* overlayPanel_ = nullptr;
  se::PictureView* pictureView_ = nullptr;
  se::BlockPresenter* blockPresenter_ = nullptr;
  se::BlockInfoPanel* blockInfo_ = nullptr;
  se::StreamViewerPanel* streamViewer_ = nullptr;
  se::HexPanel* hexPanel_ = nullptr;
  se::DpbPanel* dpbPanel_ = nullptr;
  se::MessagePanel* messagePanel_ = nullptr;
  se::BufferPanel* bufferPanel_ = nullptr;
  se::CommentsPanel* commentsPanel_ = nullptr;
  se::SeStatusStrip* statusStrip_ = nullptr;

  QAction* openAction_ = nullptr;
  QAction* firstAction_ = nullptr;
  QAction* prevAction_ = nullptr;
  QAction* playAction_ = nullptr;
  QAction* nextAction_ = nullptr;
  QAction* lastAction_ = nullptr;
  QHash<QString, QAction*> overlayActions_;
  QComboBox* orderCombo_ = nullptr;
  QComboBox* zoomCombo_ = nullptr;
  QComboBox* streamCombo_ = nullptr;
  QLineEdit* searchEdit_ = nullptr;
  QComboBox* layoutCombo_ = nullptr;
  QAction* saveLayoutAction_ = nullptr;
  QAction* deleteLayoutAction_ = nullptr;
  QTimer* playTimer_ = nullptr;
  QString currentLayout_;
  bool loadingComments_ = false;
  bool layoutPending_ = true;
  bool syncing_ = false;
};

}  // namespace mats::gui
