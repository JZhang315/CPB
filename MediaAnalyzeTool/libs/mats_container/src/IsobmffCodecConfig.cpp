// Decoders for codec configuration records found in ISOBMFF sample entries and Matroska CodecPrivate.
#include <algorithm>

#include "mats/container/Isobmff.h"
#include "mats/core/BitReader.h"
#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats::container {

namespace {
Json err(const char* what) {
  Json j = Json::object();
  j["error"] = what;
  return j;
}
Json nalArray(const uint8_t* d, size_t n, size_t& pos, uint32_t count, size_t maxHex) {
  Json arr = Json::array();
  for (uint32_t i = 0; i < count; ++i) {
    if (pos + 2 > n) break;
    uint32_t len = rd16(d + pos);
    pos += 2;
    if (pos + len > n) {
      Json e = Json::object();
      e["length"] = len;
      e["error"] = "truncated";
      arr.push_back(e);
      pos = n;
      break;
    }
    Json e = Json::object();
    e["length"] = len;
    if (len > 0) e["nalType"] = int(d[pos] & 0x1F);
    e["hex"] = hexPreview(d + pos, len, maxHex);
    arr.push_back(e);
    pos += len;
  }
  return arr;
}
}  // namespace

std::string h264ProfileName(int p, int cf) {
  switch (p) {
    case 66: return (cf & 0x40) ? "Constrained Baseline" : "Baseline";
    case 77: return "Main";
    case 88: return "Extended";
    case 100: return (cf & 0x0C) == 0x0C ? "Constrained High" : "High";
    case 110: return (cf & 0x10) ? "High 10 Intra" : "High 10";
    case 122: return (cf & 0x10) ? "High 4:2:2 Intra" : "High 4:2:2";
    case 244: return (cf & 0x10) ? "High 4:4:4 Intra" : "High 4:4:4 Predictive";
    case 44: return "CAVLC 4:4:4 Intra";
    case 83: return "Scalable Baseline";
    case 86: return "Scalable High";
    case 118: return "Multiview High";
    case 128: return "Stereo High";
    case 138: return "Multiview Depth High";
    default: return strf("profile_idc %d", p);
  }
}

std::string hevcProfileName(int p) {
  switch (p) {
    case 1: return "Main";
    case 2: return "Main 10";
    case 3: return "Main Still Picture";
    case 4: return "Format Range Extensions";
    case 5: return "High Throughput";
    case 6: return "Multiview Main";
    case 7: return "Scalable Main";
    case 8: return "3D Main";
    case 9: return "Screen Content Coding";
    case 10: return "Scalable Format Range Extensions";
    case 11: return "High Throughput Screen Content Coding";
    default: return strf("profile_idc %d", p);
  }
}

std::string av1ProfileName(int p) {
  switch (p) {
    case 0: return "Main";
    case 1: return "High";
    case 2: return "Professional";
    default: return strf("profile %d", p);
  }
}

std::string aacObjectTypeName(int aot) {
  switch (aot) {
    case 1: return "AAC Main";
    case 2: return "AAC LC";
    case 3: return "AAC SSR";
    case 4: return "AAC LTP";
    case 5: return "SBR (HE-AAC)";
    case 6: return "AAC Scalable";
    case 7: return "TwinVQ";
    case 8: return "CELP";
    case 9: return "HVXC";
    case 17: return "ER AAC LC";
    case 19: return "ER AAC LTP";
    case 20: return "ER AAC Scalable";
    case 22: return "ER BSAC";
    case 23: return "ER AAC LD";
    case 29: return "PS (HE-AAC v2)";
    case 39: return "ER AAC ELD";
    case 42: return "USAC (xHE-AAC)";
    default: return strf("AOT %d", aot);
  }
}

Json decodeAvcC(const uint8_t* d, size_t n) {
  if (!d || n < 7) return err("avcC too short");
  Json j = Json::object();
  j["configurationVersion"] = int(d[0]);
  j["AVCProfileIndication"] = int(d[1]);
  j["profile_compatibility"] = int(d[2]);
  j["AVCLevelIndication"] = int(d[3]);
  j["profileName"] = h264ProfileName(d[1], d[2]);
  j["level"] = strf("%d.%d", d[3] / 10, d[3] % 10);
  j["lengthSizeMinusOne"] = int(d[4] & 3);
  uint32_t numSps = d[5] & 0x1F;
  j["numOfSequenceParameterSets"] = int(numSps);
  size_t pos = 6;
  j["sequenceParameterSets"] = nalArray(d, n, pos, numSps, 48);
  if (pos < n) {
    uint32_t numPps = d[pos++];
    j["numOfPictureParameterSets"] = int(numPps);
    j["pictureParameterSets"] = nalArray(d, n, pos, numPps, 32);
  } else {
    j["numOfPictureParameterSets"] = 0;
  }
  for (const char* key : {"sequenceParameterSets", "pictureParameterSets"}) {
    const Json* arr = j.find(key);
    if (arr && arr->isArray())
      for (const Json& e : arr->asArray())
        if (e.contains("error")) j["error"] = std::string(key) + ": parameter set truncated";
  }
  if (j["sequenceParameterSets"].size() < numSps && !j.contains("error")) j["error"] = "sequenceParameterSets: record truncated";
  int p = d[1];
  if ((p == 100 || p == 110 || p == 122 || p == 144) && pos + 4 <= n) {
    int chroma = d[pos] & 3;
    j["chroma_format"] = chroma;
    j["chromaFormatName"] = chroma == 0 ? "monochrome" : chroma == 1 ? "4:2:0" : chroma == 2 ? "4:2:2" : "4:4:4";
    j["bit_depth_luma"] = int((d[pos + 1] & 7) + 8);
    j["bit_depth_chroma"] = int((d[pos + 2] & 7) + 8);
    j["numOfSequenceParameterSetExt"] = int(d[pos + 3]);
  }
  return j;
}

Json decodeHvcC(const uint8_t* d, size_t n) {
  if (!d || n < 23) return err("hvcC too short");
  Json j = Json::object();
  j["configurationVersion"] = int(d[0]);
  j["general_profile_space"] = int(d[1] >> 6);
  j["general_tier_flag"] = int((d[1] >> 5) & 1);
  int profileIdc = d[1] & 0x1F;
  j["general_profile_idc"] = profileIdc;
  j["profileName"] = hevcProfileName(profileIdc);
  j["general_profile_compatibility_flags"] = static_cast<long long>(rd32(d + 2));
  j["general_constraint_indicator_flags"] = toHex(d + 6, 6, true, "");
  j["general_progressive_source_flag"] = (d[6] >> 7) & 1;
  j["general_interlaced_source_flag"] = (d[6] >> 6) & 1;
  j["general_non_packed_constraint_flag"] = (d[6] >> 5) & 1;
  j["general_frame_only_constraint_flag"] = (d[6] >> 4) & 1;
  j["general_level_idc"] = int(d[12]);
  j["level"] = strf("%d.%d", d[12] / 30, (d[12] % 30) / 3);
  j["min_spatial_segmentation_idc"] = int(rd16(d + 13) & 0x0FFF);
  j["parallelismType"] = int(d[15] & 3);
  int chroma = d[16] & 3;
  j["chromaFormat"] = chroma;
  j["chromaFormatName"] = chroma == 0 ? "monochrome" : chroma == 1 ? "4:2:0" : chroma == 2 ? "4:2:2" : "4:4:4";
  j["bitDepthLuma"] = int((d[17] & 7) + 8);
  j["bitDepthChroma"] = int((d[18] & 7) + 8);
  j["avgFrameRate"] = int(rd16(d + 19));
  j["constantFrameRate"] = int(d[21] >> 6);
  j["numTemporalLayers"] = int((d[21] >> 3) & 7);
  j["temporalIdNested"] = int((d[21] >> 2) & 1);
  j["lengthSizeMinusOne"] = int(d[21] & 3);
  uint32_t numArrays = d[22];
  j["numOfArrays"] = int(numArrays);
  Json arrays = Json::array();
  size_t pos = 23;
  int vps = 0, sps = 0, pps = 0, sei = 0;
  for (uint32_t a = 0; a < numArrays && pos + 3 <= n; ++a) {
    Json arr = Json::object();
    int nalType = d[pos] & 0x3F;
    arr["array_completeness"] = int(d[pos] >> 7);
    arr["NAL_unit_type"] = nalType;
    const char* tn = nalType == 32 ? "VPS" : nalType == 33 ? "SPS" : nalType == 34 ? "PPS" : (nalType == 39 || nalType == 40) ? "SEI" : "other";
    arr["name"] = tn;
    uint32_t numNalus = rd16(d + pos + 1);
    arr["numNalus"] = int(numNalus);
    pos += 3;
    Json nals = Json::array();
    for (uint32_t k = 0; k < numNalus && pos + 2 <= n; ++k) {
      uint32_t len = rd16(d + pos);
      pos += 2;
      Json e = Json::object();
      e["length"] = len;
      if (pos + len > n) {
        e["error"] = "truncated";
        j["error"] = "hvcC NAL unit array truncated";
        nals.push_back(e);
        pos = n;
        break;
      }
      e["hex"] = hexPreview(d + pos, len, 32);
      nals.push_back(e);
      pos += len;
      if (nalType == 32) ++vps;
      else if (nalType == 33) ++sps;
      else if (nalType == 34) ++pps;
      else if (nalType == 39 || nalType == 40) ++sei;
    }
    arr["nalUnits"] = nals;
    arrays.push_back(arr);
  }
  j["arrays"] = arrays;
  j["vpsCount"] = vps;
  j["spsCount"] = sps;
  j["ppsCount"] = pps;
  j["seiCount"] = sei;
  return j;
}

Json decodeAv1C(const uint8_t* d, size_t n) {
  if (!d || n < 4) return err("av1C too short");
  Json j = Json::object();
  j["marker"] = int(d[0] >> 7);
  j["version"] = int(d[0] & 0x7F);
  int profile = d[1] >> 5;
  j["seq_profile"] = profile;
  j["profileName"] = av1ProfileName(profile);
  int levelIdx = d[1] & 0x1F;
  j["seq_level_idx_0"] = levelIdx;
  j["level"] = levelIdx == 31 ? std::string("max") : strf("%d.%d", 2 + levelIdx / 4, levelIdx % 4);
  j["seq_tier_0"] = int(d[2] >> 7);
  int highBitdepth = (d[2] >> 6) & 1;
  int twelveBit = (d[2] >> 5) & 1;
  j["high_bitdepth"] = highBitdepth;
  j["twelve_bit"] = twelveBit;
  j["bitDepth"] = highBitdepth ? (twelveBit ? 12 : 10) : 8;
  int mono = (d[2] >> 4) & 1;
  int ssx = (d[2] >> 3) & 1, ssy = (d[2] >> 2) & 1;
  j["monochrome"] = mono;
  j["chroma_subsampling_x"] = ssx;
  j["chroma_subsampling_y"] = ssy;
  j["chromaFormatName"] = mono ? "monochrome" : (ssx && ssy) ? "4:2:0" : (ssx && !ssy) ? "4:2:2" : "4:4:4";
  j["chroma_sample_position"] = int(d[2] & 3);
  int ipdPresent = (d[3] >> 4) & 1;
  j["initial_presentation_delay_present"] = ipdPresent;
  if (ipdPresent) j["initial_presentation_delay_minus_one"] = int(d[3] & 0x0F);
  if (n > 4) j["configOBUs"] = hexPreview(d + 4, n - 4, 32);
  return j;
}

Json decodeVpcC(const uint8_t* d, size_t n) {
  if (!d || n < 8) return err("vpcC too short");
  Json j = Json::object();
  j["profile"] = int(d[0]);
  j["level"] = int(d[1]);
  j["bitDepth"] = int(d[2] >> 4);
  int cs = (d[2] >> 1) & 7;
  j["chromaSubsampling"] = cs;
  j["chromaFormatName"] = cs == 0 ? "4:2:0 vertical" : cs == 1 ? "4:2:0 colocated" : cs == 2 ? "4:2:2" : cs == 3 ? "4:4:4" : "reserved";
  j["videoFullRangeFlag"] = int(d[2] & 1);
  j["colourPrimaries"] = int(d[3]);
  j["transferCharacteristics"] = int(d[4]);
  j["matrixCoefficients"] = int(d[5]);
  uint32_t initSize = rd16(d + 6);
  j["codecIntializationDataSize"] = int(initSize);
  if (initSize && n > 8) j["codecIntializationData"] = hexPreview(d + 8, std::min<size_t>(n - 8, initSize), 32);
  return j;
}

namespace {
const int kAacFreq[16] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350, 0, 0, 0};
int readAot(BitReader& br) {
  int aot = int(br.u(5));
  if (aot == 31) aot = 32 + int(br.u(6));
  return aot;
}
int readFreq(BitReader& br, int* index) {
  *index = int(br.u(4));
  if (*index == 15) return int(br.u(24));
  return kAacFreq[*index];
}
}  // namespace

Json decodeAudioSpecificConfig(const uint8_t* d, size_t n) {
  if (!d || n < 2) return err("AudioSpecificConfig too short");
  Json j = Json::object();
  BitReader br(d, n);
  int aot = readAot(br);
  int sfi = 0;
  int freq = readFreq(br, &sfi);
  int chCfg = int(br.u(4));
  j["audioObjectType"] = aot;
  j["audioObjectTypeName"] = aacObjectTypeName(aot);
  j["samplingFrequencyIndex"] = sfi;
  j["samplingFrequency"] = freq;
  j["channelConfiguration"] = chCfg;
  static const int kCh[16] = {0, 1, 2, 3, 4, 5, 6, 8, 0, 0, 0, 7, 8, 0, 8, 0};
  j["channels"] = kCh[chCfg & 15];
  bool sbr = false, ps = false;
  int extAot = 0;
  int extFreq = 0;
  if (aot == 5 || aot == 29) {
    extAot = 5;
    sbr = true;
    if (aot == 29) ps = true;
    int esfi = 0;
    extFreq = readFreq(br, &esfi);
    j["extensionSamplingFrequencyIndex"] = esfi;
    j["extensionSamplingFrequency"] = extFreq;
    aot = readAot(br);
    j["baseAudioObjectType"] = aot;
    if (aot == 22) j["extensionChannelConfiguration"] = int(br.u(4));
  }
  // GASpecificConfig
  switch (aot) {
    case 1: case 2: case 3: case 4: case 6: case 7: case 17: case 19: case 20: case 21: case 22: case 23: {
      int frameLengthFlag = int(br.u(1));
      j["frameLengthFlag"] = frameLengthFlag;
      j["frameLength"] = (aot == 23) ? (frameLengthFlag ? 480 : 512) : (frameLengthFlag ? 960 : 1024);
      int dependsOnCoreCoder = int(br.u(1));
      if (dependsOnCoreCoder) j["coreCoderDelay"] = int(br.u(14));
      int extensionFlag = int(br.u(1));
      if (chCfg == 0) j["programConfigElement"] = "present (not decoded)";
      if (aot == 6 || aot == 20) br.u(3);  // layerNr
      if (extensionFlag) {
        if (aot == 22) br.u(16);               // numOfSubFrame + layer_length
        if (aot == 17 || aot == 19 || aot == 20 || aot == 23) br.u(3);  // ER flags
        br.u(1);  // extensionFlag3
      }
      break;
    }
    default: break;
  }
  // Backward compatible explicit SBR/PS signalling (sync extension).
  if (extAot != 5 && br.bitsLeft() >= 16) {
    uint32_t sync = br.peek(11);
    if (sync == 0x2B7) {
      br.u(11);
      int ext = readAot(br);
      if (ext == 5) {
        extAot = 5;
        sbr = br.u(1) != 0;
        if (sbr) {
          int esfi = 0;
          extFreq = readFreq(br, &esfi);
          j["extensionSamplingFrequencyIndex"] = esfi;
          j["extensionSamplingFrequency"] = extFreq;
          if (br.bitsLeft() >= 12 && br.peek(11) == 0x548) {
            br.u(11);
            ps = br.u(1) != 0;
          }
        }
      }
    }
  }
  j["sbrPresent"] = sbr;
  j["psPresent"] = ps;
  j["profileName"] = ps ? "HE-AAC v2" : sbr ? "HE-AAC" : aacObjectTypeName(aot);
  if (sbr && extFreq) j["outputSamplingFrequency"] = extFreq;
  if (br.overrun()) j["warning"] = "config shorter than expected";
  return j;
}

namespace {
// Expandable descriptor size (ISO 14496-1 8.3.3): up to 4 bytes, MSB continuation.
uint32_t readDescriptorSize(const uint8_t* d, size_t n, size_t& pos) {
  uint32_t size = 0;
  for (int i = 0; i < 4 && pos < n; ++i) {
    uint8_t b = d[pos++];
    size = (size << 7) | (b & 0x7F);
    if (!(b & 0x80)) break;
  }
  return size;
}
const char* streamTypeName(int st) {
  switch (st) {
    case 0x01: return "ObjectDescriptorStream";
    case 0x02: return "ClockReferenceStream";
    case 0x03: return "SceneDescriptionStream";
    case 0x04: return "VisualStream";
    case 0x05: return "AudioStream";
    case 0x06: return "MPEG7Stream";
    case 0x07: return "IPMPStream";
    case 0x08: return "ObjectContentInfoStream";
    case 0x09: return "MPEGJStream";
    case 0x0A: return "InteractionStream";
    case 0x0B: return "IPMPToolStream";
    default: return "reserved/user private";
  }
}
const char* otiName(int oti) {
  switch (oti) {
    case 0x20: return "MPEG-4 Visual";
    case 0x21: return "H.264/AVC";
    case 0x23: return "HEVC";
    case 0x40: return "MPEG-4 Audio (AAC)";
    case 0x60: return "MPEG-2 Visual Simple";
    case 0x61: return "MPEG-2 Visual Main";
    case 0x62: return "MPEG-2 Visual SNR";
    case 0x63: return "MPEG-2 Visual Spatial";
    case 0x64: return "MPEG-2 Visual High";
    case 0x65: return "MPEG-2 Visual 4:2:2";
    case 0x66: return "MPEG-2 AAC Main";
    case 0x67: return "MPEG-2 AAC LC";
    case 0x68: return "MPEG-2 AAC SSR";
    case 0x69: return "MPEG-2 Audio (MP3/MP2)";
    case 0x6A: return "MPEG-1 Visual";
    case 0x6B: return "MPEG-1 Audio (MP3)";
    case 0x6C: return "JPEG";
    case 0x6E: return "JPEG 2000";
    case 0xA5: return "AC-3";
    case 0xA6: return "E-AC-3";
    case 0xA9: return "DTS";
    case 0xAD: return "Opus";
    case 0xDD: return "Vorbis";
    default: return "unknown";
  }
}
}  // namespace

Json decodeEsds(const uint8_t* d, size_t n) {
  if (!d || n < 2) return err("esds too short");
  Json j = Json::object();
  size_t pos = 0;
  if (d[pos] != 0x03) return err("ES_Descriptor tag missing");
  ++pos;
  uint32_t esSize = readDescriptorSize(d, n, pos);
  j["ES_DescriptorSize"] = int(esSize);
  if (pos + 3 > n) return err("ES_Descriptor truncated");
  j["ES_ID"] = int(rd16(d + pos));
  uint8_t fl = d[pos + 2];
  pos += 3;
  bool streamDependence = (fl & 0x80) != 0, urlFlag = (fl & 0x40) != 0, ocr = (fl & 0x20) != 0;
  j["streamPriority"] = int(fl & 0x1F);
  if (streamDependence && pos + 2 <= n) {
    j["dependsOn_ES_ID"] = int(rd16(d + pos));
    pos += 2;
  }
  if (urlFlag && pos < n) {
    uint8_t len = d[pos++];
    if (pos + len <= n) j["URL"] = std::string(reinterpret_cast<const char*>(d + pos), len);
    pos += len;
  }
  if (ocr && pos + 2 <= n) {
    j["OCR_ES_Id"] = int(rd16(d + pos));
    pos += 2;
  }
  // DecoderConfigDescriptor
  if (pos < n && d[pos] == 0x04) {
    ++pos;
    uint32_t dcSize = readDescriptorSize(d, n, pos);
    size_t dcEnd = std::min(n, pos + dcSize);
    if (pos + 13 <= n) {
      int oti = d[pos];
      j["objectTypeIndication"] = oti;
      j["objectTypeName"] = otiName(oti);
      int st = d[pos + 1] >> 2;
      j["streamType"] = st;
      j["streamTypeName"] = streamTypeName(st);
      j["upStream"] = int((d[pos + 1] >> 1) & 1);
      j["bufferSizeDB"] = static_cast<long long>(rd24(d + pos + 2));
      j["maxBitrate"] = static_cast<long long>(rd32(d + pos + 5));
      j["avgBitrate"] = static_cast<long long>(rd32(d + pos + 9));
      pos += 13;
      if (pos < dcEnd && d[pos] == 0x05) {
        ++pos;
        uint32_t dsiSize = readDescriptorSize(d, n, pos);
        size_t dsiLen = std::min<size_t>(dsiSize, n - pos);
        Json dsi = Json::object();
        dsi["size"] = int(dsiSize);
        dsi["hex"] = hexPreview(d + pos, dsiLen, 64);
        if (st == 0x05 && (oti == 0x40 || oti == 0x66 || oti == 0x67 || oti == 0x68)) {
          j["audioSpecificConfig"] = decodeAudioSpecificConfig(d + pos, dsiLen);
        } else if (st == 0x04 && oti == 0x20) {
          // MPEG-4 Visual: look for VisualObjectSequence start code 00 00 01 B0 + profile_and_level
          for (size_t k = 0; k + 4 < dsiLen; ++k) {
            if (d[pos + k] == 0 && d[pos + k + 1] == 0 && d[pos + k + 2] == 1 && d[pos + k + 3] == 0xB0) {
              dsi["profileAndLevelIndication"] = int(d[pos + k + 4]);
              break;
            }
          }
        }
        j["decoderSpecificInfo"] = dsi;
        pos += dsiLen;
      }
    }
    pos = std::max(pos, dcEnd);
  }
  if (pos < n && d[pos] == 0x06) {
    ++pos;
    uint32_t slSize = readDescriptorSize(d, n, pos);
    Json sl = Json::object();
    sl["size"] = int(slSize);
    if (pos < n) sl["predefined"] = int(d[pos]);
    j["SLConfigDescriptor"] = sl;
  }
  return j;
}

Json decodeDOps(const uint8_t* d, size_t n) {
  if (!d || n < 11) return err("dOps too short");
  Json j = Json::object();
  j["Version"] = int(d[0]);
  j["OutputChannelCount"] = int(d[1]);
  j["PreSkip"] = int(rd16(d + 2));
  j["InputSampleRate"] = static_cast<long long>(rd32(d + 4));
  j["OutputGain"] = double(static_cast<int16_t>(rd16(d + 8))) / 256.0;
  int family = d[10];
  j["ChannelMappingFamily"] = family;
  if (family != 0 && n >= 13) {
    j["StreamCount"] = int(d[11]);
    j["CoupledCount"] = int(d[12]);
    size_t cnt = d[1];
    if (13 + cnt <= n) j["ChannelMapping"] = hexPreview(d + 13, cnt, 16);
  }
  return j;
}

Json decodeDac3(const uint8_t* d, size_t n) {
  if (!d || n < 3) return err("dac3 too short");
  Json j = Json::object();
  BitReader br(d, n);
  int fscod = int(br.u(2));
  static const int kFs[4] = {48000, 44100, 32000, 0};
  static const int kBr[19] = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640};
  static const int kAcmodCh[8] = {2, 1, 2, 3, 3, 4, 4, 5};
  static const char* kAcmodName[8] = {"1+1", "1/0", "2/0", "3/0", "2/1", "3/1", "2/2", "3/2"};
  j["fscod"] = fscod;
  j["sampleRate"] = kFs[fscod];
  j["bsid"] = int(br.u(5));
  j["bsmod"] = int(br.u(3));
  int acmod = int(br.u(3));
  j["acmod"] = acmod;
  j["acmodName"] = kAcmodName[acmod];
  int lfeon = int(br.u(1));
  j["lfeon"] = lfeon;
  j["channels"] = kAcmodCh[acmod] + lfeon;
  int brc = int(br.u(5));
  j["bit_rate_code"] = brc;
  j["bitrateKbps"] = brc < 19 ? kBr[brc] : 0;
  return j;
}

Json decodeDec3(const uint8_t* d, size_t n) {
  if (!d || n < 2) return err("dec3 too short");
  Json j = Json::object();
  BitReader br(d, n);
  j["data_rate"] = int(br.u(13));
  int numInd = int(br.u(3));
  j["num_ind_sub"] = numInd;
  static const int kFs[4] = {48000, 44100, 32000, 0};
  static const int kAcmodCh[8] = {2, 1, 2, 3, 3, 4, 4, 5};
  Json subs = Json::array();
  int channels = 0;
  for (int i = 0; i <= numInd && br.bitsLeft() >= 24; ++i) {
    Json s = Json::object();
    int fscod = int(br.u(2));
    s["fscod"] = fscod;
    s["sampleRate"] = kFs[fscod];
    s["bsid"] = int(br.u(5));
    br.u(1);  // reserved
    s["asvc"] = int(br.u(1));
    s["bsmod"] = int(br.u(3));
    int acmod = int(br.u(3));
    s["acmod"] = acmod;
    int lfeon = int(br.u(1));
    s["lfeon"] = lfeon;
    br.u(3);
    int numDep = int(br.u(4));
    s["num_dep_sub"] = numDep;
    if (numDep > 0) s["chan_loc"] = int(br.u(9));
    else br.u(1);
    if (i == 0) channels = kAcmodCh[acmod] + lfeon;
    subs.push_back(s);
  }
  j["substreams"] = subs;
  j["channels"] = channels;
  if (br.bitsLeft() >= 16) {
    br.u(7);
    int flagEc3Ext = int(br.u(1));
    j["flag_ec3_extension_type_a"] = flagEc3Ext;
    if (flagEc3Ext) j["complexity_index_type_a"] = int(br.u(8));
  }
  return j;
}

Json decodeFlacStreamInfo(const uint8_t* d, size_t n) {
  if (!d || n < 4) return err("dfLa too short");
  Json j = Json::object();
  size_t pos = 0;
  Json blocks = Json::array();
  while (pos + 4 <= n) {
    bool last = (d[pos] & 0x80) != 0;
    int type = d[pos] & 0x7F;
    uint32_t len = rd24(d + pos + 1);
    pos += 4;
    Json b = Json::object();
    b["type"] = type;
    b["length"] = static_cast<long long>(len);
    if (type == 0 && pos + 34 <= n) {
      BitReader br(d + pos, 34);
      b["name"] = "STREAMINFO";
      j["minBlockSize"] = int(br.u(16));
      j["maxBlockSize"] = int(br.u(16));
      j["minFrameSize"] = int(br.u(24));
      j["maxFrameSize"] = int(br.u(24));
      j["sampleRate"] = int(br.u(20));
      j["channels"] = int(br.u(3)) + 1;
      j["bitsPerSample"] = int(br.u(5)) + 1;
      j["totalSamples"] = static_cast<long long>(br.u64(36));
      j["md5"] = toHex(d + pos + 18, 16, false, "");
    } else {
      b["name"] = type == 4 ? "VORBIS_COMMENT" : type == 3 ? "SEEKTABLE" : type == 6 ? "PICTURE" : type == 1 ? "PADDING" : "other";
    }
    blocks.push_back(b);
    if (pos + len > n) break;
    pos += len;
    if (last) break;
  }
  j["metadataBlocks"] = blocks;
  return j;
}

Json decodeColr(const uint8_t* d, size_t n) {
  if (!d || n < 4) return err("colr too short");
  Json j = Json::object();
  std::string type(reinterpret_cast<const char*>(d), 4);
  j["colour_type"] = type;
  if ((type == "nclx" || type == "nclc") && n >= 10) {
    j["colour_primaries"] = int(rd16(d + 4));
    j["transfer_characteristics"] = int(rd16(d + 6));
    j["matrix_coefficients"] = int(rd16(d + 8));
    if (type == "nclx" && n >= 11) j["full_range_flag"] = int(d[10] >> 7);
  } else if (type == "rICC" || type == "prof") {
    j["iccProfileSize"] = static_cast<long long>(n - 4);
  }
  return j;
}

}  // namespace mats::container
