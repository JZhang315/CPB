#include "app/JsonConvert.h"

#include <QJsonDocument>

#include <cmath>

namespace mats::gui {

QJsonValue toQJson(const mats::Json& j) {
  switch (j.type()) {
    case mats::Json::Type::Null: return QJsonValue(QJsonValue::Null);
    case mats::Json::Type::Bool: return QJsonValue(j.asBool());
    case mats::Json::Type::Number: return QJsonValue(j.asDouble());
    case mats::Json::Type::String: return QJsonValue(QString::fromStdString(j.asString()));
    case mats::Json::Type::Array: {
      QJsonArray a;
      for (const auto& item : j.asArray()) a.append(toQJson(item));
      return a;
    }
    case mats::Json::Type::Object: return toQJsonObject(j);
  }
  return QJsonValue();
}

QJsonObject toQJsonObject(const mats::Json& j) {
  QJsonObject o;
  if (!j.isObject()) return o;
  for (const auto& kv : j.asObject()) o.insert(QString::fromStdString(kv.first), toQJson(kv.second));
  return o;
}

mats::Json fromQJson(const QJsonValue& v) {
  switch (v.type()) {
    case QJsonValue::Null:
    case QJsonValue::Undefined: return mats::Json();
    case QJsonValue::Bool: return mats::Json(v.toBool());
    case QJsonValue::Double: return mats::Json(v.toDouble());
    case QJsonValue::String: return mats::Json(v.toString().toStdString());
    case QJsonValue::Array: {
      mats::Json a = mats::Json::array();
      const QJsonArray arr = v.toArray();
      for (const auto& item : arr) a.push_back(fromQJson(item));
      return a;
    }
    case QJsonValue::Object: return fromQJson(v.toObject());
  }
  return mats::Json();
}

mats::Json fromQJson(const QJsonObject& o) {
  mats::Json j = mats::Json::object();
  for (auto it = o.begin(); it != o.end(); ++it) j.set(it.key().toStdString(), fromQJson(it.value()));
  return j;
}

QString jsonToQString(const mats::Json& j, int indent) { return QString::fromStdString(j.dump(indent)); }

mats::Json jsonFromQString(const QString& text, QString* error) {
  std::string err;
  mats::Json j = mats::Json::parse(text.toStdString(), &err);
  if (error) *error = QString::fromStdString(err);
  return j;
}

QVariant jsonToVariant(const mats::Json& j) {
  switch (j.type()) {
    case mats::Json::Type::Null: return QVariant();
    case mats::Json::Type::Bool: return QVariant(j.asBool());
    case mats::Json::Type::Number: {
      const double d = j.asDouble();
      if (d == double(qint64(d)) && std::abs(d) < 9.0e15) return QVariant(qint64(d));
      return QVariant(d);
    }
    case mats::Json::Type::String: return QVariant(QString::fromStdString(j.asString()));
    default: return QVariant(QString::fromStdString(j.dump()));
  }
}

}  // namespace mats::gui
