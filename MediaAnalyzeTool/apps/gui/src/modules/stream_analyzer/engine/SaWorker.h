// Worker of StreamAnalyzerController (internal header, see SaController.h for the threading design).
#pragma once
#include <QHash>
#include <QString>
#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "mats/core/Event.h"
#include "mats/ts/TsAnalyzer.h"
#include "modules/stream_analyzer/engine/SaController.h"
#include "modules/stream_analyzer/engine/SaConvert.h"

// Teletext / EPG are optional parts of mats_ts (added by a parallel work item): use them when present.
#if defined(__has_include)
#if __has_include("mats/ts/Teletext.h")
#include "mats/ts/Teletext.h"
#define MATS_SA_HAVE_TELETEXT 1
#endif
#if __has_include("mats/ts/Epg.h")
#include "mats/ts/Epg.h"
#define MATS_SA_HAVE_EPG 1
#endif
#endif
#ifndef MATS_SA_HAVE_TELETEXT
#define MATS_SA_HAVE_TELETEXT 0
#endif
#ifndef MATS_SA_HAVE_EPG
#define MATS_SA_HAVE_EPG 0
#endif

namespace mats {
namespace net {
class InputSource;
}
}  // namespace mats

namespace mats::gui::sa {

struct VideoTrack;
struct AudioTrack;
struct EpgState;

class SaWorker : public mats::EventSink {
 public:
  SaWorker(StreamAnalyzerController* controller, const ControllerConfig& config, std::unique_ptr<mats::net::InputSource> source,
           std::shared_ptr<mats::ts::TsAnalyzer> outer, bool live, int64_t fileSize, quint64 generation);
  ~SaWorker() override;

  void start();
  void requestStop();
  void join();
  void setPaused(bool p) { paused_ = p; }
  void setSelectedService(int prog) { selectedService_ = prog; }
  void setRecording(const QString& path);
  bool hasTeletextDecoder() const;
  bool hasEpgModel() const;

  // EventSink (analyzer / source events; any thread)
  void onEvent(const mats::Event& e) override;

 private:
  void run();
  void setupCallbacks();
  void onPacket(const mats::ts::TsPacket& p, int64_t streamTimeNs);
  void onSection(const mats::ts::Section& s);
  void processPes();
  void processOnePes(const mats::ts::PesPacket& pes);
  void refreshClassification(bool force);
  void classifyFrom(const mats::ts::TsSnapshot& snap);
  void updatePesPidFilter();
  void publish(bool final);
  void post(std::shared_ptr<SaUpdate> u);
  void fillSiTables(const mats::ts::TsSnapshot& snap, SaUpdate* u);
  void fillEpg(SaUpdate* u);
  void fillTeletext(SaUpdate* u);
  void fillAudio(SaUpdate* u, const mats::ts::TsSnapshot& snap);
  void handleRecording(const uint8_t* data, size_t size);
  void finishTracks();

  StreamAnalyzerController* controller_;
  ControllerConfig cfg_;
  std::unique_ptr<mats::net::InputSource> source_;
  std::shared_ptr<mats::ts::TsAnalyzer> outer_;   // analyses the input bytes (file offsets, syntax index)
  std::unique_ptr<mats::ts::TsAnalyzer> inner_;   // T2-MI mode: analyses the extracted PLP TS
  mats::ts::TsAnalyzer* content_ = nullptr;       // the analyzer feeding the DVB workspace
  bool live_;
  int64_t fileSize_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  std::atomic<bool> paused_{false};
  std::atomic<int> selectedService_{-1};
  std::shared_ptr<std::atomic<bool>> inFlight_ = std::make_shared<std::atomic<bool>>(false);  // shared with queued lambdas
  quint64 generation_ = 0;
  std::mutex recordMutex_;
  QString recordPath_;
  bool recordChanged_ = false;
  std::FILE* recordFile_ = nullptr;

  // events
  std::mutex eventMutex_;
  std::vector<mats::Event> events_;
  uint64_t eventsDropped_ = 0;

  // packet level measurements (bitrate per timeslice)
  int64_t sliceNs_ = 1000000000;
  int64_t sliceIndex_ = -1;
  uint64_t slicePackets_ = 0, sliceNull_ = 0;
  std::vector<BitrateSample> bitrate_;
  double lastPcrSeriesT_ = -1;

  // PES queue (filled inside feed(), processed after it)
  std::vector<mats::ts::PesPacket> pesQueue_;
  std::map<uint16_t, std::deque<mats::ts::PesPacket>> unclassified_;
  struct PidClass {
    mats::ts::PidKind kind = mats::ts::PidKind::Unknown;
    std::string codec;
    std::string language;
  };
  std::map<uint16_t, PidClass> classes_;
  std::map<uint16_t, int> pidProgram_;  // ES pid -> first program
  int64_t lastClassifyNs_ = 0;
  std::vector<uint16_t> pesPids_;
  bool allPmtsKnown_ = false;
  std::map<uint16_t, std::unique_ptr<VideoTrack>> video_;
  std::map<uint16_t, std::unique_ptr<AudioTrack>> audio_;
  std::unique_ptr<EpgState> epg_;
  bool esIndexing_ = false;

  // sections
  std::mutex sectionMutex_;
  RawSectionCache rawSections_;
  size_t rawSectionBytes_ = 0;

  // publish state
  std::shared_ptr<SaUpdate> carry_;
  std::mutex carryMutex_;
  QHash<QString, Etr290State> sentEtr_;
  std::map<SectionKey, std::pair<int, uint64_t>> siSignature_;  // version, sectionCount
  std::map<SectionKey, SiNode> siCache_;
  QHash<int, VideoSummary> videoSummary_;
  int64_t lastPublishPackets_ = 0;
  int64_t lastPublishWallNs_ = 0;
  int64_t lastTeletextPublishNs_ = 0;
  int64_t lastEpgPublishNs_ = 0;
  int64_t lastSiRefreshNs_ = 0;
  uint64_t teletextPagesSeen_ = 0;
  uint64_t bytesRead_ = 0;
  bool firstPublish_ = true;
  QString inputLabel_, inputType_;
};

}  // namespace mats::gui::sa
