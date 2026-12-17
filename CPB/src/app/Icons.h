#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>

namespace icons {

// Names: dashboard, source, buffer, bitrate, timing, hrd, sei, conformance, network, file,
//        play, stop, export, logo, arrow, check, warn, fail, info
QIcon icon(const QString& name, const QColor& color = QColor(0xc9, 0xce, 0xd6), int size = 22);
QPixmap pixmap(const QString& name, const QColor& color, int size);

} // namespace icons
