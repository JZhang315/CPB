#pragma once
#include <QDialog>

namespace mats::gui {

class AboutDialog : public QDialog {
  Q_OBJECT
 public:
  explicit AboutDialog(QWidget* parent = nullptr);
  static QString buildInfoText();  // plain text block with versions / features (also used by --version)
};

}  // namespace mats::gui
