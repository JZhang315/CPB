#include "app/PreferencesDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkInterface>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include "app/Icons.h"
#include "app/SettingsKeys.h"
#include "app/ThemeManager.h"

namespace mats::gui {

// ------------------------------------------------------------------------------------------- thresholds

const QVector<Etr290Threshold>& Etr290Thresholds::definitions() {
  static const QVector<Etr290Threshold> defs = {
      {"pat_max_interval", "PAT repetition (1.3a)", 500, "ms"},
      {"pmt_max_interval", "PMT repetition (1.5a)", 500, "ms"},
      {"pcr_max_repetition", "PCR repetition (2.3a)", 40, "ms"},
      {"pcr_max_discontinuity", "PCR discontinuity (2.3)", 100, "ms"},
      {"pcr_max_accuracy", "PCR accuracy (2.4)", 500, "ns"},
      {"pts_max_interval", "PTS repetition (2.5)", 700, "ms"},
      {"pid_timeout", "PID timeout (1.6)", 5, "s"},
      {"sdt_max_interval", "SDT repetition (3.5a)", 2, "s"},
      {"nit_max_interval", "NIT repetition (3.1a)", 10, "s"},
      {"eit_max_interval", "EIT p/f repetition (3.6a)", 2, "s"},
      {"tdt_max_interval", "TDT repetition (3.8)", 30, "s"},
  };
  return defs;
}

double Etr290Thresholds::value(const QString& key) {
  QSettings s;
  for (const auto& d : definitions()) {
    if (key == QLatin1String(d.key)) return s.value(QLatin1String(keys::kEtr290Prefix) + key, d.defaultValue).toDouble();
  }
  return s.value(QLatin1String(keys::kEtr290Prefix) + key, 0.0).toDouble();
}

void Etr290Thresholds::setValue(const QString& key, double v) {
  QSettings s;
  s.setValue(QLatin1String(keys::kEtr290Prefix) + key, v);
}

void Etr290Thresholds::restoreDefaults() {
  QSettings s;
  for (const auto& d : definitions()) s.remove(QLatin1String(keys::kEtr290Prefix) + QLatin1String(d.key));
}

// ------------------------------------------------------------------------------------------- dialog

PreferencesDialog::PreferencesDialog(QWidget* parent) : QDialog(parent) {
  setWindowTitle(tr("Preferences"));
  setWindowIcon(Icons::icon(QStringLiteral("settings")));
  auto* layout = new QVBoxLayout(this);
  auto* body = new QHBoxLayout();
  list_ = new QListWidget(this);
  list_->setFixedWidth(140);
  pages_ = new QStackedWidget(this);
  struct Page {
    const char* name;
    QWidget* w;
  };
  const Page pages[] = {{"General", buildGeneralPage()},
                        {"Analysis", buildAnalysisPage()},
                        {"Network", buildNetworkPage()},
                        {"Monitoring", buildMonitoringPage()},
                        {"Paths", buildPathsPage()}};
  for (const auto& p : pages) {
    list_->addItem(tr(p.name));
    pages_->addWidget(p.w);
  }
  body->addWidget(list_);
  body->addWidget(pages_, 1);
  layout->addLayout(body, 1);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this);
  layout->addWidget(buttons);
  connect(list_, &QListWidget::currentRowChanged, pages_, &QStackedWidget::setCurrentIndex);
  connect(buttons, &QDialogButtonBox::accepted, this, [this]() {
    save();
    accept();
  });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &PreferencesDialog::save);
  list_->setCurrentRow(0);
  load();
  resize(720, 480);
}

void PreferencesDialog::showPage(const QString& name) {
  for (int i = 0; i < list_->count(); ++i)
    if (list_->item(i)->text() == name) list_->setCurrentRow(i);
}

QWidget* PreferencesDialog::buildGeneralPage() {
  auto* w = new QWidget(this);
  auto* f = new QFormLayout(w);
  theme_ = new QComboBox(w);
  for (const QString& t : ThemeManager::availableThemes()) theme_->addItem(t);
  f->addRow(tr("Theme:"), theme_);
  language_ = new QComboBox(w);
  language_->addItem(tr("English (system)"), QStringLiteral("en"));
  language_->setToolTip(tr("Additional translations are a roadmap item."));
  f->addRow(tr("Language:"), language_);
  recentCount_ = new QSpinBox(w);
  recentCount_->setRange(1, 30);
  f->addRow(tr("Recent files:"), recentCount_);
  restoreSession_ = new QCheckBox(tr("Restore last module and window layout on start"), w);
  f->addRow(QString(), restoreSession_);
  return w;
}

QWidget* PreferencesDialog::buildAnalysisPage() {
  auto* w = new QWidget(this);
  auto* v = new QVBoxLayout(w);
  v->addWidget(new QLabel(tr("ETR 290 (TR 101 290) measurement thresholds. Values are read by the TS analyser when an "
                             "analysis starts."),
                          w));
  thresholds_ = new QTableWidget(w);
  thresholds_->setColumnCount(4);
  thresholds_->setHorizontalHeaderLabels({tr("Parameter"), tr("Value"), tr("Unit"), tr("Default")});
  thresholds_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  thresholds_->verticalHeader()->setVisible(false);
  thresholds_->setRowCount(Etr290Thresholds::definitions().size());
  int r = 0;
  for (const auto& d : Etr290Thresholds::definitions()) {
    auto* name = new QTableWidgetItem(QLatin1String(d.label));
    name->setFlags(name->flags() & ~Qt::ItemIsEditable);
    name->setData(Qt::UserRole, QLatin1String(d.key));
    thresholds_->setItem(r, 0, name);
    auto* val = new QTableWidgetItem(QString::number(d.defaultValue));
    val->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    thresholds_->setItem(r, 1, val);
    auto* unit = new QTableWidgetItem(QLatin1String(d.unit));
    unit->setFlags(unit->flags() & ~Qt::ItemIsEditable);
    thresholds_->setItem(r, 2, unit);
    auto* def = new QTableWidgetItem(QString::number(d.defaultValue));
    def->setFlags(def->flags() & ~Qt::ItemIsEditable);
    def->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    thresholds_->setItem(r, 3, def);
    ++r;
  }
  v->addWidget(thresholds_, 1);
  auto* restore = new QPushButton(Icons::icon(QStringLiteral("reset")), tr("Restore defaults"), w);
  connect(restore, &QPushButton::clicked, this, [this]() {
    for (int i = 0; i < thresholds_->rowCount(); ++i) thresholds_->item(i, 1)->setText(thresholds_->item(i, 3)->text());
  });
  auto* h = new QHBoxLayout();
  h->addStretch(1);
  h->addWidget(restore);
  v->addLayout(h);
  return w;
}

QWidget* PreferencesDialog::buildNetworkPage() {
  auto* w = new QWidget(this);
  auto* f = new QFormLayout(w);
  bufferKb_ = new QSpinBox(w);
  bufferKb_->setRange(64, 262144);
  bufferKb_->setSingleStep(256);
  bufferKb_->setSuffix(tr(" KB"));
  f->addRow(tr("Default UDP/RTP socket buffer:"), bufferKb_);
  srtLatency_ = new QSpinBox(w);
  srtLatency_->setRange(20, 10000);
  srtLatency_->setSuffix(tr(" ms"));
  f->addRow(tr("Default SRT latency:"), srtLatency_);
  interface_ = new QComboBox(w);
  interface_->addItem(tr("(default route)"), QString());
  for (const QNetworkInterface& ifc : QNetworkInterface::allInterfaces()) {
    if (!(ifc.flags() & QNetworkInterface::IsUp)) continue;
    for (const QNetworkAddressEntry& e : ifc.addressEntries())
      if (e.ip().protocol() == QAbstractSocket::IPv4Protocol)
        interface_->addItem(QStringLiteral("%1 (%2)").arg(ifc.humanReadableName(), e.ip().toString()), e.ip().toString());
  }
  f->addRow(tr("Default multicast interface:"), interface_);
  return w;
}

QWidget* PreferencesDialog::buildMonitoringPage() {
  auto* w = new QWidget(this);
  auto* v = new QVBoxLayout(w);
  v->addWidget(new QLabel(tr("SNMP v2c trap targets"), w));
  snmpTargets_ = new QTableWidget(0, 3, w);
  snmpTargets_->setHorizontalHeaderLabels({tr("Host"), tr("Port"), tr("Community")});
  snmpTargets_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  snmpTargets_->verticalHeader()->setVisible(false);
  v->addWidget(snmpTargets_, 1);
  auto* h = new QHBoxLayout();
  auto* add = new QPushButton(Icons::icon(QStringLiteral("add")), tr("Add"), w);
  auto* remove = new QPushButton(Icons::icon(QStringLiteral("remove")), tr("Remove"), w);
  h->addWidget(add);
  h->addWidget(remove);
  h->addStretch(1);
  v->addLayout(h);
  connect(add, &QPushButton::clicked, this, [this]() {
    const int r = snmpTargets_->rowCount();
    snmpTargets_->insertRow(r);
    snmpTargets_->setItem(r, 0, new QTableWidgetItem(QStringLiteral("127.0.0.1")));
    snmpTargets_->setItem(r, 1, new QTableWidgetItem(QStringLiteral("162")));
    snmpTargets_->setItem(r, 2, new QTableWidgetItem(QStringLiteral("public")));
  });
  connect(remove, &QPushButton::clicked, this, [this]() {
    if (snmpTargets_->currentRow() >= 0) snmpTargets_->removeRow(snmpTargets_->currentRow());
  });
  auto* f = new QFormLayout();
  statusPort_ = new QSpinBox(w);
  statusPort_->setRange(0, 65535);
  statusPort_->setSpecialValueText(tr("disabled"));
  f->addRow(tr("Status HTTP port:"), statusPort_);
  auto* dirRow = new QHBoxLayout();
  reportDir_ = new QLineEdit(w);
  dirRow->addWidget(reportDir_, 1);
  auto* browse = new QPushButton(tr("Browse..."), w);
  dirRow->addWidget(browse);
  connect(browse, &QPushButton::clicked, this, [this]() {
    const QString d = QFileDialog::getExistingDirectory(this, tr("Report directory"), reportDir_->text());
    if (!d.isEmpty()) reportDir_->setText(d);
  });
  f->addRow(tr("Report directory:"), dirRow);
  v->addLayout(f);
  return w;
}

QWidget* PreferencesDialog::buildPathsPage() {
  auto* w = new QWidget(this);
  auto* f = new QFormLayout(w);
  auto makeRow = [this, w, f](const QString& label, QLineEdit** edit, bool dir, const QString& filter) {
    auto* row = new QHBoxLayout();
    *edit = new QLineEdit(w);
    row->addWidget(*edit, 1);
    auto* browse = new QPushButton(tr("Browse..."), w);
    row->addWidget(browse);
    QLineEdit* e = *edit;
    connect(browse, &QPushButton::clicked, this, [this, e, dir, filter]() {
      const QString p = dir ? QFileDialog::getExistingDirectory(this, tr("Select directory"), e->text())
                            : QFileDialog::getOpenFileName(this, tr("Select file"), e->text(), filter);
      if (!p.isEmpty()) e->setText(p);
    });
    f->addRow(label, row);
  };
  makeRow(tr("ffmpeg executable (VMAF fallback):"), &ffmpegPath_, false, tr("Executables (*)"));
  makeRow(tr("VMAF model:"), &vmafModelPath_, false, tr("VMAF models (*.json *.pkl);;All files (*)"));
  makeRow(tr("QC profiles directory:"), &profilesDir_, true, QString());
  f->addRow(QString(), new QLabel(tr("Leave empty to use the bundled defaults / PATH lookup."), w));
  return w;
}

void PreferencesDialog::load() {
  QSettings s;
  theme_->setCurrentText(s.value(QLatin1String(keys::kTheme), ThemeManager::defaultTheme()).toString());
  recentCount_->setValue(s.value(QLatin1String(keys::kRecentCount), 10).toInt());
  restoreSession_->setChecked(s.value(QLatin1String(keys::kRestoreSession), true).toBool());
  for (int i = 0; i < thresholds_->rowCount(); ++i) {
    const QString key = thresholds_->item(i, 0)->data(Qt::UserRole).toString();
    thresholds_->item(i, 1)->setText(QString::number(Etr290Thresholds::value(key)));
  }
  bufferKb_->setValue(s.value(QLatin1String(keys::kNetBufferKb), 4096).toInt());
  srtLatency_->setValue(s.value(QLatin1String(keys::kNetSrtLatency), 120).toInt());
  const int ifIdx = interface_->findData(s.value(QLatin1String(keys::kNetInterface)).toString());
  interface_->setCurrentIndex(ifIdx >= 0 ? ifIdx : 0);
  snmpTargets_->setRowCount(0);
  const QJsonArray targets = QJsonDocument::fromJson(s.value(QLatin1String(keys::kSnmpTargets)).toByteArray()).array();
  for (const QJsonValue& v : targets) {
    const QJsonObject o = v.toObject();
    const int r = snmpTargets_->rowCount();
    snmpTargets_->insertRow(r);
    snmpTargets_->setItem(r, 0, new QTableWidgetItem(o.value(QStringLiteral("host")).toString()));
    snmpTargets_->setItem(r, 1, new QTableWidgetItem(QString::number(o.value(QStringLiteral("port")).toInt(162))));
    snmpTargets_->setItem(r, 2, new QTableWidgetItem(o.value(QStringLiteral("community")).toString(QStringLiteral("public"))));
  }
  statusPort_->setValue(s.value(QLatin1String(keys::kStatusHttpPort), 0).toInt());
  reportDir_->setText(s.value(QLatin1String(keys::kReportDir)).toString());
  ffmpegPath_->setText(s.value(QLatin1String(keys::kFfmpegPath)).toString());
  vmafModelPath_->setText(s.value(QLatin1String(keys::kVmafModelPath)).toString());
  profilesDir_->setText(s.value(QLatin1String(keys::kProfilesDir)).toString());
}

void PreferencesDialog::save() {
  QSettings s;
  const QString oldTheme = s.value(QLatin1String(keys::kTheme), ThemeManager::defaultTheme()).toString();
  s.setValue(QLatin1String(keys::kTheme), theme_->currentText());
  s.setValue(QLatin1String(keys::kLanguage), language_->currentData().toString());
  s.setValue(QLatin1String(keys::kRecentCount), recentCount_->value());
  s.setValue(QLatin1String(keys::kRestoreSession), restoreSession_->isChecked());
  for (int i = 0; i < thresholds_->rowCount(); ++i) {
    const QString key = thresholds_->item(i, 0)->data(Qt::UserRole).toString();
    bool ok = false;
    const double v = thresholds_->item(i, 1)->text().toDouble(&ok);
    if (ok) Etr290Thresholds::setValue(key, v);
  }
  s.setValue(QLatin1String(keys::kNetBufferKb), bufferKb_->value());
  s.setValue(QLatin1String(keys::kNetSrtLatency), srtLatency_->value());
  s.setValue(QLatin1String(keys::kNetInterface), interface_->currentData().toString());
  QJsonArray targets;
  for (int r = 0; r < snmpTargets_->rowCount(); ++r) {
    QJsonObject o;
    o.insert(QStringLiteral("host"), snmpTargets_->item(r, 0) ? snmpTargets_->item(r, 0)->text() : QString());
    o.insert(QStringLiteral("port"), snmpTargets_->item(r, 1) ? snmpTargets_->item(r, 1)->text().toInt() : 162);
    o.insert(QStringLiteral("community"), snmpTargets_->item(r, 2) ? snmpTargets_->item(r, 2)->text() : QStringLiteral("public"));
    targets.append(o);
  }
  s.setValue(QLatin1String(keys::kSnmpTargets), QJsonDocument(targets).toJson(QJsonDocument::Compact));
  s.setValue(QLatin1String(keys::kStatusHttpPort), statusPort_->value());
  s.setValue(QLatin1String(keys::kReportDir), reportDir_->text());
  s.setValue(QLatin1String(keys::kFfmpegPath), ffmpegPath_->text());
  s.setValue(QLatin1String(keys::kVmafModelPath), vmafModelPath_->text());
  s.setValue(QLatin1String(keys::kProfilesDir), profilesDir_->text());
  if (oldTheme != theme_->currentText()) Q_EMIT themeChanged(theme_->currentText());
  Q_EMIT settingsChanged();
}

}  // namespace mats::gui
