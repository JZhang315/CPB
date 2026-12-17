// Qt 5.15 / Qt 6 compatibility helpers. Keep every version-dependent API behind these shims so the rest
// of the GUI stays free of QT_VERSION checks.
#pragma once
#include <QtGlobal>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPointF>
#include <QString>
#include <QStringView>

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QEnterEvent>
using MatsEnterEvent = QEnterEvent;
#else
#include <QEvent>
using MatsEnterEvent = QEvent;
#endif

namespace mats::gui::compat {

// Local (widget) position of a mouse event as QPointF.
inline QPointF pos(const QMouseEvent* e) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
  return e->position();
#else
  return e->localPos();
#endif
}

// Local (widget) position of a wheel event as QPointF.
inline QPointF pos(const QWheelEvent* e) {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
  return e->position();
#else
  return QPointF(e->pos());
#endif
}

// Global position of a mouse event.
inline QPointF globalPos(const QMouseEvent* e) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
  return e->globalPosition();
#else
  return e->screenPos();
#endif
}

// Returns the integer size of a Qt container as int (qsizetype in Qt 6, int in Qt 5).
template <typename Container>
inline int count(const Container& c) {
  return static_cast<int>(c.size());
}

inline Qt::SplitBehavior skipEmptyParts() { return Qt::SkipEmptyParts; }

}  // namespace mats::gui::compat
