// Conversions between mats::Json and Qt JSON / strings.
#pragma once
#include <QJsonValue>
#include <QJsonObject>
#include <QJsonArray>
#include <QString>
#include <QVariant>

#include "mats/core/Json.h"

namespace mats::gui {

QJsonValue toQJson(const mats::Json& j);
QJsonObject toQJsonObject(const mats::Json& j);   // empty object if j is not an object
mats::Json fromQJson(const QJsonValue& v);
mats::Json fromQJson(const QJsonObject& o);
QString jsonToQString(const mats::Json& j, int indent = 2);
mats::Json jsonFromQString(const QString& text, QString* error = nullptr);
QVariant jsonToVariant(const mats::Json& j);      // scalar values only (others -> dump string)

}  // namespace mats::gui
