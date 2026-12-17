// IP Probe (ST 2110): SMPTE ST 2110-20/-22/-30/-31/-40, ST 2022-6, ST 2022-7 and PTPv2 flow analysis from pcap /
// pcapng captures, live multicast (software timestamps) or the built-in test-pattern generator ("Demo source").
//
// Layout: left navigation (protocol pages) | flow selector cards + page stack | summary panel. The analysis runs in
// mats::st2110::St2110Analyzer, fed on a worker thread (see IpProbeEngine); the GUI polls snapshots at 4 Hz.
// Without the mats_st2110 library (MATS_GUI_HAVE_ST2110 undefined) the module shows a "not available" page.
#pragma once
#include <QStringList>
#include <memory>

#include "app/ModuleWidget.h"

class QAction;
class QListWidget;
class QListWidgetItem;
class QSplitter;
class QStackedWidget;
class QTimer;

namespace mats::gui::ipprobe {
class Engine;
class FlowCardStrip;
class VideoFlowPage;
class AudioFlowPage;
class AncFlowPage;
class GenericFlowPage;
class PtpPage;
class SeamlessPage;
class FlowsOverviewPage;
class SummaryPanel;
}  // namespace mats::gui::ipprobe

namespace mats::gui {

class IpProbeModule : public ModuleWidget {
  Q_OBJECT
 public:
  enum Nav { NavAll = 0, NavVideo, NavJxs, NavAudio, NavAnc, NavHbrmt, NavSeamless, NavPtp, NavMpts, NavSrt, NavRist, NavCount };

  explicit IpProbeModule(QWidget* parent = nullptr);
  ~IpProbeModule() override;

  QString moduleId() const override { return QStringLiteral("ip_probe"); }
  QString title() const override { return tr("IP Probe (ST 2110)"); }
  QString description() const override;
  bool openSource(const QString& pathOrUrl, QString* error = nullptr) override;
  void closeSource() override;
  bool acceptsSource(const QString& pathOrUrl) const override;
  QList<QAction*> toolbarActions() const override;
  bool exportReport(const QString& path, QString* error = nullptr) override;
  QString reportFileFilter() const override;
  QJsonObject saveState() const override;
  void restoreState(const QJsonObject& state) override;
  void selfTest() override;
  void activated() override;

  // Programmatic control (also used by the selftest).
  bool startDemo(QString* error = nullptr);
  bool openPcap(const QString& path, QString* error = nullptr);
  bool openSdpFile(const QString& path, QString* error = nullptr);
  bool joinMulticast(const QStringList& endpoints, const QString& interfaceIp, const QString& sourceIp, QString* error = nullptr);
  void stopSource();
  void resetErrors();
  int flowCount() const;
  void setNav(int nav);
  void selectFlow(int flowId);

 private:
  void buildUi();
  void buildUnavailable();
  void refresh();
  void updateActions();
  void onOpenPcap();
  void onOpenSdp();
  void onJoin();
  void onExportJson();
  bool runSelfTest(QString* detail);

#if MATS_GUI_HAVE_ST2110
  std::unique_ptr<ipprobe::Engine> engine_;
#endif
  QTimer* timer_ = nullptr;
  QSplitter* splitter_ = nullptr;
  QListWidget* nav_ = nullptr;
  QListWidgetItem* navItems_[NavCount] = {};
  ipprobe::FlowCardStrip* cards_ = nullptr;
  QStackedWidget* stack_ = nullptr;
  ipprobe::FlowsOverviewPage* overview_ = nullptr;
  ipprobe::VideoFlowPage* video_ = nullptr;
  ipprobe::AudioFlowPage* audio_ = nullptr;
  ipprobe::AncFlowPage* anc_ = nullptr;
  ipprobe::GenericFlowPage* generic_ = nullptr;
  ipprobe::PtpPage* ptp_ = nullptr;
  ipprobe::SeamlessPage* seamless_ = nullptr;
  ipprobe::SummaryPanel* summary_ = nullptr;

  QAction* openPcapAct_ = nullptr;
  QAction* openSdpAct_ = nullptr;
  QAction* joinAct_ = nullptr;
  QAction* demoAct_ = nullptr;
  QAction* stopAct_ = nullptr;
  QAction* resetAct_ = nullptr;
  QAction* exportAct_ = nullptr;

  int navId_ = NavAll;
  int selectedFlow_ = -1;
  int lastShownFlow_ = -1;
  bool wasRunning_ = false;
  int refreshCount_ = 0;
  QStringList joinEndpoints_;
  QString joinInterface_;
  QString joinSource_;
};

}  // namespace mats::gui
