// StreamEye charts: per picture BarChart (bits coloured by type, bit allocation / instant bitrate / QP overlays,
// reference badges + arrows for the selected picture, temporal layer strip, timestamps axis), the Thumbnails strip
// with its reference dependency graph and the stacked AreaChart.
#pragma once
#include <QAbstractScrollArea>
#include <QRect>
#include <QVector>
#include <QWidget>

#include "modules/streameye/model/StreamEyeModel.h"

class QComboBox;

namespace mats::gui::se {

// Shared horizontal "picture axis" behaviour (order, zoom, scroll, selection) of the bar chart and thumbnails.
class PictureAxisView : public QAbstractScrollArea {
  Q_OBJECT
 public:
  explicit PictureAxisView(StreamEyeModel* model, QWidget* parent = nullptr);
  int cellWidth() const { return cellW_; }
  void setCellWidth(int w);
  void ensureVisible(int decodeIndex);
  int positionOf(int decodeIndex) const;       // axis position (decode or display order)
  int decodeIndexAt(int position) const;
  int count() const { return model_->pictureCount(); }

 protected:
  virtual int leftMargin() const { return 0; }
  int xOfPosition(int position) const;          // viewport x of the left edge of a cell
  int positionAtX(int x) const;                 // -1 outside
  void updateScroll();
  void resizeEvent(QResizeEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void keyPressEvent(QKeyEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void scrollContentsBy(int dx, int dy) override;
  StreamEyeModel* model_;
  int cellW_ = 8;
  int minCell_ = 2;
  int maxCell_ = 48;
};

class BarChartView : public PictureAxisView {
  Q_OBJECT
 public:
  explicit BarChartView(StreamEyeModel* model, QWidget* parent = nullptr);
  bool showBitAllocation() const { return showAlloc_; }
  bool showInstantBitrate() const { return showInstant_; }
  bool showQp() const { return showQp_; }
  void setShowBitAllocation(bool on);
  void setShowInstantBitrate(bool on);
  void setShowQp(bool on);
  QSize minimumSizeHint() const override { return QSize(200, 120); }

 protected:
  int leftMargin() const override { return 58; }
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  bool viewportEvent(QEvent* e) override;
  void contextMenuEvent(QContextMenuEvent* e) override;

 private:
  QRect legendRect_[3];
  bool showAlloc_ = true;
  bool showInstant_ = true;
  bool showQp_ = true;
};

class ThumbnailsView : public PictureAxisView {
  Q_OBJECT
 public:
  explicit ThumbnailsView(StreamEyeModel* model, QWidget* parent = nullptr);
  QSize minimumSizeHint() const override { return QSize(200, 140); }

 protected:
  void paintEvent(QPaintEvent* e) override;
  bool viewportEvent(QEvent* e) override;
};

class AreaChartView : public QWidget {
  Q_OBJECT
 public:
  enum class Mode { FrameType = 0, SyntaxGroup };
  explicit AreaChartView(StreamEyeModel* model, QWidget* parent = nullptr);
  void setMode(Mode m);
  Mode mode() const { return mode_; }
  QSize minimumSizeHint() const override { return QSize(200, 120); }

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;

 private:
  QRect plotRect() const;
  StreamEyeModel* model_;
  Mode mode_ = Mode::FrameType;
};

// AreaChart dock content: mode selector + chart.
class AreaChartPanel : public QWidget {
  Q_OBJECT
 public:
  explicit AreaChartPanel(StreamEyeModel* model, QWidget* parent = nullptr);
  AreaChartView* view() const { return view_; }

 private:
  AreaChartView* view_ = nullptr;
  QComboBox* mode_ = nullptr;
};

}  // namespace mats::gui::se
