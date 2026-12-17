#include "mats/net/InputSource.h"

#include <cmath>

#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {
namespace net {

const char* contentHintName(ContentHint h) {
  switch (h) {
    case ContentHint::TS: return "ts";
    case ContentHint::FMP4: return "fmp4";
    case ContentHint::Unknown: break;
  }
  return "unknown";
}

// ---------------------------------------------------------------- JSON of stats structs

Json InputStats::toJson() const {
  Json j = Json::object();
  j["bytes"] = static_cast<long long>(bytes);
  j["chunks"] = static_cast<long long>(chunks);
  j["bitrate"] = bitrateBps;
  j["bitrateAvg"] = bitrateAvgBps;
  j["uptimeSec"] = uptimeSec;
  j["reconnects"] = reconnects;
  if (!lastError.empty()) j["lastError"] = lastError;
  if (openedWallNs) j["opened"] = formatIso8601(openedWallNs);
  if (lastDataWallNs) j["lastData"] = formatIso8601(lastDataWallNs);
  return j;
}

Json IatStats::toJson() const {
  Json j = Json::object();
  j["count"] = static_cast<long long>(count);
  j["minMs"] = minMs;
  j["maxMs"] = maxMs;
  j["meanMs"] = meanMs;
  j["stddevMs"] = stddevMs;
  j["lastMs"] = lastMs;
  j["jitterMs"] = jitterMs;
  return j;
}

Json RtpStats::toJson() const {
  Json j = Json::object();
  j["active"] = active;
  if (!active) return j;
  j["ssrc"] = static_cast<long long>(ssrc);
  j["payloadType"] = payloadType;
  j["packets"] = static_cast<long long>(packets);
  j["expected"] = static_cast<long long>(expected);
  j["lost"] = static_cast<long long>(lost);
  j["duplicates"] = static_cast<long long>(duplicates);
  j["reordered"] = static_cast<long long>(reordered);
  j["late"] = static_cast<long long>(late);
  j["sequenceDiscontinuities"] = static_cast<long long>(sequenceDiscontinuities);
  j["lossEvents"] = static_cast<long long>(lossEvents);
  j["maxBurstLoss"] = static_cast<long long>(maxBurstLoss);
  j["ssrcChanges"] = static_cast<long long>(ssrcChanges);
  j["jitterMs"] = jitterMs;
  j["jitterMaxMs"] = jitterMaxMs;
  j["lastSeq"] = lastSeq;
  j["fecDetected"] = fecDetected;
  if (fecDetected) {
    j["fecRowPackets"] = static_cast<long long>(fecRowPackets);
    j["fecColPackets"] = static_cast<long long>(fecColPackets);
  }
  return j;
}

Json MdiStats::toJson() const {
  Json j = Json::object();
  j["active"] = active;
  if (!active) return j;
  j["dfMs"] = dfMs;
  j["dfMaxMs"] = dfMaxMs;
  j["dfAvgMs"] = dfAvgMs;
  j["mlr"] = mlr;
  j["mlrMax"] = mlrMax;
  j["mlrAvg"] = mlrAvg;
  j["lostPacketsTotal"] = static_cast<long long>(lostPacketsTotal);
  j["mediaRate"] = mediaRateBps;
  j["intervals"] = static_cast<long long>(intervals);
  return j;
}

Json SrtStats::toJson() const {
  Json j = Json::object();
  j["connected"] = connected;
  j["latencyMs"] = latencyMs;
  j["rttMs"] = rttMs;
  j["bandwidthMbps"] = bandwidthMbps;
  j["recvRateMbps"] = recvRateMbps;
  j["sendRateMbps"] = sendRateMbps;
  j["pktReceived"] = static_cast<long long>(pktReceived);
  j["pktLost"] = static_cast<long long>(pktLost);
  j["pktRetransmitted"] = static_cast<long long>(pktRetransmitted);
  j["pktDropped"] = static_cast<long long>(pktDropped);
  j["pktBelated"] = static_cast<long long>(pktBelated);
  j["pktFlightSize"] = static_cast<long long>(pktFlightSize);
  j["bytesReceived"] = static_cast<long long>(bytesReceived);
  j["rcvBufferBytes"] = static_cast<long long>(rcvBufferBytes);
  j["rcvBufferMs"] = rcvBufferMs;
  j["reconnects"] = reconnects;
  return j;
}

Json DvbSignalStats::toJson() const {
  Json j = Json::object();
  j["lock"] = lock;
  j["hasSignal"] = hasSignal;
  j["hasCarrier"] = hasCarrier;
  j["hasViterbi"] = hasViterbi;
  j["hasSync"] = hasSync;
  j["statusFlags"] = static_cast<long long>(statusFlags);
  if (!std::isnan(strengthDbm)) j["strengthDbm"] = strengthDbm;
  if (strengthPercent >= 0) j["strengthPercent"] = strengthPercent;
  if (!std::isnan(snrDb)) j["snrDb"] = snrDb;
  j["ber"] = ber;
  j["uncorrectedBlocks"] = static_cast<long long>(uncorrectedBlocks);
  if (!deliverySystem.empty()) j["deliverySystem"] = deliverySystem;
  return j;
}

Json QosStats::toJson() const {
  Json j = Json::object();
  j["bitrate"] = bitrateBps;
  j["bitrateAvg"] = bitrateAvgBps;
  j["datagrams"] = static_cast<long long>(datagrams);
  j["tsPackets"] = static_cast<long long>(tsPackets);
  j["ccErrors"] = static_cast<long long>(ccErrors);
  j["inputLossCount"] = static_cast<long long>(inputLossCount);
  j["inputLost"] = inputLost;
  if (lastLossWallNs) j["lastLoss"] = formatIso8601(lastLossWallNs);
  j["iat"] = iat.toJson();
  j["rtp"] = rtp.toJson();
  j["mdi"] = mdi.toJson();
  if (srt.connected || srt.pktReceived) j["srt"] = srt.toJson();
  if (!dvb.deliverySystem.empty()) j["dvb"] = dvb.toJson();
  return j;
}

// ---------------------------------------------------------------- SourceOptions

void SourceOptions::applyUrl(const ParsedUrl& url) {
  for (const auto& kv : url.params) params[kv.first] = kv.second;
  if (!url.userInfo.empty() && (url.scheme == "udp" || url.scheme == "rtp")) sourceAddress = url.userInfo;
  std::string h = toLower(url.param("hint"));
  if (h == "ts") hint = ContentHint::TS;
  else if (h == "fmp4" || h == "mp4") hint = ContentHint::FMP4;
  // file
  if (url.hasParam("chunk")) chunkSize = size_t(url.paramInt64("chunk", int64_t(chunkSize)));
  alignTs = url.paramBool("align", alignTs);
  if (url.hasParam("pace")) paceBitrate = url.paramDouble("pace", paceBitrate);
  if (url.hasParam("bitrate")) paceBitrate = url.paramDouble("bitrate", paceBitrate);
  paceFromPcr = url.paramBool("pcr", paceFromPcr);
  loop = url.paramBool("loop", loop);
  if (url.hasParam("offset")) startOffset = uint64_t(url.paramInt64("offset", int64_t(startOffset)));
  // udp / rtp
  if (url.hasParam("ifaddr")) ifaddr = url.param("ifaddr");
  if (url.hasParam("iface")) ifaddr = url.param("iface");
  if (url.hasParam("buffer")) recvBufferBytes = int(url.paramInt64("buffer", recvBufferBytes));
  if (url.hasParam("timeout")) inputLossTimeoutMs = url.paramInt("timeout", inputLossTimeoutMs);
  if (url.hasParam("fifo")) fifoDatagrams = url.paramInt("fifo", fifoDatagrams);
  if (url.hasParam("rtp")) {
    std::string r = toLower(url.param("rtp"));
    if (r == "auto") rtpMode = RtpMode::Auto;
    else rtpMode = url.paramBool("rtp", true) ? RtpMode::Force : RtpMode::Off;
  }
  if (url.hasParam("reorder")) rtpReorderMs = url.paramInt("reorder", rtpReorderMs);
  rtpFecDetect = url.paramBool("fec", rtpFecDetect);
  mdi = url.paramBool("mdi", mdi);
  if (url.hasParam("df")) mdiDfWarningMs = url.paramDouble("df", mdiDfWarningMs);
  if (url.hasParam("nominal")) mdiNominalBitrate = url.paramDouble("nominal", mdiNominalBitrate);
  // srt
  if (url.hasParam("mode")) srtMode = toLower(url.param("mode"));
  if (url.hasParam("latency")) srtLatencyMs = url.paramInt("latency", srtLatencyMs);
  if (url.hasParam("passphrase")) srtPassphrase = url.param("passphrase");
  if (url.hasParam("pbkeylen")) srtPbKeyLen = url.paramInt("pbkeylen", srtPbKeyLen);
  if (url.hasParam("streamid")) srtStreamId = url.param("streamid");
  if (url.hasParam("maxbw")) srtMaxBw = url.paramInt64("maxbw", srtMaxBw);
  if (url.hasParam("inputbw")) srtInputBw = url.paramInt64("inputbw", srtInputBw);
  if (url.hasParam("payloadsize")) srtPayloadSize = url.paramInt("payloadsize", srtPayloadSize);
  // connection
  if (url.hasParam("conntimeout")) connectTimeoutMs = url.paramInt("conntimeout", connectTimeoutMs);
  autoReconnect = url.paramBool("reconnect", autoReconnect);
  if (url.hasParam("reconnectdelay")) reconnectDelayMs = url.paramInt("reconnectdelay", reconnectDelayMs);
  if (url.hasParam("reconnectmax")) reconnectMaxDelayMs = url.paramInt("reconnectmax", reconnectMaxDelayMs);
  // http
  if (url.hasParam("readtimeout")) httpReadTimeoutMs = url.paramInt("readtimeout", httpReadTimeoutMs);
  tlsVerify = url.paramBool("verify", tlsVerify);
  if (url.hasParam("useragent")) userAgent = url.param("useragent");
  // hls / dash
  if (url.hasParam("variant")) hlsVariant = url.paramInt("variant", hlsVariant);
  if (url.hasParam("maxbandwidth")) maxBandwidth = url.paramInt64("maxbandwidth", maxBandwidth);
  if (url.hasParam("livestart")) hlsLiveStartSegments = url.paramInt("livestart", hlsLiveStartSegments);
  if (url.hasParam("video")) dashVideoRepresentation = url.param("video");
  if (url.hasParam("audio")) dashAudioRepresentation = url.param("audio");
  if (url.hasParam("delay")) dashPresentationDelaySec = url.paramDouble("delay", dashPresentationDelaySec);
  // ffmpeg
  if (url.hasParam("ffopts")) ffmpegOptions = url.param("ffopts");
}

Json SourceOptions::toJson() const {
  Json j = Json::object();
  j["hint"] = contentHintName(hint);
  j["chunkSize"] = static_cast<long long>(chunkSize);
  j["alignTs"] = alignTs;
  j["paceBitrate"] = paceBitrate;
  j["paceFromPcr"] = paceFromPcr;
  j["loop"] = loop;
  j["startOffset"] = static_cast<long long>(startOffset);
  j["ifaddr"] = ifaddr;
  j["sourceAddress"] = sourceAddress;
  j["recvBufferBytes"] = recvBufferBytes;
  j["inputLossTimeoutMs"] = inputLossTimeoutMs;
  j["fifoDatagrams"] = fifoDatagrams;
  j["rtpMode"] = rtpMode == RtpMode::Off ? "off" : (rtpMode == RtpMode::Auto ? "auto" : "force");
  j["rtpReorderMs"] = rtpReorderMs;
  j["rtpFecDetect"] = rtpFecDetect;
  j["mdi"] = mdi;
  j["mdiDfWarningMs"] = mdiDfWarningMs;
  j["mdiNominalBitrate"] = mdiNominalBitrate;
  j["srtMode"] = srtMode;
  j["srtLatencyMs"] = srtLatencyMs;
  j["srtPbKeyLen"] = srtPbKeyLen;
  j["srtStreamId"] = srtStreamId;
  j["srtEncrypted"] = !srtPassphrase.empty();
  j["connectTimeoutMs"] = connectTimeoutMs;
  j["autoReconnect"] = autoReconnect;
  j["httpReadTimeoutMs"] = httpReadTimeoutMs;
  j["tlsVerify"] = tlsVerify;
  j["userAgent"] = userAgent;
  j["hlsVariant"] = hlsVariant;
  j["maxBandwidth"] = static_cast<long long>(maxBandwidth);
  j["dashVideo"] = dashVideoRepresentation;
  j["dashAudio"] = dashAudioRepresentation;
  return j;
}

// ---------------------------------------------------------------- InputSource

InputSource::InputSource(std::string url, SourceOptions options) : options_(std::move(options)), url_(std::move(url)) {
  sink_ = options_.eventSink;
  sourceName_ = options_.sourceName.empty() ? url_ : options_.sourceName;
}

InputSource::~InputSource() = default;

void InputSource::close() { markClosed(); }

void InputSource::interrupt() { interrupt_.store(true); }

bool InputSource::isOpen() const {
  std::lock_guard<std::mutex> lock(baseMutex_);
  return open_;
}

bool InputSource::eof() const {
  std::lock_guard<std::mutex> lock(baseMutex_);
  return eof_;
}

InputStats InputSource::stats() const {
  std::lock_guard<std::mutex> lock(baseMutex_);
  InputStats s = stats_;
  int64_t now = nowMonotonicNs();
  if (open_) {
    s.uptimeSec = double(now - openedMonoNs_) / 1e9;
    s.bitrateBps = rate_.rate(double(now) / 1e9);
    s.bitrateAvgBps = s.uptimeSec > 0 ? double(s.bytes) * 8.0 / s.uptimeSec : 0.0;
  }
  return s;
}

std::string InputSource::url() const { return url_; }

std::string InputSource::description() const { return url_; }

QosStats InputSource::qosSnapshot() const { return QosStats(); }

void InputSource::setEventSink(EventSink* sink) {
  std::lock_guard<std::mutex> lock(baseMutex_);
  sink_ = sink;
  options_.eventSink = sink;
}

EventSink* InputSource::eventSink() const {
  std::lock_guard<std::mutex> lock(baseMutex_);
  return sink_;
}

void InputSource::setSourceName(const std::string& name) {
  std::lock_guard<std::mutex> lock(baseMutex_);
  sourceName_ = name;
}

std::string InputSource::sourceName() const {
  std::lock_guard<std::mutex> lock(baseMutex_);
  return sourceName_;
}

void InputSource::markOpened() {
  std::lock_guard<std::mutex> lock(baseMutex_);
  open_ = true;
  eof_ = false;
  openedMonoNs_ = nowMonotonicNs();
  stats_.openedWallNs = nowWallNs();
  stats_.lastError.clear();
}

void InputSource::markClosed() {
  std::lock_guard<std::mutex> lock(baseMutex_);
  if (open_) {
    int64_t now = nowMonotonicNs();
    double up = double(now - openedMonoNs_) / 1e9;
    stats_.uptimeSec = up;
    stats_.bitrateAvgBps = up > 0 ? double(stats_.bytes) * 8.0 / up : 0.0;
  }
  open_ = false;
  stats_.openedWallNs = 0;
  rate_.clear();
  interrupt_.store(false);
}

void InputSource::setEof(bool eof) {
  std::lock_guard<std::mutex> lock(baseMutex_);
  eof_ = eof;
}

void InputSource::recordChunk(size_t bytes, int64_t monoNs, int64_t wallNs) {
  std::lock_guard<std::mutex> lock(baseMutex_);
  stats_.bytes += bytes;
  ++stats_.chunks;
  stats_.lastDataWallNs = wallNs;
  rate_.add(double(monoNs) / 1e9, double(bytes) * 8.0);
}

void InputSource::setLastError(const std::string& message) {
  std::lock_guard<std::mutex> lock(baseMutex_);
  stats_.lastError = message;
}

Status InputSource::fail(const std::string& message) {
  setLastError(message);
  return Status::Error(message);
}

void InputSource::incrementReconnects() {
  std::lock_guard<std::mutex> lock(baseMutex_);
  ++stats_.reconnects;
}

void InputSource::stampChunk(DataChunk* chunk, int64_t monoNs, int64_t wallNs) {
  chunk->arrivalMonoNs = monoNs;
  chunk->arrivalWallNs = wallNs;
  if (options_.hint != ContentHint::Unknown) chunk->hint = options_.hint;
  {
    std::lock_guard<std::mutex> lock(baseMutex_);
    chunk->sequence = sequence_++;
  }
  recordChunk(chunk->data.size(), monoNs, wallNs);
}

void InputSource::emitEvent(Severity severity, const std::string& code, const std::string& message, Json details,
                            const char* category) const {
  EventSink* sink = nullptr;
  std::string source;
  {
    std::lock_guard<std::mutex> lock(baseMutex_);
    sink = sink_;
    source = sourceName_;
  }
  if (!sink) return;
  Event e;
  e.wallTimeNs = nowWallNs();
  e.source = source;
  e.category = category ? category : "QoS";
  e.code = code;
  e.severity = severity;
  e.message = message;
  e.details = std::move(details);
  sink->onEvent(e);
}

// ---------------------------------------------------------------- buildInfo

Json buildInfo() {
  Json j = Json::object();
#if defined(MATS_NET_HAVE_SRT)
  j["srt"] = true;
#else
  j["srt"] = false;
#endif
#if defined(MATS_NET_HAVE_OPENSSL)
  j["openssl"] = true;
#else
  j["openssl"] = false;
#endif
#if defined(MATS_NET_HAVE_FFMPEG)
  j["ffmpeg"] = true;
#else
  j["ffmpeg"] = false;
#endif
#if defined(MATS_NET_HAVE_NDI)
  j["ndi"] = true;
#else
  j["ndi"] = false;
#endif
#if defined(MATS_NET_HAVE_LINUX_DVB)
  j["dvb"] = true;
#else
  j["dvb"] = false;
#endif
  j["sdi"] = false;
  return j;
}

}  // namespace net
}  // namespace mats
