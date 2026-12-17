// "Zoom" panel of the YUV Viewer: a grid of sample values around a centre pixel (follows the mouse or a locked
// position). Every cell shows Y / U / V (native bit depth, decimal or hex) on a background tinted with the pixel
// colour; row and column numbers are drawn on the edges. For subsampled chroma (4:2:0 / 4:2:2) U and V are shown
// once per chroma block (2x2 / 2x1) and the block boundaries are drawn thicker. Difference mode shows a - b per
// component with a heat tint.
#pragma once
#include <QImage>
#include <QPoint>
#include <QWidget>
#include <memory>

#include "mats/core/Frame.h"

namespace mats::gui {

class YuvPixelGrid : public QWidget {
  Q_OBJECT
 public:
  enum Component { CompY = 1, CompU = 2, CompV = 4, CompAll = 7 };

  explicit YuvPixelGrid(QWidget* parent = nullptr);

  // colour = picture as displayed (same size as the frame), used to tint the cells.
  void setFrame(std::shared_ptr<const mats::VideoFrame> frame, const QImage& colour);
  void setDifference(std::shared_ptr<const mats::VideoFrame> a, std::shared_ptr<const mats::VideoFrame> b);
  void clearFrames();
  void setCenter(const QPoint& p);
  QPoint centerPixel() const { return center_; }
  void setHex(bool hex);
  bool hex() const { return hex_; }
  void setComponents(int mask);
  int components() const { return components_; }
  // Text summary of the centre pixel ("x 12 y 8  Y 123 U 128 V 130"), empty when outside.
  QString centerText() const;

  QSize sizeHint() const override { return QSize(320, 400); }
  QSize minimumSizeHint() const override { return QSize(120, 120); }

 signals:
  void pixelClicked(const QPoint& p);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;

 private:
  QString fmt(int v, int bitDepth) const;
  struct CellLayout {
    int cellW = 0, cellH = 0, headW = 0, headH = 0, cols = 0, rows = 0, x0 = 0, y0 = 0;
  };
  CellLayout layout() const;

  std::shared_ptr<const mats::VideoFrame> frame_, other_;
  QImage colour_;
  bool diff_ = false;
  QPoint center_{0, 0};
  bool hex_ = false;
  int components_ = CompAll;
};

}  // namespace mats::gui
