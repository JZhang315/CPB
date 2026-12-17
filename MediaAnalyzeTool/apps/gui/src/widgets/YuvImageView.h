// Picture view for the YUV Viewer and the Video Quality Estimator:
//   * zoom x0.25 .. x16 (or fit), nearest-neighbour sampling when magnified, smooth when reduced; only the visible
//     part of the image is drawn so 4K pictures stay fluid at any zoom
//   * pan by dragging, wheel zoom around the mouse, double click toggles fit / 1:1
//   * block grid overlay (4..128), pixel grid at high zoom, locked-position marker
//   * ROI rectangle drawn with the mouse (ROI mode), outside area dimmed
//   * YuvViewGroup keeps zoom / centre synchronised between several views (A / B / Diff / RAW)
#pragma once
#include <QImage>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QVector>
#include <QWidget>

namespace mats::gui {

class YuvViewGroup;

class YuvImageView : public QWidget {
  Q_OBJECT
 public:
  explicit YuvImageView(QWidget* parent = nullptr);
  ~YuvImageView() override;

  // Keeps zoom / centre when the size is unchanged (playback).
  void setImage(const QImage& image);
  void clearImage();
  const QImage& image() const { return image_; }
  void setPlaceholderText(const QString& text);
  void setCaption(const QString& text);  // small label in the top-left corner (empty = none)

  // Zoom: 0 = fit to the widget.
  void setZoom(double zoom);
  double zoom() const { return zoom_; }
  double effectiveScale() const;
  void setCenter(const QPointF& imagePoint);
  QPointF center() const { return center_; }
  void setViewState(double zoom, const QPointF& center);  // no signal (used by YuvViewGroup)

  void setGridSize(int pixels);  // 0 = off
  int gridSize() const { return grid_; }
  void setRoiMode(bool on);
  bool roiMode() const { return roiMode_; }
  void setRoi(const QRect& roi);  // image coordinates, null = none
  QRect roi() const { return roi_; }
  void setMarker(const QPoint& imagePoint);  // (-1,-1) = none
  QPoint widgetToImage(const QPointF& widgetPos) const;  // (-1,-1) outside

  static QVector<double> zoomSteps();  // 0.25 ... 16

 signals:
  void pixelHovered(int x, int y);  // (-1,-1) when leaving the image
  void pixelClicked(int x, int y, Qt::MouseButton button);
  void roiEdited(const QRect& roi);
  void viewChangedByUser(double zoom, const QPointF& center);
  void zoomChanged(double zoom);  // requested zoom (0 = fit)

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void leaveEvent(QEvent* e) override;

 private:
  friend class YuvViewGroup;
  double fitScale() const;
  QPointF origin() const;  // widget position of image pixel (0,0)
  void clampCenter();
  void userViewChange();

  QImage image_;
  QString placeholder_, caption_;
  double zoom_ = 0.0;
  QPointF center_;
  int grid_ = 0;
  bool roiMode_ = false;
  QRect roi_;
  QPoint marker_{-1, -1};
  // interaction
  bool pressed_ = false;
  bool dragging_ = false;
  bool drawingRoi_ = false;
  Qt::MouseButton pressButton_ = Qt::NoButton;
  QPointF pressPos_;
  QPointF pressCenter_;
  QPoint roiStart_;
  QPoint lastHover_{-1, -1};
  QPointer<YuvViewGroup> group_;
};

// Synchronises zoom and centre of the member views.
class YuvViewGroup : public QObject {
  Q_OBJECT
 public:
  explicit YuvViewGroup(QObject* parent = nullptr);
  void add(YuvImageView* view);
  void setZoom(double zoom);  // applies to every view
  void setGridSize(int pixels);
  void setRoiMode(bool on);
  void setRoi(const QRect& roi);
  void setMarker(const QPoint& p);
  const QList<QPointer<YuvImageView>>& views() const { return views_; }

 signals:
  void zoomChanged(double zoom);

 private:
  friend class YuvImageView;
  void sync(YuvImageView* source);
  QList<QPointer<YuvImageView>> views_;
  bool syncing_ = false;
};

}  // namespace mats::gui
