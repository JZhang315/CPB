#include "mats/ts/Model.h"

#include "mats/core/StringUtil.h"

namespace mats {
namespace ts {

namespace {
std::string hex16(unsigned v) { return strf("0x%04X", v & 0xFFFF); }
Json tsOrNull(int64_t v) { return v == kInvalidTimestamp ? Json() : Json(double(v)); }
Json seriesJson(const TimeSeries& s) {
  Json arr = Json::array();
  for (auto& p : s.samples()) arr.push_back(Json::array({Json(p.t), Json(p.v)}));
  return arr;
}
}  // namespace

Json IntervalStats::toJson() const {
  Json j = Json::object();
  j["count"] = double(count);
  j["min_ms"] = minMs;
  j["max_ms"] = maxMs;
  j["avg_ms"] = avgMs;
  j["last_ms"] = lastMs;
  return j;
}

Json BitrateStats::toJson() const {
  Json j = Json::object();
  j["current_bps"] = currentBps;
  j["min_bps"] = minBps;
  j["max_bps"] = maxBps;
  j["avg_bps"] = avgBps;
  j["bytes"] = double(bytes);
  j["share_percent"] = sharePercent;
  j["human"] = humanBitrate(currentBps > 0 ? currentBps : avgBps);
  return j;
}

Json PcrStats::toJson() const {
  Json j = Json::object();
  j["pid"] = hex16(pid);
  j["count"] = double(count);
  j["first_pcr"] = tsOrNull(firstPcr);
  j["last_pcr"] = tsOrNull(lastPcr);
  if (lastPcr != kInvalidTimestamp) j["last_pcr_time"] = pcrToString(lastPcr);
  j["interval"] = interval.toJson();
  Json acc = Json::object();
  acc["last_ns"] = accuracyLastNs;
  acc["min_ns"] = accuracyMinNs;
  acc["max_ns"] = accuracyMaxNs;
  acc["avg_ns"] = accuracyAvgNs;
  acc["errors"] = double(accuracyErrors);
  j["accuracy"] = acc;
  Json jit = Json::object();
  jit["last_ns"] = jitterLastNs;
  jit["max_ns"] = jitterMaxNs;
  if (clockMeasurementsValid) {
    jit["frequency_offset_ppm"] = frequencyOffsetPpm;
    jit["drift_rate_ppm_per_hour"] = driftRatePpmPerHour;
  }
  j["jitter"] = jit;
  j["discontinuities"] = double(discontinuities);
  j["signalled_discontinuities"] = double(signalledDiscontinuities);
  j["repetition_errors"] = double(repetitionErrors);
  j["mux_rate_bps"] = muxRateBps;
  return j;
}

Json PtsStats::toJson() const {
  Json j = Json::object();
  j["pts_count"] = double(ptsCount);
  j["dts_count"] = double(dtsCount);
  j["first_pts"] = tsOrNull(firstPts);
  j["last_pts"] = tsOrNull(lastPts);
  if (firstPts != kInvalidTimestamp) j["first_pts_time"] = ptsToString(firstPts);
  if (lastPts != kInvalidTimestamp) j["last_pts_time"] = ptsToString(lastPts);
  j["first_dts"] = tsOrNull(firstDts);
  j["last_dts"] = tsOrNull(lastDts);
  j["pts_interval"] = ptsInterval.toJson();
  j["pts_pcr_delta_ms"] = ptsPcrDeltaMs;
  j["pts_pcr_delta_min_ms"] = ptsPcrDeltaMinMs;
  j["pts_pcr_delta_max_ms"] = ptsPcrDeltaMaxMs;
  j["dts_pts_delta_ms"] = dtsPtsDeltaMs;
  j["reorder_count"] = double(reorderCount);
  j["discontinuities"] = double(discontinuities);
  j["repetition_errors"] = double(repetitionErrors);
  j["dts_pts_errors"] = double(dtsPtsErrors);
  return j;
}

Json PidInfo::toJson() const {
  Json j = Json::object();
  j["pid"] = int(pid);
  j["pid_hex"] = hex16(pid);
  j["kind"] = pidKindName(kind);
  j["stream_type"] = strf("0x%02X", streamType);
  j["stream_type_name"] = streamTypeName(streamType);
  j["codec"] = codec;
  j["codec_name"] = codecDisplayName(codec);
  j["description"] = description;
  if (!language.empty()) j["language"] = language;
  Json svc = Json::array();
  for (auto s : serviceIds) svc.push_back(int(s));
  j["services"] = svc;
  j["packets"] = double(packets);
  j["bitrate"] = bitrate.toJson();
  j["cc_errors"] = double(ccErrors);
  j["tei_packets"] = double(teiPackets);
  j["scrambled"] = scrambled;
  j["scrambled_packets"] = double(scrambledPackets);
  j["has_pcr"] = hasPcr;
  j["has_pts"] = hasPts;
  j["has_dts"] = hasDts;
  if (hasPcr) j["pcr"] = pcr.toJson();
  if (hasPts) j["pts"] = pts.toJson();
  j["pes_count"] = double(pesCount);
  j["pes_errors"] = double(pesErrors);
  j["section_count"] = double(sectionCount);
  j["crc_errors"] = double(crcErrors);
  j["first_seen_s"] = firstSeenNs == kInvalidTimestamp ? Json() : Json(double(firstSeenNs) / 1e9);
  j["last_seen_s"] = lastSeenNs == kInvalidTimestamp ? Json() : Json(double(lastSeenNs) / 1e9);
  j["referenced"] = referenced;
  return j;
}

Json ServiceComponent::toJson() const {
  Json j = Json::object();
  j["pid"] = int(pid);
  j["pid_hex"] = hex16(pid);
  j["stream_type"] = strf("0x%02X", streamType);
  j["stream_type_name"] = streamTypeName(streamType);
  j["kind"] = pidKindName(kind);
  j["codec"] = codec;
  j["codec_name"] = codecDisplayName(codec);
  j["description"] = description;
  if (!language.empty()) j["language"] = language;
  j["descriptors"] = descriptors;
  return j;
}

Json ServiceInfo::toJson() const {
  Json j = Json::object();
  j["program_number"] = int(programNumber);
  j["pmt_pid"] = hex16(pmtPid);
  j["pcr_pid"] = hex16(pcrPid);
  j["pmt_received"] = pmtReceived;
  j["pmt_version"] = pmtVersion;
  j["name"] = name;
  j["provider"] = provider;
  j["service_type"] = strf("0x%02X", serviceType);
  j["service_type_name"] = serviceTypeName;
  j["running_status"] = runningStatusName(runningStatus);
  j["free_CA_mode"] = freeCaMode;
  j["scrambled"] = scrambled;
  j["EIT_schedule"] = eitSchedule;
  j["EIT_present_following"] = eitPresentFollowing;
  Json comps = Json::array();
  for (auto& c : components) comps.push_back(c.toJson());
  j["components"] = comps;
  if (!presentEventName.empty() || !presentEventStart.empty()) {
    Json p = Json::object();
    p["name"] = presentEventName;
    p["start"] = presentEventStart;
    p["duration_s"] = presentEventDuration;
    j["present_event"] = p;
  }
  if (!followingEventName.empty() || !followingEventStart.empty()) {
    Json f = Json::object();
    f["name"] = followingEventName;
    f["start"] = followingEventStart;
    f["duration_s"] = followingEventDuration;
    j["following_event"] = f;
  }
  j["bitrate_bps"] = bitrateBps;
  j["bitrate_human"] = humanBitrate(bitrateBps);
  if (!ecmPids.empty()) {
    Json ca = Json::array();
    for (auto& e : ecmPids) {
      Json c = Json::object();
      c["CA_system_ID"] = hex16(e.caSystemId);
      c["name"] = caSystemName(e.caSystemId);
      c["ECM_PID"] = hex16(e.pid);
      ca.push_back(c);
    }
    j["ecm_pids"] = ca;
  }
  if (registration) j["registration"] = fourcc(registration);
  if (!programDescriptors.isNull()) j["program_descriptors"] = programDescriptors;
  return j;
}

Json TableInfo::toJson(bool includeTree) const {
  Json j = Json::object();
  j["pid"] = int(pid);
  j["pid_hex"] = hex16(pid);
  j["table_id"] = strf("0x%02X", tableId);
  j["table_id_extension"] = int(tableIdExtension);
  j["name"] = name;
  j["version"] = version;
  j["last_section_number"] = lastSectionNumber;
  j["sections_received"] = sectionsReceived;
  j["complete"] = complete;
  j["section_count"] = double(sectionCount);
  j["version_changes"] = double(versionChanges);
  j["crc_errors"] = double(crcErrors);
  j["repetition"] = repetition.toJson();
  j["min_section_spacing_ms"] = minSectionSpacingMs;
  j["first_seen_s"] = firstSeenNs == kInvalidTimestamp ? Json() : Json(double(firstSeenNs) / 1e9);
  j["last_seen_s"] = lastSeenNs == kInvalidTimestamp ? Json() : Json(double(lastSeenNs) / 1e9);
  j["size_bytes"] = double(sizeBytes);
  if (includeTree && !tree.isNull()) j["tree"] = tree;
  return j;
}

Json Etr290Status::toJson() const {
  Json j = Json::object();
  j["id"] = id;
  j["name"] = name;
  j["priority"] = priority;
  j["enabled"] = enabled;
  j["implemented"] = implemented;
  j["count"] = double(count);
  j["first_s"] = firstStreamTimeNs == kInvalidTimestamp ? Json() : Json(double(firstStreamTimeNs) / 1e9);
  j["last_s"] = lastStreamTimeNs == kInvalidTimestamp ? Json() : Json(double(lastStreamTimeNs) / 1e9);
  j["last_wall"] = lastWallNs ? Json(formatIso8601(lastWallNs)) : Json();
  j["active"] = active;
  j["description"] = description;
  if (!lastMessage.empty()) j["last_message"] = lastMessage;
  return j;
}

Json TimingInfo::toJson() const {
  Json j = Json::object();
  j["reference_pcr_pid"] = referencePcrPid;
  j["clock_source"] = clockSource;
  j["mux_rate_bps"] = muxRateBps;
  j["mux_rate_human"] = humanBitrate(muxRateBps);
  j["mux_rate_avg_bps"] = muxRateAvgBps;
  j["stream_time_s"] = double(streamTimeNs) / 1e9;
  j["duration_s"] = double(durationNs) / 1e9;
  j["first_pcr"] = tsOrNull(firstPcr);
  j["last_pcr"] = tsOrNull(lastPcr);
  j["current_pcr"] = tsOrNull(currentPcr);
  if (currentPcr != kInvalidTimestamp) j["current_pcr_time"] = pcrToString(currentPcr);
  Json arr = Json::array();
  for (auto& p : pcrPids) arr.push_back(p.toJson());
  j["pcr_pids"] = arr;
  return j;
}

Json Scte35Event::toJson() const {
  Json j = Json::object();
  j["stream_time_s"] = streamTimeNs == kInvalidTimestamp ? Json() : Json(double(streamTimeNs) / 1e9);
  j["wall_time"] = wallNs ? Json(formatIso8601(wallNs)) : Json();
  j["byte_offset"] = double(byteOffset);
  j["pid"] = hex16(pid);
  j["service_id"] = int(serviceId);
  j["command_type"] = strf("0x%02X", commandType);
  j["command"] = command;
  j["event_id"] = strf("0x%08X", eventId);
  j["cancel"] = cancel;
  j["out_of_network"] = outOfNetwork;
  j["immediate"] = immediate;
  j["splice_pts"] = tsOrNull(splicePts);
  if (splicePts != kInvalidTimestamp) j["splice_time"] = ptsToString(splicePts);
  j["pcr_at_arrival"] = tsOrNull(pcrAtArrival);
  if (preRollValid) j["pre_roll_ms"] = preRollMs;
  if (duration90k >= 0) {
    j["duration_90k"] = double(duration90k);
    j["duration_s"] = double(duration90k) / 90000.0;
    j["auto_return"] = autoReturn;
  }
  j["unique_program_id"] = int(uniqueProgramId);
  j["avail_num"] = int(availNum);
  j["avails_expected"] = int(availsExpected);
  Json seg = Json::array();
  for (auto& s : segmentationTypes) seg.push_back(s);
  j["segmentation_types"] = seg;
  Json up = Json::array();
  for (auto& u : upids) up.push_back(u);
  j["upids"] = up;
  j["crc_valid"] = crcValid;
  j["details"] = details;
  return j;
}

Json T2miPlpInfo::toJson() const {
  Json j = Json::object();
  j["plp_id"] = int(plpId);
  j["bb_frames"] = double(bbFrames);
  j["bytes"] = double(bytes);
  j["bitrate_bps"] = bitrateBps;
  j["crc8_errors"] = double(crc8Errors);
  j["ts_packets_out"] = double(tsPacketsOut);
  j["sync_errors"] = double(syncErrors);
  j["high_efficiency_mode"] = highEfficiencyMode;
  return j;
}

Json T2miInfo::toJson() const {
  Json j = Json::object();
  j["pid"] = pid;
  j["detected"] = detected;
  j["t2mi_stream_id"] = int(t2miStreamId);
  j["packets"] = double(packets);
  j["bytes"] = double(bytes);
  j["crc_errors"] = double(crcErrors);
  j["packet_count_errors"] = double(packetCountErrors);
  j["superframe_errors"] = double(superframeErrors);
  j["frame_index_errors"] = double(frameIndexErrors);
  j["discarded"] = double(discarded);
  j["l1_changes"] = double(l1Changes);
  j["timestamp_count"] = double(timestampCount);
  j["last_timestamp"] = lastTimestamp;
  Json types = Json::array();
  for (auto& kv : packetTypeCounts) {
    Json e = Json::object();
    e["type"] = strf("0x%02X", kv.first);
    e["count"] = double(kv.second);
    types.push_back(e);
  }
  j["packet_types"] = types;
  Json pl = Json::array();
  for (auto& p : plps) pl.push_back(p.toJson());
  j["plps"] = pl;
  j["extracted_plp"] = extractedPlp;
  if (!l1Current.isNull()) j["l1_current"] = l1Current;
  if (!lastTimestampJson.isNull()) j["timestamp"] = lastTimestampJson;
  return j;
}

Json TsSeries::toJson() const {
  Json j = Json::object();
  j["pcr_interval_ms"] = seriesJson(pcrInterval);
  j["pcr_accuracy_ns"] = seriesJson(pcrAccuracy);
  j["pcr_jitter_ns"] = seriesJson(pcrJitter);
  j["total_bitrate_bps"] = seriesJson(totalBitrate);
  j["null_bitrate_bps"] = seriesJson(nullBitrate);
  Json pb = Json::object();
  for (auto& kv : pidBitrate) pb[std::to_string(kv.first)] = seriesJson(kv.second);
  j["pid_bitrate_bps"] = pb;
  Json pp = Json::object();
  for (auto& kv : ptsPcrDelta) pp[std::to_string(kv.first)] = seriesJson(kv.second);
  j["pts_pcr_delta_ms"] = pp;
  return j;
}

const PidInfo* TsSnapshot::findPid(uint16_t p) const {
  for (auto& x : pids)
    if (x.pid == p) return &x;
  return nullptr;
}

const ServiceInfo* TsSnapshot::findService(uint16_t programNumber) const {
  for (auto& s : services)
    if (s.programNumber == programNumber) return &s;
  return nullptr;
}

Json TsSnapshot::toJson(bool includeSeries, bool includeTableTrees) const {
  Json j = Json::object();
  j["source"] = source;
  j["time"] = wallNs ? Json(formatIso8601(wallNs)) : Json();
  j["packet_size"] = packetSize;
  j["synced"] = synced;
  j["packets"] = double(packets);
  j["bytes"] = double(bytes);
  j["null_packets"] = double(nullPackets);
  j["sync_losses"] = double(syncLosses);
  j["sync_byte_errors"] = double(syncByteErrors);
  j["cc_errors"] = double(ccErrors);
  j["tei_packets"] = double(teiPackets);
  j["crc_errors"] = double(crcErrors);
  j["scrambled_packets"] = double(scrambledPackets);
  j["stream_time_s"] = double(streamTimeNs) / 1e9;
  j["duration_s"] = double(durationNs) / 1e9;
  j["mux_rate_bps"] = muxRateBps;
  j["mux_rate_human"] = humanBitrate(muxRateBps);
  j["null_rate_bps"] = nullRateBps;
  j["null_share_percent"] = nullSharePercent;
  j["transport_stream_id"] = transportStreamId;
  j["original_network_id"] = originalNetworkId;
  j["network_id"] = networkId;
  j["network_name"] = networkName;
  j["utc_time"] = utcTime;
  j["local_time_offset"] = localTimeOffset;
  Json p = Json::array();
  for (auto& x : pids) p.push_back(x.toJson());
  j["pids"] = p;
  Json s = Json::array();
  for (auto& x : services) s.push_back(x.toJson());
  j["services"] = s;
  Json t = Json::array();
  for (auto& x : tables) t.push_back(x.toJson(includeTableTrees));
  j["tables"] = t;
  Json e = Json::array();
  for (auto& x : etr290) e.push_back(x.toJson());
  j["etr290"] = e;
  j["timing"] = timing.toJson();
  Json sc = Json::array();
  for (auto& x : scte35) sc.push_back(x.toJson());
  j["scte35"] = sc;
  if (t2mi.detected || t2mi.pid >= 0) j["t2mi"] = t2mi.toJson();
  if (t2miInner) j["t2mi_inner"] = t2miInner->toJson(includeSeries, includeTableTrees);
  if (includeSeries && hasSeries) j["series"] = series.toJson();
  return j;
}

}  // namespace ts
}  // namespace mats
