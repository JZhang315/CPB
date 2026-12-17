// Stream Analyzer model seam.
//
// AnalyzerModel holds the complete presentation state of the Stream Analyzer workspace as plain structs (no widgets,
// no analysis code). Panels ONLY read from it and repaint on its change signals. StreamAnalyzerController
// (engine/SaController.h) writes into it from the analysis worker (queued to the GUI thread):
//
//   mats::ts::TsAnalyzer         -> setTransport/setPids/setServices/setSiTables/setEpg/setTeletextPages/
//                                   addBitrateSample/addPcrSample/setEtr290/setStatus/addEvent
//   mats::codec::VideoEsAnalyzer -> appendGopPictures, ServiceInfo video fields
//   mats_media + mats_qc         -> setThumbnail / setAudio (levels + loudness)
//
// All setters must be called on the GUI thread. DemoData.{h,cpp} fills the model with demo data for --selftest and
// the labelled simulation (Start without a source).
#pragma once
#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include "mats/core/Event.h"

namespace mats::gui::sa {

enum class PidKind { Video, Audio, Subtitle, Teletext, Data, Section, Null, Unknown };

struct Field {
  QString name, value;
};

struct Descriptor {
  int tag = 0;
  QString name;             // "ISO_639_language_descriptor"
  QVector<Field> fields;
  QByteArray raw;           // complete descriptor (tag + length + payload)
};

struct PidInfo {
  int pid = 0;
  PidKind kind = PidKind::Unknown;
  bool pes = false;         // PES (true) or sections (false)
  QString description;      // "PAT", "NIT Actual", "AVC Video stream", "Audio MPEG-1"
  QString language;         // "German" / "Multiple languages" / ""
  int streamType = -1;
  double bitrateBps = 0;
  double percent = 0;
  qint64 packets = 0;
  qint64 ccErrors = 0;
  qint64 transportErrors = 0;
  bool pcr = false;         // carries PCR
  bool scrambled = false;
  bool referenced = true;   // referenced by PAT/PMT/CAT (or a standard SI PID)
  qint64 pesPackets = 0;
  qint64 sections = 0;
  QVector<int> programs;    // programs referencing this PID
  bool hasErrors() const { return ccErrors > 0 || transportErrors > 0; }
};

struct ElementaryStream {
  int pid = 0;
  int streamType = 0;
  QString typeName;         // "AVC Video stream", "Audio MPEG-1", "Private PES, Teletext"
  QString language;
  double bitrateBps = 0;
  double percent = 0;
  QVector<Descriptor> descriptors;
};

struct ServiceInfo {
  int programNumber = 0;
  QString name, provider;
  int serviceType = 1;      // DVB service_type: 0x01 TV, 0x02 radio, 0x19 HD AVC ...
  int pmtPid = 0, pcrPid = 0;
  bool scrambled = false;
  double bitrateBps = 0;
  double percent = 0;
  QVector<ElementaryStream> streams;
  QVector<Descriptor> programDescriptors;
  // Video summary (VideoEsAnalyzer)
  QString codec, resolution, profileLevel, chroma;  // "H.264", "1280x720p", "High@4.0", "4:2:0 8 bit"
  double frameRate = 0;
  double videoBitrateBps = 0;
  int videoPid = -1;
  // EIT present/following titles (convenience copy of the EPG)
  QString nowTitle, nextTitle;
  bool isRadio() const { return serviceType == 0x02 || serviceType == 0x0A; }
};

// Generic SI/PSI/PSIP tree: tables -> sections -> fields / loops / descriptors. sectionData is the raw section of the
// node (or of its nearest section ancestor) shown in the hex pane.
struct SiNode {
  QString label;
  QString value;
  QByteArray sectionData;
  QVector<SiNode> children;
};

struct EpgEvent {
  int serviceId = 0;
  int eventId = 0;
  int tableId = 0x4E;       // 0x4E/0x4F p/f actual/other, 0x50.. schedule
  int eitPid = 0x12;
  int tsId = 0;
  QDateTime start;          // UTC
  int durationSec = 0;
  QString title, shortText, description, language, genre;
  int runningStatus = 0;    // 4 = running
  bool presentFollowing = true;
  bool following = false;   // p/f: 0 = present, 1 = following
  QDateTime end() const { return start.addSecs(durationSec); }
};

// Teletext page: 25 rows x 40 characters; characters 0x00..0x1F are spacing attributes (ETS 300 706 level 1).
struct TeletextPage {
  int pid = 0;
  int magazinePage = 0x100;  // hex page number, e.g. 0x100
  int subpage = 0;
  int subpageCount = 1;
  QVector<QString> rows;     // 25 entries, each up to 40 chars
};

struct AudioChannel {
  QString label;             // L, R, C, LFE, Ls, Rs
  float levelDb = -90.f;     // dBFS
  float peakDb = -90.f;
};

struct AudioInfo {
  int serviceId = 0;
  int pid = 0;
  QString codec;             // "MPEG-1 Layer II", "AC-3"
  QString language;
  int sampleRate = 48000;
  double bitrateBps = 0;
  QVector<AudioChannel> channels;
  double momentary = -70, shortTerm = -70, integrated = -70;  // LUFS
  bool running = false;
};

struct GopPicture {
  qint64 decodeIndex = 0;
  qint64 presentationIndex = 0;
  char type = 'P';           // 'I', 'P', 'B'
  int sizeBytes = 0;
  int structure = 0;         // 0 frame, 1 top field, 2 bottom field
  bool randomAccess = false;
  double ptsSec = 0;
  QDateTime wallTime;
};

struct BitrateSample {
  double timeSec = 0;
  double tsBps = 0, payloadBps = 0, stuffingBps = 0;
};

struct Etr290State {
  QString code;
  int count = 0;
  QString last;
  bool active = false;
  bool implemented = true;
};

struct AnalyzerStatus {
  QString inputAddress;       // "udp://239.120.121.1:1234" or file name
  QString inputType;          // "File", "UDP multicast", ...
  double packetsPerSecond = 0;
  double tsBitrateBps = 0;
  double channelCapacityBps = 0;  // for the utilisation gauge (0 = unknown)
  bool pcrOk = true;
  bool running = false;
  bool paused = false;
  bool recording = false;
  QString mode;               // "Raw TS", "DVB-T2 (T2-MI)", "ATSC"
  double progress = -1;       // files: 0..1 (read position), -1 = live / unknown
  qint64 packets = 0;         // TS packets analysed
  QString qos;                // live inputs: short QoS summary (input rate, RTP loss / jitter, MDI)
  bool simulation = false;    // demo data (no analysis engine)
};

class AnalyzerModel : public QObject {
  Q_OBJECT
 public:
  explicit AnalyzerModel(QObject* parent = nullptr);

  // ---- writers (analysis layer) ----
  void clear();
  void setTransport(int tsId, int originalNetworkId, const QString& networkName);
  void setPids(const QVector<PidInfo>& pids);
  void updatePid(const PidInfo& pid);  // insert or replace by PID
  void setServices(const QVector<ServiceInfo>& services);
  void updateService(const ServiceInfo& service);
  void setSiTables(const QVector<SiNode>& tables);
  void setEpg(const QVector<EpgEvent>& events);
  void setTeletextPages(const QVector<TeletextPage>& pages);
  void setAudio(const QVector<AudioInfo>& audio);
  void updateAudio(const AudioInfo& audio);  // by (serviceId, pid)
  void setGop(int serviceId, const QVector<GopPicture>& pictures);
  void appendGopPictures(int serviceId, const QVector<GopPicture>& pictures, int maxPictures = 2000);
  void setThumbnail(int serviceId, const QImage& image);
  void addBitrateSample(const BitrateSample& s);
  void addPcrSample(double timeSec, double intervalMs, double accuracyNs);
  void setEtr290(const Etr290State& state);
  void setStatus(const AnalyzerStatus& status);
  void addEvent(const mats::Event& event);

  // ---- readers (panels) ----
  int tsId() const { return tsId_; }
  int originalNetworkId() const { return onid_; }
  QString networkName() const { return networkName_; }
  const QVector<PidInfo>& pids() const { return pids_; }
  const PidInfo* pid(int pid) const;
  const QVector<ServiceInfo>& services() const { return services_; }
  const ServiceInfo* service(int programNumber) const;
  QString serviceName(int programNumber) const;
  const QVector<SiNode>& siTables() const { return siTables_; }
  const QVector<EpgEvent>& epg() const { return epg_; }
  const QVector<TeletextPage>& teletextPages() const { return teletext_; }
  const QVector<AudioInfo>& audio() const { return audio_; }
  QVector<GopPicture> gop(int serviceId) const { return gops_.value(serviceId); }
  QImage thumbnail(int serviceId) const { return thumbnails_.value(serviceId); }
  const QVector<BitrateSample>& bitrateHistory() const { return bitrate_; }
  const QVector<QPair<double, QPair<double, double>>>& pcrHistory() const { return pcr_; }
  const QHash<QString, Etr290State>& etr290() const { return etr290_; }
  const AnalyzerStatus& status() const { return status_; }
  // EIT present (index 0) / following (index 1) for a service, nullptr if unknown.
  const EpgEvent* presentFollowing(int serviceId, bool following) const;

  static QString kindName(PidKind k);
  static QString formatBitrate(double bps);

 signals:
  void cleared();
  void transportChanged();
  void pidsChanged();
  void servicesChanged();
  void siTablesChanged();
  void epgChanged();
  void teletextChanged();
  void audioChanged(int serviceId);           // -1 = all
  void gopChanged(int serviceId);
  void thumbnailChanged(int serviceId);
  void bitrateSampleAdded(const mats::gui::sa::BitrateSample& sample);
  void pcrSampleAdded(double timeSec, double intervalMs, double accuracyNs);
  void etr290Changed(const QString& code);
  void statusChanged();
  void eventAdded(const mats::Event& event);

 private:
  int tsId_ = 0, onid_ = 0;
  QString networkName_;
  QVector<PidInfo> pids_;
  QVector<ServiceInfo> services_;
  QVector<SiNode> siTables_;
  QVector<EpgEvent> epg_;
  QVector<TeletextPage> teletext_;
  QVector<AudioInfo> audio_;
  QHash<int, QVector<GopPicture>> gops_;
  QHash<int, QImage> thumbnails_;
  QVector<BitrateSample> bitrate_;
  QVector<QPair<double, QPair<double, double>>> pcr_;
  QHash<QString, Etr290State> etr290_;
  AnalyzerStatus status_;
};

}  // namespace mats::gui::sa

Q_DECLARE_METATYPE(mats::gui::sa::BitrateSample)
