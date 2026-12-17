// "Join multicast" dialog of the IP Probe: list of group:port endpoints, local interface, optional SSM source.
#pragma once
#include <QDialog>
#include <QStringList>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;

namespace mats::gui::ipprobe {

class JoinMulticastDialog : public QDialog {
  Q_OBJECT
 public:
  explicit JoinMulticastDialog(QWidget* parent = nullptr);

  void setEndpoints(const QStringList& endpoints);
  QStringList endpoints() const;      // "239.1.1.1:5004" entries (whitespace / comma / newline separated input)
  void setInterface(const QString& ip);
  QString interfaceIp() const;        // "" = OS default
  void setSourceIp(const QString& ip);
  QString sourceIp() const;           // "" = any source (ASM)

  // Validates "a.b.c.d:port" syntax; returns the offending entry in *bad.
  static bool validate(const QStringList& endpoints, QString* bad);

  void accept() override;

 private:
  QPlainTextEdit* endpoints_ = nullptr;
  QComboBox* iface_ = nullptr;
  QLineEdit* source_ = nullptr;
  QLabel* error_ = nullptr;
};

}  // namespace mats::gui::ipprobe
