#pragma once
// Facade: feed transport stream bytes, get a model snapshot, events and callbacks.
#include <cstdint>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Status.h"
#include "mats/core/Time.h"
#include "mats/ts/Etr290.h"
#include "mats/ts/Model.h"
#include "mats/ts/Pes.h"
#include "mats/ts/Section.h"
#include "mats/ts/StreamIndex.h"
#include "mats/ts/TimingSeries.h"
#include "mats/ts/TsPacket.h"

namespace mats {
namespace ts {

class TeletextDecoder;
class DvbSubtitleDecoder;
class EpgModel;

struct T2miOptions {
  int pid = -1;             // -1: auto detect from PMT (T2MI descriptor); 0x1FFF: disabled; else forced PID
  int plp = -1;             // PLP whose TS is extracted (-1 = first PLP seen)
  bool analyzeInnerTs = true;  // run a nested TsAnalyzer on the extracted TS (snapshot().t2miInner)
};

struct TsAnalyzerOptions {
  int packetSize = 0;                 // 0 auto, else 188/192/204
  bool enableEtr290 = true;
  Etr290Thresholds etr290;
  bool liveMode = false;              // stream clock = arrival wall time (feed() arrivalWallNs), PCR jitter measured
  std::string source;                 // file name / URL used in events
  int maxEventsPerSecond = 500;       // 0 = unlimited; excess events are summarised in a "System"/"events_suppressed" event
  T2miOptions t2mi;
  int packetRingSize = 16;            // last N raw packets kept per PID for hex view (0 disables)
  bool collectPesPayload = false;     // forced on when a PES callback is set
  size_t seriesMaxSamples = 100000;   // TimeSeries bound
  double seriesMaxSpanSec = 0;        // 0 = unbounded span
  bool buildTableTrees = true;        // decode Json trees for tables (per version)
  bool parseEitSchedule = true;       // track EIT schedule sub-tables (can be large)
  double bitrateBucketSec = 1.0;      // per-PID bitrate bucket
  std::vector<uint16_t> userPrivatePids;  // never reported as Unreferenced_PID
  double defaultBitrateBps = 0;       // fallback stream clock rate when no PCR (0 = 10 Mbit/s)
  // Syntax index (TS/PSI/PES/ES item list for a stream view); see index().
  bool buildIndex = false;
  StreamIndexOptions index;
  // Offset based timing series (PCR/PTS/DTS/PTS-PCR/bitrate vs file offset); see offsetSeries().
  bool collectOffsetSeries = true;
  size_t offsetSeriesMaxSamples = 4000000;  // per series (decimated by 2 when exceeded)
  size_t maxEtr290Occurrences = 1000000;    // occurrence list bound (counters keep counting)
  // Content decoders (off by default). Teletext / DVB subtitle PIDs announced in PMTs (teletext_descriptor,
  // subtitling_descriptor) get a decoder each (see teletextDecoder() / subtitleDecoder()); buildEpg feeds every
  // EIT / SDT / TDT / TOT section into an EpgModel (see epg()).
  bool decodeTeletext = false;
  bool decodeSubtitles = false;
  bool buildEpg = false;
};

class TsAnalyzer {
 public:
  using Options = TsAnalyzerOptions;
  using PacketCallback = std::function<void(const TsPacket&, int64_t streamTimeNs, int64_t byteOffset)>;
  using PesCallback = std::function<void(const PesPacket&)>;
  using PesHeaderCallback = std::function<void(uint16_t pid, const PesHeader&, int64_t byteOffset, int64_t streamTimeNs)>;
  using SectionCallback = std::function<void(const Section&)>;
  using TableCallback = std::function<void(const TableInfo&)>;
  using Scte35Callback = std::function<void(const Scte35Event&)>;

  explicit TsAnalyzer(const Options& options = Options());
  ~TsAnalyzer();
  TsAnalyzer(const TsAnalyzer&) = delete;
  TsAnalyzer& operator=(const TsAnalyzer&) = delete;

  // Takes effect at the next reset(); applied immediately when no data has been fed yet.
  void setOptions(const Options& options);
  const Options& options() const;
  void setEventSink(EventSink* sink);

  // Any chunk size. arrivalWallNs stamps packets of this chunk (live mode clock / PCR jitter).
  void feed(const uint8_t* data, size_t size, int64_t arrivalWallNs = nowWallNs());
  void flush();   // end of stream: emit pending PES, finalise bitrate bucket
  void reset();   // forget everything (keeps sink/callbacks, applies pending options)
  // Live mode: advances the stream clock to `wallNs` and evaluates the ETR 290 timers even when no data arrives
  // (e.g. call every 100 ms from the input thread so PAT/PMT/PID timeouts fire on a dead input). No-op otherwise.
  void tick(int64_t wallNs = nowWallNs());

  // Thread-safe snapshot; series and table trees are only copied when requested.
  TsSnapshot snapshot(bool includeSeries = false, bool includeTableTrees = false) const;
  Json tableTree(uint16_t pid, uint8_t tableId, uint16_t tableIdExtension) const;
  // Raw last packets (oldest first) of a PID for a hex view. Each entry is the packet as found in the input: 188 or
  // 204 bytes starting with the sync byte; 192-byte M2TS packets start with their 4-byte timestamp prefix.
  std::vector<std::vector<uint8_t>> lastPackets(uint16_t pid) const;

  // Callbacks are invoked from inside feed() (same thread, analyzer lock held; re-entrant calls are allowed).
  void setPacketCallback(PacketCallback cb);
  // Complete PES packets with payload ("PES-payload callback" for ES parsers). PesPacket carries pid, esOffset (ES
  // byte offset of payload[0]), pts/dts, byteOffset (file offset of the PES start) and the per-packet layout.
  // `onlyPids` restricts payload collection to these PIDs (empty = all PES PIDs).
  void setPesCallback(PesCallback cb, const std::vector<uint16_t>& onlyPids = std::vector<uint16_t>());
  // Cheap header-only notification for every PES packet start (all PES PIDs).
  void setPesHeaderCallback(PesHeaderCallback cb);
  void setSectionCallback(SectionCallback cb);
  void setTableCallback(TableCallback cb);
  void setScte35Callback(Scte35Callback cb);
  // Inner TS bytes extracted from the T2-MI PLP (multiple of 188 bytes).
  void setT2miTsCallback(std::function<void(const uint8_t*, size_t)> cb);
  // Nested analyzer for the T2-MI inner TS (nullptr when no T2-MI stream is being analysed).
  TsAnalyzer* innerT2miAnalyzer() const;

  // ---- syntax index (nullptr unless options.buildIndex). The index is internally synchronised and may be queried
  // from any thread while the analysis runs. ES units from mats_codec are added with index()->addEsItem(); the ES
  // offset map is fed automatically for PIDs whose payload is delivered through the PES callback.
  std::shared_ptr<StreamIndex> index() const;

  // ---- ETR 290 occurrence list ("TR 101 290" panel)
  size_t etr290OccurrenceCount() const;
  std::vector<Etr290Occurrence> etr290Occurrences(size_t first = 0, size_t maxCount = SIZE_MAX) const;
  uint64_t etr290DroppedOccurrences() const;
  void setEtr290CheckEnabled(Etr290Check check, bool enabled);  // takes effect immediately

  // ---- offset based series. pid: PCR PID for Pcr*, PES PID for Pts/Dts/*Delta/*MinusPcr, for Bitrate -1 = total
  // mux, 0x1FFF = null packets, else the PID. PtsDelta / DtsDelta are derived on request.
  std::vector<OffsetSample> offsetSeries(OffsetSeriesType type, int pid) const;
  std::vector<int> offsetSeriesPids(OffsetSeriesType type) const;
  int64_t packetIndexOf(int64_t byteOffset) const;  // -1 when unknown

  // ---- content decoders (TsAnalyzerOptions::decodeTeletext / decodeSubtitles / buildEpg). The objects are
  // internally synchronised and may be queried from any thread; they are fed from inside feed(). reset() replaces
  // them. nullptr when disabled / the PID is not a teletext (DVB subtitle) PID of any PMT.
  std::shared_ptr<TeletextDecoder> teletextDecoder(uint16_t pid) const;
  std::vector<uint16_t> teletextPids() const;
  std::shared_ptr<DvbSubtitleDecoder> subtitleDecoder(uint16_t pid) const;
  std::vector<uint16_t> subtitlePids() const;
  std::shared_ptr<EpgModel> epg() const;

  int64_t streamTimeNs() const;
  uint64_t packetCount() const;
  uint64_t byteCount() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// File convenience wrapper with a Json report.
class TsFileAnalyzer {
 public:
  // progress(bytesDone, totalBytes) -> return false to abort.
  using ProgressCallback = std::function<bool(uint64_t, uint64_t)>;
  TsFileAnalyzer() = default;
  Status analyzeFile(const std::string& path, const TsAnalyzer::Options& options, ProgressCallback progress = nullptr,
                     EventSink* extraSink = nullptr);
  const TsSnapshot& snapshot() const { return snapshot_; }
  const std::vector<Event>& events() const { return events_; }
  // {"file":..., "format":..., "snapshot": TsSnapshot::toJson(), "events": [...], "summary": {...}}
  Json report(bool includeSeries = false, bool includeTableTrees = true) const;

 private:
  std::string path_;
  TsSnapshot snapshot_;
  std::vector<Event> events_;
  std::string format_;
  uint64_t fileSize_ = 0;
  double elapsedSec_ = 0;
};

}  // namespace ts
}  // namespace mats
