#include "Icons.h"

#include <QHash>
#include <QPainter>
#include <QSvgRenderer>

namespace icons {

static QString svgBody(const QString& name) {
    static const QHash<QString, QString> bodies = {
        {"dashboard", R"(<rect x="3" y="3" width="7" height="7" rx="1.5"/><rect x="14" y="3" width="7" height="7" rx="1.5"/>
                         <rect x="3" y="14" width="7" height="7" rx="1.5"/><rect x="14" y="14" width="7" height="7" rx="1.5"/>)"},
        {"source", R"(<path d="M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/>)"},
        {"file", R"(<path d="M14 3H6a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V9z"/><path d="M14 3v6h6"/>
                    <path d="M9 14l2 2 4-4"/>)"},
        {"network", R"(<circle cx="12" cy="12" r="2"/><path d="M16.24 7.76a6 6 0 0 1 0 8.49"/><path d="M7.76 16.24a6 6 0 0 1 0-8.49"/>
                       <path d="M19.07 4.93a10 10 0 0 1 0 14.14"/><path d="M4.93 19.07a10 10 0 0 1 0-14.14"/>)"},
        {"buffer", R"(<ellipse cx="12" cy="5.5" rx="8" ry="2.8"/><path d="M4 5.5v13c0 1.55 3.58 2.8 8 2.8s8-1.25 8-2.8v-13"/>
                      <path d="M4 12c0 1.55 3.58 2.8 8 2.8s8-1.25 8-2.8"/>)"},
        {"bitrate", R"(<path d="M3 21h18"/><path d="M6 17V11"/><path d="M10 17V5"/><path d="M14 17V9"/><path d="M18 17V13"/>)"},
        {"timing", R"(<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3 3"/>)"},
        {"hrd", R"(<path d="M4 21v-7"/><path d="M4 10V3"/><path d="M12 21v-9"/><path d="M12 8V3"/><path d="M20 21v-5"/>
                   <path d="M20 12V3"/><path d="M1 14h6"/><path d="M9 8h6"/><path d="M17 16h6"/>)"},
        {"sei", R"(<path d="M21 15a2 2 0 0 1-2 2H7l-4 4V5a2 2 0 0 1 2-2h14a2 2 0 0 1 2 2z"/><path d="M8 9h8"/><path d="M8 13h5"/>)"},
        {"conformance", R"(<circle cx="12" cy="12" r="9"/><path d="M8 12.5l2.8 2.8L16.5 9"/>)"},
        {"check", R"(<circle cx="12" cy="12" r="9"/><path d="M8 12.5l2.8 2.8L16.5 9"/>)"},
        {"warn", R"(<path d="M12 3l9.5 17h-19z"/><path d="M12 10v4"/><path d="M12 17.5v.01"/>)"},
        {"fail", R"(<circle cx="12" cy="12" r="9"/><path d="M9 9l6 6"/><path d="M15 9l-6 6"/>)"},
        {"info", R"(<circle cx="12" cy="12" r="9"/><path d="M12 11v6"/><path d="M12 7.5v.01"/>)"},
        {"play", R"(<path d="M7 4l13 8-13 8z"/>)"},
        {"stop", R"(<rect x="6" y="6" width="12" height="12" rx="1.5"/>)"},
        {"export", R"(<path d="M12 3v12"/><path d="M7 10l5 5 5-5"/><path d="M4 17v2a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2v-2"/>)"},
        {"arrow", R"(<path d="M5 12h14"/><path d="M13 6l6 6-6 6"/>)"},
        {"decoder", R"(<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M3 16l5-5 4 4 3-3 6 6"/><circle cx="15.5" cy="8.5" r="1.5"/>)"},
        {"reset", R"(<path d="M3 12a9 9 0 1 0 3-6.7"/><path d="M3 4v5h5"/>)"},
    };
    return bodies.value(name);
}

QPixmap pixmap(const QString& name, const QColor& color, int size) {
    QString svg;
    if (name == "logo") {
        // CPB logo: green buffer bars
        svg = QStringLiteral(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
            <rect x="2" y="13" width="4" height="9" rx="1" fill="#6cc24a"/>
            <rect x="7.5" y="8" width="4" height="14" rx="1" fill="#6cc24a"/>
            <rect x="13" y="4" width="4" height="18" rx="1" fill="#8fd66f"/>
            <rect x="18.5" y="10" width="3.5" height="12" rx="1" fill="#6cc24a"/>
            <path d="M1.5 6 L8 3 L13.5 2 L21 6" stroke="#e3c14b" stroke-width="1.6" fill="none" stroke-linecap="round"/></svg>)");
    } else {
        const bool filled = name == "play" || name == "stop";
        svg = QStringLiteral(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="%1" stroke="%2"
                    stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">%3</svg>)")
                  .arg(filled ? color.name() : QStringLiteral("none"), color.name(), svgBody(name));
    }
    const qreal dpr = 2.0;
    QPixmap pm(int(size * dpr), int(size * dpr));
    pm.fill(Qt::transparent);
    QSvgRenderer r(svg.toUtf8());
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    r.render(&p);
    p.end();
    pm.setDevicePixelRatio(dpr);
    return pm;
}

QIcon icon(const QString& name, const QColor& color, int size) {
    QIcon ic;
    ic.addPixmap(pixmap(name, color, size), QIcon::Normal);
    ic.addPixmap(pixmap(name, QColor(0xff, 0xff, 0xff), size), QIcon::Selected);
    ic.addPixmap(pixmap(name, QColor(0x6b, 0x73, 0x7d), size), QIcon::Disabled);
    return ic;
}

} // namespace icons
