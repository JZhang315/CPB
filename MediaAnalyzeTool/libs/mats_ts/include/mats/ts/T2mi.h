#pragma once
// DVB-T2 Modulator Interface (ETSI TS 102 773) parsing.
//
// Encapsulation reading (TS 102 773 clause 5.2 / Annex F "Transport of T2-MI over MPEG-2 TS"): T2-MI packets are
// carried in the payload of TS packets of a single PID (stream_type 0x06 with a T2MI_descriptor, 0x7F ext 0x11).
// The payload_unit_start_indicator is set in TS packets where a T2-MI packet begins and the first payload byte is a
// pointer_field (number of bytes to skip before the first T2-MI packet starts), exactly like PSI sections. A T2-MI
// packet may span several TS packets and several T2-MI packets may share a TS packet; 0xFF bytes after the last
// packet of a TS payload are stuffing. T2-MI packet = 6 byte header (packet_type 8, packet_count 8, superframe_idx 4,
// rfu 4+5, t2mi_stream_id 3, payload_len 16 in bits) + payload (padded to bytes) + CRC-32 (MPEG-2 polynomial over
// header + payload).
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "mats/core/Bytes.h"
#include "mats/core/Json.h"
#include "mats/ts/Model.h"
#include "mats/ts/TsPacket.h"

namespace mats {
namespace ts {

constexpr uint8_t kT2miBasebandFrame = 0x00;
constexpr uint8_t kT2miAuxStreamIq = 0x01;
constexpr uint8_t kT2miArbitraryCell = 0x02;
constexpr uint8_t kT2miL1Current = 0x10;
constexpr uint8_t kT2miL1Future = 0x11;
constexpr uint8_t kT2miP2BiasBalancing = 0x12;
constexpr uint8_t kT2miTimestamp = 0x20;
constexpr uint8_t kT2miIndividualAddressing = 0x21;
constexpr uint8_t kT2miFefNull = 0x30;
constexpr uint8_t kT2miFefIq = 0x31;
constexpr uint8_t kT2miFefComposite = 0x32;
constexpr uint8_t kT2miFefSubPart = 0x33;

const char* t2miPacketTypeName(uint8_t type);

struct T2miPacketHeader {
  uint8_t packetType = 0;
  uint8_t packetCount = 0;
  uint8_t superframeIdx = 0;
  uint8_t t2miStreamId = 0;
  uint16_t payloadLenBits = 0;
  size_t payloadBytes = 0;
  size_t totalBytes = 0;  // 6 + payloadBytes + 4
  uint32_t crc32 = 0;
  bool crcValid = false;
  Json toJson() const;
};

struct BbHeader {
  // MATYPE-1
  uint8_t tsGs = 3;        // 11 = TS, 00 = GFPS, 01 = GCS, 10 = GSE
  bool sis = true;         // single input stream
  bool ccm = true;         // constant coding and modulation
  bool issyi = false;
  bool npd = false;
  uint8_t ext = 0;         // T2: 00 normal mode, 01 high efficiency mode (S2: roll-off)
  bool highEfficiencyMode() const { return ext == 1; }
  uint8_t isi = 0;         // MATYPE-2 (if MIS)
  uint16_t upl = 0;        // user packet length (bits); ISSY in HEM
  uint16_t dfl = 0;        // data field length (bits)
  uint8_t sync = 0;
  uint16_t syncd = 0;      // bits
  uint8_t crc8 = 0;
  bool crc8Valid = false;
  Json toJson() const;
};

struct T2miBbFrame {
  uint8_t frameIdx = 0;
  uint8_t plpId = 0;
  bool intlFrameStart = false;
  BbHeader bbheader;
  ByteView dataField;  // DFL/8 bytes (clamped to available)
};

struct T2miL1Pre {
  uint8_t type = 0;
  bool bwtExt = false;
  uint8_t s1 = 0, s2 = 0;
  bool l1RepetitionFlag = false;
  uint8_t guardInterval = 0, papr = 0, l1Mod = 0, l1Cod = 0, l1FecType = 0;
  uint32_t l1PostSize = 0, l1PostInfoSize = 0;
  uint8_t pilotPattern = 0, txIdAvailability = 0;
  uint16_t cellId = 0, networkId = 0, t2SystemId = 0;
  uint8_t numT2Frames = 0;
  uint16_t numDataSymbols = 0;
  uint8_t regenFlag = 0;
  bool l1PostExtension = false;
  uint8_t numRf = 0, currentRfIdx = 0, t2Version = 0;
  bool l1PostScrambled = false, t2BaseLite = false;
  uint32_t crc32 = 0;
  Json toJson() const;
};

struct T2miPlpConfig {
  uint8_t plpId = 0, plpType = 0, plpPayloadType = 0;
  bool ffFlag = false;
  uint8_t firstRfIdx = 0, firstFrameIdx = 0, plpGroupId = 0, plpCod = 0, plpMod = 0;
  bool plpRotation = false;
  uint8_t plpFecType = 0;
  uint16_t plpNumBlocksMax = 0;
  uint8_t frameInterval = 0, timeIlLength = 0;
  bool timeIlType = false, inBandAFlag = false, inBandBFlag = false;
  uint8_t plpMode = 0;
  bool staticFlag = false, staticPaddingFlag = false;
  Json toJson() const;
};

struct T2miL1PostConfigurable {
  uint16_t subSlicesPerFrame = 0;
  uint8_t numPlp = 0, numAux = 0, auxConfigRfu = 0;
  struct Rf {
    uint8_t rfIdx = 0;
    uint32_t frequencyHz = 0;
  };
  std::vector<Rf> rfs;
  bool fefPresent = false;
  uint8_t fefType = 0;
  uint32_t fefLength = 0;
  uint8_t fefInterval = 0;
  std::vector<T2miPlpConfig> plps;
  uint8_t fefLengthMsb = 0;
  struct Aux {
    uint8_t auxStreamType = 0;
    uint32_t auxPrivateConf = 0;
  };
  std::vector<Aux> auxs;
  Json toJson() const;
};

struct T2miL1PostDynamic {
  uint8_t frameIdx = 0;
  uint32_t subSliceInterval = 0, type2Start = 0;
  uint8_t l1ChangeCounter = 0, startRfIdx = 0;
  struct Plp {
    uint8_t plpId = 0;
    uint32_t plpStart = 0;
    uint16_t plpNumBlocks = 0;
  };
  std::vector<Plp> plps;
  std::vector<uint64_t> auxPrivateDyn;
  Json toJson() const;
};

struct T2miL1Current {
  uint8_t frameIdx = 0;
  T2miL1Pre pre;
  T2miL1PostConfigurable conf;
  T2miL1PostDynamic dyn;
  bool confValid = false, dynValid = false;
  std::vector<uint8_t> l1Ext;
  Json toJson() const;
};

struct T2miTimestamp {
  uint8_t bandwidth = 0;
  uint64_t secondsSince2000 = 0;
  uint32_t subseconds = 0;
  uint16_t utco = 0;
  double subsecondsSec = 0;  // using the T2 elementary period of the bandwidth
  int64_t unixSeconds = 0;   // seconds_since_2000 - utco, converted to unix epoch (UTC)
  std::string utc;           // "YYYY-MM-DD HH:MM:SS.ffffff"
  Json toJson() const;
};

// Names for L1 fields.
const char* t2FftSizeName(uint8_t s2Field1);
const char* t2GuardIntervalName(uint8_t gi);
const char* t2L1ModName(uint8_t m);
const char* t2L1CodName(uint8_t c);
const char* t2PilotPatternName(uint8_t pp);
const char* t2PaprName(uint8_t p);
const char* t2PlpCodName(uint8_t c);
const char* t2PlpModName(uint8_t m);
const char* t2PlpTypeName(uint8_t t);
const char* t2PlpPayloadTypeName(uint8_t t);
const char* t2FecTypeName(uint8_t t);
const char* t2S1Name(uint8_t s1);
const char* t2BandwidthName(uint8_t bw);

// Static parsers (also used by tests).
bool parseT2miHeader(const uint8_t* data, size_t size, T2miPacketHeader* out);  // needs >= 6 bytes
bool parseBbHeader(const uint8_t* data, size_t size, BbHeader* out);           // 10 bytes
bool parseT2miBbFrame(const uint8_t* payload, size_t size, T2miBbFrame* out);
bool parseT2miL1Current(const uint8_t* payload, size_t size, T2miL1Current* out);
bool parseT2miTimestamp(const uint8_t* payload, size_t size, T2miTimestamp* out);
uint8_t crc8Dvb(const uint8_t* data, size_t size);  // EN 302 755 CRC-8 (poly 0xD5)

class T2miParser {
 public:
  struct Callbacks {
    std::function<void(const T2miPacketHeader&, const uint8_t* payload, size_t size)> onPacket;
    std::function<void(const T2miBbFrame&)> onBbFrame;
    std::function<void(const T2miL1Current&)> onL1Current;
    std::function<void(const T2miTimestamp&)> onTimestamp;
    // Reconstructed inner TS bytes (multiple of 188) of the selected PLP.
    std::function<void(uint8_t plpId, const uint8_t* ts, size_t size)> onTsOutput;
    // problems (CRC, continuity, ...) -> code, message
    std::function<void(const std::string& code, const std::string& message, Json details)> onError;
  };

  T2miParser();
  void setCallbacks(Callbacks cb) { cb_ = std::move(cb); }
  void setPid(int pid) { info_.pid = pid; }
  // PLP to extract TS from (-1 = first PLP seen carrying TS).
  void setPlpFilter(int plp) { plpFilter_ = plp; }
  void setStreamTime(int64_t ns) { now_ = ns; }  // for bitrate computation

  void feedTsPacket(const TsPacket& pkt);
  void feedT2miPacket(const uint8_t* data, size_t size);  // complete T2-MI packet (raw file / tests)
  void reset();
  const T2miInfo& info() const { return info_; }
  T2miInfo snapshot() const;

 private:
  void consume(const uint8_t* d, int n);
  void handlePacket(const uint8_t* d, size_t n);
  void handleBbFrame(const T2miBbFrame& bb);
  void extractTs(const T2miBbFrame& bb, T2miPlpInfo& plp);
  T2miPlpInfo& plpInfo(uint8_t plpId);
  void error(const std::string& code, const std::string& msg, Json details = Json());

  Callbacks cb_;
  T2miInfo info_;
  int plpFilter_ = -1;
  int64_t now_ = kInvalidTimestamp;
  std::vector<uint8_t> buf_;  // partial T2-MI packet
  bool inPacket_ = false;
  size_t expected_ = 0;
  int lastCc_ = -1;
  int lastPacketCount_ = -1;
  int lastSuperframe_ = -1;
  int lastL1ChangeCounter_ = -1;
  struct PlpState {
    std::vector<uint8_t> partial;  // tail of a user packet continued in the next BB frame
    bool hem = false;
    int lastFrameIdx = -1;
    int64_t bytesInBucket = 0;
    int64_t bucketStartNs = kInvalidTimestamp;
  };
  std::map<uint8_t, PlpState> plpState_;
  std::vector<uint8_t> tsOut_;
};

}  // namespace ts
}  // namespace mats
