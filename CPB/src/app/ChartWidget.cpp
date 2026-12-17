#include "ChartWidget.h"
#include "Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>

ChartWidget::ChartWidget(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_xFmt = [](double v) { return QString::number(v, 'g', 6); };
    m_yFmt = [](double v) { return QString::number(v, 'g', 4); };
}

void ChartWidget::setTitle(const QString& t) {
    m_title = t;
    update();
}

void ChartWidget::clear() {
    m_series.clear();
    update();
}

void ChartWidget::setSeries(const QVector<Series>& s, bool keepZoom) {
    double ox0 = m_vx0, ox1 = m_vx1, odx0 = m_dx0, odx1 = m_dx1;
    m_series = s;
    computeDataBounds();
    if (m_follow) {
        applyFollow();
        autoY();
        update();
        return;
    }
    bool wasFull = std::abs(ox0 - odx0) < 1e-12 && std::abs(ox1 - odx1) < 1e-12;
    if (keepZoom && !wasFull && ox1 > ox0) {
        m_vx0 = ox0;
        m_vx1 = ox1;
    } else {
        m_vx0 = m_dx0;
        m_vx1 = m_dx1;
    }
    autoY();
    update();
}

void ChartWidget::computeDataBounds() {
    double lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
    for (const auto& s : m_series) {
        if (s.type == Type::HLine || s.points.isEmpty()) continue;
        double half = s.type == Type::Bars ? s.barWidth / 2 : 0;
        lo = std::min(lo, s.points.front().x() - half);
        hi = std::max(hi, s.points.back().x() + half);
    }
    if (lo > hi) {
        lo = 0;
        hi = 1;
    }
    if (hi - lo < 1e-12) hi = lo + 1;
    m_dx0 = lo;
    m_dx1 = hi;
}

void ChartWidget::autoY() {
    double lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
    for (const auto& s : m_series) {
        if (s.type == Type::HLine) {
            for (const auto& p : s.points) {
                lo = std::min(lo, p.y());
                hi = std::max(hi, p.y());
            }
            continue;
        }
        auto first = std::lower_bound(s.points.begin(), s.points.end(), m_vx0 - (s.type == Type::Bars ? s.barWidth : 0),
                                      [](const QPointF& p, double x) { return p.x() < x; });
        for (auto it = first; it != s.points.end() && it->x() <= m_vx1 + (s.type == Type::Bars ? s.barWidth : 0); ++it) {
            lo = std::min(lo, it->y());
            hi = std::max(hi, it->y());
        }
    }
    if (lo > hi) {
        lo = 0;
        hi = 1;
    }
    if (m_yMinZero) lo = std::min(lo, 0.0);
    if (hi - lo < 1e-12) hi = lo + 1;
    double pad = (hi - lo) * 0.06;
    m_vy0 = m_yMinZero && lo >= 0 ? 0 : lo - pad;
    m_vy1 = hi + pad;
}

void ChartWidget::setFollow(bool enabled, double span) {
    m_follow = enabled;
    m_followSpan = span;
    if (m_follow) {
        applyFollow();
        autoY();
        update();
    }
}

void ChartWidget::setPlayhead(double x) {
    m_playheadOn = true;
    m_playhead = x;
    update();
}

void ChartWidget::setBand(double x0, double x1, const QString& label) {
    m_bandOn = x1 >= x0;
    m_band0 = x0;
    m_band1 = x1;
    m_bandLabel = label;
    update();
}

void ChartWidget::clearBand() {
    m_bandOn = false;
    update();
}

void ChartWidget::clearPlayhead() {
    m_playheadOn = false;
    update();
}

void ChartWidget::ensureVisible(double x, double span) {
    if (span <= 0 || m_dx1 - m_dx0 <= span) {
        if (m_vx0 != m_dx0 || m_vx1 != m_dx1) {
            m_vx0 = m_dx0;
            m_vx1 = m_dx1;
            autoY();
        }
        update();
        return;
    }
    // keep the playhead at ~30% of the visible span
    double x0 = std::clamp(x - span * 0.3, m_dx0, m_dx1 - span);
    if (std::abs(x0 - m_vx0) > 1e-9 || std::abs((m_vx1 - m_vx0) - span) > 1e-9) {
        m_vx0 = x0;
        m_vx1 = x0 + span;
        autoY();
    }
    update();
}

void ChartWidget::applyFollow() {
    if (m_followSpan > 0 && m_dx1 - m_dx0 > m_followSpan) {
        m_vx1 = m_dx1;
        m_vx0 = m_dx1 - m_followSpan;
    } else {
        m_vx0 = m_dx0;
        m_vx1 = m_dx1;
    }
}

void ChartWidget::userInteraction() {
    if (m_follow) {
        m_follow = false;
        emit followPaused();
    }
}

void ChartWidget::resetZoom() {
    m_vx0 = m_dx0;
    m_vx1 = m_dx1;
    autoY();
    update();
    emit viewChanged(m_vx0, m_vx1);
}

void ChartWidget::setXView(double x0, double x1) {
    if (x1 <= x0) return;
    m_vx0 = x0;
    m_vx1 = x1;
    autoY();
    update();
}

QRectF ChartWidget::plotRect() const {
    const int left = 64, right = 14;
    const int top = m_title.isEmpty() ? 10 : 34;
    const int bottom = 54;
    return QRectF(left, top, std::max(10, width() - left - right), std::max(10, height() - top - bottom));
}

double ChartWidget::toPx(double x, const QRectF& r) const { return r.left() + (x - m_vx0) / (m_vx1 - m_vx0) * r.width(); }
double ChartWidget::toPy(double y, const QRectF& r) const { return r.bottom() - (y - m_vy0) / (m_vy1 - m_vy0) * r.height(); }
double ChartWidget::fromPx(double px, const QRectF& r) const { return m_vx0 + (px - r.left()) / r.width() * (m_vx1 - m_vx0); }

QVector<double> ChartWidget::niceTicks(double lo, double hi, int maxTicks) {
    QVector<double> t;
    double range = hi - lo;
    if (range <= 0 || maxTicks < 2) return t;
    double raw = range / maxTicks;
    double mag = std::pow(10.0, std::floor(std::log10(raw)));
    double norm = raw / mag;
    double step = (norm < 1.5 ? 1 : norm < 3 ? 2 : norm < 7 ? 5 : 10) * mag;
    for (double v = std::ceil(lo / step) * step; v <= hi + step * 1e-9; v += step) t.push_back(std::abs(v) < step * 1e-9 ? 0 : v);
    return t;
}

void ChartWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.fillRect(rect(), theme::cardBg);
    const QRectF r = plotRect();
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.9);
    p.setFont(small);
    const QFontMetrics fm(small);

    if (!m_title.isEmpty()) {
        QFont tf = font();
        tf.setPointSizeF(font().pointSizeF() * 1.05);
        p.setFont(tf);
        p.setPen(theme::textPrimary);
        p.drawText(QRectF(14, 6, width() - 28, 24), Qt::AlignLeft | Qt::AlignVCenter, m_title);
        p.setFont(small);
    }

    // grid + ticks
    p.setPen(QPen(theme::gridLine, 1));
    auto yt = niceTicks(m_vy0, m_vy1, std::max(2, int(r.height() / 45)));
    for (double v : yt) {
        double y = std::round(toPy(v, r)) + 0.5;
        p.setPen(QPen(theme::gridLine, 1));
        p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        p.setPen(theme::textSecondary);
        p.drawText(QRectF(0, y - 9, r.left() - 8, 18), Qt::AlignRight | Qt::AlignVCenter, m_yFmt(v));
    }
    auto xt = niceTicks(m_vx0 + m_xOff, m_vx1 + m_xOff, std::max(2, int(r.width() / 110))); // round labels
    for (double v : xt) {
        double x = std::round(toPx(v - m_xOff, r)) + 0.5;
        p.setPen(QPen(theme::gridLine, 1));
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        p.setPen(theme::textSecondary);
        p.drawText(QRectF(x - 60, r.bottom() + 4, 120, 18), Qt::AlignHCenter | Qt::AlignTop, m_xFmt(v));
    }
    p.setPen(QPen(QColor(0x3a, 0x40, 0x4a), 1));
    p.drawLine(QPointF(r.left(), r.bottom() + 0.5), QPointF(r.right(), r.bottom() + 0.5));

    if (!m_yLabel.isEmpty()) {
        p.save();
        p.translate(12, r.center().y());
        p.rotate(-90);
        p.setPen(theme::textMuted);
        p.drawText(QRectF(-r.height() / 2, -8, r.height(), 16), Qt::AlignCenter, m_yLabel);
        p.restore();
    }

    // series
    p.setClipRect(r.adjusted(0, -2, 1, 1));
    if (m_bandOn && m_band1 >= m_vx0 && m_band0 <= m_vx1) {
        const double bx0 = std::max(toPx(m_band0, r), r.left());
        const double bx1 = std::min(toPx(m_band1, r), r.right());
        QRectF band(bx0, r.top(), std::max(2.0, bx1 - bx0), r.height());
        p.fillRect(band, QColor(0x4a, 0x80, 0xd8, 38));
        p.setPen(QPen(QColor(0x4a, 0x80, 0xd8, 150), 1, Qt::DashLine));
        p.drawLine(QPointF(band.left(), r.top()), QPointF(band.left(), r.bottom()));
        p.drawLine(QPointF(band.right(), r.top()), QPointF(band.right(), r.bottom()));
        if (!m_bandLabel.isEmpty() && band.width() > 40) {
            p.setPen(QColor(0x8f, 0xb4, 0xf0));
            p.drawText(band.adjusted(6, 2, -4, 0), Qt::AlignLeft | Qt::AlignTop, m_bandLabel);
        }
    }
    p.setRenderHint(QPainter::Antialiasing, true);
    for (const auto& s : m_series) {
        if (s.type == Type::HLine) {
            for (const auto& pt : s.points) {
                double y = toPy(pt.y(), r);
                QPen pen(s.color, s.lineWidth, s.dashed ? Qt::DashLine : Qt::SolidLine);
                p.setPen(pen);
                p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
            }
            continue;
        }
        if (s.points.isEmpty()) continue;
        double margin = s.type == Type::Bars ? s.barWidth : 0;
        auto first = std::lower_bound(s.points.begin(), s.points.end(), m_vx0 - margin,
                                      [](const QPointF& a, double x) { return a.x() < x; });
        if (first != s.points.begin()) --first;
        auto last = std::upper_bound(s.points.begin(), s.points.end(), m_vx1 + margin,
                                     [](double x, const QPointF& a) { return x < a.x(); });
        if (last != s.points.end()) ++last;
        int count = int(last - first);
        if (count <= 0) continue;
        int baseIdx = int(first - s.points.begin());

        if (s.type == Type::Bars) {
            double bwPx = s.barWidth / (m_vx1 - m_vx0) * r.width();
            double y0 = toPy(std::max(0.0, m_vy0), r);
            p.setRenderHint(QPainter::Antialiasing, false);
            if (bwPx >= 2.0) {
                for (int i = 0; i < count; ++i) {
                    const QPointF& pt = first[i];
                    QColor c = s.pointColors.isEmpty() ? s.color : s.pointColors[baseIdx + i];
                    double x = toPx(pt.x(), r);
                    double y = toPy(pt.y(), r);
                    double w = std::max(1.0, bwPx * 0.78);
                    QRectF bar(x - w / 2, y, w, y0 - y);
                    QColor fill = c;
                    fill.setAlpha(150);
                    p.fillRect(bar, fill);
                    p.fillRect(QRectF(bar.left(), y, bar.width(), 2), c);
                }
            } else {
                // decimate: per pixel column keep the tallest bar of every colour (frame type) and draw
                // them tallest first, so that I / P / B stay visible as layers like in the zoomed-in view
                const int cols = int(r.width()) + 2;
                QVector<QRgb> palette;
                QVector<int> colorIdx(count);
                for (int i = 0; i < count; ++i) {
                    const QRgb c = (s.pointColors.isEmpty() ? s.color : s.pointColors[baseIdx + i]).rgba();
                    int k = int(palette.indexOf(c));
                    if (k < 0 && palette.size() < 8) {
                        palette << c;
                        k = int(palette.size()) - 1;
                    }
                    colorIdx[i] = k < 0 ? 0 : k;
                }
                const int nc = std::max<int>(1, int(palette.size()));
                QVector<double> maxY(cols * nc, -1);
                for (int i = 0; i < count; ++i) {
                    const QPointF& pt = first[i];
                    const int cx = int(toPx(pt.x(), r) - r.left());
                    if (cx < 0 || cx >= cols) continue;
                    double& m = maxY[cx * nc + colorIdx[i]];
                    if (pt.y() > m) m = pt.y();
                }
                QVector<int> order(nc);
                for (int cx = 0; cx < cols; ++cx) {
                    const double* my = maxY.constData() + cx * nc;
                    for (int k = 0; k < nc; ++k) order[k] = k;
                    std::sort(order.begin(), order.end(), [my](int a, int b) { return my[a] > my[b]; });
                    for (int k : order) {
                        if (my[k] < 0) break;
                        const double y = toPy(my[k], r);
                        p.setPen(palette.isEmpty() ? s.color : QColor::fromRgba(palette[k]));
                        p.drawLine(QPointF(r.left() + cx + 0.5, y0), QPointF(r.left() + cx + 0.5, y));
                    }
                }
            }
            p.setRenderHint(QPainter::Antialiasing, true);
            continue;
        }

        if (s.type == Type::Markers) {
            for (int i = 0; i < count; ++i) {
                const QPointF& pt = first[i];
                QColor c = s.pointColors.isEmpty() ? s.color : s.pointColors[baseIdx + i];
                QPointF c0(toPx(pt.x(), r), toPy(pt.y(), r));
                p.setPen(QPen(c.darker(150), 1));
                p.setBrush(c);
                double ms = s.markerSize;
                QPainterPath tri;
                tri.moveTo(c0.x(), c0.y() - ms * 0.6);
                tri.lineTo(c0.x() - ms * 0.55, c0.y() + ms * 0.45);
                tri.lineTo(c0.x() + ms * 0.55, c0.y() + ms * 0.45);
                tri.closeSubpath();
                p.drawPath(tri);
            }
            p.setBrush(Qt::NoBrush);
            continue;
        }

        // Line / Area with min/max decimation per pixel column
        QPolygonF poly;
        if (count > r.width() * 3) {
            int cols = int(r.width()) + 1;
            struct Col { double mn, mx, first, last; bool used = false; };
            QVector<Col> c(cols);
            for (int i = 0; i < count; ++i) {
                const QPointF& pt = first[i];
                int cx = std::clamp(int(toPx(pt.x(), r) - r.left()), 0, cols - 1);
                Col& cc = c[cx];
                if (!cc.used) {
                    cc = {pt.y(), pt.y(), pt.y(), pt.y(), true};
                } else {
                    cc.mn = std::min(cc.mn, pt.y());
                    cc.mx = std::max(cc.mx, pt.y());
                    cc.last = pt.y();
                }
            }
            for (int cx = 0; cx < cols; ++cx) {
                if (!c[cx].used) continue;
                double x = r.left() + cx;
                poly << QPointF(x, toPy(c[cx].first, r)) << QPointF(x, toPy(c[cx].mn, r)) << QPointF(x, toPy(c[cx].mx, r))
                     << QPointF(x, toPy(c[cx].last, r));
            }
        } else {
            poly.reserve(count);
            for (int i = 0; i < count; ++i) poly << QPointF(toPx(first[i].x(), r), toPy(first[i].y(), r));
        }
        if (poly.isEmpty()) continue;
        if (s.type == Type::Area) {
            QPolygonF area = poly;
            double y0 = toPy(std::max(0.0, m_vy0), r);
            area << QPointF(poly.last().x(), y0) << QPointF(poly.first().x(), y0);
            QColor fill = s.color;
            fill.setAlpha(45);
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            p.drawPolygon(area);
            p.setBrush(Qt::NoBrush);
        }
        p.setPen(QPen(s.color, s.lineWidth, s.dashed ? Qt::DashLine : Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(poly);
    }
    // playhead
    if (m_playheadOn && m_playhead >= m_vx0 && m_playhead <= m_vx1) {
        double x = std::round(toPx(m_playhead, r)) + 0.5;
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(QPen(QColor(0xff, 0xff, 0xff, 210), 1.5));
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        p.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath tri;
        tri.moveTo(x - 6, r.top() - 1);
        tri.lineTo(x + 6, r.top() - 1);
        tri.lineTo(x, r.top() + 8);
        tri.closeSubpath();
        p.fillPath(tri, QColor(0xff, 0xff, 0xff));
    }
    p.setClipping(false);

    // legend
    {
        double x = 14;
        double y = height() - 16;
        auto drawItem = [&](const QString& name, const QColor& c, bool dashed) {
            p.setPen(QPen(c, 3, dashed ? Qt::DashLine : Qt::SolidLine, Qt::FlatCap));
            p.drawLine(QPointF(x, y), QPointF(x + 20, y));
            p.setPen(theme::textPrimary);
            int w = fm.horizontalAdvance(name);
            p.drawText(QRectF(x + 26, y - 9, w + 4, 18), Qt::AlignVCenter | Qt::AlignLeft, name);
            x += 26 + w + 22;
        };
        for (const auto& s : m_series)
            if (s.legend && !s.name.isEmpty()) drawItem(s.name, s.color, s.dashed);
        for (const auto& e : m_extraLegend) drawItem(e.first, e.second, false);
        if (!m_xLabel.isEmpty()) {
            p.setPen(theme::textMuted);
            p.drawText(QRectF(0, y - 9, width() - 14, 18), Qt::AlignRight | Qt::AlignVCenter, m_xLabel);
        }
    }

    // hover crosshair + tooltip
    if (r.contains(m_hover) && !m_dragging) {
        double hx = fromPx(m_hover.x(), r);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(QPen(QColor(0x80, 0x88, 0x92), 1, Qt::DotLine));
        p.drawLine(QPointF(m_hover.x(), r.top()), QPointF(m_hover.x(), r.bottom()));
        struct TipLine { QString text; QColor color; };
        QVector<TipLine> tips;
        double snapX = hx;
        bool snapped = false;
        for (const auto& s : m_series) {
            if (!s.tooltip || s.type == Type::HLine || s.points.isEmpty()) continue;
            auto it = std::lower_bound(s.points.begin(), s.points.end(), hx, [](const QPointF& a, double x) { return a.x() < x; });
            if (it == s.points.end()) --it;
            if (it != s.points.begin() && std::abs((it - 1)->x() - hx) < std::abs(it->x() - hx)) --it;
            if (s.type == Type::Markers && std::abs(toPx(it->x(), r) - m_hover.x()) > 12) continue;
            if (!snapped) {
                snapX = it->x();
                snapped = true;
            }
            tips.push_back({s.name + ": " + m_yFmt(it->y()), s.color});
        }
        if (!tips.isEmpty()) {
            QString head = m_xFmt(snapX + m_xOff);
            int maxW = fm.horizontalAdvance(head);
            for (const auto& t : tips) maxW = std::max(maxW, fm.horizontalAdvance(t.text) + 14);
            int lh = fm.height() + 2;
            QRectF box(m_hover.x() + 14, m_hover.y() + 10, maxW + 20, lh * (tips.size() + 1) + 10);
            if (box.right() > width() - 4) box.moveRight(m_hover.x() - 14);
            if (box.bottom() > height() - 4) box.moveBottom(height() - 4);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(QPen(QColor(0x3a, 0x40, 0x4a), 1));
            p.setBrush(QColor(0x23, 0x28, 0x30, 240));
            p.drawRoundedRect(box, 3, 3);
            p.setBrush(Qt::NoBrush);
            p.setPen(theme::textSecondary);
            p.drawText(QRectF(box.left() + 10, box.top() + 5, maxW + 4, lh), Qt::AlignLeft | Qt::AlignVCenter, head);
            for (int i = 0; i < tips.size(); ++i) {
                QRectF lr(box.left() + 10, box.top() + 5 + (i + 1) * lh, maxW + 4, lh);
                p.fillRect(QRectF(lr.left(), lr.center().y() - 4, 8, 8), tips[i].color);
                p.setPen(theme::textPrimary);
                p.drawText(lr.adjusted(14, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, tips[i].text);
            }
        }
    }
}

void ChartWidget::wheelEvent(QWheelEvent* e) {
    const QRectF r = plotRect();
    double mx = fromPx(e->position().x(), r);
    double factor = e->angleDelta().y() > 0 ? 0.8 : 1.25;
    double nx0 = mx - (mx - m_vx0) * factor;
    double nx1 = mx + (m_vx1 - mx) * factor;
    double minSpan = (m_dx1 - m_dx0) * 1e-5;
    if (nx1 - nx0 < minSpan) return;
    userInteraction();
    nx0 = std::max(nx0, m_dx0);
    nx1 = std::min(nx1, m_dx1);
    m_vx0 = nx0;
    m_vx1 = nx1;
    autoY();
    update();
    emit viewChanged(m_vx0, m_vx1);
    e->accept();
}

void ChartWidget::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) {
        m_dragging = true;
        m_moved = false;
        m_dragStart = e->position();
        m_dragVx0 = m_vx0;
        m_dragVx1 = m_vx1;
        setCursor(Qt::ClosedHandCursor);
    }
}

void ChartWidget::mouseMoveEvent(QMouseEvent* e) {
    m_hover = e->position();
    if (m_dragging) {
        const QRectF r = plotRect();
        double dx = (e->position().x() - m_dragStart.x()) / r.width() * (m_dragVx1 - m_dragVx0);
        if (std::abs(e->position().x() - m_dragStart.x()) > 3) {
            if (!m_moved) userInteraction();
            m_moved = true;
        }
        double span = m_dragVx1 - m_dragVx0;
        double nx0 = std::clamp(m_dragVx0 - dx, m_dx0, m_dx1 - span);
        m_vx0 = nx0;
        m_vx1 = nx0 + span;
        autoY();
        emit viewChanged(m_vx0, m_vx1);
    }
    update();
}

void ChartWidget::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) {
        m_dragging = false;
        unsetCursor();
        if (!m_moved) {
            const QRectF r = plotRect();
            if (r.contains(e->position())) emit pointClicked(fromPx(e->position().x(), r));
        }
        update();
    }
}

void ChartWidget::mouseDoubleClickEvent(QMouseEvent*) { resetZoom(); }

void ChartWidget::leaveEvent(QEvent*) {
    m_hover = QPointF(-1, -1);
    update();
}
