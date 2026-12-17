#include "mats/codec/AudioEsParser.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

// ---------------------------------------------------------------- AAC tables

int aacSamplingFrequency(int index) {
  static const int kRates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
  if (index < 0 || index >= 13) return 0;
  return kRates[index];
}

const char* aacAudioObjectTypeName(int aot) {
  switch (aot) {
    case 0: return "Null";
    case 1: return "AAC Main";
    case 2: return "AAC LC";
    case 3: return "AAC SSR";
    case 4: return "AAC LTP";
    case 5: return "SBR (HE-AAC)";
    case 6: return "AAC Scalable";
    case 7: return "TwinVQ";
    case 8: return "CELP";
    case 9: return "HVXC";
    case 12: return "TTSI";
    case 13: return "Main Synthetic";
    case 14: return "Wavetable Synthesis";
    case 15: return "General MIDI";
    case 16: return "Algorithmic Synthesis and Audio FX";
    case 17: return "ER AAC LC";
    case 19: return "ER AAC LTP";
    case 20: return "ER AAC Scalable";
    case 21: return "ER TwinVQ";
    case 22: return "ER BSAC";
    case 23: return "ER AAC LD";
    case 24: return "ER CELP";
    case 25: return "ER HVXC";
    case 26: return "ER HILN";
    case 27: return "ER Parametric";
    case 28: return "SSC";
    case 29: return "PS (HE-AAC v2)";
    case 30: return "MPEG Surround";
    case 31: return "escape";
    case 32: return "Layer-1";
    case 33: return "Layer-2";
    case 34: return "Layer-3";
    case 35: return "DST";
    case 36: return "ALS";
    case 37: return "SLS";
    case 38: return "SLS non-core";
    case 39: return "ER AAC ELD";
    case 40: return "SMR Simple";
    case 41: return "SMR Main";
    case 42: return "USAC";
    case 43: return "SAOC";
    case 44: return "LD MPEG Surround";
    default: return "reserved";
  }
}

int aacChannelCount(int cfg) {
  static const int kCount[16] = {0, 1, 2, 3, 4, 5, 6, 8, 0, 0, 0, 7, 8, 24, 8, 0};
  if (cfg < 0 || cfg > 15) return 0;
  return kCount[cfg];
}

const char* aacChannelConfigurationName(int cfg) {
  switch (cfg) {
    case 0: return "PCE";
    case 1: return "mono";
    case 2: return "stereo";
    case 3: return "3.0";
    case 4: return "4.0";
    case 5: return "5.0";
    case 6: return "5.1";
    case 7: return "7.1";
    case 11: return "6.1";
    case 12: return "7.1";
    case 13: return "22.2";
    case 14: return "7.1 (top)";
    default: return "reserved";
  }
}

// ---------------------------------------------------------------- ADTS

const char* AdtsHeader::profileName() const {
  switch (profile) {
    case 0: return "AAC Main";
    case 1: return "AAC LC";
    case 2: return "AAC SSR";
    case 3: return "AAC LTP";
    default: return "unknown";
  }
}

Json AdtsHeader::toJson() const {
  Json j = Json::object();
  j.set("syncword", "0xFFF");
  j.set("mpeg_version", mpegVersion);
  j.set("layer", layer);
  j.set("protection_absent", protectionAbsent);
  j.set("profile", strf("%d (%s)", profile, profileName()));
  j.set("sampling_frequency_index", strf("%d (%d Hz)", samplingFrequencyIndex, sampleRate));
  j.set("private_bit", privateBit);
  j.set("channel_configuration", strf("%d (%s)", channelConfiguration, channelsString().c_str()));
  j.set("original_copy", original);
  j.set("home", home);
  j.set("copyright_identification_bit", copyrightIdBit);
  j.set("copyright_identification_start", copyrightIdStart);
  j.set("aac_frame_length", frameLength);
  j.set("adts_buffer_fullness", isVbr() ? Json("0x7FF (VBR)") : Json(bufferFullness));
  j.set("number_of_raw_data_blocks_in_frame", numberOfRawDataBlocks);
  if (!protectionAbsent) j.set("crc_check", crc);
  j.set("samples_per_frame", samplesPerFrame());
  return j;
}

bool parseAdtsHeader(const uint8_t* d, size_t size, AdtsHeader* out) {
  if (!out) return false;
  *out = AdtsHeader();
  if (!d || size < 7) return false;
  BitReader br(d, size);
  if (br.u(12) != 0xFFF) return false;
  out->mpegVersion = br.flag() ? 2 : 4;
  out->layer = int(br.u(2));
  out->protectionAbsent = br.flag();
  out->profile = int(br.u(2));
  out->samplingFrequencyIndex = int(br.u(4));
  out->privateBit = br.flag();
  out->channelConfiguration = int(br.u(3));
  out->original = br.flag();
  out->home = br.flag();
  out->copyrightIdBit = br.flag();
  out->copyrightIdStart = br.flag();
  out->frameLength = int(br.u(13));
  out->bufferFullness = int(br.u(11));
  out->numberOfRawDataBlocks = int(br.u(2));
  if (!out->protectionAbsent) {
    if (size < 9) return false;
    out->crc = int(br.u(16));
  }
  if (br.overrun()) return false;
  if (out->layer != 0) return false;
  if (out->samplingFrequencyIndex >= 13) return false;
  out->sampleRate = aacSamplingFrequency(out->samplingFrequencyIndex);
  if (out->frameLength < out->headerSize()) return false;
  out->valid = true;
  return true;
}

// ---------------------------------------------------------------- AudioSpecificConfig

Json AudioSpecificConfig::toJson() const {
  Json j = Json::object();
  j.set("audio_object_type", strf("%d (%s)", audioObjectType, aacAudioObjectTypeName(audioObjectType)));
  j.set("sampling_frequency_index", samplingFrequencyIndex);
  j.set("sampling_frequency", sampleRate);
  j.set("channel_configuration", strf("%d (%s)", channelConfiguration, aacChannelConfigurationName(channelConfiguration)));
  j.set("sbr_present", sbrPresent);
  j.set("ps_present", psPresent);
  if (extensionAudioObjectType) {
    j.set("extension_audio_object_type", extensionAudioObjectType);
    j.set("extension_sampling_frequency", extensionSampleRate);
  }
  if (extensionChannelConfiguration >= 0) j.set("extension_channel_configuration", extensionChannelConfiguration);
  j.set("frame_length_flag", frameLengthFlag);
  j.set("depends_on_core_coder", dependsOnCoreCoder);
  if (dependsOnCoreCoder) j.set("core_coder_delay", coreCoderDelay);
  j.set("extension_flag", extensionFlag);
  j.set("program_config_element", hasProgramConfigElement);
  j.set("complete", complete);
  j.set("samples_per_frame", samplesPerFrame());
  return j;
}

namespace {

int readAot(BitReader& br) {
  int aot = int(br.u(5));
  if (aot == 31) aot = 32 + int(br.u(6));
  return aot;
}

int readSamplingIndex(BitReader& br, int* explicitFreq) {
  int idx = int(br.u(4));
  *explicitFreq = 0;
  if (idx == 15) *explicitFreq = int(br.u(24));
  return idx;
}

// Parses an AudioSpecificConfig from the current bit position. allowSyncExtension: the buffer contains the
// complete ASC (e.g. esds / LATM audioMuxVersion 1) so the backward compatible SBR/PS sync extension may be read.
bool parseAscBits(BitReader& br, AudioSpecificConfig* out, bool allowSyncExtension) {
  *out = AudioSpecificConfig();
  size_t start = br.bitPos();
  out->audioObjectType = readAot(br);
  out->samplingFrequencyIndex = readSamplingIndex(br, &out->samplingFrequency);
  out->sampleRate = out->samplingFrequencyIndex == 15 ? out->samplingFrequency : aacSamplingFrequency(out->samplingFrequencyIndex);
  out->channelConfiguration = int(br.u(4));
  if (br.overrun()) return false;
  if (out->audioObjectType == 5 || out->audioObjectType == 29) {
    out->extensionAudioObjectType = 5;
    out->sbrPresent = true;
    out->psPresent = out->audioObjectType == 29;
    int f = 0;
    out->extensionSamplingFrequencyIndex = readSamplingIndex(br, &f);
    out->extensionSampleRate = out->extensionSamplingFrequencyIndex == 15 ? f : aacSamplingFrequency(out->extensionSamplingFrequencyIndex);
    out->audioObjectType = readAot(br);
    if (out->audioObjectType == 22) out->extensionChannelConfiguration = int(br.u(4));
  }
  if (br.overrun()) return false;
  out->valid = true;
  switch (out->audioObjectType) {
    case 1: case 2: case 3: case 4: case 6: case 7: case 17: case 19: case 20: case 21: case 22: case 23: {
      // GASpecificConfig
      out->frameLengthFlag = br.flag();
      out->dependsOnCoreCoder = br.flag();
      if (out->dependsOnCoreCoder) out->coreCoderDelay = int(br.u(14));
      out->extensionFlag = br.flag();
      if (br.overrun()) return false;
      if (out->channelConfiguration == 0) {
        out->hasProgramConfigElement = true;  // program_config_element() not interpreted
        out->complete = false;
        out->bitsConsumed = br.bitPos() - start;
        return true;
      }
      if (out->audioObjectType == 6 || out->audioObjectType == 20) br.skip(3);  // layerNr
      if (out->extensionFlag) {
        if (out->audioObjectType == 22) br.skip(5 + 11);  // numOfSubFrame, layer_length
        if (out->audioObjectType == 17 || out->audioObjectType == 19 || out->audioObjectType == 20 || out->audioObjectType == 23)
          br.skip(3);  // aacSectionDataResilienceFlag, aacScalefactorDataResilienceFlag, aacSpectralDataResilienceFlag
        br.skip(1);    // extensionFlag3
      }
      out->complete = !br.overrun();
      break;
    }
    case 39: {  // ELDSpecificConfig (partial)
      out->frameLengthFlag = br.flag();
      br.skip(3);
      bool ldSbr = br.flag();
      out->sbrPresent = ldSbr;
      out->complete = false;
      break;
    }
    default:
      out->complete = false;
      break;
  }
  if (br.overrun()) return false;
  if (out->complete) {
    int aot = out->audioObjectType;
    if ((aot >= 17 && aot <= 27) || aot == 39) {
      int epConfig = int(br.u(2));
      if (epConfig == 2 || epConfig == 3) out->complete = false;  // ErrorProtectionSpecificConfig not parsed
    }
  }
  if (out->complete && allowSyncExtension && out->extensionAudioObjectType != 5 && br.bitsLeft() >= 16) {
    size_t save = br.bitPos();
    int syncExtensionType = int(br.u(11));
    if (syncExtensionType == 0x2B7) {
      int extAot = readAot(br);
      if (extAot == 5) {
        out->extensionAudioObjectType = 5;
        out->sbrPresent = br.flag();
        if (out->sbrPresent) {
          int f = 0;
          out->extensionSamplingFrequencyIndex = readSamplingIndex(br, &f);
          out->extensionSampleRate = out->extensionSamplingFrequencyIndex == 15 ? f : aacSamplingFrequency(out->extensionSamplingFrequencyIndex);
          if (br.bitsLeft() >= 12) {
            size_t save2 = br.bitPos();
            if (br.u(11) == 0x548) out->psPresent = br.flag();
            else br.seekBit(save2);
          }
        }
      } else if (extAot == 22) {
        out->extensionAudioObjectType = 22;
        out->sbrPresent = br.flag();
        if (out->sbrPresent) {
          int f = 0;
          out->extensionSamplingFrequencyIndex = readSamplingIndex(br, &f);
          out->extensionSampleRate = out->extensionSamplingFrequencyIndex == 15 ? f : aacSamplingFrequency(out->extensionSamplingFrequencyIndex);
        }
        out->extensionChannelConfiguration = int(br.u(4));
      } else {
        br.seekBit(save);
      }
    } else {
      br.seekBit(save);
    }
  }
  out->bitsConsumed = br.bitPos() - start;
  return !br.overrun();
}

}  // namespace

bool parseAudioSpecificConfig(const uint8_t* d, size_t size, AudioSpecificConfig* out) {
  if (!out) return false;
  *out = AudioSpecificConfig();
  if (!d || size < 2) return false;
  BitReader br(d, size);
  return parseAscBits(br, out, true);
}

// ---------------------------------------------------------------- LOAS / LATM

Json LoasLatmInfo::toJson() const {
  Json j = Json::object();
  j.set("syncword", "0x2B7");
  j.set("audio_mux_length_bytes", audioMuxLengthBytes);
  j.set("use_same_stream_mux", useSameStreamMux);
  j.set("stream_mux_config_present", streamMuxConfigPresent);
  if (streamMuxConfigPresent) {
    j.set("audio_mux_version", audioMuxVersion);
    j.set("audio_mux_version_a", audioMuxVersionA);
    j.set("all_streams_same_time_framing", allStreamsSameTimeFraming);
    j.set("num_sub_frames", numSubFrames);
    j.set("num_program", numProgram);
    j.set("num_layer", numLayer);
    j.set("audio_specific_config", asc.toJson());
    j.set("frame_length_type", frameLengthType);
    if (frameLengthType == 0) j.set("latm_buffer_fullness", latmBufferFullness);
    if (frameLengthType == 1) j.set("frame_length", frameLength);
    j.set("other_data_present", otherDataPresent);
    if (otherDataPresent) j.set("other_data_len_bits", Json(double(otherDataLenBits)));
    j.set("crc_check_present", crcCheckPresent);
    if (crcCheckPresent) j.set("crc_check_sum", crcCheckSum);
  }
  if (payloadLength >= 0) j.set("payload_length", payloadLength);
  j.set("audio_object_type", strf("%d (%s)", audioObjectType, aacAudioObjectTypeName(audioObjectType)));
  j.set("sample_rate", sampleRate);
  j.set("channel_configuration", strf("%d (%s)", channelConfiguration, aacChannelConfigurationName(channelConfiguration)));
  return j;
}

namespace {

uint32_t latmGetValue(BitReader& br) {
  int bytesForValue = int(br.u(2));
  uint32_t v = 0;
  for (int i = 0; i <= bytesForValue; ++i) v = (v << 8) | br.u(8);
  return v;
}

// Parses StreamMuxConfig(); returns false when the configuration could not be followed completely.
bool parseStreamMuxConfig(BitReader& br, LoasLatmInfo* out) {
  out->audioMuxVersion = int(br.u(1));
  out->audioMuxVersionA = 0;
  if (out->audioMuxVersion == 1) out->audioMuxVersionA = int(br.u(1));
  if (out->audioMuxVersionA != 0) return false;  // reserved
  if (out->audioMuxVersion == 1) (void)latmGetValue(br);  // taraBufferFullness
  out->allStreamsSameTimeFraming = br.flag();
  out->numSubFrames = int(br.u(6));
  out->numProgram = int(br.u(4));
  int prevAot[2] = {0, 0};
  for (int prog = 0; prog <= out->numProgram; ++prog) {
    int numLayer = int(br.u(3));
    if (prog == 0) out->numLayer = numLayer;
    for (int lay = 0; lay <= numLayer; ++lay) {
      bool useSameConfig = (prog == 0 && lay == 0) ? false : br.flag();
      AudioSpecificConfig asc;
      if (!useSameConfig) {
        if (out->audioMuxVersion == 0) {
          if (!parseAscBits(br, &asc, false) || !asc.complete) {
            if (prog == 0 && lay == 0) out->asc = asc;
            return false;  // cannot locate the end of the config
          }
        } else {
          uint32_t ascLen = latmGetValue(br);
          size_t startBit = br.bitPos();
          bool ok = parseAscBits(br, &asc, true);
          size_t used = br.bitPos() - startBit;
          if (!ok || used > ascLen) return false;
          br.skip(size_t(ascLen) - used);  // fillBits
        }
      } else {
        asc = out->asc;
      }
      if (prog == 0 && lay == 0) {
        out->asc = asc;
        out->audioObjectType = asc.audioObjectType;
        out->samplingFrequencyIndex = asc.samplingFrequencyIndex;
        out->sampleRate = asc.sampleRate;
        out->channelConfiguration = asc.channelConfiguration;
      }
      int frameLengthType = int(br.u(3));
      if (prog == 0 && lay == 0) out->frameLengthType = frameLengthType;
      if (frameLengthType == 0) {
        int fullness = int(br.u(8));
        if (prog == 0 && lay == 0) out->latmBufferFullness = fullness;
        if (!out->allStreamsSameTimeFraming && lay > 0) {
          bool coreOffset = (asc.audioObjectType == 6 || asc.audioObjectType == 20) && (prevAot[1] == 8 || prevAot[1] == 24);
          if (coreOffset) br.skip(6);  // coreFrameOffset
        }
      } else if (frameLengthType == 1) {
        int fl = int(br.u(9));
        if (prog == 0 && lay == 0) out->frameLength = fl;
      } else if (frameLengthType == 3 || frameLengthType == 4 || frameLengthType == 5) {
        br.skip(6);  // CELPframeLengthTableIndex
      } else if (frameLengthType == 6 || frameLengthType == 7) {
        br.skip(1);  // HVXCframeLengthTableIndex
      }
      prevAot[0] = prevAot[1];
      prevAot[1] = asc.audioObjectType;
      if (br.overrun()) return false;
    }
  }
  out->otherDataPresent = br.flag();
  if (out->otherDataPresent) {
    if (out->audioMuxVersion == 1) {
      out->otherDataLenBits = latmGetValue(br);
    } else {
      uint32_t v = 0;
      for (int i = 0; i < 8; ++i) {
        bool esc = br.flag();
        v = (v << 8) | br.u(8);
        if (!esc) break;
      }
      out->otherDataLenBits = v;
    }
  }
  out->crcCheckPresent = br.flag();
  if (out->crcCheckPresent) out->crcCheckSum = int(br.u(8));
  return !br.overrun();
}

bool parseLoasHeaderWithContext(const uint8_t* d, size_t size, LoasLatmInfo* out, const LoasLatmInfo* previous) {
  if (!out) return false;
  *out = LoasLatmInfo();
  if (!d || size < 3) return false;
  BitReader br(d, size);
  if (br.u(11) != 0x2B7) return false;
  out->audioMuxLengthBytes = int(br.u(13));
  if (out->audioMuxLengthBytes == 0) return false;
  out->valid = true;
  if (size < 4) return true;
  // AudioMuxElement(muxConfigPresent = 1)
  out->useSameStreamMux = br.flag();
  bool configKnown = false;
  if (!out->useSameStreamMux) {
    LoasLatmInfo cfg = *out;
    if (parseStreamMuxConfig(br, &cfg)) {
      *out = cfg;
      out->streamMuxConfigPresent = true;
      configKnown = true;
    } else {
      // keep whatever was decoded for diagnostics
      cfg.streamMuxConfigPresent = false;
      cfg.frameLengthType = -1;
      *out = cfg;
    }
  } else if (previous && previous->frameLengthType >= 0) {
    out->asc = previous->asc;
    out->audioMuxVersion = previous->audioMuxVersion;
    out->allStreamsSameTimeFraming = previous->allStreamsSameTimeFraming;
    out->numSubFrames = previous->numSubFrames;
    out->numProgram = previous->numProgram;
    out->numLayer = previous->numLayer;
    out->audioObjectType = previous->audioObjectType;
    out->samplingFrequencyIndex = previous->samplingFrequencyIndex;
    out->sampleRate = previous->sampleRate;
    out->channelConfiguration = previous->channelConfiguration;
    out->frameLengthType = previous->frameLengthType;
    out->frameLength = previous->frameLength;
    configKnown = true;
  }
  if (configKnown && out->allStreamsSameTimeFraming && out->frameLengthType == 0 && out->numProgram == 0 &&
      out->numLayer == 0) {
    // PayloadLengthInfo() of the first subframe
    int total = 0;
    for (int i = 0; i < 64; ++i) {
      int tmp = int(br.u(8));
      total += tmp;
      if (tmp != 255) break;
    }
    if (!br.overrun()) out->payloadLength = total;
  } else if (configKnown && out->frameLengthType == 1) {
    out->payloadLength = out->frameLength;
  }
  return true;
}

}  // namespace

bool parseLoasHeader(const uint8_t* d, size_t size, LoasLatmInfo* out) {
  return parseLoasHeaderWithContext(d, size, out, nullptr);
}

// ---------------------------------------------------------------- AC-3 / E-AC-3

namespace {

const uint16_t kAc3FrameWords[3][38] = {
    {64, 64, 80, 80, 96, 96, 112, 112, 128, 128, 160, 160, 192, 192, 224, 224, 256, 256, 320, 320, 384, 384, 448, 448,
     512, 512, 640, 640, 768, 768, 896, 896, 1024, 1024, 1152, 1152, 1280, 1280},
    {69, 70, 87, 88, 104, 105, 121, 122, 139, 140, 174, 175, 208, 209, 243, 244, 278, 279, 348, 349, 417, 418, 487,
     488, 557, 558, 696, 697, 835, 836, 975, 976, 1114, 1115, 1253, 1254, 1393, 1394},
    {96, 96, 120, 120, 144, 144, 168, 168, 192, 192, 240, 240, 288, 288, 336, 336, 384, 384, 480, 480, 576, 576, 672,
     672, 768, 768, 960, 960, 1152, 1152, 1344, 1344, 1536, 1536, 1728, 1728, 1920, 1920}};
const int kAc3Bitrates[19] = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640};
const int kAc3SampleRates[3] = {48000, 44100, 32000};
const int kEac3SampleRates2[3] = {24000, 22050, 16000};
const int kEac3Blocks[4] = {1, 2, 3, 6};

}  // namespace

int ac3FrameSizeBytes(const uint8_t* d, size_t size, bool* eac3) {
  if (eac3) *eac3 = false;
  if (!d || size < 6 || d[0] != 0x0B || d[1] != 0x77) return 0;
  int bsid = (d[5] >> 3) & 0x1f;
  if (bsid <= 10) {
    int fscod = (d[4] >> 6) & 3;
    int frmsizecod = d[4] & 0x3f;
    if (fscod == 3 || frmsizecod >= 38) return 0;
    return kAc3FrameWords[fscod][frmsizecod] * 2;
  }
  if (bsid >= 11 && bsid <= 16) {
    int fscod = (d[4] >> 6) & 3;
    if (fscod == 3 && ((d[4] >> 4) & 3) == 3) return 0;
    if (eac3) *eac3 = true;
    int frmsiz = ((d[2] & 0x07) << 8) | d[3];
    return (frmsiz + 1) * 2;
  }
  return 0;
}

const char* Ac3Header::acmodName() const {
  static const char* kNames[8] = {"1+1", "1/0", "2/0", "3/0", "2/1", "3/1", "2/2", "3/2"};
  return (acmod >= 0 && acmod < 8) ? kNames[acmod] : "?";
}

int Ac3Header::fullBandwidthChannels() const {
  static const int kChans[8] = {2, 1, 2, 3, 3, 4, 4, 5};
  return (acmod >= 0 && acmod < 8) ? kChans[acmod] : 0;
}

std::string Ac3Header::channelsString() const {
  if (acmod == 0) return lfeon ? "dual mono + LFE" : "dual mono";
  int fb = fullBandwidthChannels();
  if (fb == 1 && !lfeon) return "mono";
  if (fb == 2 && !lfeon) return "stereo";
  return strf("%d.%d", fb, lfeon ? 1 : 0);
}

int Ac3Header::numBlocks() const {
  if (!eac3) return 6;
  return (numblkscod >= 0 && numblkscod < 4) ? kEac3Blocks[numblkscod] : 6;
}

const char* Ac3Header::bsmodName() const {
  switch (bsmod) {
    case 0: return "main audio service: complete main (CM)";
    case 1: return "main audio service: music and effects (ME)";
    case 2: return "associated service: visually impaired (VI)";
    case 3: return "associated service: hearing impaired (HI)";
    case 4: return "associated service: dialogue (D)";
    case 5: return "associated service: commentary (C)";
    case 6: return "associated service: emergency (E)";
    case 7: return acmod == 1 ? "associated service: voice over (VO)" : "main audio service: karaoke";
    default: return "?";
  }
}

const char* Ac3Header::dsurmodName() const {
  switch (dsurmod) {
    case 0: return "not indicated";
    case 1: return "not Dolby Surround encoded";
    case 2: return "Dolby Surround encoded";
    case 3: return "reserved";
    default: return "n/a";
  }
}

const char* Ac3Header::strmtypName() const {
  switch (strmtyp) {
    case 0: return "independent";
    case 1: return "dependent";
    case 2: return "independent (AC-3 converted)";
    default: return "reserved";
  }
}

Json Ac3Header::toJson() const {
  Json j = Json::object();
  j.set("syncword", "0x0B77");
  j.set("codec", eac3 ? "E-AC-3" : "AC-3");
  j.set("bsid", bsid);
  if (eac3) {
    j.set("strmtyp", strf("%d (%s)", strmtyp, strmtypName()));
    j.set("substreamid", substreamid);
    j.set("frmsiz", frmsiz);
    j.set("fscod", fscod);
    if (fscod == 3) j.set("fscod2", fscod2);
    j.set("numblkscod", strf("%d (%d blocks)", numblkscod, numBlocks()));
  } else {
    j.set("crc1", strf("0x%04X", crc1));
    j.set("fscod", fscod);
    j.set("frmsizecod", frmsizecod);
    j.set("bsmod", strf("%d (%s)", bsmod, bsmodName()));
  }
  j.set("sample_rate", sampleRate);
  j.set("frame_size_words", frameSizeWords);
  j.set("frame_size_bytes", frameSizeBytes);
  j.set("bitrate_kbps", bitrateKbps);
  j.set("acmod", strf("%d (%s)", acmod, acmodName()));
  j.set("channels", channelsString());
  if (cmixlev >= 0) j.set("cmixlev", cmixlev);
  if (surmixlev >= 0) j.set("surmixlev", surmixlev);
  if (dsurmod >= 0) j.set("dsurmod", strf("%d (%s)", dsurmod, dsurmodName()));
  j.set("lfeon", lfeon);
  j.set("dialnorm", strf("%d (-%d dB)", dialnorm, dialnorm == 0 ? 31 : dialnorm));
  j.set("compre", compre);
  if (compre) j.set("compr", compr);
  if (!eac3) {
    j.set("langcode", langcode);
    if (langcode) j.set("langcod", langcod);
  }
  j.set("audprodie", audprodie);
  if (audprodie) {
    j.set("mixlevel", strf("%d (%d dB)", mixlevel, 80 + mixlevel));
    j.set("roomtyp", roomtyp);
  }
  if (acmod == 0) {
    j.set("dialnorm2", dialnorm2);
    j.set("compr2e", compr2e);
    if (!eac3) j.set("langcod2e", langcod2e);
    j.set("audprodi2e", audprodi2e);
  }
  if (eac3) {
    if (strmtyp == 1) {
      j.set("chanmape", chanmape);
      if (chanmape) j.set("chanmap", strf("0x%04X", chanmap));
    }
    j.set("mixmdate", mixmdate);
    if (mixmdate) {
      if (dmixmod >= 0) j.set("dmixmod", dmixmod);
      if (ltrtcmixlev >= 0) j.set("ltrtcmixlev", ltrtcmixlev);
      if (ltrtsurmixlev >= 0) j.set("ltrtsurmixlev", ltrtsurmixlev);
      if (lorocmixlev >= 0) j.set("lorocmixlev", lorocmixlev);
      if (lorosurmixlev >= 0) j.set("lorosurmixlev", lorosurmixlev);
      j.set("lfemixlevcode", lfemixlevcode);
      if (lfemixlevcode) j.set("lfemixlevcod", lfemixlevcod);
      j.set("pgmscle", pgmscle);
      if (pgmscle) j.set("pgmscl", pgmscl);
      j.set("extpgmscle", extpgmscle);
      if (extpgmscle) j.set("extpgmscl", extpgmscl);
      j.set("mixdef", mixdef);
      j.set("paninfoe", paninfoe);
    }
    j.set("infomdse", infomdse);
    if (infomdse) {
      j.set("bsmod", strf("%d (%s)", bsmod, bsmodName()));
      j.set("copyrightb", copyrightb);
      j.set("origbs", origbs);
      if (dheadphonmod >= 0) j.set("dheadphonmod", dheadphonmod);
      if (dsurexmod >= 0) j.set("dsurexmod", dsurexmod);
      if (audprodie) j.set("adconvtyp", adconvtyp);
      if (fscod < 3) j.set("sourcefscod", sourcefscod);
    }
    if (strmtyp == 0 && numblkscod != 3) j.set("convsync", convsync);
    if (strmtyp == 2 && blkid) j.set("frmsizecod", frmsizecodEac3);
  } else {
    j.set("copyrightb", copyrightb);
    j.set("origbs", origbs);
    j.set("timecod1e", timecod1e);
    if (timecod1e) j.set("timecod1", timecod1);
    j.set("timecod2e", timecod2e);
    if (timecod2e) j.set("timecod2", timecod2);
  }
  j.set("addbsie", addbsie);
  if (addbsie) j.set("addbsil", addbsil);
  j.set("samples_per_frame", samplesPerFrame());
  return j;
}

bool parseAc3Header(const uint8_t* d, size_t size, Ac3Header* out) {
  if (!out) return false;
  *out = Ac3Header();
  if (!d || size < 6 || d[0] != 0x0B || d[1] != 0x77) return false;
  out->syncword = 0x0B77;
  int bsid = (d[5] >> 3) & 0x1f;
  BitReader br(d, size);
  br.skip(16);
  if (bsid <= 10) {
    out->eac3 = false;
    out->crc1 = int(br.u(16));
    out->fscod = int(br.u(2));
    out->frmsizecod = int(br.u(6));
    out->bsid = int(br.u(5));
    out->bsmod = int(br.u(3));
    out->acmod = int(br.u(3));
    if (out->fscod == 3 || out->frmsizecod >= 38) return false;
    int shift = bsid == 9 ? 1 : (bsid == 10 ? 2 : 0);
    out->sampleRate = kAc3SampleRates[out->fscod] >> shift;
    out->frameSizeWords = kAc3FrameWords[out->fscod][out->frmsizecod];
    out->frameSizeBytes = out->frameSizeWords * 2;
    out->bitrateKbps = kAc3Bitrates[out->frmsizecod >> 1] >> shift;
    out->numblkscod = 3;
    if ((out->acmod & 1) && out->acmod != 1) out->cmixlev = int(br.u(2));
    if (out->acmod & 4) out->surmixlev = int(br.u(2));
    if (out->acmod == 2) out->dsurmod = int(br.u(2));
    out->lfeon = br.flag();
    out->dialnorm = int(br.u(5));
    if (br.overrun()) return false;
    out->valid = true;  // mandatory part complete; the remaining BSI fields are best effort
    out->compre = br.flag();
    if (out->compre) out->compr = int(br.u(8));
    out->langcode = br.flag();
    if (out->langcode) out->langcod = int(br.u(8));
    out->audprodie = br.flag();
    if (out->audprodie) {
      out->mixlevel = int(br.u(5));
      out->roomtyp = int(br.u(2));
    }
    if (out->acmod == 0) {
      out->dialnorm2 = int(br.u(5));
      out->compr2e = br.flag();
      if (out->compr2e) out->compr2 = int(br.u(8));
      out->langcod2e = br.flag();
      if (out->langcod2e) out->langcod2 = int(br.u(8));
      out->audprodi2e = br.flag();
      if (out->audprodi2e) {
        out->mixlevel2 = int(br.u(5));
        out->roomtyp2 = int(br.u(2));
      }
    }
    out->copyrightb = br.flag();
    out->origbs = br.flag();
    out->timecod1e = br.flag();
    if (out->timecod1e) out->timecod1 = int(br.u(14));
    out->timecod2e = br.flag();
    if (out->timecod2e) out->timecod2 = int(br.u(14));
    out->addbsie = br.flag();
    if (out->addbsie) out->addbsil = int(br.u(6));
    return true;
  }
  if (bsid >= 11 && bsid <= 16) {
    out->eac3 = true;
    out->strmtyp = int(br.u(2));
    out->substreamid = int(br.u(3));
    out->frmsiz = int(br.u(11));
    out->fscod = int(br.u(2));
    if (out->fscod == 3) {
      out->fscod2 = int(br.u(2));
      out->numblkscod = 3;
      if (out->fscod2 == 3) return false;
      out->sampleRate = kEac3SampleRates2[out->fscod2];
    } else {
      out->numblkscod = int(br.u(2));
      out->sampleRate = kAc3SampleRates[out->fscod];
    }
    out->acmod = int(br.u(3));
    out->lfeon = br.flag();
    out->bsid = int(br.u(5));
    out->dialnorm = int(br.u(5));
    if (br.overrun()) return false;
    out->frameSizeWords = out->frmsiz + 1;
    out->frameSizeBytes = out->frameSizeWords * 2;
    int samples = out->numBlocks() * 256;
    out->bitrateKbps = int(std::lround(double(out->frameSizeBytes) * 8.0 * out->sampleRate / double(samples) / 1000.0));
    out->valid = true;
    out->compre = br.flag();
    if (out->compre) out->compr = int(br.u(8));
    if (out->acmod == 0) {
      out->dialnorm2 = int(br.u(5));
      out->compr2e = br.flag();
      if (out->compr2e) out->compr2 = int(br.u(8));
    }
    if (out->strmtyp == 1) {
      out->chanmape = br.flag();
      if (out->chanmape) out->chanmap = int(br.u(16));
    }
    out->mixmdate = br.flag();
    if (out->mixmdate) {
      if (out->acmod > 2) out->dmixmod = int(br.u(2));
      if ((out->acmod & 1) && out->acmod > 2) {
        out->ltrtcmixlev = int(br.u(3));
        out->lorocmixlev = int(br.u(3));
      }
      if (out->acmod & 4) {
        out->ltrtsurmixlev = int(br.u(3));
        out->lorosurmixlev = int(br.u(3));
      }
      if (out->lfeon) {
        out->lfemixlevcode = br.flag();
        if (out->lfemixlevcode) out->lfemixlevcod = int(br.u(5));
      }
      if (out->strmtyp == 0) {
        out->pgmscle = br.flag();
        if (out->pgmscle) out->pgmscl = int(br.u(6));
        if (out->acmod == 0) {
          if (br.flag()) br.skip(6);  // pgmscl2e / pgmscl2
        }
        out->extpgmscle = br.flag();
        if (out->extpgmscle) out->extpgmscl = int(br.u(6));
        out->mixdef = int(br.u(2));
        if (out->mixdef == 1) br.skip(5);
        else if (out->mixdef == 2) br.skip(12);
        else if (out->mixdef == 3) {
          int mixdeflen = int(br.u(5));
          br.skip(size_t(mixdeflen + 2) * 8);
        }
        if (out->acmod < 2) {
          out->paninfoe = br.flag();
          if (out->paninfoe) br.skip(14);  // panmean, paninfo
          if (out->acmod == 0) {
            if (br.flag()) br.skip(14);  // paninfo2e / panmean2, paninfo2
          }
        }
        if (br.flag()) {  // frmmixcfginfoe
          if (out->numblkscod == 0) {
            br.skip(5);
          } else {
            int blocks = out->numBlocks();
            for (int b = 0; b < blocks; ++b) {
              if (br.flag()) br.skip(5);
            }
          }
        }
      }
    }
    out->infomdse = br.flag();
    if (out->infomdse) {
      out->bsmod = int(br.u(3));
      out->copyrightb = br.flag();
      out->origbs = br.flag();
      if (out->acmod == 2) {
        out->dsurmod = int(br.u(2));
        out->dheadphonmod = int(br.u(2));
      }
      if (out->acmod >= 6) out->dsurexmod = int(br.u(2));
      out->audprodie = br.flag();
      if (out->audprodie) {
        out->mixlevel = int(br.u(5));
        out->roomtyp = int(br.u(2));
        out->adconvtyp = br.flag();
      }
      if (out->acmod == 0) {
        out->audprodi2e = br.flag();
        if (out->audprodi2e) {
          out->mixlevel2 = int(br.u(5));
          out->roomtyp2 = int(br.u(2));
          br.skip(1);  // adconvtyp2
        }
      }
      if (out->fscod < 3) out->sourcefscod = br.flag();
    }
    if (out->strmtyp == 0 && out->numblkscod != 3) out->convsync = br.flag();
    if (out->strmtyp == 2) {
      out->blkid = out->numblkscod == 3 ? true : br.flag();
      if (out->blkid) out->frmsizecodEac3 = int(br.u(6));
    }
    out->addbsie = br.flag();
    if (out->addbsie) out->addbsil = int(br.u(6));
    return true;
  }
  return false;  // bsid 17..31 reserved
}

// ---------------------------------------------------------------- MPEG audio

const char* MpegAudioHeader::modeName() const {
  switch (mode) {
    case 0: return "stereo";
    case 1: return "joint stereo";
    case 2: return "dual channel";
    case 3: return "mono";
    default: return "?";
  }
}

const char* MpegAudioHeader::emphasisName() const {
  switch (emphasis) {
    case 0: return "none";
    case 1: return "50/15 us";
    case 2: return "reserved";
    case 3: return "CCITT J.17";
    default: return "?";
  }
}

const char* MpegAudioHeader::versionName() const {
  switch (version) {
    case 1: return "MPEG-1";
    case 2: return "MPEG-2";
    case 25: return "MPEG-2.5";
    default: return "?";
  }
}

int MpegAudioHeader::samplesPerFrame() const {
  if (layer == 1) return 384;
  if (layer == 2) return 1152;
  if (layer == 3) return version == 1 ? 1152 : 576;
  return 0;
}

std::string MpegAudioHeader::modeExtensionString() const {
  if (mode != 1) return "";
  if (layer == 3) {
    return strf("intensity stereo %s, MS stereo %s", (modeExtension & 1) ? "on" : "off", (modeExtension & 2) ? "on" : "off");
  }
  static const char* kBands[4] = {"subbands 4-31", "subbands 8-31", "subbands 12-31", "subbands 16-31"};
  return kBands[modeExtension & 3];
}

Json MpegAudioHeader::toJson() const {
  Json j = Json::object();
  j.set("syncword", "0x7FF");
  j.set("version", versionName());
  j.set("layer", layer);
  j.set("protection_bit", protectionBit);
  j.set("bitrate_index", bitrateIndex);
  j.set("bitrate_kbps", bitrateKbps == 0 ? Json("free format") : Json(bitrateKbps));
  j.set("sampling_frequency_index", samplingFrequencyIndex);
  j.set("sample_rate", sampleRate);
  j.set("padding_bit", padding);
  j.set("private_bit", privateBit);
  j.set("mode", strf("%d (%s)", mode, modeName()));
  j.set("mode_extension", mode == 1 ? Json(strf("%d (%s)", modeExtension, modeExtensionString().c_str())) : Json(modeExtension));
  j.set("copyright", copyright);
  j.set("original_home", original);
  j.set("emphasis", strf("%d (%s)", emphasis, emphasisName()));
  j.set("frame_length", frameLength);
  j.set("samples_per_frame", samplesPerFrame());
  if (crc >= 0) j.set("crc_check", crc);
  return j;
}

bool parseMpegAudioHeader(const uint8_t* d, size_t size, MpegAudioHeader* out) {
  if (!out) return false;
  *out = MpegAudioHeader();
  if (!d || size < 4) return false;
  BitReader br(d, size);
  if (br.u(11) != 0x7FF) return false;
  int versionBits = int(br.u(2));
  int layerBits = int(br.u(2));
  out->protectionBit = br.flag();
  out->bitrateIndex = int(br.u(4));
  out->samplingFrequencyIndex = int(br.u(2));
  out->padding = br.flag();
  out->privateBit = br.flag();
  out->mode = int(br.u(2));
  out->modeExtension = int(br.u(2));
  out->copyright = br.flag();
  out->original = br.flag();
  out->emphasis = int(br.u(2));
  if (versionBits == 1 || layerBits == 0 || out->bitrateIndex == 15 || out->samplingFrequencyIndex == 3) return false;
  out->version = versionBits == 3 ? 1 : (versionBits == 2 ? 2 : 25);
  out->layer = 4 - layerBits;
  static const int kBrV1[3][16] = {
      {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0},
      {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0},
      {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0}};
  static const int kBrV2[3][16] = {
      {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0},
      {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0},
      {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0}};
  static const int kSr[3][3] = {{44100, 48000, 32000}, {22050, 24000, 16000}, {11025, 12000, 8000}};
  out->bitrateKbps = (out->version == 1 ? kBrV1 : kBrV2)[out->layer - 1][out->bitrateIndex];
  int srRow = out->version == 1 ? 0 : (out->version == 2 ? 1 : 2);
  out->sampleRate = kSr[srRow][out->samplingFrequencyIndex];
  if (out->bitrateKbps > 0) {
    int br1000 = out->bitrateKbps * 1000;
    if (out->layer == 1) out->frameLength = (12 * br1000 / out->sampleRate + (out->padding ? 1 : 0)) * 4;
    else if (out->layer == 2) out->frameLength = 144 * br1000 / out->sampleRate + (out->padding ? 1 : 0);
    else out->frameLength = (out->version == 1 ? 144 : 72) * br1000 / out->sampleRate + (out->padding ? 1 : 0);
  } else {
    out->frameLength = 0;  // free format: not supported for framing
  }
  if (!out->protectionBit && size >= 6) out->crc = rd16(d + 4);
  out->valid = true;
  return true;
}

// ---------------------------------------------------------------- stats

Json AudioEsStats::toJson() const {
  Json j = Json::object();
  j.set("frames", Json(double(frames)));
  j.set("bytes", Json(double(bytes)));
  j.set("bitrate_avg_kbps", bitrateAvgKbps);
  j.set("bitrate_min_kbps", bitrateMinKbps);
  j.set("bitrate_max_kbps", bitrateMaxKbps);
  j.set("cbr", cbr);
  j.set("sample_rate", sampleRate);
  j.set("channels", channels);
  j.set("sample_rate_changes", sampleRateChanges);
  j.set("channel_changes", channelChanges);
  j.set("sync_losses", syncLosses);
  j.set("duration_sec", durationSec);
  j.set("samples", Json(double(samples)));
  return j;
}

// ---------------------------------------------------------------- analyzer

AudioEsAnalyzer::AudioEsAnalyzer(CodecId codec) : codec_(codec), requested_(codec) {
  switch (codec) {
    case CodecId::AAC: format_ = StreamFormat::Adts; break;
    case CodecId::AAC_LATM: format_ = StreamFormat::Loas; break;
    case CodecId::AC3: case CodecId::EAC3: format_ = StreamFormat::Ac3Sync; break;
    case CodecId::MP2: case CodecId::MP3: format_ = StreamFormat::MpegAudioSync; break;
    default: codec_ = CodecId::Unknown; format_ = StreamFormat::Unknown; break;
  }
}

void AudioEsAnalyzer::setCodec(CodecId codec) {
  *this = AudioEsAnalyzer(codec);
}

void AudioEsAnalyzer::reset() { *this = AudioEsAnalyzer(requested_); }

void AudioEsAnalyzer::feed(const uint8_t* data, size_t size, int64_t pts) {
  if (!data || size == 0) return;
  if (pts != INT64_MIN) {
    PtsTag t;
    t.offset = bytesFed_;
    t.pts = pts;
    ptsTags_.push_back(t);
  }
  buffer_.insert(buffer_.end(), data, data + size);
  bytesFed_ += int64_t(size);
  process(false);
}

void AudioEsAnalyzer::flush() {
  process(true);
  bufferOffset_ += int64_t(buffer_.size());
  buffer_.clear();
  ptsTags_.clear();
}

bool AudioEsAnalyzer::detect() {
  if (codec_ != CodecId::Unknown) return true;
  StreamFormat fmt = StreamFormat::Unknown;
  CodecId id = detectAudioCodec(buffer_.data(), buffer_.size(), &fmt);
  if (id == CodecId::Unknown) {
    if (buffer_.size() > 32768) {
      // give up on the oldest half of the buffer
      size_t drop = buffer_.size() / 2;
      buffer_.erase(buffer_.begin(), buffer_.begin() + long(drop));
      bufferOffset_ += int64_t(drop);
      ++parseErrors_;
    }
    return false;
  }
  codec_ = id;
  format_ = fmt;
  return true;
}

bool AudioEsAnalyzer::syncAt(const uint8_t* p, size_t avail) const {
  if (avail < 2) return false;
  switch (format_) {
    case StreamFormat::Adts: return p[0] == 0xFF && (p[1] & 0xF6) == 0xF0;
    case StreamFormat::Loas: return p[0] == 0x56 && (p[1] & 0xE0) == 0xE0;
    case StreamFormat::Ac3Sync: return p[0] == 0x0B && p[1] == 0x77;
    case StreamFormat::MpegAudioSync: return p[0] == 0xFF && (p[1] & 0xE0) == 0xE0 && (p[1] & 0x06) != 0 && (p[1] & 0x18) != 0x08;
    default: return false;
  }
}

int AudioEsAnalyzer::frameLengthAt(const uint8_t* p, size_t avail, bool flushing) {
  (void)flushing;
  switch (format_) {
    case StreamFormat::Adts: {
      if (avail < 7) return -1;
      AdtsHeader h;
      if (!parseAdtsHeader(p, avail, &h)) return 0;
      return h.frameLength;
    }
    case StreamFormat::Loas: {
      if (avail < 3) return -1;
      if (!(p[0] == 0x56 && (p[1] & 0xE0) == 0xE0)) return 0;
      int len = ((p[1] & 0x1f) << 8) | p[2];
      return len > 0 ? len + 3 : 0;
    }
    case StreamFormat::Ac3Sync: {
      if (avail < 6) return -1;
      return ac3FrameSizeBytes(p, avail, nullptr);
    }
    case StreamFormat::MpegAudioSync: {
      if (avail < 4) return -1;
      MpegAudioHeader h;
      if (!parseMpegAudioHeader(p, avail, &h)) return 0;
      return h.frameLength;  // 0 for free format -> treated as invalid
    }
    default: return 0;
  }
}

void AudioEsAnalyzer::process(bool flushing) {
  if (!detect()) {
    if (flushing && !buffer_.empty()) ++parseErrors_;
    return;
  }
  for (;;) {
    size_t avail = buffer_.size();
    if (avail == 0) return;
    const uint8_t* p = buffer_.data();
    bool inSync = syncAt(p, avail);
    int len = inSync ? frameLengthAt(p, avail, flushing) : 0;
    if (len == -1) {
      if (!flushing) return;
      len = 0;  // truncated header at end of stream
    }
    bool verified = false;
    if (len > 0) {
      if (size_t(len) + 2 <= avail) {
        verified = syncAt(p + len, avail - size_t(len));
        if (!verified) len = 0;  // false sync (random bytes matched the sync pattern)
      } else if (size_t(len) <= avail) {
        if (!flushing) return;  // wait for the following sync word to confirm
        verified = true;
      } else {
        if (!flushing) return;  // frame incomplete
        ++parseErrors_;         // truncated final frame
        bufferOffset_ += int64_t(avail);
        buffer_.clear();
        return;
      }
    }
    if (len <= 0) {
      // lose sync: scan forward for the next sync pattern
      if (!resyncPending_) {
        ++syncLosses_;
        ++parseErrors_;
        resyncPending_ = true;
      }
      size_t next = 1;
      while (next + 1 < avail && !syncAt(p + next, avail - next)) ++next;
      if (next + 1 >= avail) {
        // no sync candidate: keep the last byte (a sync word may straddle the chunk boundary)
        size_t keep = avail >= 1 ? 1 : 0;
        size_t drop = avail - keep;
        if (flushing) drop = avail;
        buffer_.erase(buffer_.begin(), buffer_.begin() + long(drop));
        bufferOffset_ += int64_t(drop);
        if (!flushing) return;
        continue;
      }
      buffer_.erase(buffer_.begin(), buffer_.begin() + long(next));
      bufferOffset_ += int64_t(next);
      continue;
    }
    emitFrame(p, size_t(len), bufferOffset_, resyncPending_);
    resyncPending_ = false;
    buffer_.erase(buffer_.begin(), buffer_.begin() + len);
    bufferOffset_ += len;
  }
}

int64_t AudioEsAnalyzer::takePts(int64_t frameOffset) {
  // the most recent tag at or before the frame start that was not consumed yet
  int64_t pts = INT64_MIN;
  size_t idx = 0;
  bool found = false;
  for (size_t i = 0; i < ptsTags_.size(); ++i) {
    if (ptsTags_[i].offset <= frameOffset) {
      idx = i;
      found = true;
    } else {
      break;
    }
  }
  if (found) {
    pts = ptsTags_[idx].pts;
    ptsTags_.erase(ptsTags_.begin(), ptsTags_.begin() + long(idx) + 1);
  }
  return pts;
}

namespace {

void scanEncoderSignature(const uint8_t* p, size_t len, EncoderInfo* info) {
  // every printable run (>= 6 chars) in the payload is checked for known encoder names
  static const char* kKeys[] = {"Lavc", "Nero", "FAAC", "fdk", "FhG", "LAME", "Dolby", "x26", "libav", "Fraunhofer"};
  size_t runStart = 0, runLen = 0;
  for (size_t i = 0; i <= len; ++i) {
    bool printable = i < len && p[i] >= 0x20 && p[i] < 0x7f;
    if (printable) {
      if (runLen == 0) runStart = i;
      ++runLen;
      continue;
    }
    if (runLen >= 6) {
      std::string text(reinterpret_cast<const char*>(p + runStart), runLen);
      EncoderInfo e = parseEncoderInfoText(text);
      bool known = !e.name.empty();
      for (const char* k : kKeys)
        if (text.find(k) != std::string::npos) known = true;
      if (known) {
        *info = e;
        return;
      }
    }
    runLen = 0;
  }
}

}  // namespace

void AudioEsAnalyzer::emitFrame(const uint8_t* p, size_t len, int64_t offset, bool afterResync) {
  AudioFrameInfo f;
  f.offset = offset;
  f.size = uint32_t(len);
  f.pts = takePts(offset);
  f.syncError = afterResync;
  bool headerOk = true;
  switch (format_) {
    case StreamFormat::Adts: {
      AdtsHeader h;
      headerOk = parseAdtsHeader(p, len, &h);
      if (headerOk) {
        if (!firstAdts_.valid) {
          firstAdts_ = h;
          if (len > size_t(h.headerSize())) scanEncoderSignature(p + h.headerSize(), len - size_t(h.headerSize()), &encoderInfo_);
        }
        lastAdts_ = h;
        f.samples = h.samplesPerFrame();
        f.sampleRate = h.sampleRate;
        f.channels = h.channels();
      }
      break;
    }
    case StreamFormat::Loas: {
      LoasLatmInfo h;
      headerOk = parseLoasHeaderWithContext(p, len, &h, lastLatm_.valid ? &lastLatm_ : nullptr);
      if (headerOk) {
        if (h.streamMuxConfigPresent) latmAsc_ = h.asc;
        if (!firstLatm_.valid) firstLatm_ = h;
        lastLatm_ = h;
        if (h.frameLengthType < 0 && latmAsc_.valid) {
          h.sampleRate = latmAsc_.sampleRate;
          h.channelConfiguration = latmAsc_.channelConfiguration;
          h.audioObjectType = latmAsc_.audioObjectType;
        }
        int subFrames = h.numSubFrames + 1;
        f.samples = (latmAsc_.valid ? latmAsc_.samplesPerFrame() : 1024) * subFrames;
        f.sampleRate = h.sampleRate;
        f.channels = h.channels();
        if (h.useSameStreamMux && !latmAsc_.valid) ++parseErrors_;  // config unknown (stream joined mid-way)
      }
      break;
    }
    case StreamFormat::Ac3Sync: {
      Ac3Header h;
      headerOk = parseAc3Header(p, len, &h);
      if (headerOk) {
        if (!firstAc3_.valid) {
          firstAc3_ = h;
          if (h.eac3 && codec_ == CodecId::AC3) codec_ = CodecId::EAC3;
          if (!h.eac3 && codec_ == CodecId::EAC3) codec_ = CodecId::AC3;
        }
        lastAc3_ = h;
        f.samples = h.samplesPerFrame();
        f.sampleRate = h.sampleRate;
        f.channels = h.channels();
        f.bitrateKbps = h.bitrateKbps;
      }
      break;
    }
    case StreamFormat::MpegAudioSync: {
      MpegAudioHeader h;
      headerOk = parseMpegAudioHeader(p, len, &h);
      if (headerOk) {
        if (!firstMpa_.valid) {
          firstMpa_ = h;
          if (h.layer == 3 && codec_ == CodecId::MP2) codec_ = CodecId::MP3;
          if (h.layer != 3 && codec_ == CodecId::MP3) codec_ = CodecId::MP2;
        }
        lastMpa_ = h;
        f.samples = h.samplesPerFrame();
        f.sampleRate = h.sampleRate;
        f.channels = h.channels();
        f.bitrateKbps = h.bitrateKbps;
      }
      break;
    }
    default:
      headerOk = false;
      break;
  }
  if (!headerOk) {
    ++parseErrors_;
    return;
  }
  double frameKbps = 0.0;
  if (f.samples > 0 && f.sampleRate > 0) {
    frameKbps = double(len) * 8.0 * double(f.sampleRate) / double(f.samples) / 1000.0;
    durationSec_ += double(f.samples) / double(f.sampleRate);
    samples_ += f.samples;
  }
  if (f.bitrateKbps == 0) f.bitrateKbps = int(std::lround(frameKbps));
  if (frames_.empty()) {
    kbpsMin_ = kbpsMax_ = frameKbps;
    firstSize_ = f.size;
  } else {
    kbpsMin_ = std::min(kbpsMin_, frameKbps);
    kbpsMax_ = std::max(kbpsMax_, frameKbps);
    // MPEG audio padding toggles the size by one byte for CBR at 44.1 kHz: tolerate 1 byte
    uint32_t a = f.size, b = firstSize_;
    uint32_t diff = a > b ? a - b : b - a;
    if (diff > (format_ == StreamFormat::MpegAudioSync ? 1u : 0u)) sizesEqual_ = false;
  }
  if (lastSampleRate_ && f.sampleRate != lastSampleRate_) ++sampleRateChanges_;
  if (lastChannels_ && f.channels != lastChannels_) ++channelChanges_;
  lastSampleRate_ = f.sampleRate;
  lastChannels_ = f.channels;
  frameBytes_ += int64_t(len);
  frames_.push_back(f);
}

AudioEsStats AudioEsAnalyzer::stats() const {
  AudioEsStats s;
  s.frames = int64_t(frames_.size());
  s.bytes = frameBytes_;
  s.durationSec = durationSec_;
  s.samples = samples_;
  s.bitrateAvgKbps = durationSec_ > 0 ? double(frameBytes_) * 8.0 / durationSec_ / 1000.0 : 0.0;
  s.bitrateMinKbps = kbpsMin_;
  s.bitrateMaxKbps = kbpsMax_;
  s.cbr = !frames_.empty() && sizesEqual_;
  s.sampleRate = lastSampleRate_;
  s.channels = lastChannels_;
  s.sampleRateChanges = sampleRateChanges_;
  s.channelChanges = channelChanges_;
  s.syncLosses = syncLosses_;
  return s;
}

Json AudioEsAnalyzer::headerJson() const {
  Json j = Json::object();
  j.set("codec", codecIdName(codec_));
  j.set("codec_long", codecIdLongName(codec_));
  j.set("format", streamFormatName(format_));
  switch (format_) {
    case StreamFormat::Adts:
      if (firstAdts_.valid) j.set("first_header", firstAdts_.toJson());
      if (lastAdts_.valid) j.set("last_header", lastAdts_.toJson());
      break;
    case StreamFormat::Loas:
      if (firstLatm_.valid) j.set("first_header", firstLatm_.toJson());
      if (lastLatm_.valid) j.set("last_header", lastLatm_.toJson());
      if (latmAsc_.valid) j.set("audio_specific_config", latmAsc_.toJson());
      break;
    case StreamFormat::Ac3Sync:
      if (firstAc3_.valid) j.set("first_header", firstAc3_.toJson());
      if (lastAc3_.valid) j.set("last_header", lastAc3_.toJson());
      break;
    case StreamFormat::MpegAudioSync:
      if (firstMpa_.valid) j.set("first_header", firstMpa_.toJson());
      if (lastMpa_.valid) j.set("last_header", lastMpa_.toJson());
      break;
    default: break;
  }
  if (encoderInfo_.present) j.set("encoder", encoderInfo_.toJson());
  j.set("stats", stats().toJson());
  return j;
}

NameValueList AudioEsAnalyzer::encoderParameters() const {
  NameValueList out;
  AudioEsStats st = stats();
  addParam(out, "Codec", codecIdLongName(codec_));
  std::string rate = st.cbr ? strf("%.0f kbit/s (CBR)", st.bitrateAvgKbps)
                            : strf("%.1f kbit/s avg, %.0f..%.0f (VBR)", st.bitrateAvgKbps, st.bitrateMinKbps, st.bitrateMaxKbps);
  switch (format_) {
    case StreamFormat::Adts: {
      const AdtsHeader& h = lastAdts_;
      if (!h.valid) break;
      addParam(out, "MPEG version", h.mpegVersion == 2 ? "MPEG-2 (ID=1)" : "MPEG-4 (ID=0)");
      addParam(out, "Profile", h.profileName());
      addParam(out, "Sample rate", strf("%d Hz (index %d)", h.sampleRate, h.samplingFrequencyIndex));
      addParam(out, "Channels", strf("%d (%s, channel_configuration %d)", h.channels(), h.channelsString().c_str(), h.channelConfiguration));
      addParam(out, "Bit rate", rate);
      addParam(out, "Buffer fullness", h.isVbr() ? "0x7FF (VBR)" : strf("%d", h.bufferFullness));
      addParam(out, "Frame length", strf("%d samples, %d raw data block(s)", h.samplesPerFrame(), h.numberOfRawDataBlocks + 1));
      addParam(out, "Protection", h.protectionAbsent ? "none (protection_absent)" : "CRC");
      addParam(out, "Original / Home", strf("%s / %s", h.original ? "yes" : "no", h.home ? "yes" : "no"));
      break;
    }
    case StreamFormat::Loas: {
      const LoasLatmInfo& h = lastLatm_;
      if (!h.valid) break;
      const AudioSpecificConfig& a = latmAsc_;
      addParam(out, "Audio object type", strf("%d (%s)", a.audioObjectType, aacAudioObjectTypeName(a.audioObjectType)));
      if (a.sbrPresent) addParam(out, "SBR / PS", strf("%s / %s", a.sbrPresent ? "yes" : "no", a.psPresent ? "yes" : "no"));
      addParam(out, "Sample rate", strf("%d Hz", a.sampleRate));
      if (a.extensionSampleRate) addParam(out, "Extension sample rate", strf("%d Hz", a.extensionSampleRate));
      addParam(out, "Channels", strf("%d (%s)", a.channels(), aacChannelConfigurationName(a.channelConfiguration)));
      addParam(out, "Bit rate", rate);
      addParam(out, "audioMuxVersion", strf("%d", h.audioMuxVersion));
      addParam(out, "frameLengthType", strf("%d", h.frameLengthType));
      addParam(out, "Subframes per AudioMuxElement", strf("%d", h.numSubFrames + 1));
      addParam(out, "Frame length", strf("%d samples", a.samplesPerFrame()));
      break;
    }
    case StreamFormat::Ac3Sync: {
      const Ac3Header& h = lastAc3_;
      if (!h.valid) break;
      addParam(out, "Bitstream id (bsid)", strf("%d", h.bsid));
      if (h.eac3) {
        addParam(out, "Stream type", strf("%d (%s), substream %d", h.strmtyp, h.strmtypName(), h.substreamid));
        addParam(out, "Blocks per frame", strf("%d (numblkscod %d)", h.numBlocks(), h.numblkscod));
      } else {
        addParam(out, "Bitstream mode", strf("%d (%s)", h.bsmod, h.bsmodName()));
      }
      addParam(out, "Sample rate", strf("%d Hz (fscod %d)", h.sampleRate, h.fscod));
      addParam(out, "Channels", strf("%s (acmod %d, %s)%s", h.channelsString().c_str(), h.acmod, h.acmodName(), h.lfeon ? ", LFE" : ""));
      addParam(out, "Bit rate", rate);
      addParam(out, "Frame size", strf("%d bytes (%d words), %d samples", h.frameSizeBytes, h.frameSizeWords, h.samplesPerFrame()));
      addParam(out, "Dialogue normalisation", strf("-%d dB", h.dialnorm == 0 ? 31 : h.dialnorm));
      addParam(out, "Compression (compr)", h.compre ? strf("present (0x%02X)", h.compr) : "absent");
      if (h.cmixlev >= 0) {
        static const char* kC[4] = {"-3.0 dB", "-4.5 dB", "-6.0 dB", "reserved"};
        addParam(out, "Centre mix level", kC[h.cmixlev & 3]);
      }
      if (h.surmixlev >= 0) {
        static const char* kS[4] = {"-3 dB", "-6 dB", "0 (muted)", "reserved"};
        addParam(out, "Surround mix level", kS[h.surmixlev & 3]);
      }
      if (h.dsurmod >= 0) addParam(out, "Dolby Surround mode", h.dsurmodName());
      if (h.eac3 && h.chanmape) addParam(out, "Channel map", strf("0x%04X", h.chanmap));
      if (h.eac3) addParam(out, "Mixing / info metadata", strf("%s / %s", h.mixmdate ? "yes" : "no", h.infomdse ? "yes" : "no"));
      if (!h.eac3 || h.infomdse) addParam(out, "Copyright / Original", strf("%s / %s", h.copyrightb ? "yes" : "no", h.origbs ? "yes" : "no"));
      if (h.audprodie) addParam(out, "Audio production info", strf("mix level %d dB, room type %d", 80 + h.mixlevel, h.roomtyp));
      if (!h.eac3 && (h.timecod1e || h.timecod2e)) addParam(out, "Time code", "present");
      break;
    }
    case StreamFormat::MpegAudioSync: {
      const MpegAudioHeader& h = lastMpa_;
      if (!h.valid) break;
      static const char* kLayer[4] = {"?", "I", "II", "III"};
      addParam(out, "Version / Layer", strf("%s Layer %s", h.versionName(), kLayer[h.layer & 3]));
      addParam(out, "Sample rate", strf("%d Hz", h.sampleRate));
      addParam(out, "Channels", strf("%d (%s)", h.channels(), h.modeName()));
      if (h.mode == 1) addParam(out, "Mode extension", h.modeExtensionString());
      addParam(out, "Bit rate", h.bitrateKbps == 0 ? std::string("free format") : rate);
      addParam(out, "Frame length", strf("%d bytes, %d samples", h.frameLength, h.samplesPerFrame()));
      addParam(out, "Protection", h.protectionBit ? "none" : "CRC");
      addParam(out, "Emphasis", h.emphasisName());
      addParam(out, "Copyright / Original", strf("%s / %s", h.copyright ? "yes" : "no", h.original ? "yes" : "no"));
      break;
    }
    default: break;
  }
  if (encoderInfo_.present && !encoderInfo_.text.empty()) addParam(out, "Encoder", encoderInfo_.text);
  addParam(out, "Frames", strf("%lld", static_cast<long long>(st.frames)));
  addParam(out, "Duration", formatHms(st.durationSec));
  if (st.syncLosses) addParam(out, "Sync losses", strf("%d", st.syncLosses));
  return out;
}

Json AudioEsAnalyzer::summary() const {
  Json j = Json::object();
  j.set("codec", codecIdName(codec_));
  j.set("format", streamFormatName(format_));
  j.set("stats", stats().toJson());
  j.set("header", headerJson());
  Json params = Json::object();
  for (const auto& kv : encoderParameters()) params.set(kv.first, kv.second);
  j.set("parameters", params);
  j.set("parse_errors", Json(double(parseErrors_)));
  j.set("bytes_fed", Json(double(bytesFed_)));
  return j;
}

}  // namespace codec
}  // namespace mats
