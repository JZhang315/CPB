// IP Probe page for one ST 2110-20 video flow: preview, stream identity, frame analysis + SRD distribution,
// sequence analysis, frame integrity, picture checks (with the 24 h history strip), ST 2110-21 timing (TRO / packet
// deviation histograms, VRX / CINST per sender model, PIT) and the last 100 packets. Boxes re-flow into 1-3 columns
// depending on the available width.
#pragma once
#if MATS_GUI_HAVE_ST2110
#include <QCoreApplication>
#include <QImage>
#include <QVector>
#include <QWidget>

#include "mats/st2110/Analyzer.h"

class QGridLayout;
class QGroupBox;
class QLabel;
class QProgressBar;
class QScrollArea;

namespace mats::gui {
class HistogramWidget;
class LedIndicator;
class TableWidgetBase;
class TimelineWidget;
class VideoView;
}  // namespace mats::gui

namespace mats::gui::ipprobe {

class RecentPacketsTable;

class VideoFlowPage : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(mats::gui::ipprobe::VideoFlowPage)
 public:
  explicit VideoFlowPage(QWidget* parent = nullptr);
  // preview: last reconstructed frame (null image = none available).
  void setSnapshot(const st2110::FlowSnapshot& snap, const QImage& preview);
  void clear();

 protected:
  void resizeEvent(QResizeEvent* e) override;
  void showEvent(QShowEvent* e) override;

 private:
  void buildUi();
  void relayout(bool force = false);
  void updateIdentity(const st2110::FlowSnapshot& s);
  void updateFrame(const st2110::VideoStats& v);
  void updateSequence(const st2110::FlowSnapshot& s);
  void updateIntegrity(const st2110::FrameIntegrity& fi);
  void updatePicture(const st2110::PictureCheckStats& pc, int64_t nowNs, int64_t firstSeenNs);
  void updateTiming(const st2110::FlowSnapshot& s);
  void clearModels();

  QScrollArea* scroll_ = nullptr;
  QWidget* content_ = nullptr;
  QGridLayout* grid_ = nullptr;
  int columns_ = 0;
  QVector<QGroupBox*> smallBoxes_;
  QGroupBox* timingBox_ = nullptr;
  QGridLayout* timingGrid_ = nullptr;
  QWidget* timingLeft_ = nullptr;
  QWidget* timingRight_ = nullptr;
  bool wideTiming_ = true;
  QGroupBox* recentBox_ = nullptr;

  // preview
  VideoView* preview_ = nullptr;
  QLabel* previewNote_ = nullptr;
  // identity
  QLabel *idName_ = nullptr, *idSrc_ = nullptr, *idDst_ = nullptr, *idSsrc_ = nullptr, *idRaster_ = nullptr,
         *idRate_ = nullptr, *idSampling_ = nullptr, *idPgroup_ = nullptr, *idPacking_ = nullptr, *idSender_ = nullptr,
         *idColor_ = nullptr, *idFormatFrom_ = nullptr, *idBitrate_ = nullptr, *idPktRate_ = nullptr;
  // frame analysis
  QLabel *faPpf_ = nullptr, *faSrdLen_ = nullptr, *faPayload_ = nullptr, *faMulti_ = nullptr, *faFrames_ = nullptr;
  QProgressBar* srdBars_[4] = {nullptr, nullptr, nullptr, nullptr};
  // sequence analysis: [row][0 = RTP, 1 = ext]
  enum SeqRow { SeqReceived = 0, SeqLost, SeqGaps, SeqDup, SeqReorder, SeqResets, SeqLast, SeqRowCount };
  QLabel* seq_[SeqRowCount][2] = {};
  // integrity
  QLabel *fiTotal_ = nullptr, *fiComplete_ = nullptr, *fiIncomplete_ = nullptr, *fiMissingLines_ = nullptr,
         *fiPartial_ = nullptr, *fiOoo_ = nullptr, *fiMarker_ = nullptr, *fiMissingPkts_ = nullptr, *fiLate_ = nullptr,
         *fiLast_ = nullptr;
  // picture checks
  LedIndicator *ledFrozen_ = nullptr, *ledBlack_ = nullptr, *ledNoSignal_ = nullptr;
  QLabel *pcFrozen_ = nullptr, *pcBlack_ = nullptr, *pcNoSignal_ = nullptr, *pcInfo_ = nullptr, *pcWindow_ = nullptr;
  TimelineWidget* pcTimeline_ = nullptr;
  // timing
  QLabel *tmEstimated_ = nullptr, *tmCompliance_ = nullptr, *tmClock_ = nullptr, *tmSender_ = nullptr, *tmTro_ = nullptr,
         *tmTroDefault_ = nullptr, *tmRtpOffset_ = nullptr, *tmPit_ = nullptr, *tmGap_ = nullptr, *tmFrames_ = nullptr;
  enum { ModelRowCount = 6 };
  TableWidgetBase* models_ = nullptr;
  QProgressBar* vrxFill_ = nullptr;
  HistogramWidget* troHist_ = nullptr;
  HistogramWidget* devHist_ = nullptr;
  // recent packets
  RecentPacketsTable* recent_ = nullptr;
};

// Last-N packets table shared by all flow pages (newest first, receive-time delta column).
class RecentPacketsTable : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(mats::gui::ipprobe::RecentPacketsTable)
 public:
  explicit RecentPacketsTable(QWidget* parent = nullptr);
  void setPackets(const std::vector<st2110::RecentPacket>& packets, bool extendedSeq, bool precise);
  void clear();

 private:
  TableWidgetBase* table_ = nullptr;
  QLabel* note_ = nullptr;
};

}  // namespace mats::gui::ipprobe
#endif  // MATS_GUI_HAVE_ST2110
