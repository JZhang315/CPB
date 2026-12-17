#include "Splash.h"
#include "Icons.h"
#include "Session.h"
#include "Theme.h"

#include <QApplication>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QTimer>
#include <QVariantAnimation>

static QPixmap background() {
    const qreal dpr = qApp->devicePixelRatio();
    QPixmap pm(QSize(560, 300) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(QColor(0x15, 0x17, 0x1c));
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r(0, 0, 560, 300);
    // accent band + border
    QLinearGradient g(r.topLeft(), r.topRight());
    g.setColorAt(0, QColor(0x3e, 0x8a, 0x37));
    g.setColorAt(1, QColor(0x4a, 0x80, 0xd8));
    p.fillRect(QRectF(0, 0, 560, 4), g);
    p.setPen(QPen(QColor(0x2c, 0x30, 0x37), 1));
    p.drawRect(r.adjusted(0.5, 0.5, -0.5, -0.5));
    // decorative CPB fullness curve in the background
    QPainterPath curve;
    curve.moveTo(0, 230);
    for (int x = 0; x <= 560; x += 8) {
        const double saw = (x % 64) / 64.0;
        curve.lineTo(x, 200 + 26 * saw - 18 * ((x / 64) % 2));
    }
    curve.lineTo(560, 300);
    curve.lineTo(0, 300);
    curve.closeSubpath();
    p.fillPath(curve, QColor(0x3e, 0x8a, 0x37, 26));
    p.drawPixmap(QRectF(36, 44, 56, 56), icons::pixmap("logo", QColor(), 112), QRectF());
    QFont f = qApp->font();
    f.setPointSizeF(22);
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(QColor(0xe6, 0xe9, 0xee));
    p.drawText(QRectF(108, 42, 420, 36), Qt::AlignLeft | Qt::AlignVCenter, "CPB Analyzer");
    f.setPointSizeF(10);
    f.setWeight(QFont::Normal);
    p.setFont(f);
    p.setPen(QColor(0x9a, 0xa3, 0xaf));
    p.drawText(QRectF(110, 78, 420, 22), Qt::AlignLeft | Qt::AlignVCenter,
               "H.264 / H.265 / H.266 coded picture buffer (HRD) analyzer");
    f.setPointSizeF(9);
    p.setFont(f);
    p.setPen(QColor(0x6b, 0x73, 0x7d));
    p.drawText(QRectF(36, 262, 488, 20), Qt::AlignLeft | Qt::AlignVCenter,
               QString("v%1  ·  Qt %2  ·  FFmpeg %3")
                   .arg(QApplication::applicationVersion(), qVersion(),
                        QString::fromStdString(cpb::AnalysisSession::ffmpegVersion())));
    return pm;
}

Splash::Splash() : QSplashScreen(background(), Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint) {
    m_clock.start();
    setCursor(Qt::BusyCursor);
}

void Splash::step(int percent, const QString& message) {
    m_percent = percent;
    m_message = message;
    repaint();
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
}

void Splash::drawContents(QPainter* p) {
    p->setRenderHint(QPainter::Antialiasing);
    QFont f = font();
    f.setPointSizeF(9.5);
    p->setFont(f);
    p->setPen(QColor(0xc9, 0xce, 0xd6));
    p->drawText(QRectF(36, 196, 488, 20), Qt::AlignLeft | Qt::AlignVCenter, m_message);
    const QRectF bar(36, 224, 488, 6);
    p->setPen(Qt::NoPen);
    p->setBrush(QColor(0x0f, 0x11, 0x15));
    p->drawRoundedRect(bar, 3, 3);
    p->setBrush(QColor(0x4a, 0x80, 0xd8));
    p->drawRoundedRect(QRectF(bar.left(), bar.top(), bar.width() * m_percent / 100.0, bar.height()), 3, 3);
}

void Splash::finishInto(QWidget* w, std::function<void()> onShown, int minimumMs) {
    // lay out and render once while hidden: page sizes, scroll areas and charts settle before the window
    // is ever on screen (no visible relayout after it appears)
    step(90, "Preparing the window…");
    w->ensurePolished();
    (void)w->grab();
    step(100, "Ready");
    const int wait = std::max(0, minimumMs - int(m_clock.elapsed()));
    QTimer::singleShot(wait, w, [this, w, onShown]() {
        w->setWindowOpacity(0.0);
        w->show();
        w->activateWindow();
        w->raise();
        auto* fade = new QVariantAnimation(w);
        fade->setStartValue(0.0);
        fade->setEndValue(1.0);
        fade->setDuration(180);
        QObject::connect(fade, &QVariantAnimation::valueChanged, w, [w](const QVariant& v) { w->setWindowOpacity(v.toDouble()); });
        QObject::connect(fade, &QVariantAnimation::finished, w, [this, w, onShown]() {
            w->setWindowOpacity(1.0);
            close();
            deleteLater();
            if (onShown) onShown();
        });
        fade->start(QAbstractAnimation::DeleteWhenStopped);
    });
}
