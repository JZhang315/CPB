#include "mats/ts/T2mi.h"

#include <ctime>

#include "mats/core/BitReader.h"
#include "mats/core/Crc32.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {
namespace ts {

const char* t2miPacketTypeName(uint8_t t) {
  switch (t) {
    case 0x00: return "Baseband Frame";
    case 0x01: return "Auxiliary stream I/Q data";
    case 0x02: return "Arbitrary cell insertion";
    case 0x10: return "L1-current";
    case 0x11: return "L1-future";
    case 0x12: return "P2 bias balancing cells";
    case 0x20: return "DVB-T2 timestamp";
    case 0x21: return "Individual addressing";
    case 0x30: return "FEF part: Null";
    case 0x31: return "FEF part: I/Q data";
    case 0x32: return "FEF part: composite";
    case 0x33: return "FEF sub-part";
    default: return "reserved";
  }
}

const char* t2FftSizeName(uint8_t s) {
  switch (s & 7) {
    case 0: return "1K";
    case 1: return "2K";
    case 2: return "4K";
    case 3: return "8K";
    case 4: return "16K";
    case 5: return "32K";
    case 6: return "8K (extended GI set)";
    default: return "32K (extended GI set)";
  }
}
const char* t2GuardIntervalName(uint8_t gi) {
  switch (gi & 7) {
    case 0: return "1/32";
    case 1: return "1/16";
    case 2: return "1/8";
    case 3: return "1/4";
    case 4: return "1/128";
    case 5: return "19/128";
    case 6: return "19/256";
    default: return "reserved";
  }
}
const char* t2L1ModName(uint8_t m) {
  switch (m & 15) {
    case 0: return "BPSK";
    case 1: return "QPSK";
    case 2: return "16-QAM";
    case 3: return "64-QAM";
    default: return "reserved";
  }
}
const char* t2L1CodName(uint8_t c) { return (c & 3) == 0 ? "1/2" : "reserved"; }
const char* t2PilotPatternName(uint8_t pp) {
  static const char* names[] = {"PP1", "PP2", "PP3", "PP4", "PP5", "PP6", "PP7", "PP8"};
  return pp < 8 ? names[pp] : "reserved";
}
const char* t2PaprName(uint8_t p) {
  switch (p & 15) {
    case 0: return "none";
    case 1: return "ACE";
    case 2: return "TR";
    case 3: return "ACE+TR";
    default: return "reserved";
  }
}
const char* t2PlpCodName(uint8_t c) {
  switch (c & 7) {
    case 0: return "1/2";
    case 1: return "3/5";
    case 2: return "2/3";
    case 3: return "3/4";
    case 4: return "4/5";
    case 5: return "5/6";
    case 6: return "1/3 (T2-Lite)";
    default: return "2/5 (T2-Lite)";
  }
}
const char* t2PlpModName(uint8_t m) {
  switch (m & 7) {
    case 0: return "QPSK";
    case 1: return "16-QAM";
    case 2: return "64-QAM";
    case 3: return "256-QAM";
    default: return "reserved";
  }
}
const char* t2PlpTypeName(uint8_t t) {
  switch (t & 7) {
    case 0: return "common";
    case 1: return "data type 1";
    case 2: return "data type 2";
    default: return "reserved";
  }
}
const char* t2PlpPayloadTypeName(uint8_t t) {
  switch (t & 31) {
    case 0: return "GFPS";
    case 1: return "GCS";
    case 2: return "GSE";
    case 3: return "TS";
    default: return "reserved";
  }
}
const char* t2FecTypeName(uint8_t t) { return (t & 3) == 0 ? "16K LDPC" : ((t & 3) == 1 ? "64K LDPC" : "reserved"); }
const char* t2S1Name(uint8_t s1) {
  switch (s1 & 7) {
    case 0: return "T2 SISO";
    case 1: return "T2 MISO";
    case 2: return "non-T2 (FEF)";
    case 3: return "T2-Lite SISO";
    case 4: return "T2-Lite MISO";
    default: return "reserved";
  }
}
const char* t2BandwidthName(uint8_t bw) {
  switch (bw & 15) {
    case 0: return "1.7 MHz";
    case 1: return "5 MHz";
    case 2: return "6 MHz";
    case 3: return "7 MHz";
    case 4: return "8 MHz";
    case 5: return "10 MHz";
    default: return "reserved";
  }
}

uint8_t crc8Dvb(const uint8_t* d, size_t n) {
  uint8_t crc = 0;
  for (size_t i = 0; i < n; ++i) {
    crc ^= d[i];
    for (int k = 0; k < 8; ++k) crc = (crc & 0x80) ? uint8_t((crc << 1) ^ 0xD5) : uint8_t(crc << 1);
  }
  return crc;
}

// ------------------------------------------------------------------------------------------- parsing

bool parseT2miHeader(const uint8_t* d, size_t n, T2miPacketHeader* h) {
  if (n < 6) return false;
  h->packetType = d[0];
  h->packetCount = d[1];
  h->superframeIdx = uint8_t(d[2] >> 4);
  h->t2miStreamId = uint8_t(d[3] & 7);
  h->payloadLenBits = rd16(d + 4);
  h->payloadBytes = (size_t(h->payloadLenBits) + 7) / 8;
  h->totalBytes = 6 + h->payloadBytes + 4;
  h->crc32 = 0;
  h->crcValid = false;
  if (n >= h->totalBytes) {
    h->crc32 = rd32(d + 6 + h->payloadBytes);
    h->crcValid = crc32Mpeg2(d, 6 + h->payloadBytes) == h->crc32;
  }
  return true;
}

Json T2miPacketHeader::toJson() const {
  Json j = Json::object();
  j["packet_type"] = strf("0x%02X", packetType);
  j["packet_type_name"] = t2miPacketTypeName(packetType);
  j["packet_count"] = int(packetCount);
  j["superframe_idx"] = int(superframeIdx);
  j["t2mi_stream_id"] = int(t2miStreamId);
  j["payload_len_bits"] = int(payloadLenBits);
  j["crc32"] = strf("0x%08X", crc32);
  j["crc_valid"] = crcValid;
  return j;
}

bool parseBbHeader(const uint8_t* d, size_t n, BbHeader* b) {
  if (n < 10) return false;
  b->tsGs = uint8_t(d[0] >> 6);
  b->sis = (d[0] & 0x20) != 0;
  b->ccm = (d[0] & 0x10) != 0;
  b->issyi = (d[0] & 0x08) != 0;
  b->npd = (d[0] & 0x04) != 0;
  b->ext = uint8_t(d[0] & 3);
  b->isi = d[1];
  b->upl = rd16(d + 2);
  b->dfl = rd16(d + 4);
  b->sync = d[6];
  b->syncd = rd16(d + 7);
  b->crc8 = d[9];
  b->crc8Valid = crc8Dvb(d, 9) == d[9];
  return true;
}

Json BbHeader::toJson() const {
  Json j = Json::object();
  const char* tsgs = tsGs == 3 ? "TS" : (tsGs == 0 ? "GFPS" : (tsGs == 1 ? "GCS" : "GSE"));
  j["TS_GS"] = tsgs;
  j["SIS_MIS"] = sis ? "single" : "multiple";
  j["CCM_ACM"] = ccm ? "CCM" : "ACM";
  j["ISSYI"] = issyi;
  j["NPD"] = npd;
  j["mode"] = ext == 0 ? "normal" : (ext == 1 ? "high efficiency" : "reserved");
  if (!sis) j["ISI"] = int(isi);
  j["UPL"] = int(upl);
  j["DFL"] = int(dfl);
  j["SYNC"] = strf("0x%02X", sync);
  j["SYNCD"] = int(syncd);
  j["CRC8"] = strf("0x%02X", crc8);
  j["crc8_valid"] = crc8Valid;
  return j;
}

bool parseT2miBbFrame(const uint8_t* p, size_t n, T2miBbFrame* out) {
  if (n < 13) return false;
  out->frameIdx = p[0];
  out->plpId = p[1];
  out->intlFrameStart = (p[2] & 0x80) != 0;
  if (!parseBbHeader(p + 3, n - 3, &out->bbheader)) return false;
  size_t dfBytes = size_t(out->bbheader.dfl) / 8;
  size_t avail = n - 13;
  out->dataField = ByteView(p + 13, dfBytes < avail ? dfBytes : avail);
  return true;
}

static bool parseL1Pre(BitReader& br, T2miL1Pre* l) {
  l->type = uint8_t(br.u(8));
  l->bwtExt = br.flag();
  l->s1 = uint8_t(br.u(3));
  l->s2 = uint8_t(br.u(4));
  l->l1RepetitionFlag = br.flag();
  l->guardInterval = uint8_t(br.u(3));
  l->papr = uint8_t(br.u(4));
  l->l1Mod = uint8_t(br.u(4));
  l->l1Cod = uint8_t(br.u(2));
  l->l1FecType = uint8_t(br.u(2));
  l->l1PostSize = br.u(18);
  l->l1PostInfoSize = br.u(18);
  l->pilotPattern = uint8_t(br.u(4));
  l->txIdAvailability = uint8_t(br.u(8));
  l->cellId = uint16_t(br.u(16));
  l->networkId = uint16_t(br.u(16));
  l->t2SystemId = uint16_t(br.u(16));
  l->numT2Frames = uint8_t(br.u(8));
  l->numDataSymbols = uint16_t(br.u(12));
  l->regenFlag = uint8_t(br.u(3));
  l->l1PostExtension = br.flag();
  l->numRf = uint8_t(br.u(3));
  l->currentRfIdx = uint8_t(br.u(3));
  l->t2Version = uint8_t(br.u(4));
  l->l1PostScrambled = br.flag();
  l->t2BaseLite = br.flag();
  br.skip(4);  // reserved
  return !br.overrun();
}

Json T2miL1Pre::toJson() const {
  Json j = Json::object();
  j["TYPE"] = strf("0x%02X", type);
  j["TYPE_name"] = type == 0 ? "TS only" : (type == 1 ? "GS only" : (type == 2 ? "TS and GS" : "reserved"));
  j["BWT_EXT"] = bwtExt;
  j["S1"] = int(s1);
  j["S1_name"] = t2S1Name(s1);
  j["S2"] = int(s2);
  j["FFT_size"] = t2FftSizeName(uint8_t(s2 >> 1));
  j["S2_mixed"] = (s2 & 1) != 0;
  j["L1_REPETITION_FLAG"] = l1RepetitionFlag;
  j["GUARD_INTERVAL"] = t2GuardIntervalName(guardInterval);
  j["PAPR"] = t2PaprName(papr);
  j["L1_MOD"] = t2L1ModName(l1Mod);
  j["L1_COD"] = t2L1CodName(l1Cod);
  j["L1_FEC_TYPE"] = t2FecTypeName(l1FecType);
  j["L1_POST_SIZE"] = double(l1PostSize);
  j["L1_POST_INFO_SIZE"] = double(l1PostInfoSize);
  j["PILOT_PATTERN"] = t2PilotPatternName(pilotPattern);
  j["TX_ID_AVAILABILITY"] = int(txIdAvailability);
  j["CELL_ID"] = strf("0x%04X", cellId);
  j["NETWORK_ID"] = strf("0x%04X", networkId);
  j["T2_SYSTEM_ID"] = strf("0x%04X", t2SystemId);
  j["NUM_T2_FRAMES"] = int(numT2Frames);
  j["NUM_DATA_SYMBOLS"] = int(numDataSymbols);
  j["REGEN_FLAG"] = int(regenFlag);
  j["L1_POST_EXTENSION"] = l1PostExtension;
  j["NUM_RF"] = int(numRf);
  j["CURRENT_RF_IDX"] = int(currentRfIdx);
  j["T2_VERSION"] = strf("%d.%d.%d", 1, 1 + int(t2Version), 1);
  j["T2_VERSION_raw"] = int(t2Version);
  j["L1_POST_SCRAMBLED"] = l1PostScrambled;
  j["T2_BASE_LITE"] = t2BaseLite;
  j["CRC_32"] = "not carried in T2-MI (L1PRE is 168 bits)";
  return j;
}

Json T2miPlpConfig::toJson() const {
  Json j = Json::object();
  j["PLP_ID"] = int(plpId);
  j["PLP_TYPE"] = t2PlpTypeName(plpType);
  j["PLP_PAYLOAD_TYPE"] = t2PlpPayloadTypeName(plpPayloadType);
  j["FF_FLAG"] = ffFlag;
  j["FIRST_RF_IDX"] = int(firstRfIdx);
  j["FIRST_FRAME_IDX"] = int(firstFrameIdx);
  j["PLP_GROUP_ID"] = int(plpGroupId);
  j["PLP_COD"] = t2PlpCodName(plpCod);
  j["PLP_MOD"] = t2PlpModName(plpMod);
  j["PLP_ROTATION"] = plpRotation;
  j["PLP_FEC_TYPE"] = t2FecTypeName(plpFecType);
  j["PLP_NUM_BLOCKS_MAX"] = int(plpNumBlocksMax);
  j["FRAME_INTERVAL"] = int(frameInterval);
  j["TIME_IL_LENGTH"] = int(timeIlLength);
  j["TIME_IL_TYPE"] = int(timeIlType);
  j["IN_BAND_A_FLAG"] = inBandAFlag;
  j["IN_BAND_B_FLAG"] = inBandBFlag;
  j["PLP_MODE"] = plpMode == 0 ? "not specified" : (plpMode == 1 ? "normal mode" : (plpMode == 2 ? "high efficiency mode" : "reserved"));
  j["STATIC_FLAG"] = staticFlag;
  j["STATIC_PADDING_FLAG"] = staticPaddingFlag;
  return j;
}

static bool parseL1Conf(BitReader& br, uint8_t numRf, bool fefPresent, T2miL1PostConfigurable* c) {
  c->subSlicesPerFrame = uint16_t(br.u(15));
  c->numPlp = uint8_t(br.u(8));
  c->numAux = uint8_t(br.u(4));
  c->auxConfigRfu = uint8_t(br.u(8));
  c->rfs.clear();
  for (int i = 0; i < numRf; ++i) {
    T2miL1PostConfigurable::Rf rf;
    rf.rfIdx = uint8_t(br.u(3));
    rf.frequencyHz = br.u(32);
    c->rfs.push_back(rf);
  }
  c->fefPresent = fefPresent;
  if (fefPresent) {
    c->fefType = uint8_t(br.u(4));
    c->fefLength = br.u(22);
    c->fefInterval = uint8_t(br.u(8));
  }
  c->plps.clear();
  for (int i = 0; i < c->numPlp && !br.overrun(); ++i) {
    T2miPlpConfig p;
    p.plpId = uint8_t(br.u(8));
    p.plpType = uint8_t(br.u(3));
    p.plpPayloadType = uint8_t(br.u(5));
    p.ffFlag = br.flag();
    p.firstRfIdx = uint8_t(br.u(3));
    p.firstFrameIdx = uint8_t(br.u(8));
    p.plpGroupId = uint8_t(br.u(8));
    p.plpCod = uint8_t(br.u(3));
    p.plpMod = uint8_t(br.u(3));
    p.plpRotation = br.flag();
    p.plpFecType = uint8_t(br.u(2));
    p.plpNumBlocksMax = uint16_t(br.u(10));
    p.frameInterval = uint8_t(br.u(8));
    p.timeIlLength = uint8_t(br.u(8));
    p.timeIlType = br.flag();
    p.inBandAFlag = br.flag();
    p.inBandBFlag = br.flag();
    br.skip(11);  // RESERVED_1
    p.plpMode = uint8_t(br.u(2));
    p.staticFlag = br.flag();
    p.staticPaddingFlag = br.flag();
    c->plps.push_back(p);
  }
  c->fefLengthMsb = uint8_t(br.u(2));
  br.skip(30);  // RESERVED_2
  c->auxs.clear();
  for (int i = 0; i < c->numAux && !br.overrun(); ++i) {
    T2miL1PostConfigurable::Aux a;
    a.auxStreamType = uint8_t(br.u(4));
    a.auxPrivateConf = br.u(28);
    c->auxs.push_back(a);
  }
  return !br.overrun();
}

Json T2miL1PostConfigurable::toJson() const {
  Json j = Json::object();
  j["SUB_SLICES_PER_FRAME"] = int(subSlicesPerFrame);
  j["NUM_PLP"] = int(numPlp);
  j["NUM_AUX"] = int(numAux);
  Json rf = Json::array();
  for (auto& r : rfs) {
    Json e = Json::object();
    e["RF_IDX"] = int(r.rfIdx);
    e["FREQUENCY_Hz"] = double(r.frequencyHz);
    rf.push_back(e);
  }
  j["RF"] = rf;
  if (fefPresent) {
    j["FEF_TYPE"] = int(fefType);
    j["FEF_LENGTH"] = double((uint32_t(fefLengthMsb) << 22) | fefLength);
    j["FEF_INTERVAL"] = int(fefInterval);
  }
  Json pl = Json::array();
  for (auto& p : plps) pl.push_back(p.toJson());
  j["PLPs"] = pl;
  Json ax = Json::array();
  for (auto& a : auxs) {
    Json e = Json::object();
    e["AUX_STREAM_TYPE"] = int(a.auxStreamType);
    e["AUX_PRIVATE_CONF"] = strf("0x%07X", a.auxPrivateConf);
    ax.push_back(e);
  }
  j["AUX"] = ax;
  return j;
}

static bool parseL1Dyn(BitReader& br, int numPlp, int numAux, T2miL1PostDynamic* d) {
  d->frameIdx = uint8_t(br.u(8));
  d->subSliceInterval = br.u(22);
  d->type2Start = br.u(22);
  d->l1ChangeCounter = uint8_t(br.u(8));
  d->startRfIdx = uint8_t(br.u(3));
  br.skip(8);  // RESERVED_1
  d->plps.clear();
  for (int i = 0; i < numPlp && !br.overrun(); ++i) {
    T2miL1PostDynamic::Plp p;
    p.plpId = uint8_t(br.u(8));
    p.plpStart = br.u(22);
    p.plpNumBlocks = uint16_t(br.u(10));
    br.skip(8);  // RESERVED_2
    d->plps.push_back(p);
  }
  br.skip(8);  // RESERVED_3
  d->auxPrivateDyn.clear();
  for (int i = 0; i < numAux && !br.overrun(); ++i) d->auxPrivateDyn.push_back(br.u64(48));
  return !br.overrun();
}

Json T2miL1PostDynamic::toJson() const {
  Json j = Json::object();
  j["FRAME_IDX"] = int(frameIdx);
  j["SUB_SLICE_INTERVAL"] = double(subSliceInterval);
  j["TYPE_2_START"] = double(type2Start);
  j["L1_CHANGE_COUNTER"] = int(l1ChangeCounter);
  j["START_RF_IDX"] = int(startRfIdx);
  Json pl = Json::array();
  for (auto& p : plps) {
    Json e = Json::object();
    e["PLP_ID"] = int(p.plpId);
    e["PLP_START"] = double(p.plpStart);
    e["PLP_NUM_BLOCKS"] = int(p.plpNumBlocks);
    pl.push_back(e);
  }
  j["PLPs"] = pl;
  Json ax = Json::array();
  for (auto a : auxPrivateDyn) ax.push_back(strf("0x%012llX", static_cast<unsigned long long>(a)));
  j["AUX_PRIVATE_DYN"] = ax;
  return j;
}

bool parseT2miL1Current(const uint8_t* p, size_t n, T2miL1Current* out) {
  // frame_idx(8) rfu(8) L1PRE(168 bits = 21 bytes) L1CONF_LEN(16) L1CONF L1DYN_CURR_LEN(16) L1DYN L1EXT_LEN(16) L1EXT
  if (n < 2 + 21 + 2) return false;
  out->frameIdx = p[0];
  BitReader pre(p + 2, 21);
  if (!parseL1Pre(pre, &out->pre)) return false;
  size_t i = 2 + 21;
  size_t confBits = rd16(p + i);
  i += 2;
  size_t confBytes = (confBits + 7) / 8;
  out->confValid = out->dynValid = false;
  if (i + confBytes > n) return true;
  if (confBytes) {
    BitReader br(p + i, confBytes);
    out->confValid = parseL1Conf(br, out->pre.numRf, (out->pre.s2 & 1) != 0, &out->conf);
  }
  i += confBytes;
  if (i + 2 > n) return true;
  size_t dynBits = rd16(p + i);
  i += 2;
  size_t dynBytes = (dynBits + 7) / 8;
  if (i + dynBytes > n) return true;
  if (dynBytes && out->confValid) {
    BitReader br(p + i, dynBytes);
    out->dynValid = parseL1Dyn(br, out->conf.numPlp, out->conf.numAux, &out->dyn);
  }
  i += dynBytes;
  out->l1Ext.clear();
  if (i + 2 <= n) {
    size_t extBits = rd16(p + i);
    i += 2;
    size_t extBytes = (extBits + 7) / 8;
    if (i + extBytes <= n) out->l1Ext.assign(p + i, p + i + extBytes);
  }
  return true;
}

Json T2miL1Current::toJson() const {
  Json j = Json::object();
  j["frame_idx"] = int(frameIdx);
  j["l1_pre"] = pre.toJson();
  if (confValid) j["l1_post_configurable"] = conf.toJson();
  if (dynValid) j["l1_post_dynamic"] = dyn.toJson();
  if (!l1Ext.empty()) j["l1_ext"] = toHex(l1Ext);
  return j;
}

bool parseT2miTimestamp(const uint8_t* p, size_t n, T2miTimestamp* t) {
  if (n < 12) return false;
  BitReader br(p, 12);
  br.skip(12);
  t->bandwidth = uint8_t(br.u(4));
  t->secondsSince2000 = br.u64(40);
  t->subseconds = br.u(27);
  t->utco = uint16_t(br.u(13));
  double T;  // elementary period in seconds
  switch (t->bandwidth) {
    case 0: T = 71.0 / 131.0 * 1e-6; break;
    case 1: T = 7.0 / 40.0 * 1e-6; break;
    case 2: T = 7.0 / 48.0 * 1e-6; break;
    case 3: T = 1.0 / 8.0 * 1e-6; break;
    case 4: T = 7.0 / 64.0 * 1e-6; break;
    case 5: T = 7.0 / 80.0 * 1e-6; break;
    default: T = 7.0 / 64.0 * 1e-6; break;
  }
  t->subsecondsSec = double(t->subseconds) * T;
  // seconds_since_2000 counts TAI-like seconds since 2000-01-01T00:00:00Z; utco is the current TAI-UTC offset.
  t->unixSeconds = 946684800LL + int64_t(t->secondsSince2000) - int64_t(t->utco);
  t->utc = formatUtcSeconds(t->unixSeconds) + strf(".%06d", int(t->subsecondsSec * 1e6));
  return true;
}

Json T2miTimestamp::toJson() const {
  Json j = Json::object();
  j["bandwidth"] = t2BandwidthName(bandwidth);
  j["seconds_since_2000"] = double(secondsSince2000);
  j["subseconds"] = double(subseconds);
  j["subseconds_s"] = subsecondsSec;
  j["utco"] = int(utco);
  j["utc"] = utc;
  j["unix_seconds"] = double(unixSeconds);
  return j;
}

// --------------------------------------------------------------------------------------------- parser

T2miParser::T2miParser() { buf_.reserve(65536 + 16); }

void T2miParser::reset() {
  int pid = info_.pid;
  info_ = T2miInfo();
  info_.pid = pid;
  buf_.clear();
  inPacket_ = false;
  expected_ = 0;
  lastCc_ = -1;
  lastPacketCount_ = -1;
  lastSuperframe_ = -1;
  lastL1ChangeCounter_ = -1;
  plpState_.clear();
  tsOut_.clear();
}

T2miInfo T2miParser::snapshot() const { return info_; }

void T2miParser::error(const std::string& code, const std::string& msg, Json details) {
  if (cb_.onError) cb_.onError(code, msg, std::move(details));
}

T2miPlpInfo& T2miParser::plpInfo(uint8_t plpId) {
  for (auto& p : info_.plps)
    if (p.plpId == plpId) return p;
  T2miPlpInfo n;
  n.plpId = plpId;
  info_.plps.push_back(n);
  return info_.plps.back();
}

void T2miParser::feedTsPacket(const TsPacket& pkt) {
  if (!pkt.hasPayload() || pkt.payloadSize <= 0) return;
  if (lastCc_ >= 0 && !pkt.af.discontinuity) {
    if (pkt.cc == lastCc_) return;  // duplicate
    if (pkt.cc != ((lastCc_ + 1) & 0x0F) && inPacket_) {
      ++info_.discarded;
      inPacket_ = false;
      buf_.clear();
      expected_ = 0;
    }
  }
  lastCc_ = pkt.cc;
  const uint8_t* d = pkt.payload;
  int n = pkt.payloadSize;
  if (pkt.pusi) {
    int pointer = d[0];
    if (pointer + 1 > n) {
      ++info_.discarded;
      inPacket_ = false;
      buf_.clear();
      return;
    }
    if (pointer > 0 && inPacket_) consume(d + 1, pointer);
    if (inPacket_) {
      ++info_.discarded;
      inPacket_ = false;
      buf_.clear();
      expected_ = 0;
    }
    consume(d + 1 + pointer, n - 1 - pointer);
  } else {
    if (!inPacket_) return;
    consume(d, n);
  }
}

void T2miParser::consume(const uint8_t* d, int n) {
  int pos = 0;
  while (pos < n) {
    if (!inPacket_) {
      if (d[pos] == 0xFF) return;  // stuffing
      inPacket_ = true;
      buf_.clear();
      expected_ = 0;
    }
    if (expected_ == 0) {
      int need = 6 - int(buf_.size());
      int take = need < (n - pos) ? need : (n - pos);
      buf_.insert(buf_.end(), d + pos, d + pos + take);
      pos += take;
      if (buf_.size() < 6) return;
      T2miPacketHeader h;
      parseT2miHeader(buf_.data(), buf_.size(), &h);
      expected_ = h.totalBytes;
      if (expected_ > 65536 + 10) {
        ++info_.discarded;
        inPacket_ = false;
        buf_.clear();
        expected_ = 0;
        return;
      }
    }
    size_t remaining = expected_ - buf_.size();
    int take = int(remaining) < (n - pos) ? int(remaining) : (n - pos);
    buf_.insert(buf_.end(), d + pos, d + pos + take);
    pos += take;
    if (buf_.size() >= expected_) {
      handlePacket(buf_.data(), buf_.size());
      inPacket_ = false;
      buf_.clear();
      expected_ = 0;
    }
  }
}

void T2miParser::feedT2miPacket(const uint8_t* data, size_t size) { handlePacket(data, size); }

void T2miParser::handlePacket(const uint8_t* d, size_t n) {
  T2miPacketHeader h;
  if (!parseT2miHeader(d, n, &h) || n < h.totalBytes) {
    ++info_.discarded;
    return;
  }
  info_.detected = true;
  ++info_.packets;
  info_.bytes += h.totalBytes;
  info_.t2miStreamId = h.t2miStreamId;
  ++info_.packetTypeCounts[h.packetType];
  if (!h.crcValid) {
    ++info_.crcErrors;
    error("T2MI_CRC_error", strf("T2-MI packet CRC error (type 0x%02X, count %d)", h.packetType, h.packetCount), h.toJson());
    return;
  }
  if (lastPacketCount_ >= 0 && h.packetCount != ((lastPacketCount_ + 1) & 0xFF)) {
    ++info_.packetCountErrors;
    Json dj = Json::object();
    dj["expected"] = (lastPacketCount_ + 1) & 0xFF;
    dj["got"] = int(h.packetCount);
    error("T2MI_packet_count_error", strf("T2-MI packet_count discontinuity (expected %d, got %d)", (lastPacketCount_ + 1) & 0xFF, h.packetCount), dj);
  }
  lastPacketCount_ = h.packetCount;
  if (lastSuperframe_ >= 0 && h.superframeIdx != lastSuperframe_ && h.superframeIdx != ((lastSuperframe_ + 1) & 0x0F)) {
    ++info_.superframeErrors;
    error("T2MI_superframe_error", strf("superframe_idx jumped from %d to %d", lastSuperframe_, h.superframeIdx));
  }
  lastSuperframe_ = h.superframeIdx;
  const uint8_t* payload = d + 6;
  size_t pn = h.payloadBytes;
  if (cb_.onPacket) cb_.onPacket(h, payload, pn);
  switch (h.packetType) {
    case kT2miBasebandFrame: {
      T2miBbFrame bb;
      if (parseT2miBbFrame(payload, pn, &bb)) handleBbFrame(bb);
      else ++info_.discarded;
      break;
    }
    case kT2miL1Current: {
      T2miL1Current l1;
      if (parseT2miL1Current(payload, pn, &l1)) {
        if (l1.dynValid) {
          if (lastL1ChangeCounter_ >= 0 && l1.dyn.l1ChangeCounter != lastL1ChangeCounter_) ++info_.l1Changes;
          lastL1ChangeCounter_ = l1.dyn.l1ChangeCounter;
        }
        info_.l1Current = l1.toJson();
        if (cb_.onL1Current) cb_.onL1Current(l1);
      }
      break;
    }
    case kT2miTimestamp: {
      T2miTimestamp ts;
      if (parseT2miTimestamp(payload, pn, &ts)) {
        ++info_.timestampCount;
        info_.lastTimestamp = ts.utc;
        info_.lastTimestampJson = ts.toJson();
        if (cb_.onTimestamp) cb_.onTimestamp(ts);
      }
      break;
    }
    default:
      break;
  }
}

void T2miParser::handleBbFrame(const T2miBbFrame& bb) {
  T2miPlpInfo& plp = plpInfo(bb.plpId);
  PlpState& st = plpState_[bb.plpId];
  ++plp.bbFrames;
  plp.bytes += bb.dataField.size;
  plp.highEfficiencyMode = bb.bbheader.highEfficiencyMode();
  if (!bb.bbheader.crc8Valid) ++plp.crc8Errors;
  if (st.lastFrameIdx >= 0 && bb.frameIdx != st.lastFrameIdx && bb.frameIdx != st.lastFrameIdx + 1 && bb.frameIdx != 0) ++info_.frameIndexErrors;
  st.lastFrameIdx = bb.frameIdx;
  // bitrate (1 s buckets on the stream clock when available)
  if (now_ != kInvalidTimestamp) {
    if (st.bucketStartNs == kInvalidTimestamp) st.bucketStartNs = now_;
    st.bytesInBucket += int64_t(bb.dataField.size);
    if (now_ - st.bucketStartNs >= kNsPerSec) {
      plp.bitrateBps = double(st.bytesInBucket) * 8.0 * 1e9 / double(now_ - st.bucketStartNs);
      st.bytesInBucket = 0;
      st.bucketStartNs = now_;
    }
  }
  if (cb_.onBbFrame) cb_.onBbFrame(bb);
  if (bb.bbheader.tsGs != 3) return;  // not TS
  if (info_.extractedPlp < 0) {
    if (plpFilter_ < 0 || plpFilter_ == bb.plpId) info_.extractedPlp = bb.plpId;
  }
  if (info_.extractedPlp == int(bb.plpId)) extractTs(bb, plp);
}

void T2miParser::extractTs(const T2miBbFrame& bb, T2miPlpInfo& plp) {
  PlpState& st = plpState_[bb.plpId];
  const BbHeader& bh = bb.bbheader;
  const bool hem = bh.highEfficiencyMode();
  size_t ul;  // user packet unit length in bytes inside the data field
  if (hem) {
    ul = 187 + (bh.npd ? 1 : 0);
  } else {
    ul = size_t(bh.upl) / 8;
    if (ul < 188) {
      ++plp.syncErrors;
      st.partial.clear();
      return;
    }
  }
  const uint8_t* d = bb.dataField.data;
  size_t L = bb.dataField.size;
  tsOut_.clear();
  auto emitUnit = [&](const uint8_t* u) {
    size_t base = tsOut_.size();
    tsOut_.resize(base + 188);
    tsOut_[base] = kTsSyncByte;
    if (hem) {
      std::copy(u, u + 187, tsOut_.begin() + std::ptrdiff_t(base + 1));
    } else {
      std::copy(u + 1, u + 188, tsOut_.begin() + std::ptrdiff_t(base + 1));
    }
    ++plp.tsPacketsOut;
    if (bh.npd) {
      // deleted null packets count follows the UP (last byte of the unit)
      int dnp = u[ul - 1];
      for (int k = 0; k < dnp; ++k) {
        size_t b2 = tsOut_.size();
        tsOut_.resize(b2 + 188, 0xFF);
        tsOut_[b2] = kTsSyncByte;
        tsOut_[b2 + 1] = 0x1F;
        tsOut_[b2 + 2] = 0xFF;
        tsOut_[b2 + 3] = 0x10;
        ++plp.tsPacketsOut;
      }
    }
  };
  size_t pos = 0;
  if (bh.syncd == 0xFFFF) {
    // no UP starts in this frame: everything continues the pending UP
    st.partial.insert(st.partial.end(), d, d + L);
    if (st.partial.size() >= ul) {
      emitUnit(st.partial.data());
      st.partial.erase(st.partial.begin(), st.partial.begin() + std::ptrdiff_t(ul));
    }
    pos = L;
  } else {
    size_t syncd = size_t(bh.syncd) / 8;
    if (syncd > L) {
      ++plp.syncErrors;
      st.partial.clear();
      return;
    }
    if (!st.partial.empty()) {
      if (st.partial.size() + syncd == ul) {
        st.partial.insert(st.partial.end(), d, d + syncd);
        emitUnit(st.partial.data());
      } else {
        ++plp.syncErrors;
      }
      st.partial.clear();
    }
    pos = syncd;
    while (pos + ul <= L) {
      emitUnit(d + pos);
      pos += ul;
    }
    if (pos < L) st.partial.assign(d + pos, d + L);
  }
  if (!tsOut_.empty() && cb_.onTsOutput) cb_.onTsOutput(bb.plpId, tsOut_.data(), tsOut_.size());
}

}  // namespace ts
}  // namespace mats
