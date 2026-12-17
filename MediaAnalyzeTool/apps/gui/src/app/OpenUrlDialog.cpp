#include "app/OpenUrlDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkInterface>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

#include "app/Icons.h"
#include "app/SettingsKeys.h"

namespace mats::gui {

namespace {
enum Page { PageUdp = 0, PageSrt, PageHttp, PageDvb, PageNdi, PageFile };
}

QStringList OpenUrlDialog::schemes() {
  return {QStringLiteral("udp"),  QStringLiteral("rtp"),  QStringLiteral("srt"), QStringLiteral("http"),
          QStringLiteral("https"), QStringLiteral("hls"), QStringLiteral("dash"), QStringLiteral("rtmp"),
          QStringLiteral("dvb"),  QStringLiteral("ndi"),  QStringLiteral("file")};
}

QStringList OpenUrlDialog::history() {
  QSettings s;
  return s.value(QLatin1String(keys::kRecentUrls)).toStringList();
}

void OpenUrlDialog::addToHistory(const QString& url, int maxEntries) {
  if (url.isEmpty()) return;
  QSettings s;
  QStringList h = s.value(QLatin1String(keys::kRecentUrls)).toStringList();
  h.removeAll(url);
  h.prepend(url);
  while (h.size() > maxEntries) h.removeLast();
  s.setValue(QLatin1String(keys::kRecentUrls), h);
}

QStringList OpenUrlDialog::interfaceAddresses() {
  QStringList out;
  for (const QNetworkInterface& ifc : QNetworkInterface::allInterfaces()) {
    if (!(ifc.flags() & QNetworkInterface::IsUp)) continue;
    for (const QNetworkAddressEntry& e : ifc.addressEntries()) {
      if (e.ip().protocol() == QAbstractSocket::IPv4Protocol) out << e.ip().toString();
    }
  }
  return out;
}

OpenUrlDialog::OpenUrlDialog(QWidget* parent) : QDialog(parent) {
  setWindowTitle(tr("Open URL"));
  setWindowIcon(Icons::icon(QStringLiteral("url")));
  buildUi();
  resize(560, sizeHint().height());
}

int OpenUrlDialog::pageForScheme(const QString& scheme) const {
  if (scheme == QLatin1String("udp") || scheme == QLatin1String("rtp")) return PageUdp;
  if (scheme == QLatin1String("srt")) return PageSrt;
  if (scheme == QLatin1String("dvb")) return PageDvb;
  if (scheme == QLatin1String("ndi")) return PageNdi;
  if (scheme == QLatin1String("file")) return PageFile;
  return PageHttp;
}

void OpenUrlDialog::buildUi() {
  auto* layout = new QVBoxLayout(this);

  auto* top = new QFormLayout();
  historyCombo_ = new QComboBox(this);
  historyCombo_->setEditable(false);
  historyCombo_->addItem(tr("(recent URLs)"));
  for (const QString& h : history()) historyCombo_->addItem(h);
  top->addRow(tr("History:"), historyCombo_);
  schemeCombo_ = new QComboBox(this);
  for (const QString& s : schemes()) schemeCombo_->addItem(s);
  top->addRow(tr("Scheme:"), schemeCombo_);
  layout->addLayout(top);

  pages_ = new QStackedWidget(this);
  // --- UDP / RTP
  {
    auto* w = new QWidget(this);
    auto* f = new QFormLayout(w);
    udpAddress_ = new QLineEdit(QStringLiteral("239.1.1.1"), w);
    udpAddress_->setPlaceholderText(tr("multicast group or unicast address, e.g. 239.1.1.1"));
    f->addRow(tr("Address:"), udpAddress_);
    udpPort_ = new QSpinBox(w);
    udpPort_->setRange(1, 65535);
    udpPort_->setValue(1234);
    f->addRow(tr("Port:"), udpPort_);
    udpSource_ = new QLineEdit(w);
    udpSource_->setPlaceholderText(tr("optional source address (SSM / IGMPv3)"));
    f->addRow(tr("SSM source:"), udpSource_);
    udpInterface_ = new QComboBox(w);
    udpInterface_->setEditable(true);
    udpInterface_->addItem(tr("(default)"), QString());
    for (const QNetworkInterface& ifc : QNetworkInterface::allInterfaces()) {
      if (!(ifc.flags() & QNetworkInterface::IsUp)) continue;
      for (const QNetworkAddressEntry& e : ifc.addressEntries()) {
        if (e.ip().protocol() != QAbstractSocket::IPv4Protocol) continue;
        udpInterface_->addItem(QStringLiteral("%1 (%2)").arg(ifc.humanReadableName(), e.ip().toString()), e.ip().toString());
      }
    }
    f->addRow(tr("Interface:"), udpInterface_);
    udpBufferKb_ = new QSpinBox(w);
    udpBufferKb_->setRange(64, 262144);
    udpBufferKb_->setSingleStep(256);
    udpBufferKb_->setSuffix(tr(" KB"));
    QSettings s;
    udpBufferKb_->setValue(s.value(QLatin1String(keys::kNetBufferKb), 4096).toInt());
    f->addRow(tr("Socket buffer:"), udpBufferKb_);
    pages_->addWidget(w);
  }
  // --- SRT
  {
    auto* w = new QWidget(this);
    auto* f = new QFormLayout(w);
    srtHost_ = new QLineEdit(w);
    srtHost_->setPlaceholderText(tr("remote host (caller) or 0.0.0.0 (listener)"));
    f->addRow(tr("Host:"), srtHost_);
    srtPort_ = new QSpinBox(w);
    srtPort_->setRange(1, 65535);
    srtPort_->setValue(9000);
    f->addRow(tr("Port:"), srtPort_);
    srtMode_ = new QComboBox(w);
    srtMode_->addItems({QStringLiteral("caller"), QStringLiteral("listener"), QStringLiteral("rendezvous")});
    f->addRow(tr("Mode:"), srtMode_);
    srtLatency_ = new QSpinBox(w);
    srtLatency_->setRange(20, 10000);
    QSettings s;
    srtLatency_->setValue(s.value(QLatin1String(keys::kNetSrtLatency), 120).toInt());
    srtLatency_->setSuffix(tr(" ms"));
    f->addRow(tr("Latency:"), srtLatency_);
    srtPassphrase_ = new QLineEdit(w);
    srtPassphrase_->setEchoMode(QLineEdit::Password);
    srtPassphrase_->setPlaceholderText(tr("optional, 10-79 characters"));
    f->addRow(tr("Passphrase:"), srtPassphrase_);
    srtStreamId_ = new QLineEdit(w);
    srtStreamId_->setPlaceholderText(tr("optional streamid"));
    f->addRow(tr("Stream ID:"), srtStreamId_);
    pages_->addWidget(w);
  }
  // --- HTTP(S) / HLS / DASH / RTMP
  {
    auto* w = new QWidget(this);
    auto* f = new QFormLayout(w);
    httpUrl_ = new QLineEdit(w);
    httpUrl_->setPlaceholderText(tr("https://host/path/master.m3u8  |  https://host/manifest.mpd  |  rtmp://host/app/stream"));
    f->addRow(tr("URL:"), httpUrl_);
    httpBufferKb_ = new QSpinBox(w);
    httpBufferKb_->setRange(64, 262144);
    httpBufferKb_->setSingleStep(256);
    httpBufferKb_->setValue(2048);
    httpBufferKb_->setSuffix(tr(" KB"));
    f->addRow(tr("Buffer:"), httpBufferKb_);
    f->addRow(QString(), new QLabel(tr("HLS and DASH playlists are detected from the URL (.m3u8 / .mpd); the scheme field only "
                                       "selects http/https/rtmp."),
                                    w));
    pages_->addWidget(w);
  }
  // --- DVB
  {
    auto* w = new QWidget(this);
    auto* f = new QFormLayout(w);
    dvbAdapter_ = new QSpinBox(w);
    dvbAdapter_->setRange(0, 63);
    f->addRow(tr("Adapter:"), dvbAdapter_);
    dvbFrontend_ = new QSpinBox(w);
    dvbFrontend_->setRange(0, 15);
    f->addRow(tr("Frontend:"), dvbFrontend_);
    dvbDelsys_ = new QComboBox(w);
    dvbDelsys_->addItems({QStringLiteral("dvbt"), QStringLiteral("dvbt2"), QStringLiteral("dvbc"), QStringLiteral("dvbs"),
                          QStringLiteral("dvbs2"), QStringLiteral("atsc"), QStringLiteral("isdbt")});
    dvbDelsys_->setCurrentIndex(1);
    f->addRow(tr("Delivery system:"), dvbDelsys_);
    dvbFrequency_ = new QSpinBox(w);
    dvbFrequency_->setRange(1000, 20000000);
    dvbFrequency_->setValue(474000);
    dvbFrequency_->setSuffix(tr(" kHz"));
    dvbFrequency_->setGroupSeparatorShown(true);
    f->addRow(tr("Frequency:"), dvbFrequency_);
    dvbBandwidth_ = new QComboBox(w);
    dvbBandwidth_->addItems({QStringLiteral("8"), QStringLiteral("7"), QStringLiteral("6"), QStringLiteral("5"),
                             QStringLiteral("10"), QStringLiteral("1.7")});
    f->addRow(tr("Bandwidth (MHz):"), dvbBandwidth_);
    dvbPlp_ = new QSpinBox(w);
    dvbPlp_->setRange(-1, 255);
    dvbPlp_->setValue(0);
    dvbPlp_->setSpecialValueText(tr("auto"));
    f->addRow(tr("PLP (T2):"), dvbPlp_);
    dvbSymbolRate_ = new QSpinBox(w);
    dvbSymbolRate_->setRange(0, 100000);
    dvbSymbolRate_->setValue(27500);
    dvbSymbolRate_->setSuffix(tr(" kSym/s"));
    f->addRow(tr("Symbol rate (S/C):"), dvbSymbolRate_);
    dvbPolarization_ = new QComboBox(w);
    dvbPolarization_->addItems({QStringLiteral("h"), QStringLiteral("v"), QStringLiteral("l"), QStringLiteral("r")});
    f->addRow(tr("Polarisation (S):"), dvbPolarization_);
    dvbModulation_ = new QComboBox(w);
    dvbModulation_->addItems({QStringLiteral("auto"), QStringLiteral("qpsk"), QStringLiteral("8psk"), QStringLiteral("qam16"),
                              QStringLiteral("qam64"), QStringLiteral("qam256")});
    f->addRow(tr("Modulation:"), dvbModulation_);
    pages_->addWidget(w);
  }
  // --- NDI
  {
    auto* w = new QWidget(this);
    auto* f = new QFormLayout(w);
    ndiSource_ = new QLineEdit(w);
    ndiSource_->setPlaceholderText(tr("NDI source name, e.g. MACHINE (Camera 1)"));
    f->addRow(tr("Source:"), ndiSource_);
    f->addRow(QString(), new QLabel(tr("Requires a build with the NDI SDK (MATS_WITH_NDI)."), w));
    pages_->addWidget(w);
  }
  // --- File
  {
    auto* w = new QWidget(this);
    auto* f = new QFormLayout(w);
    auto* row = new QHBoxLayout();
    filePath_ = new QLineEdit(w);
    row->addWidget(filePath_, 1);
    auto* browse = new QPushButton(tr("Browse..."), w);
    row->addWidget(browse);
    f->addRow(tr("Path:"), row);
    connect(browse, &QPushButton::clicked, this, [this]() {
      const QString p = QFileDialog::getOpenFileName(this, tr("Open file"));
      if (!p.isEmpty()) filePath_->setText(p);
    });
    pages_->addWidget(w);
  }
  layout->addWidget(pages_);

  preview_ = new QLabel(this);
  preview_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  preview_->setWordWrap(true);
  preview_->setObjectName(QStringLiteral("statusLabel"));
  layout->addWidget(preview_);

  buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  buttons_->button(QDialogButtonBox::Ok)->setText(tr("Open"));
  layout->addWidget(buttons_);
  connect(buttons_, &QDialogButtonBox::accepted, this, [this]() {
    addToHistory(url());
    accept();
  });
  connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);

  connect(schemeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
    pages_->setCurrentIndex(pageForScheme(schemeCombo_->currentText()));
    updatePreview();
  });
  connect(historyCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (idx > 0) setUrl(historyCombo_->itemText(idx));
  });
  // any field change -> preview
  for (QLineEdit* le : findChildren<QLineEdit*>()) connect(le, &QLineEdit::textChanged, this, &OpenUrlDialog::updatePreview);
  for (QSpinBox* sb : findChildren<QSpinBox*>()) connect(sb, QOverload<int>::of(&QSpinBox::valueChanged), this, &OpenUrlDialog::updatePreview);
  for (QComboBox* cb : findChildren<QComboBox*>()) {
    if (cb == historyCombo_ || cb == schemeCombo_) continue;
    connect(cb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OpenUrlDialog::updatePreview);
    connect(cb, &QComboBox::editTextChanged, this, &OpenUrlDialog::updatePreview);
  }
  pages_->setCurrentIndex(PageUdp);
  updatePreview();
}

QString OpenUrlDialog::buildUrl() const {
  const QString scheme = schemeCombo_->currentText();
  switch (pageForScheme(scheme)) {
    case PageUdp: {
      QUrl u;
      u.setScheme(scheme);
      u.setHost(udpAddress_->text().trimmed());
      u.setPort(udpPort_->value());
      QUrlQuery q;
      const QString ifaddr = udpInterface_->currentData().toString().isEmpty() && udpInterface_->currentIndex() < 0
                                 ? udpInterface_->currentText().trimmed()
                                 : udpInterface_->currentData().toString();
      if (!ifaddr.isEmpty()) q.addQueryItem(QStringLiteral("ifaddr"), ifaddr);
      if (!udpSource_->text().trimmed().isEmpty()) q.addQueryItem(QStringLiteral("source"), udpSource_->text().trimmed());
      if (udpBufferKb_->value() != 4096) q.addQueryItem(QStringLiteral("buffer"), QString::number(udpBufferKb_->value()));
      u.setQuery(q);
      return u.toString();
    }
    case PageSrt: {
      QUrl u;
      u.setScheme(QStringLiteral("srt"));
      u.setHost(srtHost_->text().trimmed().isEmpty() ? QStringLiteral("0.0.0.0") : srtHost_->text().trimmed());
      u.setPort(srtPort_->value());
      QUrlQuery q;
      q.addQueryItem(QStringLiteral("mode"), srtMode_->currentText());
      q.addQueryItem(QStringLiteral("latency"), QString::number(srtLatency_->value()));
      if (!srtPassphrase_->text().isEmpty()) q.addQueryItem(QStringLiteral("passphrase"), srtPassphrase_->text());
      if (!srtStreamId_->text().trimmed().isEmpty()) q.addQueryItem(QStringLiteral("streamid"), srtStreamId_->text().trimmed());
      u.setQuery(q);
      return u.toString();
    }
    case PageHttp: {
      QString t = httpUrl_->text().trimmed();
      if (t.isEmpty()) return QString();
      if (!t.contains(QLatin1String("://"))) {
        QString s = scheme;
        if (s == QLatin1String("hls") || s == QLatin1String("dash")) s = QStringLiteral("https");
        t = s + QStringLiteral("://") + t;
      }
      return t;
    }
    case PageDvb: {
      QUrl u;
      u.setScheme(QStringLiteral("dvb"));
      u.setHost(QStringLiteral("adapter%1").arg(dvbAdapter_->value()));
      QUrlQuery q;
      if (dvbFrontend_->value() != 0) q.addQueryItem(QStringLiteral("frontend"), QString::number(dvbFrontend_->value()));
      const QString delsys = dvbDelsys_->currentText();
      q.addQueryItem(QStringLiteral("delsys"), delsys);
      q.addQueryItem(QStringLiteral("freq"), QString::number(qint64(dvbFrequency_->value()) * 1000));
      if (delsys.startsWith(QLatin1String("dvbt")) || delsys == QLatin1String("isdbt"))
        q.addQueryItem(QStringLiteral("bw"), dvbBandwidth_->currentText());
      if (delsys == QLatin1String("dvbt2") && dvbPlp_->value() >= 0) q.addQueryItem(QStringLiteral("plp"), QString::number(dvbPlp_->value()));
      if (delsys.startsWith(QLatin1String("dvbs")) || delsys == QLatin1String("dvbc"))
        q.addQueryItem(QStringLiteral("srate"), QString::number(qint64(dvbSymbolRate_->value()) * 1000));
      if (delsys.startsWith(QLatin1String("dvbs"))) q.addQueryItem(QStringLiteral("pol"), dvbPolarization_->currentText());
      if (dvbModulation_->currentIndex() > 0) q.addQueryItem(QStringLiteral("mod"), dvbModulation_->currentText());
      u.setQuery(q);
      return u.toString();
    }
    case PageNdi: {
      const QString name = ndiSource_->text().trimmed();
      return name.isEmpty() ? QString() : QStringLiteral("ndi://") + QString::fromLatin1(QUrl::toPercentEncoding(name));
    }
    case PageFile:
    default: return filePath_->text().trimmed();
  }
}

QString OpenUrlDialog::url() const { return buildUrl(); }

void OpenUrlDialog::updatePreview() {
  const QString u = buildUrl();
  preview_->setText(u.isEmpty() ? tr("URL: (incomplete)") : tr("URL: %1").arg(u));
  buttons_->button(QDialogButtonBox::Ok)->setEnabled(!u.isEmpty());
}

void OpenUrlDialog::setUrl(const QString& text) {
  const QUrl u(text);
  QString scheme = u.scheme().toLower();
  if (scheme.isEmpty() || scheme.size() == 1) {  // plain path (or Windows drive letter)
    schemeCombo_->setCurrentText(QStringLiteral("file"));
    filePath_->setText(text);
    return;
  }
  if (!schemes().contains(scheme)) scheme = QStringLiteral("http");
  schemeCombo_->setCurrentText(scheme);
  const QUrlQuery q(u);
  switch (pageForScheme(scheme)) {
    case PageUdp:
      udpAddress_->setText(u.host());
      if (u.port() > 0) udpPort_->setValue(u.port());
      udpSource_->setText(q.queryItemValue(QStringLiteral("source")));
      if (q.hasQueryItem(QStringLiteral("ifaddr"))) {
        const QString a = q.queryItemValue(QStringLiteral("ifaddr"));
        const int idx = udpInterface_->findData(a);
        if (idx >= 0)
          udpInterface_->setCurrentIndex(idx);
        else
          udpInterface_->setEditText(a);
      }
      if (q.hasQueryItem(QStringLiteral("buffer"))) udpBufferKb_->setValue(q.queryItemValue(QStringLiteral("buffer")).toInt());
      break;
    case PageSrt:
      srtHost_->setText(u.host());
      if (u.port() > 0) srtPort_->setValue(u.port());
      if (q.hasQueryItem(QStringLiteral("mode"))) srtMode_->setCurrentText(q.queryItemValue(QStringLiteral("mode")));
      if (q.hasQueryItem(QStringLiteral("latency"))) srtLatency_->setValue(q.queryItemValue(QStringLiteral("latency")).toInt());
      srtPassphrase_->setText(q.queryItemValue(QStringLiteral("passphrase")));
      srtStreamId_->setText(q.queryItemValue(QStringLiteral("streamid")));
      break;
    case PageDvb: {
      QString host = u.host();
      host.remove(QStringLiteral("adapter"));
      dvbAdapter_->setValue(host.toInt());
      dvbFrontend_->setValue(q.queryItemValue(QStringLiteral("frontend")).toInt());
      if (q.hasQueryItem(QStringLiteral("delsys"))) dvbDelsys_->setCurrentText(q.queryItemValue(QStringLiteral("delsys")));
      if (q.hasQueryItem(QStringLiteral("freq"))) dvbFrequency_->setValue(int(q.queryItemValue(QStringLiteral("freq")).toLongLong() / 1000));
      if (q.hasQueryItem(QStringLiteral("bw"))) dvbBandwidth_->setCurrentText(q.queryItemValue(QStringLiteral("bw")));
      if (q.hasQueryItem(QStringLiteral("plp"))) dvbPlp_->setValue(q.queryItemValue(QStringLiteral("plp")).toInt());
      if (q.hasQueryItem(QStringLiteral("srate"))) dvbSymbolRate_->setValue(int(q.queryItemValue(QStringLiteral("srate")).toLongLong() / 1000));
      if (q.hasQueryItem(QStringLiteral("pol"))) dvbPolarization_->setCurrentText(q.queryItemValue(QStringLiteral("pol")));
      if (q.hasQueryItem(QStringLiteral("mod"))) dvbModulation_->setCurrentText(q.queryItemValue(QStringLiteral("mod")));
      break;
    }
    case PageNdi: ndiSource_->setText(QUrl::fromPercentEncoding(text.mid(6).toUtf8())); break;
    case PageFile: filePath_->setText(u.isLocalFile() ? u.toLocalFile() : text); break;
    case PageHttp:
    default: httpUrl_->setText(text); break;
  }
  updatePreview();
}

}  // namespace mats::gui
