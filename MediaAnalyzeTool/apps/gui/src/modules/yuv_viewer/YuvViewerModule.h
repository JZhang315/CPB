// YUV Viewer: raw YUV / Y4M playback and inspection.
//
// Workspace (inner QMainWindow):
//   * Navigation dock: virtualised thumbnail strip (lazy, worker threads), current frame highlighted
//   * Zoom dock: grid of Y/U/V sample values around the mouse or a locked position, tinted with the pixel colour,
//     row/column numbers, hex/dec, chroma shown once per subsampled block
//   * central tabs A / B / Diff (synchronised zoom / pan), diff mode none / absolute / signed / heatmap
//   * toolbar: zoom x0.25..x16 (nearest neighbour when magnified), block grid 4..128, output component Y/U/V/RGB,
//     first / prev / play / next / last, play speed, format dialog (every mats_yuv format, guess from file name)
//   * status bar: frame index, position, pixel values
// Frames are read and converted on worker threads (latest request wins) so 4K material stays responsive.
#pragma once
#include <QJsonObject>
#include <memory>

#include "app/ModuleWidget.h"
#include "mats/yuv/YuvFormat.h"
#include "modules/vq_estimator/model/VqAsync.h"
#include "modules/yuv_viewer/model/YuvViewerSource.h"

class QAction;
class QComboBox;
class QLabel;
class QMainWindow;
class QSpinBox;
class QTabWidget;
class QTimer;
class QToolBar;
class QToolButton;

namespace mats::gui {

class YuvImageView;
class YuvPixelGrid;
class YuvThumbnailStrip;
class YuvViewGroup;

class YuvViewerModule : public ModuleWidget {
  Q_OBJECT
 public:
  enum Output { OutY = 0, OutU, OutV, OutRgb };

  explicit YuvViewerModule(QWidget* parent = nullptr);
  ~YuvViewerModule() override;

  QString moduleId() const override { return QStringLiteral("yuv_viewer"); }
  QString title() const override { return tr("YUV Viewer"); }
  QString description() const override;
  // Opens the file as A (format from the Y4M header / file name / last used format).
  bool openSource(const QString& pathOrUrl, QString* error = nullptr) override;
  void closeSource() override;
  bool acceptsSource(const QString& pathOrUrl) const override;
  QList<QAction*> toolbarActions() const override;
  QJsonObject saveState() const override;
  void restoreState(const QJsonObject& state) override;
  void selfTest() override;

  // ---- API
  bool openA(const QString& path, const mats::yuv::YuvFormat& format, int frameOffset, QString* error = nullptr);
  bool openB(const QString& path, const mats::yuv::YuvFormat& format, int frameOffset, QString* error = nullptr);
  void closeB();
  qint64 frameCount() const { return frameCount_; }
  qint64 currentFrame() const { return current_; }
  void setCurrentFrame(qint64 index);
  void setZoom(double zoom);  // 0 = fit
  void setGridSize(int pixels);
  void setOutput(Output o);
  void setPlaying(bool on);
  mats::yuv::YuvFormat formatA() const;

 private:
  void buildWorkspace();
  void buildToolBar();
  void openDialog(bool b);
  void formatDialog(bool b);
  void afterSourcesChanged();
  void requestFrame();
  void applyView(const yuvv::ViewResult& r);
  void navigate(qint64 index);
  void updatePixelInfo(int x, int y);
  void updateZoomPanel();
  void updatePlayInterval();
  yuvv::ViewRequest viewRequest() const;
  bool openInto(std::shared_ptr<yuvv::YuvViewerSource>* slot, const QString& path, const mats::yuv::YuvFormat& format, int offset, QString* error);
  mats::yuv::YuvFormat guessFormat(const QString& path) const;

  std::shared_ptr<yuvv::YuvViewerSource> a_, b_;
  yuvv::ViewResult shown_;
  qint64 frameCount_ = 0;
  qint64 current_ = 0;
  bool loading_ = false;
  bool reloadPending_ = false;
  int generation_ = 0;
  QPoint hover_{-1, -1};
  QPoint locked_{-1, -1};
  mats::yuv::YuvFormat lastFormat_;
  bool demo_ = false;
  vq::AsyncTracker async_{this};

  QMainWindow* workspace_ = nullptr;
  QToolBar* toolbar_ = nullptr;
  QTabWidget* tabs_ = nullptr;
  YuvImageView* viewA_ = nullptr;
  YuvImageView* viewB_ = nullptr;
  YuvImageView* viewDiff_ = nullptr;
  YuvViewGroup* group_ = nullptr;
  YuvThumbnailStrip* strip_ = nullptr;
  YuvPixelGrid* grid_ = nullptr;
  QLabel* gridInfo_ = nullptr;
  QComboBox* zoomCombo_ = nullptr;
  QComboBox* gridCombo_ = nullptr;
  QComboBox* outputCombo_ = nullptr;
  QComboBox* speedCombo_ = nullptr;
  QComboBox* diffCombo_ = nullptr;
  QComboBox* diffPlane_ = nullptr;
  QComboBox* diffAmp_ = nullptr;
  QComboBox* zoomComponents_ = nullptr;
  QSpinBox* frameSpin_ = nullptr;
  QLabel* frameTotal_ = nullptr;
  QLabel* statusFrame_ = nullptr;
  QLabel* statusPos_ = nullptr;
  QLabel* statusPixel_ = nullptr;
  QLabel* statusFormat_ = nullptr;
  QLabel* statusDiff_ = nullptr;
  QTimer* playTimer_ = nullptr;
  QAction* openAction_ = nullptr;
  QAction* openBAction_ = nullptr;
  QAction* closeBAction_ = nullptr;
  QAction* formatAction_ = nullptr;
  QAction* playAction_ = nullptr;
  QAction* hexAction_ = nullptr;
  QAction* followAction_ = nullptr;
};

}  // namespace mats::gui
