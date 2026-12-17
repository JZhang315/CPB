// Core input abstraction of mats_net: every input (file, UDP/RTP, SRT, HTTP/HLS/DASH, FFmpeg, DVB)
// delivers DataChunks through InputSource::read(). SourceFactory::create() dispatches on URL scheme.
#pragma once
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/core/Stats.h"
#include "mats/core/Status.h"
#include "mats/net/QosStats.h"
#include "mats/net/Url.h"

namespace mats {
namespace net {

enum class ContentHint { Unknown = 0, TS, FMP4 };
const char* contentHintName(ContentHint h);

// One unit of delivered data: a datagram payload, a file chunk, a piece of an HLS/DASH segment...
struct DataChunk {
  std::vector<uint8_t> data;
  int64_t arrivalWallNs = 0;    // wall clock when received (ns since epoch)
  int64_t arrivalMonoNs = 0;    // monotonic clock when received
  int64_t sequence = 0;         // chunk counter of the source (0-based)
  int rtpSeq = -1;              // RTP sequence number, -1 when not RTP
  uint32_t rtpTimestamp = 0;
  bool rtpMarker = false;
  int payloadType = -1;         // RTP payload type, -1 when not RTP
  ContentHint hint = ContentHint::Unknown;
  bool isInit = false;          // HLS/DASH initialisation segment (delivered once per map change)
  std::string track;            // DASH: "video"/"audio" representation tag; empty otherwise
  std::string uri;              // HLS/DASH: segment URI the bytes belong to; FileSource: path
  int64_t byteOffset = -1;      // byte position of data[0] inside the file/segment when known
  double mediaTimeSec = -1.0;   // HLS/DASH: segment start time (playlist/presentation time) when known

  void clear() {
    data.clear();
    arrivalWallNs = arrivalMonoNs = 0;
    rtpSeq = -1;
    rtpTimestamp = 0;
    rtpMarker = false;
    payloadType = -1;
    hint = ContentHint::Unknown;
    isInit = false;
    track.clear();
    uri.clear();
    byteOffset = -1;
    mediaTimeSec = -1.0;
  }
};

struct InputStats {
  uint64_t bytes = 0;
  uint64_t chunks = 0;
  double bitrateBps = 0;        // current (1 s sliding window)
  double bitrateAvgBps = 0;     // average since open
  double uptimeSec = 0;         // seconds since open() succeeded (0 when closed)
  int reconnects = 0;
  std::string lastError;
  int64_t openedWallNs = 0;     // 0 when not open
  int64_t lastDataWallNs = 0;   // wall time of the last delivered chunk
  Json toJson() const;
};

enum class RtpMode { Off = 0, Auto, Force };

// Options for all sources (unused fields are ignored by a given source). URL query parameters
// override these values via applyUrl() - the mapping is listed next to each field.
struct SourceOptions {
  // --- generic
  EventSink* eventSink = nullptr;    // where QoS/System events go (may be nullptr)
  std::string sourceName;            // Event.source; defaults to the URL
  ContentHint hint = ContentHint::Unknown;  // "hint=ts|fmp4" forces the delivered content hint
  // --- file (file:// or plain path)
  size_t chunkSize = 64 * 1024;      // "chunk=" bytes per read (aligned to packet size when alignTs)
  bool alignTs = true;               // "align=0|1" align chunk size to 188/192/204 when TS detected
  double paceBitrate = 0;            // "pace=" or "bitrate=" bits/s; 0 = as fast as possible
  bool paceFromPcr = false;          // "pcr=1" pace by PCR of the first PCR PID found (TS only)
  bool loop = false;                 // "loop=1" restart at EOF
  uint64_t startOffset = 0;          // "offset=" start byte offset
  // --- udp / rtp
  std::string ifaddr;                // "ifaddr=" local interface IPv4 address (or IPv6 interface index/name)
  std::string sourceAddress;         // SSM source (udp://src@group:port) -> IP_ADD_SOURCE_MEMBERSHIP
  int recvBufferBytes = 4 * 1024 * 1024;  // "buffer=" SO_RCVBUF
  int inputLossTimeoutMs = 1000;     // "timeout=" no datagram for this long -> Event input_loss
  int fifoDatagrams = 0;             // "fifo=" >0: receiver thread + bounded FIFO (precise timestamps)
  RtpMode rtpMode = RtpMode::Auto;   // "rtp=0|1|auto" (rtp:// forces on)
  int rtpReorderMs = 0;              // "reorder=" reordering buffer depth in ms (0 = off)
  bool rtpFecDetect = true;          // "fec=0|1" SMPTE 2022-1 FEC detection on ports +2/+4 (rtp:// only)
  bool mdi = true;                   // "mdi=0|1" RFC 4445 meter on TS payloads
  double mdiDfWarningMs = 50.0;      // "df=" Delay Factor warning threshold (ms)
  double mdiNominalBitrate = 0;      // "nominal=" bits/s nominal TS rate for DF (0 = measured per interval)
  // --- srt
  std::string srtMode = "caller";    // "mode=caller|listener|rendezvous"
  int srtLatencyMs = 120;            // "latency="
  std::string srtPassphrase;         // "passphrase="
  int srtPbKeyLen = 16;              // "pbkeylen=16|24|32"
  std::string srtStreamId;           // "streamid="
  int64_t srtMaxBw = -1;             // "maxbw=" bytes/s (-1 = libsrt default)
  int64_t srtInputBw = 0;            // "inputbw="
  int srtPayloadSize = 1316;         // "payloadsize="
  // --- connection / reconnection (srt, http*, ffmpeg)
  int connectTimeoutMs = 3000;       // "conntimeout="
  bool autoReconnect = true;         // "reconnect=0|1"
  int reconnectDelayMs = 1000;       // "reconnectdelay=" initial backoff
  int reconnectMaxDelayMs = 15000;   // "reconnectmax=" backoff cap
  // --- http(s)
  int httpReadTimeoutMs = 10000;     // "readtimeout="
  bool tlsVerify = true;             // "verify=0|1" certificate verification (system CA store)
  std::string userAgent = "MATS/0.1";
  std::map<std::string, std::string> httpHeaders;  // extra request headers
  // --- hls / dash
  int hlsVariant = -1;               // "variant=" index into master playlist (-1 = auto: highest bandwidth)
  int64_t maxBandwidth = 0;          // "maxbandwidth=" bits/s cap for automatic variant/representation selection
  int hlsLiveStartSegments = 3;      // "livestart=" live: start N segments before the end of the playlist
  std::string dashVideoRepresentation;  // "video=" representation id ("" = auto highest bandwidth)
  std::string dashAudioRepresentation;  // "audio=" representation id ("" = first, "none" = disabled)
  double dashPresentationDelaySec = 0;  // "delay=" live edge delay (0 = MPD suggestedPresentationDelay / 3 segments)
  // --- ffmpeg
  std::string ffmpegOptions;         // "ffopts=k1=v1:k2=v2" extra libavformat options
  // --- raw parameters (all query parameters, lower case keys) for source specific options (dvb://...)
  std::map<std::string, std::string> params;

  // Applies the recognised query parameters of a parsed URL (and the SSM source) to this struct.
  void applyUrl(const ParsedUrl& url);
  Json toJson() const;
};

// Pull interface for byte-oriented inputs.
//  read(chunk, timeoutMs): blocks at most ~timeoutMs. Returns Status::Ok() with chunk->data.empty() on
//  timeout / no data yet; Status::Ok() with data otherwise; an error Status on fatal failure (the source
//  is then closed unless it is reconnecting internally). eof() turns true when the input ended normally
//  (file end without loop, HLS ENDLIST, HTTP body complete) - read() then returns Ok + empty.
//
// Threading model:
//  - open(), read() and close() must be called from ONE thread at a time (the "reading thread", e.g. a
//    NetworkMonitor worker). Some sources run internal threads (UdpSource FIFO mode receiver, FfmpegSource
//    demux/remux thread); those are started by open() and joined by close()/the destructor.
//  - stats(), qosSnapshot(), description(), isOpen(), eof(), url(), sourceName(), setEventSink() and the
//    source specific *Stats() getters are safe to call from any thread while the reading thread works.
//  - interrupt() is safe from any thread: a blocking open()/read() returns promptly (read(): Ok + empty);
//    the reading thread is then expected to close() the source. close() clears the request.
//  - Events are emitted from the reading thread (or the source's internal thread) and never while a lock that
//    qosSnapshot()/stats() needs is held, so sinks may query the source from onEvent().
class InputSource {
 public:
  virtual ~InputSource();

  virtual Status open() = 0;
  virtual void close();
  // Thread-safe request to abort blocking work (see above). Overrides must call InputSource::interrupt().
  virtual void interrupt();
  bool interruptRequested() const { return interrupt_.load(); }
  virtual bool isOpen() const;
  virtual Status read(DataChunk* chunk, int timeoutMs) = 0;
  virtual bool eof() const;

  virtual InputStats stats() const;
  virtual std::string url() const;
  virtual std::string description() const;
  // Pointer to the live QoS structure (nullptr for sources without QoS). Fields are updated from the
  // reading thread; use qosSnapshot() from other threads.
  virtual const QosStats* qos() const { return nullptr; }
  virtual QosStats qosSnapshot() const;
  // Network sources are live (no EOF) and get reconnected by NetworkMonitor.
  virtual bool isNetwork() const { return false; }
  virtual bool isLive() const { return isNetwork(); }

  void setEventSink(EventSink* sink);
  EventSink* eventSink() const;
  void setSourceName(const std::string& name);  // Event.source (default: url)
  std::string sourceName() const;
  const SourceOptions& options() const { return options_; }

 protected:
  InputSource(std::string url, SourceOptions options);
  // Helpers for implementations.
  void markOpened();
  void markClosed();
  void setEof(bool eof);
  void recordChunk(size_t bytes, int64_t monoNs, int64_t wallNs);
  void setLastError(const std::string& message);
  Status fail(const std::string& message);  // setLastError + Status::Error
  void incrementReconnects();
  // Fills sequence/arrival times (and the forced hint when configured).
  void stampChunk(DataChunk* chunk, int64_t monoNs, int64_t wallNs);
  void emitEvent(Severity severity, const std::string& code, const std::string& message, Json details = Json(),
                 const char* category = "QoS") const;

  SourceOptions options_;
  mutable std::mutex mutex_;  // free for derived classes (the base uses its own lock)

 private:
  mutable std::mutex baseMutex_;
  std::string url_;
  std::string sourceName_;
  EventSink* sink_ = nullptr;
  std::atomic<bool> interrupt_{false};
  bool open_ = false;
  bool eof_ = false;
  int64_t openedMonoNs_ = 0;
  InputStats stats_;
  mutable RateCounter rate_{1.0};
  int64_t sequence_ = 0;
};

// Creates the right InputSource for a URL:
//   plain path / file://           FileSource (file://...?type=ffmpeg -> FfmpegSource remux of any container)
//   udp://[src@]host:port          UdpSource (RTP auto-detected unless rtp=0)
//   rtp://[src@]host:port          RtpSource (RFC 3550, FEC detection)
//   srt://host:port                SrtSource (libsrt, if compiled in)
//   http(s)://...m3u8              HlsSource
//   http(s)://...mpd               DashSource
//   http(s)://... other            HttpSource (progressive download; .m3u8/.mpd content types re-dispatched at open)
//   rtmp(s)://, rtsp://, rist://   FfmpegSource (libavformat remux to TS, if compiled in)
//   ffmpeg://<url or path>         FfmpegSource for anything libavformat can open
//   http(s)://...?type=hls|dash|ffmpeg forces the HTTP based source type
//   dvb://adapterN?...             DvbSource (Linux DVB API; Windows stub)
//   ndi://name                     NdiSource (stub: SDK not integrated)
//   sdi://device                   SdiSource (stub: DeckLink SDK not integrated)
class SourceFactory {
 public:
  // Returns nullptr and sets *status when the URL is invalid or the scheme is unsupported.
  static std::unique_ptr<InputSource> create(const std::string& url, const SourceOptions& options = SourceOptions(),
                                             Status* status = nullptr);
  static bool supportsScheme(const std::string& scheme);
  static std::vector<std::string> supportedSchemes();
  // Scheme for a URL string ("file" for plain paths, "" when unparsable).
  static std::string schemeOf(const std::string& url);
};

// Compile-time feature availability of this build of mats_net: {"srt":bool,"openssl":bool,"ffmpeg":bool,"ndi":bool,"dvb":bool,...}
Json buildInfo();

}  // namespace net
}  // namespace mats
