// Horizontal time axis with coloured segments per lane (Black / Freeze / Silence / Alarms ...), a playhead and
// click-to-seek. Used by QC results and the Stream Analyzer timing views.
#pragma once
#include <QColor>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

namespace mats::gui {

class TimelineWidget : public QWidget {
  Q_OBJECT
 public:
  struct Segment {
    int lane = 0;
    double start = 0;
    double end = 0;
    QColor color;
    QString tooltip;
  };

  explicit TimelineWidget(QWidget* parent = nullptr);

  void setDuration(double seconds);
  double duration() const { return duration_; }
  int addLane(const QString& name);             // returns lane index
  int laneIndex(const QString& name) const;     // -1 if unknown
  void setLanes(const QStringList& names);
  QStringList lanes() const { return lanes_; }
  void addSegment(const QString& lane, double start, double end, const QColor& color, const QString& tooltip = QString());
  void addSegment(int lane, double start, double end, const QColor& color, const QString& tooltip = QString());
  void clearSegments();
  const QVector<Segment>& segments() const { return segments_; }
  double position() const { return position_; }
  void setLaneHeight(int px);
  // Visible window (zoom). resetZoom() shows the whole duration.
  void setVisibleRange(double start, double end);
  void resetZoom();

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

 public slots:
  void setPosition(double seconds);

 signals:
  void positionClicked(double seconds);
  void segmentClicked(int lane, double start, double end);
  void visibleRangeChanged(double start, double end);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  bool event(QEvent* e) override;

 private:
  QRectF laneArea() const;
  double xToTime(double x) const;
  double timeToX(double t) const;
  const Segment* segmentAt(const QPointF& pos) const;
  int laneAt(double y) const;

  double duration_ = 0;
  double position_ = 0;
  double view0_ = 0, view1_ = 0;  // view1_ == 0 -> full
  QStringList lanes_;
  QVector<Segment> segments_;
  int laneHeight_ = 18;
  int labelWidth_ = 70;
  bool dragging_ = false;
  QPointF dragStart_;
  double dragView0_ = 0, dragView1_ = 0;
};

}  // namespace mats::gui
