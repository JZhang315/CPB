#pragma once

#include <QColor>
#include <QPointF>
#include <QString>
#include <QVector>
#include <QWidget>

#include <functional>

// Lightweight, fast QPainter chart: line / area / bars / markers / horizontal lines,
// wheel zoom (X), drag pan, double-click reset, hover crosshair with tooltip.
class ChartWidget : public QWidget {
    Q_OBJECT
public:
    enum class Type { Line, Area, Bars, Markers, HLine };

    struct Series {
        QString name;
        Type type = Type::Line;
        QColor color;
        QVector<QPointF> points;       // x must be ascending (except HLine: y only)
        QVector<QColor> pointColors;   // optional per-point colours (bars / markers)
        double barWidth = 0;           // in x units (bars)
        double lineWidth = 1.6;
        bool dashed = false;
        bool legend = true;
        bool tooltip = true;
        double markerSize = 7;
    };

    explicit ChartWidget(QWidget* parent = nullptr);

    void setTitle(const QString& t);
    void setSeries(const QVector<Series>& s, bool keepZoom = false);
    void clear();
    void setXLabel(const QString& l) { m_xLabel = l; update(); }
    void setYLabel(const QString& l) { m_yLabel = l; update(); }
    void setXFormatter(std::function<QString(double)> f) { m_xFmt = std::move(f); update(); }
    // Added to x values for the axis labels / hover only (data, clicks and playhead stay in data units).
    // Live CPB charts: simulation time of the rolling window -> session clock, so the axis moves.
    void setXLabelOffset(double off) { if (off != m_xOff) { m_xOff = off; update(); } }
    void setYFormatter(std::function<QString(double)> f) { m_yFmt = std::move(f); update(); }
    void setYMinZero(bool z) { m_yMinZero = z; }
    void setExtraLegend(const QVector<QPair<QString, QColor>>& items) { m_extraLegend = items; update(); }
    void resetZoom();
    void setXView(double x0, double x1);
    // Follow-live: keep the last 'span' x-units in view on every update (0 = whole range).
    // User zoom / pan pauses following (followPaused is emitted); call setFollow again to resume.
    void setFollow(bool enabled, double span);
    // Playhead: vertical marker at x (media player position); ensureVisible keeps it in view.
    void setPlayhead(double x);
    void clearPlayhead();
    // Highlighted x range (e.g. the selected GOP) drawn behind the series, with an optional label.
    void setBand(double x0, double x1, const QString& label = {});
    void clearBand();
    void ensureVisible(double x, double span);
    bool following() const { return m_follow; }

    QSize sizeHint() const override { return {600, 300}; }
    QSize minimumSizeHint() const override { return {240, 160}; }

signals:
    void pointClicked(double x);
    void viewChanged(double x0, double x1);
    void followPaused();

protected:
    void paintEvent(QPaintEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;

private:
    QRectF plotRect() const;
    void computeDataBounds();
    void autoY();
    double toPx(double x, const QRectF& r) const;
    double toPy(double y, const QRectF& r) const;
    double fromPx(double px, const QRectF& r) const;
    static QVector<double> niceTicks(double lo, double hi, int maxTicks);

    QString m_title, m_xLabel, m_yLabel;
    QVector<Series> m_series;
    QVector<QPair<QString, QColor>> m_extraLegend;
    std::function<QString(double)> m_xFmt, m_yFmt;
    double m_xOff = 0;
    bool m_yMinZero = true;
    double m_dx0 = 0, m_dx1 = 1; // data bounds
    double m_vx0 = 0, m_vx1 = 1; // view
    double m_vy0 = 0, m_vy1 = 1;
    bool m_dragging = false;
    QPointF m_dragStart;
    double m_dragVx0 = 0, m_dragVx1 = 0;
    bool m_moved = false;
    QPointF m_hover{-1, -1};
    bool m_follow = false;
    bool m_playheadOn = false;
    double m_playhead = 0;
    bool m_bandOn = false;
    double m_band0 = 0, m_band1 = 0;
    QString m_bandLabel;
    double m_followSpan = 0;
    void applyFollow();
    void userInteraction();
};
