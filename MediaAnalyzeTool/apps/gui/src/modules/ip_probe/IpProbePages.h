// IP Probe pages besides the video page: audio (-30/-31), ANC (-40), generic flows (-22, 2022-6, MPEG-TS, RTCP,
// other), PTP, ST 2022-7, the all-flows overview and the summary side panel.
#pragma once
#if MATS_GUI_HAVE_ST2110
#include <QCoreApplication>
#include <QVector>
#include <QWidget>
#include <functional>
#include <vector>

#include "mats/st2110/Analyzer.h"

class QComboBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QProgressBar;

namespace mats::gui {
class JsonTreeView;
class LevelMeter;
class TableWidgetBase;
}  // namespace mats::gui

namespace mats::gui::ipprobe {

class RecentPacketsTable;

// Identity rows common to every flow page.
struct IdentityRows {
  QLabel *name = nullptr, *type = nullptr, *src = nullptr, *dst = nullptr, *ssrc = nullptr, *status = nullptr,
         *bitrate = nullptr, *packets = nullptr, *pit = nullptr, *rtpSeq = nullptr;
  void build(QFormLayout* form);
  void update(const st2110::FlowInfo& i);
};

class AudioFlowPage : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(mats::gui::ipprobe::AudioFlowPage)
 public:
  explicit AudioFlowPage(QWidget* parent = nullptr);
  void setSnapshot(const st2110::FlowSnapshot& s);

 private:
  IdentityRows id_;
  QLabel *encoding_ = nullptr, *rate_ = nullptr, *channels_ = nullptr, *ptime_ = nullptr, *spp_ = nullptr, *order_ = nullptr,
         *from_ = nullptr, *sizeErr_ = nullptr, *tsDisc_ = nullptr, *interval_ = nullptr;
  LevelMeter* peak_ = nullptr;
  LevelMeter* rms_ = nullptr;
  TableWidgetBase* channels2_ = nullptr;
  RecentPacketsTable* recent_ = nullptr;
  int lastChannels_ = -1;
};

class AncFlowPage : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(mats::gui::ipprobe::AncFlowPage)
 public:
  explicit AncFlowPage(QWidget* parent = nullptr);
  void setSnapshot(const st2110::FlowSnapshot& s);

 private:
  IdentityRows id_;
  QLabel *timecode_ = nullptr, *afd_ = nullptr, *rtpPkts_ = nullptr, *ancPkts_ = nullptr, *empty_ = nullptr, *errors_ = nullptr,
         *undeclared_ = nullptr, *field_ = nullptr;
  TableWidgetBase* types_ = nullptr;
  RecentPacketsTable* recent_ = nullptr;
};

// ST 2110-22 / ST 2022-6 / MPEG-TS / RTCP / unknown flows: identity, protocol key values and the raw JSON.
class GenericFlowPage : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(mats::gui::ipprobe::GenericFlowPage)
 public:
  explicit GenericFlowPage(QWidget* parent = nullptr);
  void setSnapshot(const st2110::FlowSnapshot& s, bool refreshJson);

 private:
  IdentityRows id_;
  QLabel* note_ = nullptr;
  TableWidgetBase* values_ = nullptr;
  JsonTreeView* json_ = nullptr;
  RecentPacketsTable* recent_ = nullptr;
};

class PtpPage : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(mats::gui::ipprobe::PtpPage)
 public:
  explicit PtpPage(QWidget* parent = nullptr);
  void setStats(const st2110::PtpStats& s, bool precise);

 private:
  QLabel* none_ = nullptr;
  QWidget* body_ = nullptr;
  QWidget* bodyScroll_ = nullptr;
  QComboBox* domain_ = nullptr;
  QLabel *gmId_ = nullptr, *gmClass_ = nullptr, *gmAccuracy_ = nullptr, *gmPriority_ = nullptr, *gmVariance_ = nullptr,
         *gmSource_ = nullptr, *gmSteps_ = nullptr, *gmUtc_ = nullptr, *gmFlags_ = nullptr, *gmChanges_ = nullptr,
         *gmPort_ = nullptr;
  QLabel *estBadge_ = nullptr, *estOffset_ = nullptr, *estDelay_ = nullptr, *estOffsetStats_ = nullptr, *estDelayStats_ = nullptr,
         *estNote_ = nullptr, *messages_ = nullptr, *slaves_ = nullptr;
  TableWidgetBase* types_ = nullptr;
  TableWidgetBase* masters_ = nullptr;
};

class SeamlessPage : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(mats::gui::ipprobe::SeamlessPage)
 public:
  explicit SeamlessPage(QWidget* parent = nullptr);
  void setStats(const std::vector<st2110::SeamlessStats>& groups, bool precise);

 private:
  QLabel* none_ = nullptr;
  TableWidgetBase* groups_ = nullptr;
  TableWidgetBase* legs_ = nullptr;
  QLabel* detailTitle_ = nullptr;
  QLabel* note_ = nullptr;
};

class FlowsOverviewPage : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(mats::gui::ipprobe::FlowsOverviewPage)
 public:
  explicit FlowsOverviewPage(QWidget* parent = nullptr);
  void setFlows(const std::vector<st2110::FlowInfo>& flows, const QString& filterTitle);
  std::function<void(int flowId)> onActivated;
  std::function<void(int flowId, bool monitored)> onMonitoredToggled;

 private:
  QLabel* title_ = nullptr;
  TableWidgetBase* table_ = nullptr;
};

struct SourceState {
  QString kind;          // "Demo source", "pcap", "Live UDP", "none"
  QString label;
  QString state;         // "running", "finished", "stopped"
  double progress = -1;  // pcap read progress 0..1
  quint64 packetsFed = 0;
  QString timestampSource;
  bool live = false;
  int sdpCount = 0;
  QString note;
};

class SummaryPanel : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(mats::gui::ipprobe::SummaryPanel)
 public:
  explicit SummaryPanel(QWidget* parent = nullptr);
  void setSummary(const st2110::Summary& s, const SourceState& src);
  void clear();

 private:
  QLabel *srcKind_ = nullptr, *srcLabel_ = nullptr, *srcState_ = nullptr, *srcPackets_ = nullptr, *srcSdp_ = nullptr,
         *srcNote_ = nullptr;
  QProgressBar* progress_ = nullptr;
  QLabel *tsBadge_ = nullptr, *tsText_ = nullptr;
  QLabel *active_ = nullptr, *bitrate_ = nullptr, *networks_ = nullptr, *alerts_ = nullptr, *events_ = nullptr,
         *tsPrecisionTile_ = nullptr;
  QVector<QLabel*> statusCounts_;
  QVector<QLabel*> protocolCounts_;
  QVector<QWidget*> protocolRows_;
};

}  // namespace mats::gui::ipprobe
#endif  // MATS_GUI_HAVE_ST2110
