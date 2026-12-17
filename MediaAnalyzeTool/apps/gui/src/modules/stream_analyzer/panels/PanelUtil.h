// Small shared helpers for the Stream Analyzer panels (kind colours / icons, badge painting, number formatting).
#pragma once
#include <QColor>
#include <QIcon>
#include <QRectF>
#include <QString>

#include "modules/stream_analyzer/model/AnalyzerModel.h"

class QPainter;

namespace mats::gui::sa {

QColor kindColor(PidKind kind);
// Small rounded square icon with a letter (V/A/S/T/D/SI/N) in the kind colour; cached.
QIcon kindIcon(PidKind kind);
// TV / radio service icon.
QIcon serviceIcon(bool radio, const QColor& color = QColor());
QString pidLabel(int pid);  // "0x0100 (256)"
// Paints a rounded badge (text on a tinted background) at `pos` (top-left) and returns its width.
qreal paintBadge(QPainter& p, const QPointF& pos, const QString& text, const QColor& color, qreal height = 16.0);

}  // namespace mats::gui::sa
