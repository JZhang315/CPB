// ISOBMFF derived analysis: sample iteration, per-track statistics, fragments, movie-level checks, descriptor.
#include <algorithm>
#include <deque>
#include <map>

#include "IsobmffImpl.h"
#include "mats/core/StringUtil.h"

namespace mats::container {

namespace {
bool isVideoCodec(const std::string& c) {
  return c == "h264" || c == "hevc" || c == "av1" || c == "vp9" || c == "vp8" || c == "mpeg4" || c == "mpeg2video" ||
         c == "mpeg1video" || c == "mjpeg" || c == "prores" || c == "vvc" || c == "dvvideo" || c == "jpeg2000" || c == "h263";
}
bool isAudioCodec(const std::string& c) {
  return c == "aac" || c == "ac3" || c == "eac3" || c == "opus" || c == "mp3" || c == "mp2" || c == "flac" || c == "alac" ||
         c == "dts" || c == "truehd" || c == "ac4" || c == "vorbis" || c.rfind("pcm", 0) == 0 || c == "amr_nb" || c == "amr_wb";
}
}  // namespace

uint64_t IsobmffParser::Impl::moovSampleCount(const TrackBuild& t) const {
  if (t.hasStsz) return t.stszCount;
  if (t.sttsTotal) return t.sttsTotal;
  // from stsc x chunks
  uint64_t total = 0;
  uint64_t chunks = t.chunkOffsets.size();
  for (size_t i = 0; i < t.stsc.size(); ++i) {
    uint64_t first = t.stsc[i].firstChunk;
    uint64_t next = i + 1 < t.stsc.size() ? t.stsc[i + 1].firstChunk : chunks + 1;
    if (next > first && first >= 1) total += (next - first) * t.stsc[i].samplesPerChunk;
  }
  return total;
}

template <typename Visitor>
void IsobmffParser::Impl::iterateSamples(const TrackBuild& t, Visitor&& visit) const {
  uint64_t index = 0;
  int64_t dts = 0;
  const uint64_t total = moovSampleCount(t);
  if (total > 0 && !t.chunkOffsets.empty()) {
    size_t sttsIdx = 0;
    uint64_t sttsLeft = t.stts.empty() ? 0 : t.stts[0].count;
    size_t cttsIdx = 0;
    uint64_t cttsLeft = t.ctts.empty() ? 0 : t.ctts[0].count;
    size_t stssIdx = 0;
    size_t stscIdx = 0;
    const uint32_t chunkCount = static_cast<uint32_t>(std::min<size_t>(t.chunkOffsets.size(), 0xFFFFFFFFu));
    for (uint32_t chunk = 1; chunk <= chunkCount && index < total; ++chunk) {
      while (stscIdx + 1 < t.stsc.size() && t.stsc[stscIdx + 1].firstChunk <= chunk) ++stscIdx;
      uint32_t spc = t.stsc.empty() ? 1 : t.stsc[stscIdx].samplesPerChunk;
      uint32_t desc = t.stsc.empty() ? 1 : t.stsc[stscIdx].descIndex;
      if (spc == 0) continue;
      uint64_t offset = t.chunkOffsets[chunk - 1];
      for (uint32_t s = 0; s < spc && index < total; ++s) {
        SampleInfo si;
        si.index = index;
        si.offset = offset;
        si.size = t.stszDefault ? t.stszDefault : (index < t.stsz.size() ? t.stsz[index] : 0);
        si.descriptionIndex = desc;
        uint32_t delta = 0;
        while (sttsIdx < t.stts.size() && sttsLeft == 0) {
          ++sttsIdx;
          if (sttsIdx < t.stts.size()) sttsLeft = t.stts[sttsIdx].count;
        }
        if (sttsIdx < t.stts.size()) {
          delta = t.stts[sttsIdx].delta;
          --sttsLeft;
        } else if (!t.stts.empty()) {
          delta = t.stts.back().delta;
        }
        int32_t cto = 0;
        while (cttsIdx < t.ctts.size() && cttsLeft == 0) {
          ++cttsIdx;
          if (cttsIdx < t.ctts.size()) cttsLeft = t.ctts[cttsIdx].count;
        }
        if (cttsIdx < t.ctts.size()) {
          cto = t.ctts[cttsIdx].offset;
          --cttsLeft;
        }
        si.dts = dts;
        si.cts = dts + cto;
        si.duration = delta;
        if (t.hasStss) {
          while (stssIdx < t.stss.size() && t.stss[stssIdx] < index + 1) ++stssIdx;
          si.sync = stssIdx < t.stss.size() && t.stss[stssIdx] == index + 1;
        } else {
          si.sync = true;
        }
        si.flags = si.sync ? 0x02000000u : 0x01010000u;  // depends_on=2 (I) / depends_on=1 + non-sync
        if (!visit(si)) return;
        offset += si.size;
        dts += delta;
        ++index;
      }
    }
  }
  // movie fragments
  for (const FragBuild& fr : frags) {
    for (const TrafBuild& tf : fr.trafs) {
      if (tf.trackId != t.info.id) continue;
      if (tf.hasTfdt) dts = static_cast<int64_t>(std::min<uint64_t>(tf.tfdt, uint64_t(1) << 62));  // corrupt tfdt must not overflow
      uint32_t desc = tf.descIndex;
      if (desc == 0) {
        auto it = trex.find(tf.trackId);
        desc = it != trex.end() ? it->second.descIndex : 1;
      }
      for (const TrunBuild& run : tf.truns) {
        uint64_t off = run.dataStart;
        for (const TrunSample& s : run.samples) {
          SampleInfo si;
          si.index = index;
          si.offset = off;
          si.size = s.size;
          si.dts = dts;
          si.cts = dts + s.cto;
          si.duration = s.duration;
          si.flags = s.flags;
          si.sync = (s.flags & 0x10000) == 0;
          si.descriptionIndex = desc;
          if (!visit(si)) return;
          off += s.size;
          dts += s.duration;
          ++index;
        }
      }
    }
  }
}

void IsobmffParser::Impl::analyzeTrack(TrackBuild& t) {
  TrackInfo& info = t.info;
  Json det = Json::object();
  det["trackId"] = info.id;

  if (info.kind == StreamDescriptor::Kind::Unknown) {
    if (isVideoCodec(info.codec)) info.kind = StreamDescriptor::Kind::Video;
    else if (isAudioCodec(info.codec)) info.kind = StreamDescriptor::Kind::Audio;
  }
  // mandatory boxes
  bool fragmentedFile = hasMvex || !frags.empty();
  auto missing = [&](bool present, const char* box, Severity sev) {
    if (present) return;
    Json d2 = det;
    d2["box"] = box;
    finding(sev, "missing_mandatory_box", strf("track %u: mandatory box '%s' missing", info.id, box), UINT64_MAX, d2);
  };
  missing(t.hasTkhd, "tkhd", Severity::Error);
  missing(t.hasMdia, "mdia", Severity::Error);
  missing(t.hasMdhd, "mdhd", Severity::Error);
  missing(t.hasHdlr, "hdlr", Severity::Error);
  missing(t.hasMinf, "minf", Severity::Error);
  missing(t.hasStbl, "stbl", Severity::Error);
  missing(t.hasStsd, "stsd", Severity::Error);
  Severity stSev = fragmentedFile ? Severity::Warning : Severity::Error;
  missing(t.hasStts, "stts", stSev);
  missing(t.hasStsc, "stsc", stSev);
  missing(t.hasStsz, "stsz", stSev);
  missing(t.hasStco, "stco/co64", stSev);
  if (t.hasStsd && t.stsdEntryCount == 0) finding(Severity::Error, "missing_mandatory_box", strf("track %u: stsd has no sample entries", info.id), UINT64_MAX, det);

  // sample count consistency (moov part)
  if (t.hasStsz && t.hasStts && t.sttsTotal != t.stszCount) {
    Json d2 = det;
    d2["stts_samples"] = static_cast<unsigned long long>(t.sttsTotal);
    d2["stsz_samples"] = static_cast<unsigned long long>(t.stszCount);
    finding(Severity::Error, "stsz_stco_mismatch", strf("track %u: stts totals %llu samples but stsz has %u", info.id, static_cast<unsigned long long>(t.sttsTotal), t.stszCount), UINT64_MAX, d2);
  }
  if (t.hasStsc && t.hasStco && t.hasStsz) {
    uint64_t fromChunks = 0;
    uint64_t chunks = t.chunkOffsets.size();
    bool chunkOverflow = false;
    for (size_t i = 0; i < t.stsc.size(); ++i) {
      uint64_t first = t.stsc[i].firstChunk;
      uint64_t next = i + 1 < t.stsc.size() ? t.stsc[i + 1].firstChunk : chunks + 1;
      if (first > chunks) chunkOverflow = true;
      if (next > first && first >= 1) fromChunks += (next - first) * t.stsc[i].samplesPerChunk;
    }
    if (fromChunks != t.stszCount || chunkOverflow) {
      Json d2 = det;
      d2["stsc_stco_samples"] = static_cast<unsigned long long>(fromChunks);
      d2["stsz_samples"] = static_cast<unsigned long long>(t.stszCount);
      d2["chunks"] = static_cast<unsigned long long>(chunks);
      finding(Severity::Error, "stsz_stco_mismatch", strf("track %u: stsc x stco describe %llu samples, stsz has %u%s", info.id, static_cast<unsigned long long>(fromChunks), t.stszCount, chunkOverflow ? " (stsc references chunks beyond stco)" : ""), UINT64_MAX, d2);
    }
  }
  if (t.hasStss) {
    for (uint32_t s : t.stss)
      if (s == 0 || (t.stszCount && s > t.stszCount && frags.empty())) {
        finding(Severity::Warning, "stss_out_of_range", strf("track %u: stss references sample %u outside the sample table", info.id, s), UINT64_MAX, det);
        break;
      }
  }
  if (t.ctts.size() && t.hasStsz && t.cttsTotal != t.stszCount && frags.empty()) {
    Json d2 = det;
    d2["ctts_samples"] = static_cast<unsigned long long>(t.cttsTotal);
    d2["stsz_samples"] = static_cast<unsigned long long>(t.stszCount);
    finding(Severity::Warning, "stsz_stco_mismatch", strf("track %u: ctts covers %llu samples, stsz has %u", info.id, static_cast<unsigned long long>(t.cttsTotal), t.stszCount), UINT64_MAX, d2);
  }

  // edit list
  bool firstNonEmpty = false;
  for (const EditEntry& e : t.edits) {
    if (e.mediaTime == -1 && !firstNonEmpty) info.emptyEditTicks += static_cast<int64_t>(e.segmentDuration);
    else if (!firstNonEmpty) {
      info.editOffsetTicks = e.mediaTime;
      firstNonEmpty = true;
    }
  }
  if (info.hasEditList) {
    Json d2 = det;
    d2["entries"] = static_cast<unsigned long long>(t.edits.size());
    d2["mediaTime"] = static_cast<long long>(info.editOffsetTicks);
    d2["mediaTimeSec"] = info.timescale ? double(info.editOffsetTicks) / info.timescale : 0.0;
    d2["emptyEditTicks"] = static_cast<long long>(info.emptyEditTicks);
    d2["emptyEditSec"] = movieTimescale ? double(info.emptyEditTicks) / movieTimescale : 0.0;
    finding(Severity::Info, "edit_list_present", strf("track %u: edit list with %zu entr%s (media_time %lld, empty edit %lld movie ticks)", info.id, t.edits.size(), t.edits.size() == 1 ? "y" : "ies", static_cast<long long>(info.editOffsetTicks), static_cast<long long>(info.emptyEditTicks)), UINT64_MAX, d2);
  }

  // sample statistics (streaming over all samples)
  uint64_t count = 0, bytes = 0, keyframes = 0, outOfFile = 0, firstBad = UINT64_MAX;
  uint32_t maxSize = 0, maxGop = 0;
  int64_t firstDts = 0, lastDts = 0, minCts = INT64_MAX;
  uint32_t lastDur = 0;
  uint64_t lastSync = 0;
  bool haveSync = false, negativeCts = false, ctsReordered = false;
  int64_t maxCtsSeen = INT64_MIN;
  std::map<uint32_t, uint64_t> durHist;
  std::deque<std::pair<double, uint32_t>> window;
  uint64_t windowBytes = 0, maxWindowBytes = 0;
  const double ts = info.timescale ? double(info.timescale) : 0.0;
  const uint64_t keepMax = opt.includeSampleTable ? (opt.maxSamplesPerTrack ? opt.maxSamplesPerTrack : UINT64_MAX) : 0;
  if (keepMax) info.samples.reserve(static_cast<size_t>(std::min<uint64_t>(keepMax, moovSampleCount(t) + 1024)));
  uint64_t moovCount = moovSampleCount(t);
  iterateSamples(t, [&](const SampleInfo& s) {
    if (count == 0) firstDts = s.dts;
    lastDts = s.dts;
    lastDur = s.duration;
    bytes += s.size;
    maxSize = std::max(maxSize, s.size);
    minCts = std::min(minCts, s.cts);
    if (s.cts < maxCtsSeen) ctsReordered = true;
    maxCtsSeen = std::max(maxCtsSeen, s.cts);
    if (s.cts < 0) negativeCts = true;
    if (s.sync) {
      ++keyframes;
      if (haveSync) maxGop = std::max<uint32_t>(maxGop, static_cast<uint32_t>(std::min<uint64_t>(s.index - lastSync, 0xFFFFFFFFu)));
      lastSync = s.index;
      haveSync = true;
    }
    if (s.size && (s.offset > fileSize || s.size > fileSize - s.offset)) {
      ++outOfFile;
      if (firstBad == UINT64_MAX) firstBad = s.index;
    }
    if (durHist.size() < 4096 || durHist.count(s.duration)) durHist[s.duration]++;
    if (ts > 0) {
      double tsec = double(s.dts) / ts;
      window.emplace_back(tsec, s.size);
      windowBytes += s.size;
      while (!window.empty() && window.front().first <= tsec - 1.0) {
        windowBytes -= window.front().second;
        window.pop_front();
      }
      maxWindowBytes = std::max(maxWindowBytes, windowBytes);
    }
    if (count < keepMax) info.samples.push_back(s);
    ++count;
    return true;
  });
  if (haveSync && count > lastSync + 1) maxGop = std::max<uint32_t>(maxGop, static_cast<uint32_t>(count - lastSync));
  if (!haveSync && count) maxGop = static_cast<uint32_t>(std::min<uint64_t>(count, 0xFFFFFFFFu));
  info.sampleCount = count;
  info.totalBytes = bytes;
  info.keyFrameCount = keyframes;
  info.maxSampleSize = maxSize;
  info.avgSampleSize = count ? static_cast<uint32_t>(bytes / count) : 0;
  info.maxGop = maxGop;
  info.firstDts = firstDts;
  info.minCts = minCts == INT64_MAX ? 0 : minCts;
  if (ctsReordered) info.extra["ctsReordering"] = true;
  t.fragSamples = count > moovCount ? count - moovCount : 0;
  info.fragmented = t.fragSamples > 0;
  for (const FragBuild& fr : frags)
    for (const TrafBuild& tf : fr.trafs)
      if (tf.trackId == info.id) ++info.fragmentCount;
  // frame rate from the most common delta
  uint32_t modeDelta = 0;
  uint64_t modeCount = 0;
  for (const auto& kv : durHist)
    if (kv.first && kv.second > modeCount) {
      modeCount = kv.second;
      modeDelta = kv.first;
    }
  if (info.kind == StreamDescriptor::Kind::Video && modeDelta && ts > 0) info.frameRate = ts / modeDelta;
  info.extra["mostCommonSampleDelta"] = static_cast<long long>(modeDelta);
  info.extra["distinctSampleDeltas"] = static_cast<unsigned long long>(durHist.size());
  // duration
  uint64_t sampleSpan = count ? static_cast<uint64_t>(std::max<int64_t>(0, lastDts + lastDur - firstDts)) : 0;
  if (info.duration == 0 && sampleSpan) info.duration = sampleSpan;
  info.durationSec = ts > 0 ? double(info.duration) / ts : 0.0;
  info.extra["sampleSpanTicks"] = static_cast<unsigned long long>(sampleSpan);
  if (info.durationSec > 0) info.avgBitrate = double(bytes) * 8.0 / info.durationSec;
  info.maxBitrate = double(maxWindowBytes) * 8.0;
  if (info.durationSec > 0 && info.durationSec < 1.0) info.maxBitrate = std::max(info.maxBitrate, info.avgBitrate);

  // findings
  if (!t.hasMdhd || info.timescale == 0) {
    // reported already
  } else if (info.duration == 0) {
    finding(fragmentedFile ? Severity::Info : Severity::Warning, "zero_duration", strf("track %u has zero duration%s", info.id, fragmentedFile ? " (fragmented, mdhd duration unknown)" : ""), UINT64_MAX, det);
  }
  if (outOfFile) {
    Json d2 = det;
    d2["count"] = static_cast<unsigned long long>(outOfFile);
    d2["firstSample"] = static_cast<unsigned long long>(firstBad);
    finding(Severity::Error, "sample_offset_out_of_file", strf("track %u: %llu sample(s) lie outside the file (first: sample %llu)", info.id, static_cast<unsigned long long>(outOfFile), static_cast<unsigned long long>(firstBad)), UINT64_MAX, d2);
  }
  if (negativeCts) finding(Severity::Warning, "negative_cts", strf("track %u has samples with negative composition time", info.id), UINT64_MAX, det);
  if (info.encrypted) {
    Json d2 = det;
    d2["scheme"] = info.encryptionScheme;
    finding(Severity::Info, "encrypted_track", strf("track %u is encrypted (scheme %s)", info.id, info.encryptionScheme.empty() ? "?" : info.encryptionScheme.c_str()), UINT64_MAX, d2);
  }
  if (t.paramSetsMissing) {
    finding(Severity::Warning, "parameter_sets_missing", strf("track %u: sample entry '%s' carries no parameter sets (in-band parameter sets require avc3/hev1)", info.id, info.sampleEntry.c_str()), UINT64_MAX, det);
  }
  if (movieTimescale && movieDuration && t.hasTkhd && !fragmentedFile) {
    double trackSec = double(t.tkhdDuration) / movieTimescale;
    double movieSec = double(movieDuration) / movieTimescale;
    double frame = info.frameRate > 0 ? 1.0 / info.frameRate : (info.sampleRate > 0 && modeDelta && ts > 0 ? modeDelta / ts : 0.04);
    if (std::abs(trackSec - movieSec) > frame + 1e-9) {
      Json d2 = det;
      d2["trackDurationSec"] = trackSec;
      d2["movieDurationSec"] = movieSec;
      finding(Severity::Info, "track_duration_mismatch", strf("track %u duration %.3f s differs from movie duration %.3f s", info.id, trackSec, movieSec), UINT64_MAX, d2);
    }
  }
  if (count == 0 && !fragmentedFile) finding(Severity::Warning, "track_without_samples", strf("track %u has no samples", info.id), UINT64_MAX, det);
  info.codecString = codecStringRfc6381(info);
}

void IsobmffParser::Impl::buildFragments() {
  std::map<uint32_t, uint64_t> expectedNext;
  std::map<uint32_t, uint32_t> trackTimescale;
  std::map<uint32_t, std::vector<uint64_t>> durations;
  for (const TrackBuild& t : tracks) trackTimescale[t.info.id] = t.info.timescale;
  bool havePrevSeq = false;
  uint32_t prevSeq = 0;
  for (size_t fi = 0; fi < frags.size(); ++fi) {
    const FragBuild& fb = frags[fi];
    FragmentInfo fr;
    fr.moofOffset = fb.moofOffset;
    fr.moofSize = fb.moofSize;
    fr.mdatOffset = fb.mdatOffset;
    fr.mdatSize = fb.mdatSize;
    fr.size = fb.moofSize + fb.mdatSize;
    fr.sequenceNumber = fb.seq;
    fr.hasStyp = fb.hasStyp;
    if (havePrevSeq && fb.seq != prevSeq + 1) {
      Json det = Json::object();
      det["previous"] = prevSeq;
      det["current"] = fb.seq;
      finding(Severity::Warning, "fragment_sequence_gap", strf("moof at %llu: sequence_number %u follows %u", static_cast<unsigned long long>(fb.moofOffset), fb.seq, prevSeq), fb.moofOffset, det);
    }
    havePrevSeq = true;
    prevSeq = fb.seq;
    if (fb.trafs.size() > 1 && isCmaf) {
      finding(Severity::Warning, "cmaf_violation", strf("moof at %llu contains %zu track fragments (CMAF requires exactly one)", static_cast<unsigned long long>(fb.moofOffset), fb.trafs.size()), fb.moofOffset);
    }
    if (fb.trafs.empty()) finding(Severity::Warning, "fragment_without_traf", strf("moof at %llu contains no traf", static_cast<unsigned long long>(fb.moofOffset)), fb.moofOffset);
    for (const TrafBuild& tf : fb.trafs) {
      FragmentTrackRun run;
      run.trackId = tf.trackId;
      run.hasTfdt = tf.hasTfdt;
      run.trunCount = static_cast<uint32_t>(tf.truns.size());
      uint64_t base = tf.hasTfdt ? tf.tfdt : (expectedNext.count(tf.trackId) ? expectedNext[tf.trackId] : 0);
      run.baseMediaDecodeTime = base;
      bool first = true;
      for (const TrunBuild& tr : tf.truns) {
        run.sampleCount += static_cast<uint32_t>(tr.samples.size());
        run.durationTicks += tr.duration;
        run.dataSize += tr.dataSize;
        if (first) {
          run.dataOffset = tr.dataStart;
          if (!tr.samples.empty()) {
            run.firstSampleFlags = tr.samples[0].flags;
            run.firstSampleIsSync = (tr.samples[0].flags & 0x10000) == 0;
          }
          first = false;
        }
      }
      Json det = Json::object();
      det["trackId"] = tf.trackId;
      det["moofOffset"] = static_cast<unsigned long long>(fb.moofOffset);
      det["sequenceNumber"] = fb.seq;
      if (!tf.hasTfdt) {
        finding(isCmaf ? Severity::Warning : Severity::Info, isCmaf ? "cmaf_violation" : "fragment_tfdt_missing", strf("moof at %llu, track %u: no tfdt", static_cast<unsigned long long>(fb.moofOffset), tf.trackId), fb.moofOffset, det);
      } else if (expectedNext.count(tf.trackId)) {
        uint64_t exp = expectedNext[tf.trackId];
        if (tf.tfdt != exp) {
          uint32_t tsc = trackTimescale[tf.trackId];
          int64_t diff = static_cast<int64_t>(tf.tfdt) - static_cast<int64_t>(exp);
          det["expected"] = static_cast<unsigned long long>(exp);
          det["baseMediaDecodeTime"] = static_cast<unsigned long long>(tf.tfdt);
          det["diffTicks"] = static_cast<long long>(diff);
          det["diffSec"] = tsc ? double(diff) / tsc : 0.0;
          finding(Severity::Warning, diff > 0 ? "fragment_tfdt_gap" : "fragment_tfdt_overlap", strf("moof at %llu, track %u: tfdt %llu, expected %llu (%s of %lld ticks%s)", static_cast<unsigned long long>(fb.moofOffset), tf.trackId, static_cast<unsigned long long>(tf.tfdt), static_cast<unsigned long long>(exp), diff > 0 ? "gap" : "overlap", static_cast<long long>(diff > 0 ? diff : -diff), tsc ? strf(" = %.3f s", double(diff > 0 ? diff : -diff) / tsc).c_str() : ""), fb.moofOffset, det);
        }
      }
      if (tf.truns.empty() && !(tf.tfhdFlags & 0x10000)) finding(Severity::Info, "fragment_without_trun", strf("moof at %llu, track %u: traf without trun", static_cast<unsigned long long>(fb.moofOffset), tf.trackId), fb.moofOffset, det);
      if (tf.sencSampleCount && tf.sencSampleCount != run.sampleCount) finding(Severity::Warning, "senc_sample_count_mismatch", strf("moof at %llu, track %u: senc has %u samples, trun %u", static_cast<unsigned long long>(fb.moofOffset), tf.trackId, tf.sencSampleCount, run.sampleCount), fb.moofOffset, det);
      // data inside mdat / file?
      if (run.dataSize && (run.dataOffset > fileSize || run.dataSize > fileSize - run.dataOffset)) {
        finding(Severity::Error, "sample_offset_out_of_file", strf("moof at %llu, track %u: run data [%llu, +%llu) lies outside the file", static_cast<unsigned long long>(fb.moofOffset), tf.trackId, static_cast<unsigned long long>(run.dataOffset), static_cast<unsigned long long>(run.dataSize)), fb.moofOffset, det);
      }
      expectedNext[tf.trackId] = base + run.durationTicks;
      durations[tf.trackId].push_back(run.durationTicks);
      fr.tracks.push_back(run);
    }
    rep->fragments.push_back(std::move(fr));
  }
  // alignment: fragment durations within a track (excluding the last one)
  for (auto& kv : durations) {
    std::vector<uint64_t>& v = kv.second;
    if (v.size() < 3) continue;
    uint64_t mn = UINT64_MAX, mx = 0;
    for (size_t i = 0; i + 1 < v.size(); ++i) {
      mn = std::min(mn, v[i]);
      mx = std::max(mx, v[i]);
    }
    if (mx > 0 && double(mx - mn) / double(mx) > 0.2) {
      Json det = Json::object();
      det["trackId"] = kv.first;
      det["minDurationTicks"] = static_cast<unsigned long long>(mn);
      det["maxDurationTicks"] = static_cast<unsigned long long>(mx);
      uint32_t tsc = trackTimescale[kv.first];
      finding(isCmaf ? Severity::Warning : Severity::Info, "unaligned_fragments", strf("track %u: fragment durations vary between %.3f s and %.3f s", kv.first, tsc ? double(mn) / tsc : 0.0, tsc ? double(mx) / tsc : 0.0), UINT64_MAX, det);
    }
  }
  // sidx verification
  for (const SidxBuild& sb : sidxs) {
    uint64_t anchor = sb.offset + sb.boxSize + sb.firstOffset;
    size_t checked = 0, mism = 0;
    for (const SidxRef& r : sb.refs) {
      if (r.isSidx) {
        anchor += r.size;
        continue;
      }
      const FragBuild* match = nullptr;
      for (const FragBuild& fb : frags)
        if (fb.moofOffset == anchor) {
          match = &fb;
          break;
        }
      ++checked;
      if (!match || match->moofSize + match->mdatSize != r.size) {
        if (mism == 0) {
          Json det = Json::object();
          det["sidxOffset"] = static_cast<unsigned long long>(sb.offset);
          det["referenceIndex"] = static_cast<unsigned long long>(checked - 1);
          det["expectedOffset"] = static_cast<unsigned long long>(anchor);
          det["referencedSize"] = static_cast<unsigned long long>(r.size);
          det["actualSize"] = match ? static_cast<unsigned long long>(match->moofSize + match->mdatSize) : 0ull;
          finding(Severity::Warning, "sidx_mismatch", strf("sidx at %llu: reference %zu points to %llu with size %llu but %s", static_cast<unsigned long long>(sb.offset), checked - 1, static_cast<unsigned long long>(anchor), static_cast<unsigned long long>(r.size), match ? strf("moof+mdat is %llu bytes", static_cast<unsigned long long>(match->moofSize + match->mdatSize)).c_str() : "no moof starts there"), sb.offset, det);
        }
        ++mism;
      }
      anchor += r.size;
    }
    if (checked) {
      Json sj = Json::object();
      sj["offset"] = static_cast<unsigned long long>(sb.offset);
      sj["referencesChecked"] = static_cast<unsigned long long>(checked);
      sj["mismatches"] = static_cast<unsigned long long>(mism);
      rep->summary["sidxChecks"].push_back(sj);
    }
  }
}

void IsobmffParser::Impl::checkMovieLevel() {
  if (!hasFtyp) finding(Severity::Warning, "missing_mandatory_box", "ftyp box missing", 0);
  if (!hasMoov) {
    finding(Severity::Error, "missing_mandatory_box", "moov box missing", UINT64_MAX);
  } else {
    if (!hasMvhd) finding(Severity::Error, "missing_mandatory_box", "mvhd box missing", moovOffset);
    if (tracks.empty()) finding(Severity::Warning, "missing_mandatory_box", "moov contains no trak", moovOffset);
  }
  if (hasMvhd && movieTimescale && movieDuration == 0) {
    bool fragmented = hasMvex || !frags.empty();
    finding(fragmented ? Severity::Info : Severity::Warning, "zero_duration", fragmented ? (hasMehd ? "mvhd duration is 0 (fragmented; see mehd)" : "mvhd duration is 0 (fragmented, no mehd)") : "mvhd duration is 0", moovOffset);
  }
  if (hasMoov && firstMdatOffset != UINT64_MAX && firstMdatOffset < moovOffset) {
    Json det = Json::object();
    det["moovOffset"] = static_cast<unsigned long long>(moovOffset);
    det["mdatOffset"] = static_cast<unsigned long long>(firstMdatOffset);
    finding(Severity::Info, "moov_after_mdat", "moov follows mdat (not fast-start: progressive playback must read the whole file first)", moovOffset, det);
  }
  if (hasMoov && mdatCount == 0 && frags.empty()) finding(Severity::Info, "no_media_data", "no mdat and no movie fragments", moovOffset);
  std::map<uint32_t, int> ids;
  for (const TrackBuild& t : tracks)
    if (++ids[t.info.id] == 2) finding(Severity::Error, "duplicate_track_id", strf("track_ID %u used by more than one trak", t.info.id), moovOffset);
  for (const FragBuild& fb : frags)
    for (const TrafBuild& tf : fb.trafs)
      if (!ids.count(tf.trackId)) {
        finding(Severity::Error, "fragment_unknown_track", strf("moof at %llu references track_ID %u without trak", static_cast<unsigned long long>(fb.moofOffset), tf.trackId), fb.moofOffset);
        break;
      }
}

void IsobmffParser::Impl::fillDescriptor() {
  MediaDescriptor& md = rep->descriptor;
  md.path = rep->path;
  bool qt = rep->brand == "qt  " || brands.count("qt  ");
  md.container = qt ? "mov" : "mp4";
  md.containerLong = qt ? "QuickTime / MOV" : "ISO Base Media File Format (MP4)";
  if (!frags.empty()) md.containerLong += " (fragmented)";
  md.sizeBytes = static_cast<int64_t>(fileSize);
  double dur = movieTimescale ? double(movieDuration) / movieTimescale : 0.0;
  if (hasMehd && movieTimescale) dur = std::max(dur, double(mehdDuration) / movieTimescale);
  for (const TrackBuild& t : tracks) dur = std::max(dur, t.info.durationSec);
  md.durationSec = dur;
  if (dur > 0) md.bitrate = static_cast<int64_t>(double(fileSize) * 8.0 / dur);
  md.metadata = tags;
  if (!rep->brand.empty()) md.metadata["major_brand"] = rep->brand;
  if (!creationTime.empty()) md.metadata["creation_time"] = creationTime;
  for (const TrackBuild& t : tracks) {
    const TrackInfo& ti = t.info;
    StreamDescriptor sd;
    sd.index = ti.index;
    sd.id = static_cast<int>(ti.id);
    sd.kind = ti.kind;
    sd.codec = ti.codec;
    sd.codecLong = ti.codecString;
    sd.width = ti.width;
    sd.height = ti.height;
    sd.frameRate = ti.frameRate;
    sd.sampleRate = ti.sampleRate;
    sd.channels = ti.channels;
    sd.audioBitDepth = ti.bitsPerSample;
    sd.bitrate = static_cast<int64_t>(ti.avgBitrate);
    sd.language = ti.language;
    sd.title = ti.name;
    sd.durationSec = ti.durationSec;
    sd.frameCount = static_cast<int64_t>(ti.sampleCount);
    sd.isDefault = ti.isDefault;
    sd.gopSize = static_cast<int>(ti.maxGop);
    const Json& c = ti.codecConfig;
    if (ti.codec == "h264" && c.contains("AVCProfileIndication")) {
      sd.profile = c.get("profileName", "");
      sd.level = c.get("AVCLevelIndication", -1);
      sd.bitDepth = c.get("bit_depth_luma", 8);
      sd.chromaFormat = c.get("chromaFormatName", "4:2:0");
    } else if (ti.codec == "hevc" && c.contains("general_profile_idc")) {
      sd.profile = c.get("profileName", "");
      sd.level = c.get("general_level_idc", -1);
      sd.bitDepth = c.get("bitDepthLuma", 8);
      sd.chromaFormat = c.get("chromaFormatName", "4:2:0");
    } else if (ti.codec == "av1" && c.contains("seq_profile")) {
      sd.profile = c.get("profileName", "");
      sd.level = c.get("seq_level_idx_0", -1);
      sd.bitDepth = c.get("bitDepth", 8);
      sd.chromaFormat = c.get("chromaFormatName", "4:2:0");
    } else if (ti.codec == "vp9" && c.contains("profile")) {
      sd.profile = strf("Profile %d", c.get("profile", 0));
      sd.level = c.get("level", -1);
      sd.bitDepth = c.get("bitDepth", 8);
    } else if (ti.codec == "aac") {
      const Json* asc = c.find("audioSpecificConfig");
      if (asc) {
        sd.profile = asc->get("profileName", "");
        if (asc->get("samplingFrequency", 0) > 0 && sd.sampleRate == 0) sd.sampleRate = asc->get("samplingFrequency", 0);
        if (asc->get("channels", 0) > 0) sd.channels = asc->get("channels", 0);
        if (asc->get("sbrPresent", false) && asc->get("outputSamplingFrequency", 0) > 0) sd.extra["outputSampleRate"] = asc->get("outputSamplingFrequency", 0);
      }
    } else if ((ti.codec == "ac3" || ti.codec == "eac3") && c.contains("channels")) {
      sd.channels = c.get("channels", sd.channels);
      if (c.contains("bitrateKbps")) sd.bitrate = int64_t(c.get("bitrateKbps", 0)) * 1000;
    } else if (ti.codec == "opus" && c.contains("OutputChannelCount")) {
      sd.channels = c.get("OutputChannelCount", sd.channels);
      sd.sampleRate = 48000;
    } else if (ti.codec == "flac" && c.contains("sampleRate")) {
      sd.sampleRate = c.get("sampleRate", sd.sampleRate);
      sd.channels = c.get("channels", sd.channels);
      sd.audioBitDepth = c.get("bitsPerSample", sd.audioBitDepth);
    }
    if (ti.kind == StreamDescriptor::Kind::Video) {
      const Json* colr = ti.extra.find("colr");
      if (colr) {
        sd.colorPrimaries = colr->get("colour_primaries", 2);
        sd.colorTrc = colr->get("transfer_characteristics", 2);
        sd.colorSpace = colr->get("matrix_coefficients", 2);
        sd.colorRange = colr->get("full_range_flag", 0) ? 2 : 1;
      }
      const Json* pasp = ti.extra.find("pasp");
      if (pasp) {
        sd.sarNum = pasp->get("hSpacing", 0);
        sd.sarDen = pasp->get("vSpacing", 0);
      }
      const Json* fiel = ti.extra.find("fiel");
      if (fiel) sd.interlaced = fiel->get("interlaced", false);
      if (ti.extra.contains("masteringDisplay")) sd.extra["masteringDisplay"] = ti.extra["masteringDisplay"];
      if (ti.extra.contains("contentLightLevel")) sd.extra["contentLightLevel"] = ti.extra["contentLightLevel"];
    }
    if (ti.channels == 1) sd.channelLayout = "mono";
    else if (ti.channels == 2) sd.channelLayout = "stereo";
    else if (ti.channels == 6) sd.channelLayout = "5.1";
    else if (ti.channels == 8) sd.channelLayout = "7.1";
    sd.extra["codecString"] = ti.codecString;
    sd.extra["sampleEntry"] = ti.sampleEntry;
    if (ti.encrypted) sd.extra["encrypted"] = true;
    if (ti.kind == StreamDescriptor::Kind::Video) sd.hasBFrames = ti.extra.get("ctsReordering", false);
    // presentation time of the first sample: (min CTS - edit media_time) / timescale + leading empty edit
    if (ti.timescale) {
      const double firstPts = double(ti.minCts) - double(ti.hasEditList ? ti.editOffsetTicks : 0);  // double: corrupt values must not overflow
      sd.startTimeSec1000 = static_cast<int64_t>(std::max(-9.0e15, std::min(9.0e15, firstPts * 1000.0 / ti.timescale))) +
                            (ti.hasEditList && movieTimescale ? static_cast<int64_t>(double(ti.emptyEditTicks) * 1000.0 / movieTimescale) : 0);
    }
    md.streams.push_back(std::move(sd));
  }
}

void IsobmffParser::Impl::finalize() {
  for (TrackBuild& t : tracks) analyzeTrack(t);
  buildFragments();
  checkMovieLevel();
  // summary
  Json& s = rep->summary;
  s["boxCount"] = static_cast<unsigned long long>(boxCount);
  Json top = Json::array();
  for (const Node& c : rep->root.children) top.push_back(c.type);
  s["topLevelBoxes"] = top;
  bool fragmented = !frags.empty();
  if (firstMdatOffset != UINT64_MAX && hasMoov) s["faststart"] = moovOffset < firstMdatOffset;
  else if (fragmented) s["faststart"] = true;
  s["fragmented"] = fragmented;
  s["fragmentCount"] = static_cast<unsigned long long>(frags.size());
  s["hasMvex"] = hasMvex;
  s["mdatCount"] = static_cast<unsigned long long>(mdatCount);
  s["mdatBytes"] = static_cast<unsigned long long>(mdatBytes);
  s["movieTimescale"] = movieTimescale;
  s["movieDuration"] = static_cast<unsigned long long>(movieDuration);
  s["movieDurationSec"] = movieTimescale ? double(movieDuration) / movieTimescale : 0.0;
  if (hasMehd) s["mehdDurationSec"] = movieTimescale ? double(mehdDuration) / movieTimescale : 0.0;
  s["creationTime"] = creationTime;
  Json br = Json::array();
  for (const std::string& b : brands) br.push_back(b);
  s["brands"] = br;
  bool anyEnc = false;
  for (const TrackBuild& t : tracks) anyEnc = anyEnc || t.info.encrypted;
  s["encrypted"] = anyEnc;
  s["sidxCount"] = static_cast<unsigned long long>(sidxs.size());
  s["trackCount"] = static_cast<unsigned long long>(tracks.size());
  if (!tags.empty()) s["metadata"] = tags;
  if (!unknownBoxes.empty()) {
    Json ub = Json::object();
    for (const auto& kv : unknownBoxes) ub[kv.first] = kv.second;
    s["unknownBoxes"] = ub;
  }
  // CMAF / HLS friendliness
  bool allTfdt = true, singleTrack = true, anyStyp = false;
  for (const FragBuild& fb : frags) {
    if (fb.trafs.size() != 1) singleTrack = false;
    if (fb.hasStyp) anyStyp = true;
    for (const TrafBuild& tf : fb.trafs)
      if (!tf.hasTfdt) allTfdt = false;
  }
  Json cmaf = Json::object();
  cmaf["brandPresent"] = isCmaf;
  cmaf["fragmented"] = fragmented;
  cmaf["singleTrackFragments"] = fragmented && singleTrack;
  cmaf["allFragmentsHaveTfdt"] = fragmented && allTfdt;
  cmaf["stypPresent"] = anyStyp;
  cmaf["alignedFragmentDurations"] = !rep->hasFinding("unaligned_fragments");
  cmaf["conformant"] = isCmaf && fragmented && singleTrack && allTfdt && !rep->hasFinding("cmaf_violation") && !rep->hasFinding("unaligned_fragments");
  s["cmaf"] = cmaf;
  bool codecsOk = !tracks.empty();
  for (const TrackBuild& t : tracks) {
    const std::string& c = t.info.codec;
    if (t.info.kind == StreamDescriptor::Kind::Video && !(c == "h264" || c == "hevc" || c == "av1")) codecsOk = false;
    if (t.info.kind == StreamDescriptor::Kind::Audio && !(c == "aac" || c == "ac3" || c == "eac3" || c == "mp3" || c == "flac" || c == "alac" || c == "opus")) codecsOk = false;
  }
  Json hls = Json::object();
  hls["fmp4Compatible"] = fragmented && allTfdt && codecsOk;
  hls["codecsSupported"] = codecsOk;
  hls["faststart"] = s.get("faststart", false);
  hls["progressiveCompatible"] = !fragmented && s.get("faststart", false) && codecsOk;
  s["hls"] = hls;
  // tracks -> report
  for (TrackBuild& t : tracks) rep->tracks.push_back(t.info);
  fillDescriptor();
  rep->root.truncated = rep->root.truncated || rep->truncated;
  if (rep->truncated) {
    rep->summary["truncated"] = true;
    if (!rep->hasFinding("file_truncated")) finding(Severity::Warning, "file_truncated", "file ends inside a declared box", fileSize);
  }
}

Status IsobmffParser::sampleTable(uint32_t trackId, uint64_t firstIndex, uint64_t count, std::vector<SampleInfo>* out) const {
  if (!out) return Status::Error("null output");
  out->clear();
  const Impl& im = *impl_;
  if (!im.rep) return Status::Error("parse() not called");
  const TrackBuild* tb = nullptr;
  for (const TrackBuild& t : im.tracks)
    if (t.info.id == trackId) tb = &t;
  if (!tb) return Status::Error(strf("track %u not found", trackId));
  uint64_t idx = 0;
  uint64_t last = count ? firstIndex + count : UINT64_MAX;
  im.iterateSamples(*tb, [&](const SampleInfo& s) {
    if (idx >= firstIndex) out->push_back(s);
    ++idx;
    return idx < last;
  });
  return Status::Ok();
}

}  // namespace mats::container
