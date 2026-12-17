#include "mats/ts/Ps.h"

#include <algorithm>
#include <fstream>
#include <map>

#include "mats/core/Bytes.h"
#include "mats/core/Crc32.h"
#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/ts/Descriptor.h"

namespace mats {
namespace ts {

namespace {
Json tsOrNull(int64_t v) { return v == kInvalidTimestamp ? Json() : Json(double(v)); }
constexpr size_t kMaxPsUnit = 65535 + 6;
}  // namespace

// ------------------------------------------------------------------------------------------------ Json

Json PsPackHeader::toJson() const {
  Json j = Json::object();
  j["mpeg1"] = mpeg1;
  j["SCR"] = tsOrNull(scr);
  if (scr != kInvalidTimestamp) j["SCR_time"] = pcrToString(scr);
  j["program_mux_rate_bps"] = double(muxRateBps);
  j["pack_stuffing_length"] = int(stuffingLength);
  return j;
}

Json PsSystemHeader::toJson() const {
  Json j = Json::object();
  j["rate_bound_bps"] = double(rateBoundBps);
  j["audio_bound"] = int(audioBound);
  j["fixed_flag"] = fixedFlag;
  j["CSPS_flag"] = cspsFlag;
  j["system_audio_lock_flag"] = systemAudioLock;
  j["system_video_lock_flag"] = systemVideoLock;
  j["video_bound"] = int(videoBound);
  j["packet_rate_restriction_flag"] = packetRateRestriction;
  Json arr = Json::array();
  for (auto& s : streams) {
    Json e = Json::object();
    e["stream_id"] = strf("0x%02X", s.streamId);
    e["stream_id_name"] = pesStreamIdName(s.streamId);
    e["P-STD_buffer_bound_scale"] = s.bufferBoundScale;
    e["P-STD_buffer_size_bound"] = int(s.bufferSizeBound);
    e["buffer_size_bytes"] = double(s.bufferSizeBytes());
    arr.push_back(e);
  }
  j["streams"] = arr;
  return j;
}

Json PsProgramStreamMap::toJson() const {
  Json j = Json::object();
  j["version"] = int(version);
  j["current_next_indicator"] = currentNext;
  DescriptorContext ctx;
  j["program_stream_info"] = descriptorsToJson(descriptorsRaw.data(), descriptorsRaw.size(), ctx);
  Json arr = Json::array();
  for (auto& s : streams) {
    Json e = Json::object();
    e["stream_type"] = strf("0x%02X", s.streamType);
    e["stream_type_name"] = streamTypeName(s.streamType);
    e["elementary_stream_id"] = strf("0x%02X", s.elementaryStreamId);
    e["codec"] = s.classification.codec;
    e["description"] = s.classification.description;
    DescriptorContext ectx;
    ectx.streamType = s.streamType;
    e["descriptors"] = descriptorsToJson(s.descriptorsRaw.data(), s.descriptorsRaw.size(), ectx);
    arr.push_back(e);
  }
  j["elementary_streams"] = arr;
  j["crc_valid"] = crcValid;
  return j;
}

Json PsStreamInfo::toJson() const {
  Json j = Json::object();
  j["stream_id"] = strf("0x%02X", streamId);
  j["stream_id_name"] = pesStreamIdName(streamId);
  if (subStreamId) j["sub_stream_id"] = strf("0x%02X", subStreamId);
  j["stream_type"] = strf("0x%02X", streamType);
  j["kind"] = pidKindName(kind);
  j["codec"] = codec;
  j["codec_name"] = codecDisplayName(codec);
  j["description"] = description;
  j["packets"] = double(packets);
  j["bytes"] = double(bytes);
  j["bitrate_bps"] = bitrateBps;
  j["bitrate_human"] = humanBitrate(bitrateBps);
  j["first_pts"] = tsOrNull(firstPts);
  j["last_pts"] = tsOrNull(lastPts);
  if (firstPts != kInvalidTimestamp) j["first_pts_time"] = ptsToString(firstPts);
  if (lastPts != kInvalidTimestamp) j["last_pts_time"] = ptsToString(lastPts);
  j["pts_count"] = double(ptsCount);
  j["dts_count"] = double(dtsCount);
  return j;
}

const PsStreamInfo* PsSnapshot::findStream(uint8_t streamId, uint8_t subStreamId) const {
  for (auto& s : streams)
    if (s.streamId == streamId && s.subStreamId == subStreamId) return &s;
  return nullptr;
}

Json PsSnapshot::toJson() const {
  Json j = Json::object();
  j["source"] = source;
  j["bytes"] = double(bytes);
  j["packs"] = double(packs);
  j["pes_packets"] = double(pesPackets);
  j["mpeg1"] = mpeg1;
  j["mux_rate_bps"] = muxRateBps;
  j["measured_bitrate_bps"] = measuredBitrateBps;
  j["measured_bitrate_human"] = humanBitrate(measuredBitrateBps);
  j["first_scr"] = tsOrNull(firstScr);
  j["last_scr"] = tsOrNull(lastScr);
  j["duration_s"] = double(durationNs) / 1e9;
  j["scr_discontinuities"] = double(scrDiscontinuities);
  j["skipped_bytes"] = double(skippedBytes);
  j["errors"] = double(errors);
  j["end_code_seen"] = endCodeSeen;
  if (hasSystemHeader) j["system_header"] = systemHeader.toJson();
  if (hasPsm) j["program_stream_map"] = psm.toJson();
  Json arr = Json::array();
  for (auto& s : streams) arr.push_back(s.toJson());
  j["streams"] = arr;
  return j;
}

// ------------------------------------------------------------------------------------------------ parsers

int parsePsPackHeader(const uint8_t* d, size_t n, PsPackHeader* out) {
  if (n < 5) return 0;
  if (d[0] != 0 || d[1] != 0 || d[2] != 1 || d[3] != 0xBA) return -1;
  PsPackHeader h;
  if ((d[4] & 0xC0) == 0x40) {  // MPEG-2
    if (n < 14) return 0;
    if ((d[4] & 0x04) == 0 || (d[6] & 0x04) == 0 || (d[8] & 0x04) == 0 || (d[9] & 0x01) == 0) return -1;
    int64_t base = (int64_t((d[4] >> 3) & 7) << 30) | (int64_t(d[4] & 3) << 28) | (int64_t(d[5]) << 20) | (int64_t(d[6] >> 3) << 15) |
                   (int64_t(d[6] & 3) << 13) | (int64_t(d[7]) << 5) | (d[8] >> 3);
    int ext = ((d[8] & 3) << 7) | (d[9] >> 1);
    h.scr = base * 300 + ext;
    uint32_t mux = (uint32_t(d[10]) << 14) | (uint32_t(d[11]) << 6) | (uint32_t(d[12]) >> 2);
    h.muxRateBps = mux * 50u * 8u;
    h.stuffingLength = uint8_t(d[13] & 7);
    const size_t total = 14 + h.stuffingLength;
    if (n < total) return 0;
    if (out) *out = h;
    return int(total);
  }
  if ((d[4] & 0xF0) == 0x20) {  // MPEG-1
    if (n < 12) return 0;
    if ((d[4] & 0x01) == 0 || (d[6] & 0x01) == 0 || (d[8] & 0x01) == 0) return -1;
    h.mpeg1 = true;
    int64_t base = (int64_t((d[4] >> 1) & 7) << 30) | (int64_t(d[5]) << 22) | (int64_t(d[6] >> 1) << 15) | (int64_t(d[7]) << 7) | (d[8] >> 1);
    h.scr = base * 300;
    uint32_t mux = (uint32_t(d[9] & 0x7F) << 15) | (uint32_t(d[10]) << 7) | (uint32_t(d[11]) >> 1);
    h.muxRateBps = mux * 50u * 8u;
    if (out) *out = h;
    return 12;
  }
  return -1;
}

int parsePsSystemHeader(const uint8_t* d, size_t n, PsSystemHeader* out) {
  if (n < 6) return 0;
  if (d[0] != 0 || d[1] != 0 || d[2] != 1 || d[3] != 0xBB) return -1;
  const size_t len = rd16(d + 4);
  const size_t total = 6 + len;
  if (n < total) return 0;
  if (len < 6) return -1;
  PsSystemHeader h;
  const uint8_t* p = d + 6;
  uint32_t rate = ((uint32_t(p[0]) & 0x7F) << 15) | (uint32_t(p[1]) << 7) | (uint32_t(p[2]) >> 1);
  h.rateBoundBps = rate * 50u * 8u;
  h.audioBound = uint8_t(p[3] >> 2);
  h.fixedFlag = (p[3] & 0x02) != 0;
  h.cspsFlag = (p[3] & 0x01) != 0;
  h.systemAudioLock = (p[4] & 0x80) != 0;
  h.systemVideoLock = (p[4] & 0x40) != 0;
  h.videoBound = uint8_t(p[4] & 0x1F);
  h.packetRateRestriction = (p[5] & 0x80) != 0;
  size_t i = 6;
  while (i + 3 <= len && (p[i] & 0x80)) {
    PsSystemHeader::StreamBound b;
    b.streamId = p[i];
    b.bufferBoundScale = (p[i + 1] & 0x20) != 0;
    b.bufferSizeBound = uint16_t(rd16(p + i + 1) & 0x1FFF);
    h.streams.push_back(b);
    i += 3;
  }
  if (out) *out = std::move(h);
  return int(total);
}

bool parsePsProgramStreamMap(const uint8_t* d, size_t n, PsProgramStreamMap* out) {
  if (n < 16 || d[0] != 0 || d[1] != 0 || d[2] != 1 || d[3] != 0xBC) return false;
  const size_t len = rd16(d + 4);
  const size_t total = 6 + len;
  if (n < total || len < 10) return false;
  PsProgramStreamMap m;
  m.currentNext = (d[6] & 0x80) != 0;
  m.version = uint8_t(d[6] & 0x1F);
  size_t i = 8;
  const size_t infoLen = rd16(d + i);
  i += 2;
  if (i + infoLen + 2 > total - 4) return false;
  m.descriptorsRaw.assign(d + i, d + i + infoLen);
  i += infoLen;
  const size_t mapLen = rd16(d + i);
  i += 2;
  const size_t mapEnd = std::min(i + mapLen, total - 4);
  while (i + 4 <= mapEnd) {
    PsmEntry e;
    e.streamType = d[i];
    e.elementaryStreamId = d[i + 1];
    const size_t el = rd16(d + i + 2);
    i += 4;
    if (i + el > mapEnd) break;
    e.descriptorsRaw.assign(d + i, d + i + el);
    e.classification = classifyEs(e.streamType, parseDescriptors(e.descriptorsRaw.data(), e.descriptorsRaw.size()));
    m.streams.push_back(std::move(e));
    i += el;
  }
  m.crcValid = crc32Mpeg2(d, total) == 0;
  if (out) *out = std::move(m);
  return true;
}

// ------------------------------------------------------------------------------------------------ analyzer

struct PsAnalyzer::Impl {
  Options opt;
  EventEmitter em;
  std::function<void(const PesPacket&)> pesCb;
  std::vector<uint8_t> buf;
  size_t rd = 0;
  int64_t base = 0;  // absolute offset of buf[0]
  PsSnapshot snap;
  std::map<uint16_t, PsStreamInfo> streams;  // key streamId << 8 | subStreamId
  int64_t lastScr = kInvalidTimestamp;
  int64_t scrTimeNs = 0;  // accumulated SCR time (handles discontinuities)
  bool inSync = true;
  int64_t windowStart = kInvalidTimestamp;
  int eventsInWindow = 0;
  uint64_t suppressed = 0;

  explicit Impl(const Options& o) : opt(o) { em = EventEmitter(nullptr, o.source, "PS"); }

  void emit(Severity sev, const std::string& code, const std::string& msg, int64_t offset, Json details = Json()) {
    if (!em.sink()) return;
    if (windowStart == kInvalidTimestamp || scrTimeNs - windowStart >= kNsPerSec || scrTimeNs < windowStart) {
      windowStart = scrTimeNs;
      eventsInWindow = 0;
    }
    if (opt.maxEventsPerSecond > 0 && eventsInWindow >= opt.maxEventsPerSecond) {
      ++suppressed;
      return;
    }
    ++eventsInWindow;
    Event e;
    e.wallTimeNs = nowWallNs();
    e.streamTimeNs = scrTimeNs;
    e.byteOffset = offset;
    e.code = code;
    e.severity = sev;
    e.message = msg;
    e.details = std::move(details);
    em.emit(e);
  }

  static bool isPesStreamId(uint8_t id) { return id >= 0xBD; }

  void classify(PsStreamInfo& s, const uint8_t* payload, size_t n) {
    for (auto& e : snap.psm.streams) {
      if (e.elementaryStreamId == s.streamId) {
        s.streamType = e.streamType;
        s.kind = e.classification.kind;
        s.codec = e.classification.codec;
        s.description = e.classification.description;
        if (!s.codec.empty()) return;
      }
    }
    if (!s.codec.empty()) return;
    const uint8_t id = s.streamId;
    EsClassification c;
    if (id >= 0xE0 && id <= 0xEF) {
      c.kind = PidKind::Video;
      c.codec = snap.mpeg1 ? "mpeg1video" : "mpeg2video";
      c.description = snap.mpeg1 ? "MPEG-1 video" : "MPEG-2 video";
      EsClassification sniff;
      if (payload && sniffEsPayload(payload, n, &sniff) && sniff.kind == PidKind::Video) c = sniff;
    } else if (id >= 0xC0 && id <= 0xDF) {
      c.kind = PidKind::Audio;
      c.codec = "mp2";
      c.description = "MPEG audio";
      EsClassification sniff;
      if (payload && sniffEsPayload(payload, n, &sniff) && sniff.kind == PidKind::Audio) c = sniff;
    } else if (id == kStreamIdPrivate1) {
      const uint8_t sub = s.subStreamId;
      if (sub >= 0x80 && sub <= 0x87) {
        c.kind = PidKind::Audio;
        c.codec = "ac3";
        c.description = "AC-3 audio (DVD private stream 1)";
      } else if (sub >= 0x88 && sub <= 0x8F) {
        c.kind = PidKind::Audio;
        c.codec = "dts";
        c.description = "DTS audio (DVD private stream 1)";
      } else if (sub >= 0xA0 && sub <= 0xA7) {
        c.kind = PidKind::Audio;
        c.codec = "lpcm";
        c.description = "LPCM audio (DVD private stream 1)";
      } else if (sub >= 0x20 && sub <= 0x3F) {
        c.kind = PidKind::Subtitle;
        c.codec = "dvd_subtitle";
        c.description = "DVD sub-picture";
      } else {
        c.kind = PidKind::Data;
        c.description = "private_stream_1";
        if (payload) sniffEsPayload(payload, n, &c);
      }
    } else if (id == kStreamIdPadding) {
      c.kind = PidKind::Null;
      c.description = "padding_stream";
    } else {
      c.kind = PidKind::Data;
      c.description = pesStreamIdName(id);
    }
    s.kind = c.kind;
    s.codec = c.codec;
    s.description = c.description;
  }

  void onPack(const PsPackHeader& h, int64_t off) {
    ++snap.packs;
    snap.mpeg1 = h.mpeg1;
    snap.muxRateBps = h.muxRateBps;
    if (snap.firstScr == kInvalidTimestamp) snap.firstScr = h.scr;
    if (lastScr != kInvalidTimestamp) {
      int64_t d = pcrDiff(h.scr, lastScr);
      if (d < 0 || d > kPcrClockHz) {
        ++snap.scrDiscontinuities;
        Json det = Json::object();
        det["previous_scr"] = double(lastScr);
        det["scr"] = double(h.scr);
        emit(Severity::Warning, "scr_discontinuity", strf("SCR discontinuity (%.1f ms) at byte offset %lld", double(d) / 27000.0, static_cast<long long>(off)),
             off, det);
      } else {
        scrTimeNs += d * 1000 / 27;
      }
    }
    lastScr = h.scr;
    snap.lastScr = h.scr;
    snap.durationNs = scrTimeNs;
  }

  void onPes(const uint8_t* d, size_t total, int64_t off) {
    PesHeader h;
    int hl = snap.mpeg1 ? parseMpeg1PesHeader(d, total, &h) : parsePesHeader(d, total, &h);
    if (hl <= 0 || size_t(hl) > total) {
      ++snap.errors;
      emit(Severity::Warning, "pes_header_error", strf("invalid PES header (stream_id 0x%02X) at byte offset %lld", d[3], static_cast<long long>(off)), off);
      return;
    }
    ++snap.pesPackets;
    const uint8_t* payload = d + hl;
    size_t plen = total - size_t(hl);
    uint8_t sub = 0;
    if (h.streamId == kStreamIdPrivate1 && plen > 0) sub = payload[0];
    PsStreamInfo& s = streams[uint16_t((h.streamId << 8) | sub)];
    if (s.packets == 0) {
      s.streamId = h.streamId;
      s.subStreamId = sub;
      const uint8_t* sp = payload;
      size_t sn = plen;
      if (sub && sn > 4) {  // DVD private stream 1: sub id + frame count + first access unit pointer
        sp += 4;
        sn -= 4;
      }
      classify(s, sp, sn);
    }
    ++s.packets;
    s.bytes += total;
    if (h.hasPts) {
      ++s.ptsCount;
      if (s.firstPts == kInvalidTimestamp) s.firstPts = h.pts;
      s.lastPts = h.pts;
    }
    if (h.hasDts) ++s.dtsCount;
    if (pesCb && h.streamId != kStreamIdPadding) {
      PesPacket p;
      p.pid = 0;
      p.header = h;
      if (opt.collectPesPayload) p.payload.assign(payload, payload + plen);
      p.pts = h.hasPts ? h.pts : kInvalidTimestamp;
      p.dts = h.hasDts ? h.dts : kInvalidTimestamp;
      p.byteOffset = off;
      p.streamTimeNs = scrTimeNs;
      p.pcrAtStart = lastScr;
      p.tsPacketCount = 0;
      p.totalBytes = total;
      p.complete = true;
      pesCb(p);
    }
  }

  // Returns bytes consumed, 0 = need more data, -1 = not a valid unit at this position.
  int parseUnit(const uint8_t* d, size_t n, int64_t off) {
    if (n < 4) return 0;
    const uint8_t id = d[3];
    if (id == 0xBA) {
      PsPackHeader h;
      int r = parsePsPackHeader(d, n, &h);
      if (r > 0) onPack(h, off);
      return r;
    }
    if (id == 0xB9) {
      snap.endCodeSeen = true;
      return 4;
    }
    if (id == 0xBB) {
      PsSystemHeader h;
      int r = parsePsSystemHeader(d, n, &h);
      if (r > 0) {
        snap.hasSystemHeader = true;
        snap.systemHeader = h;
      }
      return r;
    }
    if (!isPesStreamId(id)) return -1;
    if (n < 6) return 0;
    const size_t total = 6 + size_t(rd16(d + 4));
    if (n < total) return 0;
    if (id == kStreamIdProgramStreamMap) {
      PsProgramStreamMap m;
      if (parsePsProgramStreamMap(d, total, &m)) {
        if (!m.crcValid) {
          ++snap.errors;
          emit(Severity::Warning, "psm_crc_error", strf("program_stream_map CRC error at byte offset %lld", static_cast<long long>(off)), off);
        }
        snap.hasPsm = true;
        snap.psm = std::move(m);
      }
      return int(total);
    }
    onPes(d, total, off);
    return int(total);
  }

  void process(bool final) {
    for (;;) {
      size_t avail = buf.size() - rd;
      if (avail < 4) break;
      const uint8_t* d = buf.data() + rd;
      if (d[0] == 0 && d[1] == 0 && d[2] == 1) {
        int r = parseUnit(d, avail, base + int64_t(rd));
        if (r > 0) {
          if (!inSync) inSync = true;
          rd += size_t(r);
          continue;
        }
        if (r == 0) {
          if (final || avail > kMaxPsUnit) {
            // truncated unit at end of stream / impossible length
            if (!final) {
              ++rd;
              ++snap.skippedBytes;
              continue;
            }
            snap.skippedBytes += avail;
            rd = buf.size();
          }
          break;
        }
      }
      // resynchronise: find the next start code with a system/PES stream id
      if (inSync) {
        inSync = false;
        ++snap.errors;
        emit(Severity::Warning, "ps_sync_lost", strf("no start code at byte offset %lld, resynchronising", static_cast<long long>(base + int64_t(rd))),
             base + int64_t(rd));
      }
      size_t i = rd + 1;
      const size_t end = buf.size();
      while (i + 3 < end && !(buf[i] == 0 && buf[i + 1] == 0 && buf[i + 2] == 1 && buf[i + 3] >= 0xB9)) ++i;
      if (i + 3 >= end) {
        // keep the last 3 bytes (could be the beginning of a start code)
        size_t keep = std::min<size_t>(3, end - rd);
        snap.skippedBytes += (end - rd) - keep;
        rd = end - keep;
        break;
      }
      snap.skippedBytes += i - rd;
      rd = i;
    }
    if (rd > 0 && (rd > buf.size() / 2 || rd > (1u << 20))) {
      buf.erase(buf.begin(), buf.begin() + std::ptrdiff_t(rd));
      base += int64_t(rd);
      rd = 0;
    }
  }

  PsSnapshot snapshot() const {
    PsSnapshot s = snap;
    s.source = opt.source;
    const double dur = double(scrTimeNs) / 1e9;
    s.durationNs = scrTimeNs;
    s.measuredBitrateBps = dur > 0 ? double(s.bytes) * 8.0 / dur : 0.0;
    s.streams.clear();
    for (auto& kv : streams) {
      PsStreamInfo i = kv.second;
      if (dur > 0) i.bitrateBps = double(i.bytes) * 8.0 / dur;
      else if (i.firstPts != kInvalidTimestamp && i.lastPts != kInvalidTimestamp && i.lastPts != i.firstPts)
        i.bitrateBps = double(i.bytes) * 8.0 / (double(ptsDiff(i.lastPts, i.firstPts)) / 90000.0);
      s.streams.push_back(i);
    }
    return s;
  }
};

PsAnalyzer::PsAnalyzer(const Options& o) : impl_(new Impl(o)) {}
PsAnalyzer::~PsAnalyzer() = default;
void PsAnalyzer::setEventSink(EventSink* sink) { impl_->em.setSink(sink); }
void PsAnalyzer::setPesCallback(std::function<void(const PesPacket&)> cb) { impl_->pesCb = std::move(cb); }

void PsAnalyzer::feed(const uint8_t* data, size_t size, int64_t arrivalWallNs) {
  (void)arrivalWallNs;
  if (!data || !size) return;
  impl_->snap.bytes += size;
  impl_->buf.insert(impl_->buf.end(), data, data + size);
  impl_->process(false);
}

void PsAnalyzer::flush() { impl_->process(true); }

void PsAnalyzer::reset() {
  Options o = impl_->opt;
  EventSink* sink = impl_->em.sink();
  auto cb = impl_->pesCb;
  impl_.reset(new Impl(o));
  impl_->em.setSink(sink);
  impl_->pesCb = cb;
}

PsSnapshot PsAnalyzer::snapshot() const { return impl_->snapshot(); }

Status analyzePsFile(const std::string& path, const PsAnalyzer::Options& options, PsSnapshot* out, EventSink* sink,
                     const std::function<bool(uint64_t, uint64_t)>& progress) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return Status::Error("cannot open " + path);
  const uint64_t total = fileSize(path);
  PsAnalyzer::Options o = options;
  if (o.source.empty()) o.source = fileName(path);
  PsAnalyzer a(o);
  a.setEventSink(sink);
  std::vector<uint8_t> buf(1u << 20);
  uint64_t done = 0;
  bool aborted = false;
  for (;;) {
    in.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size()));
    const std::streamsize n = in.gcount();
    if (n <= 0) break;
    a.feed(buf.data(), size_t(n));
    done += uint64_t(n);
    if (progress && !progress(done, total)) {
      aborted = true;
      break;
    }
  }
  a.flush();
  if (out) *out = a.snapshot();
  return aborted ? Status::Error("analysis aborted") : Status::Ok();
}

}  // namespace ts
}  // namespace mats
