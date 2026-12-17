// StreamEye picture panels: the central Picture view (Decoded / Predicted / Unfiltered / Residual tabs, zoom / pan,
// block overlays, click to select a block), the Block Presenter (magnified CTU / MB with sub-block grid, numbers and
// motion vectors) and the Block Info tree.
#pragma once
#include <QPointF>
#include <QTransform>
#include <QWidget>

#include "modules/streameye/model/StreamEyeModel.h"

class QComboBox;
class QLabel;
class QTabBar;
class QTimer;
class QToolButton;
class QTreeWidget;

namespace mats::gui::se {

// Draws block overlays in widget coordinates. `toWidget` maps luma samples to widget pixels; only blocks
// intersecting `visibleLuma` are drawn. Level of detail is reduced automatically for small blocks on screen.
class OverlayPainter {
 public:
  static void paint(QPainter& p, const PictureBlocks& b, const OverlayOptions& o, const QTransform& toWidget, const QRectF& visibleLuma,
                    bool numbers);
  static QColor qpColor(int qp, int qpMin, int qpMax, int alpha);
};

class PictureCanvas : public QWidget {
  Q_OBJECT
 public:
  explicit PictureCanvas(StreamEyeModel* model, QWidget* parent = nullptr);
  // 0 = fit to window
  void setZoom(double zoom);
  double zoom() const { return zoom_; }
  double effectiveScale() const;
  QSize pictureSize() const;
  QTransform lumaToWidget() const;

 signals:
  void zoomChanged(double zoom);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;

 private:
  void clampOffset();
  StreamEyeModel* model_;
  double zoom_ = 0.0;
  QPointF offset_;          // widget position of the picture origin (when not fitting)
  QPoint pressPos_;
  QPointF pressOffset_;
  bool dragging_ = false;
  bool pressed_ = false;
};

class PictureView : public QWidget {
  Q_OBJECT
 public:
  explicit PictureView(StreamEyeModel* model, QWidget* parent = nullptr);
  PictureCanvas* canvas() const { return canvas_; }
  QTabBar* tabs() const { return tabs_; }

 private:
  PictureCanvas* canvas_ = nullptr;
  QTabBar* tabs_ = nullptr;
};

class BlockCanvas : public QWidget {
  Q_OBJECT
 public:
  explicit BlockCanvas(StreamEyeModel* model, QWidget* parent = nullptr);
  void setMagnification(int m) { magnification_ = m; update(); }   // 0 = auto
  void setShowNumbers(bool on) { numbers_ = on; update(); }
  void setShowGrid(bool on) { grid_ = on; update(); }
  QRect region() const;      // luma region shown (CTU / MB of the selected block)

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;

 private:
  QTransform transform(const QRect& region) const;
  StreamEyeModel* model_;
  int magnification_ = 0;
  bool numbers_ = true;
  bool grid_ = true;
};

class BlockPresenter : public QWidget {
  Q_OBJECT
 public:
  explicit BlockPresenter(StreamEyeModel* model, QWidget* parent = nullptr);
  BlockCanvas* canvas() const { return canvas_; }

 private:
  BlockCanvas* canvas_ = nullptr;
};

class BlockInfoPanel : public QWidget {
  Q_OBJECT
 public:
  explicit BlockInfoPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  void refresh();
  QTreeWidget* tree() const { return tree_; }

 private:
  StreamEyeModel* model_;
  QTreeWidget* tree_ = nullptr;
  QLabel* header_ = nullptr;
  QTimer* timer_ = nullptr;
};

}  // namespace mats::gui::se
