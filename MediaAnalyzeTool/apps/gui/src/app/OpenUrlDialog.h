// "Open URL" dialog: scheme specific fields that build a MATS input URL understood by mats_net, e.g.
//   udp://239.1.1.1:1234?ifaddr=192.168.0.10&source=10.0.0.1&buffer=4096
//   srt://host:9000?mode=caller&latency=120&passphrase=secret&streamid=live
//   dvb://adapter0?frontend=0&delsys=dvbt2&freq=474000000&bw=8&plp=0
//   https://example.com/live/master.m3u8      rtmp://host/app/stream      ndi://Source%20Name
#pragma once
#include <QDialog>
#include <QStringList>

class QComboBox;
class QLineEdit;
class QSpinBox;
class QStackedWidget;
class QLabel;
class QDialogButtonBox;

namespace mats::gui {

class OpenUrlDialog : public QDialog {
  Q_OBJECT
 public:
  explicit OpenUrlDialog(QWidget* parent = nullptr);

  QString url() const;                   // URL built from the current fields
  void setUrl(const QString& url);       // best effort: fills the fields from an existing URL
  static QStringList schemes();          // {"udp","rtp","srt","http","https","hls","dash","rtmp","dvb","ndi","file"}
  static QStringList history();          // recent URLs (QSettings)
  static void addToHistory(const QString& url, int maxEntries = 20);
  static QStringList interfaceAddresses();  // IPv4 addresses of local interfaces, "name (addr)" via data()

 private:
  void buildUi();
  void updatePreview();
  QString buildUrl() const;
  int pageForScheme(const QString& scheme) const;

  QComboBox* historyCombo_ = nullptr;
  QComboBox* schemeCombo_ = nullptr;
  QStackedWidget* pages_ = nullptr;
  QLabel* preview_ = nullptr;
  QDialogButtonBox* buttons_ = nullptr;
  // udp / rtp
  QLineEdit* udpAddress_ = nullptr;
  QSpinBox* udpPort_ = nullptr;
  QLineEdit* udpSource_ = nullptr;
  QComboBox* udpInterface_ = nullptr;
  QSpinBox* udpBufferKb_ = nullptr;
  // srt
  QLineEdit* srtHost_ = nullptr;
  QSpinBox* srtPort_ = nullptr;
  QComboBox* srtMode_ = nullptr;
  QSpinBox* srtLatency_ = nullptr;
  QLineEdit* srtPassphrase_ = nullptr;
  QLineEdit* srtStreamId_ = nullptr;
  // http(s)/hls/dash/rtmp
  QLineEdit* httpUrl_ = nullptr;
  QSpinBox* httpBufferKb_ = nullptr;
  // dvb
  QSpinBox* dvbAdapter_ = nullptr;
  QSpinBox* dvbFrontend_ = nullptr;
  QComboBox* dvbDelsys_ = nullptr;
  QSpinBox* dvbFrequency_ = nullptr;   // kHz
  QComboBox* dvbBandwidth_ = nullptr;
  QSpinBox* dvbPlp_ = nullptr;
  QSpinBox* dvbSymbolRate_ = nullptr;
  QComboBox* dvbPolarization_ = nullptr;
  QComboBox* dvbModulation_ = nullptr;
  // ndi
  QLineEdit* ndiSource_ = nullptr;
  // file
  QLineEdit* filePath_ = nullptr;
};

}  // namespace mats::gui
