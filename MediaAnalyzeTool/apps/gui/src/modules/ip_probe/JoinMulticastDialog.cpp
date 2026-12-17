#include "modules/ip_probe/JoinMulticastDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkInterface>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"

namespace mats::gui::ipprobe {

JoinMulticastDialog::JoinMulticastDialog(QWidget* parent) : QDialog(parent) {
  setWindowTitle(tr("Join multicast - IP Probe (ST 2110)"));
  auto* v = new QVBoxLayout(this);
  auto* f = new QFormLayout();
  endpoints_ = new QPlainTextEdit(this);
  endpoints_->setPlaceholderText(tr("239.1.1.1:5004\n239.1.1.2:5004\n224.0.1.129:319"));
  endpoints_->setMinimumSize(320, 110);
  endpoints_->setTabChangesFocus(true);
  f->addRow(tr("Groups (group:port, one per line)"), endpoints_);
  iface_ = new QComboBox(this);
  iface_->setEditable(true);
  iface_->addItem(tr("(OS default)"), QString());
  const auto ifaces = QNetworkInterface::allInterfaces();
  for (const QNetworkInterface& ni : ifaces) {
    if (!(ni.flags() & QNetworkInterface::IsUp)) continue;
    for (const QNetworkAddressEntry& e : ni.addressEntries()) {
      if (e.ip().protocol() != QAbstractSocket::IPv4Protocol) continue;
      iface_->addItem(QStringLiteral("%1  (%2)").arg(e.ip().toString(), ni.humanReadableName()), e.ip().toString());
    }
  }
  f->addRow(tr("Interface"), iface_);
  source_ = new QLineEdit(this);
  source_->setPlaceholderText(tr("any source (ASM)"));
  f->addRow(tr("SSM source"), source_);
  v->addLayout(f);
  auto* note = new QLabel(tr("Live input uses software receive timestamps (kernel SO_TIMESTAMPNS on Linux, QueryPerformanceCounter "
                             "on Windows; no NIC hardware timestamps). Every ST 2110-21 timing value (TRO, VRX, CINST, PIT) and "
                             "the PTP offset is then an estimate and is labelled as such."),
                          this);
  note->setWordWrap(true);
  note->setObjectName(QStringLiteral("placeholderNote"));
  v->addWidget(note);
  error_ = new QLabel(this);
  error_->setStyleSheet(QStringLiteral("color:%1;").arg(ThemeManager::instance().error().name()));
  error_->setVisible(false);
  v->addWidget(error_);
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  bb->button(QDialogButtonBox::Ok)->setText(tr("Join"));
  connect(bb, &QDialogButtonBox::accepted, this, &JoinMulticastDialog::accept);
  connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
  v->addWidget(bb);
}

void JoinMulticastDialog::setEndpoints(const QStringList& endpoints) { endpoints_->setPlainText(endpoints.join(QLatin1Char('\n'))); }

QStringList JoinMulticastDialog::endpoints() const {
  return endpoints_->toPlainText().split(QRegularExpression(QStringLiteral("[\\s,;]+")), compat::skipEmptyParts());
}

void JoinMulticastDialog::setInterface(const QString& ip) {
  const int i = iface_->findData(ip);
  if (i >= 0)
    iface_->setCurrentIndex(i);
  else if (!ip.isEmpty())
    iface_->setEditText(ip);
}

QString JoinMulticastDialog::interfaceIp() const {
  const int i = iface_->currentIndex();
  if (i >= 0 && iface_->itemText(i) == iface_->currentText()) return iface_->itemData(i).toString();
  QString t = iface_->currentText().trimmed();
  const int sp = t.indexOf(QLatin1Char(' '));
  if (sp > 0) t = t.left(sp);
  return t.startsWith(QLatin1Char('(')) ? QString() : t;
}

void JoinMulticastDialog::setSourceIp(const QString& ip) { source_->setText(ip); }

QString JoinMulticastDialog::sourceIp() const { return source_->text().trimmed(); }

bool JoinMulticastDialog::validate(const QStringList& endpoints, QString* bad) {
  static const QRegularExpression re(QStringLiteral("^(\\d{1,3})\\.(\\d{1,3})\\.(\\d{1,3})\\.(\\d{1,3}):(\\d{1,5})$"));
  for (const QString& e : endpoints) {
    const QRegularExpressionMatch m = re.match(e);
    bool ok = m.hasMatch();
    for (int i = 1; ok && i <= 4; ++i) ok = m.captured(i).toInt() <= 255;
    ok = ok && m.captured(5).toInt() > 0 && m.captured(5).toInt() <= 65535;
    if (!ok) {
      if (bad) *bad = e;
      return false;
    }
  }
  return true;
}

void JoinMulticastDialog::accept() {
  const QStringList eps = endpoints();
  QString bad;
  QString err;
  if (eps.isEmpty())
    err = tr("Enter at least one group:port.");
  else if (!validate(eps, &bad))
    err = tr("Invalid endpoint '%1' (expected a.b.c.d:port).").arg(bad);
  else if (!sourceIp().isEmpty() && QHostAddress(sourceIp()).protocol() != QAbstractSocket::IPv4Protocol)
    err = tr("Invalid SSM source address '%1'.").arg(sourceIp());
  else if (!interfaceIp().isEmpty() && QHostAddress(interfaceIp()).protocol() != QAbstractSocket::IPv4Protocol)
    err = tr("Invalid interface address '%1'.").arg(interfaceIp());
  if (!err.isEmpty()) {
    error_->setText(err);
    error_->setVisible(true);
    return;
  }
  QDialog::accept();
}

}  // namespace mats::gui::ipprobe
