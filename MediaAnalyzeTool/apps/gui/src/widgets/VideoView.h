// Displays a QImage (decoded picture converted to BGRA / Format_ARGB32) with aspect-preserving fit, zoom levels,
// panning, optional pixel grid at high zoom, an overlay painter hook (block grid, motion vectors, QP heat map)
// and image-coordinate hover/click signals.
#pragma once
#include <QImage>
#include <QTransform>
#include <QWidget>
#include <functional>

namespace mats::gui {

class VideoView : public QWidget {
  Q_OBJECT
 public:
  enum class ZoomMode { Fit, Fixed };
  // Called after the image is drawn; imageToWidget maps image pixel coordinates to widget coordinates.
  using OverlayPainter = std::function<void(QPainter& painter, const QTransform& imageToWidget)>;

  explicit VideoView(QWidget* parent = nullptr);

  const QImage& image() const { return image_; }
  double zoom() const { return zoom_; }                // effective scale factor (also in Fit mode)
  ZoomMode zoomMode() const { return mode_; }
  QTransform imageToWidgetTransform() const { return imageToWidget_; }
  QPoint widgetToImage(const QPointF& widgetPos) const;  // (-1,-1) if outside the image
  bool pixelGridEnabled() const { return pixelGrid_; }
  void setOverlayPainter(OverlayPainter painter);
  void setPlaceholderText(const QString& text);
  void setCheckerboardEnabled(bool enabled);
  void setSmoothScaling(bool smooth);

  QSize sizeHint() const override { return QSize(480, 270); }
  QSize minimumSizeHint() const override { return QSize(64, 36); }

 public slots:
  // Cheap: keeps an implicitly shared copy, no deep copy.
  void setImage(const QImage& image);
  void clearImage();
  void zoomToFit();
  void setZoom(double factor);         // switches to Fixed mode; e.g. 1.0, 2.0, 4.0
  void zoomIn();
  void zoomOut();
  void setPixelGridEnabled(bool enabled);
  void centerOn(const QPointF& imagePoint);

 signals:
  void pixelHovered(int x, int y);       // image coordinates, (-1,-1) when leaving the image
  void pixelClicked(int x, int y, Qt::MouseButton button);
  void zoomChanged(double factor);
  void imageChanged(const QSize& size);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void leaveEvent(QEvent* e) override;

 private:
  void updateTransform();
  double fitScale() const;
  void clampPan();

  QImage image_;
  ZoomMode mode_ = ZoomMode::Fit;
  double zoom_ = 1.0;
  QPointF pan_;             // offset of image origin in widget coordinates (Fixed mode)
  QTransform imageToWidget_;
  bool pixelGrid_ = false;
  bool checkerboard_ = true;
  bool smooth_ = true;
  OverlayPainter overlay_;
  QString placeholder_;
  bool dragging_ = false;
  QPointF dragStart_, panStart_;
  QPoint lastHover_{-1, -1};
};

}  // namespace mats::gui
