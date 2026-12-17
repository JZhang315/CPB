#pragma once
// Audio elementary stream header parsers and frame indexer: AAC ADTS, AAC LOAS/LATM (StreamMuxConfig +
// AudioSpecificConfig), AC-3 / E-AC-3 (ETSI TS 102 366), MPEG-1/2/2.5 audio layer I/II/III.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Json.h"
#include "mats/codec/CodecCommon.h"
#include "mats/codec/CodecId.h"

namespace mats {
namespace codec {

// ISO/IEC 14496-3 sampling_frequency_index -> Hz (0 for reserved/escape).
int aacSamplingFrequency(int index);
// Audio object type names ("AAC LC", "SBR", "ER AAC ELD", ...).
const char* aacAudioObjectTypeName(int aot);
// channel_configuration -> channel count (0 when defined by a program_config_element).
int aacChannelCount(int channelConfiguration);
// "mono", "stereo", "3.0", "4.0", "5.0", "5.1", "7.1", "PCE"
const char* aacChannelConfigurationName(int channelConfiguration);

// ---------------------------------------------------------------- AAC ADTS

struct AdtsHeader {
  bool valid = false;
  int mpegVersion = 4;             // 2 (ID = 1) or 4 (ID = 0)
  int layer = 0;                   // must be 0
  bool protectionAbsent = true;    // 0 -> 16 bit CRC follows the header
  int profile = 1;                 // profile_ObjectType: 0 Main, 1 LC, 2 SSR, 3 LTP
  int samplingFrequencyIndex = 0;
  int sampleRate = 0;
  bool privateBit = false;
  int channelConfiguration = 0;
  bool original = false;
  bool home = false;
  bool copyrightIdBit = false;
  bool copyrightIdStart = false;
  int frameLength = 0;             // aac_frame_length incl. header
  int bufferFullness = 0;          // 0x7FF = VBR
  int numberOfRawDataBlocks = 0;   // number_of_raw_data_blocks_in_frame
  int crc = -1;                    // when !protectionAbsent

  const char* profileName() const;             // "AAC Main", "AAC LC", "AAC SSR", "AAC LTP"
  int audioObjectType() const { return profile + 1; }
  int channels() const { return aacChannelCount(channelConfiguration); }
  std::string channelsString() const { return aacChannelConfigurationName(channelConfiguration); }
  int headerSize() const { return protectionAbsent ? 7 : 9; }
  int samplesPerFrame() const { return 1024 * (numberOfRawDataBlocks + 1); }
  bool isVbr() const { return bufferFullness == 0x7FF; }
  Json toJson() const;
};
bool parseAdtsHeader(const uint8_t* data, size_t size, AdtsHeader* out);

// ---------------------------------------------------------------- AudioSpecificConfig (also used by MP4 esds)

struct AudioSpecificConfig {
  bool valid = false;
  int audioObjectType = 0;
  int samplingFrequencyIndex = 0;
  int samplingFrequency = 0;         // explicit value when index == 15
  int sampleRate = 0;                // derived
  int channelConfiguration = 0;
  bool sbrPresent = false;           // explicit SBR signalling (AOT 5 / 29)
  bool psPresent = false;            // AOT 29
  int extensionAudioObjectType = 0;
  int extensionSamplingFrequencyIndex = -1;
  int extensionSampleRate = 0;
  int extensionChannelConfiguration = -1;
  // GASpecificConfig
  bool frameLengthFlag = false;      // 1 -> 960 samples
  bool dependsOnCoreCoder = false;
  int coreCoderDelay = 0;
  bool extensionFlag = false;
  bool hasProgramConfigElement = false;  // channelConfiguration == 0 (PCE not interpreted)
  size_t bitsConsumed = 0;           // bits used by the config (when parsed completely)
  bool complete = false;             // false when parsing stopped at an unsupported element (PCE, non-GA object)
  int samplesPerFrame() const { return frameLengthFlag ? 960 : 1024; }
  int channels() const { return aacChannelCount(channelConfiguration); }
  Json toJson() const;
};
bool parseAudioSpecificConfig(const uint8_t* data, size_t size, AudioSpecificConfig* out);

// ---------------------------------------------------------------- AAC LOAS / LATM

struct LoasLatmInfo {
  bool valid = false;
  int audioMuxLengthBytes = 0;       // AudioSyncStream length (frame = 3 + audioMuxLengthBytes)
  bool useSameStreamMux = false;
  bool streamMuxConfigPresent = false;  // a StreamMuxConfig was parsed in this frame
  int audioMuxVersion = 0;
  int audioMuxVersionA = 0;
  bool allStreamsSameTimeFraming = false;
  int numSubFrames = 0;
  int numProgram = 0;
  int numLayer = 0;                  // of program 0
  AudioSpecificConfig asc;           // program 0 / layer 0
  int audioObjectType = 0;
  int samplingFrequencyIndex = 0;
  int sampleRate = 0;
  int channelConfiguration = 0;
  int frameLengthType = -1;
  int latmBufferFullness = 0;
  int frameLength = 0;               // frameLengthType 1
  bool otherDataPresent = false;
  uint32_t otherDataLenBits = 0;
  bool crcCheckPresent = false;
  int crcCheckSum = 0;
  int payloadLength = -1;            // PayloadLengthInfo of the first subframe (frameLengthType 0)
  int channels() const { return aacChannelCount(channelConfiguration); }
  Json toJson() const;
};
// Parses AudioSyncStream header + AudioMuxElement(muxConfigPresent = 1) as far as the StreamMuxConfig.
bool parseLoasHeader(const uint8_t* data, size_t size, LoasLatmInfo* out);

// ---------------------------------------------------------------- AC-3 / E-AC-3

struct Ac3Header {
  bool valid = false;
  bool eac3 = false;
  int syncword = 0;             // 0x0B77
  int crc1 = 0;                 // AC-3 only
  int fscod = 0;
  int fscod2 = -1;              // E-AC-3 when fscod == 3
  int sampleRate = 0;
  int frmsizecod = -1;          // AC-3
  int frmsiz = -1;              // E-AC-3
  int frameSizeWords = 0;
  int frameSizeBytes = 0;
  int bitrateKbps = 0;          // nominal (AC-3 table) or computed (E-AC-3)
  int bsid = 0;
  int bsmod = 0;
  int acmod = 0;
  int cmixlev = -1;
  int surmixlev = -1;
  int dsurmod = -1;
  bool lfeon = false;
  int dialnorm = 0;
  bool compre = false;
  int compr = 0;
  bool langcode = false;
  int langcod = 0;
  bool audprodie = false;
  int mixlevel = 0;
  int roomtyp = 0;
  // acmod == 0 (1+1) second channel
  int dialnorm2 = 0;
  bool compr2e = false;
  int compr2 = 0;
  bool langcod2e = false;
  int langcod2 = 0;
  bool audprodi2e = false;
  int mixlevel2 = 0;
  int roomtyp2 = 0;
  bool copyrightb = false;
  bool origbs = false;
  bool timecod1e = false;
  int timecod1 = 0;
  bool timecod2e = false;
  int timecod2 = 0;
  bool addbsie = false;
  int addbsil = 0;
  // E-AC-3
  int strmtyp = 0;
  int substreamid = 0;
  int numblkscod = 3;
  bool chanmape = false;
  int chanmap = 0;
  bool mixmdate = false;
  bool infomdse = false;
  int dmixmod = -1;
  int ltrtcmixlev = -1, ltrtsurmixlev = -1, lorocmixlev = -1, lorosurmixlev = -1;
  bool lfemixlevcode = false;
  int lfemixlevcod = 0;
  bool pgmscle = false;
  int pgmscl = 0;
  bool extpgmscle = false;
  int extpgmscl = 0;
  int mixdef = 0;
  bool paninfoe = false;
  int dheadphonmod = -1;
  int dsurexmod = -1;
  bool adconvtyp = false;
  bool sourcefscod = false;
  bool convsync = false;
  bool blkid = false;
  int frmsizecodEac3 = -1;  // strmtyp 2 (dependent) conversion frame size code

  const char* acmodName() const;         // "1+1", "1/0", "2/0", "3/0", "2/1", "3/1", "2/2", "3/2"
  int fullBandwidthChannels() const;      // nfchans
  int channels() const { return fullBandwidthChannels() + (lfeon ? 1 : 0); }
  std::string channelsString() const;     // "mono", "stereo", "5.1", "dual mono", "3.0"...
  int numBlocks() const;                  // E-AC-3: 1,2,3,6 ; AC-3: 6
  int samplesPerFrame() const { return numBlocks() * 256; }
  const char* bsmodName() const;
  const char* dsurmodName() const;
  const char* strmtypName() const;
  Json toJson() const;
};
bool parseAc3Header(const uint8_t* data, size_t size, Ac3Header* out);
// Frame size in bytes from the first 6 bytes only (0 when invalid); *eac3 optional.
int ac3FrameSizeBytes(const uint8_t* data, size_t size, bool* eac3 = nullptr);

// ---------------------------------------------------------------- MPEG-1/2/2.5 audio

struct MpegAudioHeader {
  bool valid = false;
  int version = 1;               // 1, 2 or 25 (MPEG-2.5)
  int layer = 0;                 // 1..3
  bool protectionBit = true;     // 1 = no CRC
  int bitrateIndex = 0;
  int bitrateKbps = 0;           // 0 = free format
  int samplingFrequencyIndex = 0;
  int sampleRate = 0;
  bool padding = false;
  bool privateBit = false;
  int mode = 0;                  // 0 stereo, 1 joint stereo, 2 dual channel, 3 single channel
  int modeExtension = 0;
  bool copyright = false;
  bool original = false;
  int emphasis = 0;
  int frameLength = 0;           // bytes incl. header (0 for free format)
  int crc = -1;

  bool protectionAbsent() const { return protectionBit; }
  const char* modeName() const;       // "stereo", "joint stereo", "dual channel", "mono"
  const char* emphasisName() const;   // "none", "50/15 us", "reserved", "CCITT J.17"
  const char* versionName() const;    // "MPEG-1", "MPEG-2", "MPEG-2.5"
  int samplesPerFrame() const;        // 384 / 1152 / 1152 (576 for MPEG-2/2.5 layer III)
  int channels() const { return mode == 3 ? 1 : 2; }
  std::string modeExtensionString() const;
  Json toJson() const;
};
bool parseMpegAudioHeader(const uint8_t* data, size_t size, MpegAudioHeader* out);

// ---------------------------------------------------------------- frame indexer

struct AudioFrameInfo {
  int64_t offset = 0;          // byte offset of the sync word in the fed stream
  uint32_t size = 0;           // frame size in bytes
  int64_t pts = INT64_MIN;     // supplied by feed() for the chunk in which the frame starts
  int samples = 0;             // PCM samples per channel
  int sampleRate = 0;
  int channels = 0;
  int bitrateKbps = 0;         // nominal (header) or size based
  bool syncError = false;      // a resync happened directly before this frame
};

struct AudioEsStats {
  int64_t frames = 0;
  int64_t bytes = 0;
  double bitrateAvgKbps = 0.0;  // bytes * 8 / duration
  double bitrateMinKbps = 0.0;  // per frame
  double bitrateMaxKbps = 0.0;
  bool cbr = false;             // all frames have the same size (ignoring padding for MPEG audio)
  int sampleRate = 0;
  int channels = 0;
  int sampleRateChanges = 0;
  int channelChanges = 0;
  int syncLosses = 0;
  double durationSec = 0.0;
  int64_t samples = 0;
  Json toJson() const;
};

class AudioEsAnalyzer {
 public:
  explicit AudioEsAnalyzer(CodecId codec = CodecId::Unknown);
  void setCodec(CodecId codec);
  CodecId codec() const { return codec_; }
  StreamFormat streamFormat() const { return format_; }
  // Arbitrary chunking; pts (INT64_MIN = unknown) applies to the first frame that starts inside this chunk.
  void feed(const uint8_t* data, size_t size, int64_t pts = INT64_MIN);
  void flush();
  void reset();

  const std::vector<AudioFrameInfo>& frames() const { return frames_; }
  AudioEsStats stats() const;
  // {"codec": ..., "format": ..., "first_header": {...}, "last_header": {...}, "stats": {...}}
  Json headerJson() const;
  NameValueList encoderParameters() const;
  Json summary() const;
  int64_t parseErrorCount() const { return parseErrors_; }
  int64_t bytesFed() const { return bytesFed_; }
  const AdtsHeader* lastAdts() const { return lastAdts_.valid ? &lastAdts_ : nullptr; }
  const Ac3Header* lastAc3() const { return lastAc3_.valid ? &lastAc3_ : nullptr; }
  const MpegAudioHeader* lastMpegAudio() const { return lastMpa_.valid ? &lastMpa_ : nullptr; }
  const LoasLatmInfo* lastLatm() const { return lastLatm_.valid ? &lastLatm_ : nullptr; }
  const AudioSpecificConfig* latmConfig() const { return latmAsc_.valid ? &latmAsc_ : nullptr; }
  const EncoderInfo& encoderInfo() const { return encoderInfo_; }

 private:
  struct PtsTag {
    int64_t offset;
    int64_t pts;
  };
  bool detect();
  void process(bool flushing);
  // Returns frame length (>0) when a valid frame header is at p; 0 when invalid; -1 when more data is needed.
  int frameLengthAt(const uint8_t* p, size_t avail, bool flushing);
  bool syncAt(const uint8_t* p, size_t avail) const;
  void emitFrame(const uint8_t* p, size_t len, int64_t offset, bool afterResync);
  int64_t takePts(int64_t frameOffset);

  CodecId codec_;
  CodecId requested_;
  StreamFormat format_ = StreamFormat::Unknown;
  std::vector<uint8_t> buffer_;
  int64_t bufferOffset_ = 0;
  int64_t bytesFed_ = 0;
  std::vector<PtsTag> ptsTags_;
  std::vector<AudioFrameInfo> frames_;
  int64_t parseErrors_ = 0;
  int syncLosses_ = 0;
  bool resyncPending_ = false;
  int64_t frameBytes_ = 0;
  int64_t samples_ = 0;
  double durationSec_ = 0.0;
  double kbpsMin_ = 0.0, kbpsMax_ = 0.0;
  uint32_t firstSize_ = 0;
  bool sizesEqual_ = true;
  int sampleRateChanges_ = 0;
  int channelChanges_ = 0;
  int lastSampleRate_ = 0;
  int lastChannels_ = 0;
  AdtsHeader firstAdts_, lastAdts_;
  Ac3Header firstAc3_, lastAc3_;
  MpegAudioHeader firstMpa_, lastMpa_;
  LoasLatmInfo firstLatm_, lastLatm_;
  AudioSpecificConfig latmAsc_;
  EncoderInfo encoderInfo_;
};

}  // namespace codec
}  // namespace mats
