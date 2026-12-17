// Static list of the analysis modules hosted by the MainWindow (sidebar order) with factories.
//
// Adding a module: implement a ModuleWidget subclass under src/modules/<id>/, add it to the table in
// ModuleRegistry.cpp and list its sources in apps/gui/CMakeLists.txt. The id must match ModuleWidget::moduleId()
// and the icon resource name (resources/icons/<id>.svg).
#pragma once
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>

class QWidget;

namespace mats::gui {

class ModuleWidget;

struct ModuleInfo {
  QString id;            // stable id, also the QSettings key and icon name
  QString title;         // translated display name
  QString shortTitle;    // sidebar label
  QString description;   // one line
  std::function<ModuleWidget*(QWidget* parent)> create;
};

class ModuleRegistry {
 public:
  // All modules in sidebar order.
  static const QVector<ModuleInfo>& modules();
  static QStringList ids();
  static const ModuleInfo* find(const QString& id);
  static int indexOf(const QString& id);  // -1 if unknown
  // Instantiates a module; nullptr for unknown ids.
  static ModuleWidget* create(const QString& id, QWidget* parent = nullptr);
  // Suggests a module for a file/URL by extension / scheme (used when the current module rejects a source).
  static QString suggestModuleFor(const QString& pathOrUrl);
};

}  // namespace mats::gui
