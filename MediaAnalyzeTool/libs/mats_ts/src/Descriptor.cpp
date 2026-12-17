#include "mats/ts/Descriptor.h"

#include "DescriptorInternal.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace ts {

using namespace detail;

std::vector<Descriptor> parseDescriptors(const uint8_t* data, size_t size) {
  std::vector<Descriptor> out;
  if (!data) return out;
  size_t pos = 0;
  while (pos + 2 <= size) {
    Descriptor d;
    d.tag = data[pos];
    size_t len = data[pos + 1];
    if (pos + 2 + len > size) break;  // truncated
    d.raw = ByteView(data + pos, 2 + len);
    if ((d.tag == 0x3F || d.tag == 0x7F) && len >= 1) d.extTag = data[pos + 2];
    out.push_back(d);
    pos += 2 + len;
  }
  return out;
}

const Descriptor* findDescriptor(const std::vector<Descriptor>& list, uint8_t tag, uint8_t extTag) {
  for (const auto& d : list)
    if (d.tag == tag && (extTag == 0xFF || d.extTag == extTag)) return &d;
  return nullptr;
}

uint32_t privateDataSpecifierOf(const std::vector<Descriptor>& list) {
  const Descriptor* d = findDescriptor(list, 0x5F);
  if (d && d->payload().size >= 4) return rd32(d->payload().data);
  return 0;
}

uint32_t registrationOf(const std::vector<Descriptor>& list) {
  const Descriptor* d = findDescriptor(list, 0x05);
  if (d && d->payload().size >= 4) return rd32(d->payload().data);
  return 0;
}

Json DescriptorInfo::toJson() const {
  Json j = Json::object();
  j["tag"] = hex8(tag);
  if (tag == 0x3F || tag == 0x7F) j["extTag"] = hex8(extTag);
  j["name"] = name;
  if (!summary.empty()) j["summary"] = summary;
  if (!valid) j["malformed"] = true;
  j["fields"] = fields;
  return j;
}

std::string descriptorName(uint8_t tag, uint8_t extTag, const DescriptorContext& ctx) {
  if (tag < 0x40) {
    if (tag == 0x3F) {
      const char* n = mpegExtensionDescriptorName(extTag);
      return n ? n : "MPEG_extension_descriptor";
    }
    const char* n = mpegDescriptorName(tag);
    return n ? n : (tag < 0x02 ? "reserved" : "MPEG_reserved");
  }
  if (tag < 0x80) {
    if (ctx.table == TableContext::Atsc) {
      // ATSC tables do not use the DVB 0x40-0x7F range (except through DVB private descriptors); fall through to DVB names
    }
    if (tag == 0x7F) {
      const char* n = dvbExtensionDescriptorName(extTag);
      return n ? n : "DVB_extension_descriptor";
    }
    const char* n = dvbDescriptorName(tag);
    return n ? n : "DVB_reserved";
  }
  if (tag == 0xFF) return "forbidden";
  if (ctx.table == TableContext::Atsc) {
    const char* n = atscDescriptorName(tag);
    return n ? n : "ATSC_private";
  }
  if (ctx.table == TableContext::Scte) {
    const char* n = scteDescriptorName(tag);
    if (n) return n;
  }
  if (ctx.table == TableContext::Mpeg) {
    // PMT context: known registrations
    if (tag == 0x8A) return "cue_identifier_descriptor";
    if (tag == 0x81 && (ctx.registration == 0x41432D33 /*AC-3*/ || ctx.streamType == 0x81 || ctx.streamType == 0x87))
      return "ATSC_AC-3_audio_descriptor";
    if (tag == 0xCC && ctx.streamType == 0x87) return "ATSC_E-AC-3_audio_descriptor";
    if (tag == 0x86) return "caption_service_descriptor";
    if (tag == 0x87) return "content_advisory_descriptor";
    if (tag == 0x80 && ctx.registration == 0x41563031 /*AV01*/) return "AV1_video_descriptor";
  }
  if (ctx.privateDataSpecifier) {
    const char* n = dvbPrivateDescriptorName(ctx.privateDataSpecifier, tag);
    if (n) return n;
  }
  return "user_private";
}

DescriptorInfo decodeDescriptor(const Descriptor& d, const DescriptorContext& ctx) {
  DescriptorInfo info;
  info.tag = d.tag;
  info.extTag = d.extTag;
  info.fields = Json::object();
  info.name = descriptorName(d.tag, d.extTag, ctx);
  bool handled = false;
  if (d.tag < 0x40) {
    handled = decodeMpegDescriptor(d, ctx, info);
  } else if (d.tag < 0x80) {
    handled = d.tag == 0x7F ? decodeDvbExtensionDescriptor(d, ctx, info) : decodeDvbDescriptor(d, ctx, info);
  } else {
    if (ctx.table == TableContext::Atsc) handled = decodeAtscDescriptor(d, ctx, info);
    if (!handled && (ctx.table == TableContext::Scte || ctx.table == TableContext::Mpeg)) handled = decodeScteDescriptor(d, ctx, info);
    if (!handled && ctx.table == TableContext::Mpeg) handled = decodeAtscDescriptor(d, ctx, info);  // 0x81 AC-3 etc. in PMT
    if (!handled) handled = decodeDvbPrivateDescriptor(d, ctx, info);
  }
  info.known = handled;
  if (!handled || !info.valid) putHexRaw(info.fields, d.payload());
  if (!handled && info.fields.size() == 1) info.fields["length"] = int(d.length());
  return info;
}

Json descriptorsToJson(const std::vector<Descriptor>& list, DescriptorContext ctx) {
  Json arr = Json::array();
  for (const auto& d : list) {
    if (d.tag == 0x5F && d.payload().size >= 4) ctx.privateDataSpecifier = rd32(d.payload().data);
    if (d.tag == 0x05 && d.payload().size >= 4) ctx.registration = rd32(d.payload().data);
    arr.push_back(decodeDescriptor(d, ctx).toJson());
  }
  return arr;
}

Json descriptorsToJson(const uint8_t* data, size_t size, DescriptorContext ctx) {
  return descriptorsToJson(parseDescriptors(data, size), ctx);
}

// ------------------------------------------------------------------------------------------- name helpers

std::string serviceTypeName(uint8_t t) {
  switch (t) {
    case 0x00: return "reserved";
    case 0x01: return "digital television";
    case 0x02: return "digital radio sound";
    case 0x03: return "Teletext";
    case 0x04: return "NVOD reference";
    case 0x05: return "NVOD time-shifted";
    case 0x06: return "mosaic";
    case 0x07: return "FM radio";
    case 0x08: return "DVB SRM";
    case 0x0A: return "advanced codec digital radio sound";
    case 0x0B: return "H.264/AVC mosaic";
    case 0x0C: return "data broadcast";
    case 0x0D: return "reserved for CI usage";
    case 0x0E: return "RCS map";
    case 0x0F: return "RCS FLS";
    case 0x10: return "DVB MHP";
    case 0x11: return "MPEG-2 HD digital television";
    case 0x16: return "H.264/AVC SD digital television";
    case 0x17: return "H.264/AVC SD NVOD time-shifted";
    case 0x18: return "H.264/AVC SD NVOD reference";
    case 0x19: return "H.264/AVC HD digital television";
    case 0x1A: return "H.264/AVC HD NVOD time-shifted";
    case 0x1B: return "H.264/AVC HD NVOD reference";
    case 0x1C: return "H.264/AVC frame compatible plano-stereoscopic HD digital television";
    case 0x1D: return "H.264/AVC frame compatible plano-stereoscopic HD NVOD time-shifted";
    case 0x1E: return "H.264/AVC frame compatible plano-stereoscopic HD NVOD reference";
    case 0x1F: return "HEVC digital television";
    case 0x20: return "HEVC UHD digital television";
    case 0x21: return "VVC digital television";
    default: break;
  }
  if (t >= 0x80 && t <= 0xFE) return "user defined";
  return "reserved";
}

std::string runningStatusName(uint8_t rs) {
  switch (rs) {
    case 0: return "undefined";
    case 1: return "not running";
    case 2: return "starts in a few seconds";
    case 3: return "pausing";
    case 4: return "running";
    case 5: return "service off-air";
    default: return "reserved";
  }
}

std::string linkageTypeName(uint8_t lt) {
  switch (lt) {
    case 0x01: return "information service";
    case 0x02: return "EPG service";
    case 0x03: return "CA replacement service";
    case 0x04: return "TS containing complete Network/Bouquet SI";
    case 0x05: return "service replacement service";
    case 0x06: return "data broadcast service";
    case 0x07: return "RCS Map";
    case 0x08: return "mobile hand-over";
    case 0x09: return "System Software Update Service";
    case 0x0A: return "TS containing SSU BAT or NIT";
    case 0x0B: return "IP/MAC Notification Service";
    case 0x0C: return "TS containing INT BAT or NIT";
    case 0x0D: return "event linkage";
    case 0x20: return "downloadable font info";
    case 0x81: return "user defined (NorDig/SSU)";
    default: break;
  }
  if (lt >= 0x0E && lt <= 0x1F) return "extended event linkage";
  if (lt >= 0x80 && lt <= 0xFE) return "user defined";
  return "reserved";
}

std::string contentNibbleName(uint8_t n1, uint8_t n2) {
  switch (n1) {
    case 0x1:
      switch (n2) {
        case 0x0: return "Movie/Drama (general)";
        case 0x1: return "detective/thriller";
        case 0x2: return "adventure/western/war";
        case 0x3: return "science fiction/fantasy/horror";
        case 0x4: return "comedy";
        case 0x5: return "soap/melodrama/folkloric";
        case 0x6: return "romance";
        case 0x7: return "serious/classical/religious/historical movie/drama";
        case 0x8: return "adult movie/drama";
        default: return "Movie/Drama";
      }
    case 0x2:
      switch (n2) {
        case 0x0: return "News/Current affairs (general)";
        case 0x1: return "news/weather report";
        case 0x2: return "news magazine";
        case 0x3: return "documentary";
        case 0x4: return "discussion/interview/debate";
        default: return "News/Current affairs";
      }
    case 0x3:
      switch (n2) {
        case 0x0: return "Show/Game show (general)";
        case 0x1: return "game show/quiz/contest";
        case 0x2: return "variety show";
        case 0x3: return "talk show";
        default: return "Show/Game show";
      }
    case 0x4:
      switch (n2) {
        case 0x0: return "Sports (general)";
        case 0x1: return "special events";
        case 0x2: return "sports magazines";
        case 0x3: return "football/soccer";
        case 0x4: return "tennis/squash";
        case 0x5: return "team sports";
        case 0x6: return "athletics";
        case 0x7: return "motor sport";
        case 0x8: return "water sport";
        case 0x9: return "winter sports";
        case 0xA: return "equestrian";
        case 0xB: return "martial sports";
        default: return "Sports";
      }
    case 0x5:
      switch (n2) {
        case 0x0: return "Children's/Youth programmes (general)";
        case 0x1: return "pre-school children's programmes";
        case 0x2: return "entertainment programmes for 6 to 14";
        case 0x3: return "entertainment programmes for 10 to 16";
        case 0x4: return "informational/educational/school programmes";
        case 0x5: return "cartoons/puppets";
        default: return "Children's/Youth programmes";
      }
    case 0x6:
      switch (n2) {
        case 0x0: return "Music/Ballet/Dance (general)";
        case 0x1: return "rock/pop";
        case 0x2: return "serious music/classical music";
        case 0x3: return "folk/traditional music";
        case 0x4: return "jazz";
        case 0x5: return "musical/opera";
        case 0x6: return "ballet";
        default: return "Music/Ballet/Dance";
      }
    case 0x7:
      switch (n2) {
        case 0x0: return "Arts/Culture (general)";
        case 0x1: return "performing arts";
        case 0x2: return "fine arts";
        case 0x3: return "religion";
        case 0x4: return "popular culture/traditional arts";
        case 0x5: return "literature";
        case 0x6: return "film/cinema";
        case 0x7: return "experimental film/video";
        case 0x8: return "broadcasting/press";
        case 0x9: return "new media";
        case 0xA: return "arts/culture magazines";
        case 0xB: return "fashion";
        default: return "Arts/Culture";
      }
    case 0x8:
      switch (n2) {
        case 0x0: return "Social/Political issues/Economics (general)";
        case 0x1: return "magazines/reports/documentary";
        case 0x2: return "economics/social advisory";
        case 0x3: return "remarkable people";
        default: return "Social/Political issues/Economics";
      }
    case 0x9:
      switch (n2) {
        case 0x0: return "Education/Science/Factual topics (general)";
        case 0x1: return "nature/animals/environment";
        case 0x2: return "technology/natural sciences";
        case 0x3: return "medicine/physiology/psychology";
        case 0x4: return "foreign countries/expeditions";
        case 0x5: return "social/spiritual sciences";
        case 0x6: return "further education";
        case 0x7: return "languages";
        default: return "Education/Science/Factual topics";
      }
    case 0xA:
      switch (n2) {
        case 0x0: return "Leisure hobbies (general)";
        case 0x1: return "tourism/travel";
        case 0x2: return "handicraft";
        case 0x3: return "motoring";
        case 0x4: return "fitness and health";
        case 0x5: return "cooking";
        case 0x6: return "advertisement/shopping";
        case 0x7: return "gardening";
        default: return "Leisure hobbies";
      }
    case 0xB:
      switch (n2) {
        case 0x0: return "original language";
        case 0x1: return "black and white";
        case 0x2: return "unpublished";
        case 0x3: return "live broadcast";
        case 0x4: return "plano-stereoscopic";
        case 0x5: return "local or regional";
        default: return "Special characteristics";
      }
    case 0xC: return "Adult";
    case 0xF: return "user defined";
    default: return "reserved";
  }
}

std::string componentName(uint8_t sc, uint8_t scExt, uint8_t ct) {
  (void)scExt;
  switch (sc) {
    case 0x1:
      switch (ct) {
        case 0x01: return "MPEG-2 video, 4:3 aspect ratio, 25 Hz";
        case 0x02: return "MPEG-2 video, 16:9 aspect ratio with pan vectors, 25 Hz";
        case 0x03: return "MPEG-2 video, 16:9 aspect ratio without pan vectors, 25 Hz";
        case 0x04: return "MPEG-2 video, > 16:9 aspect ratio, 25 Hz";
        case 0x05: return "MPEG-2 video, 4:3 aspect ratio, 30 Hz";
        case 0x06: return "MPEG-2 video, 16:9 aspect ratio with pan vectors, 30 Hz";
        case 0x07: return "MPEG-2 video, 16:9 aspect ratio without pan vectors, 30 Hz";
        case 0x08: return "MPEG-2 video, > 16:9 aspect ratio, 30 Hz";
        case 0x09: return "MPEG-2 HD video, 4:3 aspect ratio, 25 Hz";
        case 0x0A: return "MPEG-2 HD video, 16:9 aspect ratio with pan vectors, 25 Hz";
        case 0x0B: return "MPEG-2 HD video, 16:9 aspect ratio without pan vectors, 25 Hz";
        case 0x0C: return "MPEG-2 HD video, > 16:9 aspect ratio, 25 Hz";
        case 0x0D: return "MPEG-2 HD video, 4:3 aspect ratio, 30 Hz";
        case 0x0E: return "MPEG-2 HD video, 16:9 aspect ratio with pan vectors, 30 Hz";
        case 0x0F: return "MPEG-2 HD video, 16:9 aspect ratio without pan vectors, 30 Hz";
        case 0x10: return "MPEG-2 HD video, > 16:9 aspect ratio, 30 Hz";
        default: return "MPEG-2 video";
      }
    case 0x2:
      switch (ct) {
        case 0x01: return "MPEG-1 Layer 2 audio, single mono channel";
        case 0x02: return "MPEG-1 Layer 2 audio, dual mono channel";
        case 0x03: return "MPEG-1 Layer 2 audio, stereo (2 channel)";
        case 0x04: return "MPEG-1 Layer 2 audio, multi-lingual, multi-channel";
        case 0x05: return "MPEG-1 Layer 2 audio, surround sound";
        case 0x40: return "MPEG-1 Layer 2 audio description for the visually impaired";
        case 0x41: return "MPEG-1 Layer 2 audio for the hard of hearing";
        case 0x42: return "receiver-mixed supplementary audio";
        case 0x47: return "MPEG-1 Layer 2 audio, receiver-mix audio description";
        case 0x48: return "MPEG-1 Layer 2 audio, broadcaster-mix audio description";
        default: return "MPEG-1 Layer 2 audio";
      }
    case 0x3:
      switch (ct) {
        case 0x01: return "EBU Teletext subtitles";
        case 0x02: return "associated EBU Teletext";
        case 0x03: return "VBI data";
        case 0x10: return "DVB subtitles (normal) with no monitor aspect ratio criticality";
        case 0x11: return "DVB subtitles (normal) for display on 4:3 aspect ratio monitor";
        case 0x12: return "DVB subtitles (normal) for display on 16:9 aspect ratio monitor";
        case 0x13: return "DVB subtitles (normal) for display on 2.21:1 aspect ratio monitor";
        case 0x14: return "DVB subtitles (normal) for display on a high definition monitor";
        case 0x15: return "DVB subtitles (normal) with plano-stereoscopic disparity";
        case 0x16: return "DVB subtitles (normal) for display on an ultra high definition monitor";
        case 0x20: return "DVB subtitles (for the hard of hearing) with no monitor aspect ratio criticality";
        case 0x21: return "DVB subtitles (for the hard of hearing) for display on 4:3 aspect ratio monitor";
        case 0x22: return "DVB subtitles (for the hard of hearing) for display on 16:9 aspect ratio monitor";
        case 0x23: return "DVB subtitles (for the hard of hearing) for display on 2.21:1 aspect ratio monitor";
        case 0x24: return "DVB subtitles (for the hard of hearing) for display on a high definition monitor";
        case 0x25: return "DVB subtitles (for the hard of hearing) with plano-stereoscopic disparity";
        case 0x26: return "DVB subtitles (for the hard of hearing) for display on an ultra high definition monitor";
        case 0x30: return "open (in-vision) sign language interpretation for the deaf";
        case 0x31: return "closed sign language interpretation for the deaf";
        case 0x40: return "video up-sampled from standard definition source material";
        case 0x80: return "dependent SAOC-DE data stream";
        default: return "subtitles/teletext/VBI";
      }
    case 0x4: return ct < 0x80 ? "AC-3 audio (see AC-3 descriptor)" : "Enhanced AC-3 audio (see E-AC-3 descriptor)";
    case 0x5:
      switch (ct) {
        case 0x01: return "H.264/AVC SD video, 4:3 aspect ratio, 25 Hz";
        case 0x03: return "H.264/AVC SD video, 16:9 aspect ratio, 25 Hz";
        case 0x04: return "H.264/AVC SD video, > 16:9 aspect ratio, 25 Hz";
        case 0x05: return "H.264/AVC SD video, 4:3 aspect ratio, 30 Hz";
        case 0x07: return "H.264/AVC SD video, 16:9 aspect ratio, 30 Hz";
        case 0x08: return "H.264/AVC SD video, > 16:9 aspect ratio, 30 Hz";
        case 0x0B: return "H.264/AVC HD video, 16:9 aspect ratio, 25 Hz";
        case 0x0C: return "H.264/AVC HD video, > 16:9 aspect ratio, 25 Hz";
        case 0x0F: return "H.264/AVC HD video, 16:9 aspect ratio, 30 Hz";
        case 0x10: return "H.264/AVC HD video, > 16:9 aspect ratio, 30 Hz";
        case 0x80: return "H.264/AVC plano-stereoscopic frame compatible HD video, 16:9, 25 Hz, Side-by-Side";
        case 0x81: return "H.264/AVC plano-stereoscopic frame compatible HD video, 16:9, 25 Hz, Top-and-Bottom";
        case 0x82: return "H.264/AVC plano-stereoscopic frame compatible HD video, 16:9, 30 Hz, Side-by-Side";
        case 0x83: return "H.264/AVC stereoscopic frame compatible HD video, 16:9, 30 Hz, Top-and-Bottom";
        case 0x84: return "H.264/MVC dependent view, plano-stereoscopic service compatible video";
        default: return "H.264/AVC video";
      }
    case 0x6:
      switch (ct) {
        case 0x01: return "HE AAC audio, single mono channel";
        case 0x03: return "HE AAC audio, stereo";
        case 0x05: return "HE AAC audio, surround sound";
        case 0x40: return "HE AAC audio description for the visually impaired";
        case 0x41: return "HE AAC audio for the hard of hearing";
        case 0x42: return "HE AAC receiver-mixed supplementary audio";
        case 0x43: return "HE AAC v2 audio, stereo";
        case 0x44: return "HE AAC v2 audio description for the visually impaired";
        case 0x45: return "HE AAC v2 audio for the hard of hearing";
        case 0x46: return "HE AAC v2 receiver-mixed supplementary audio";
        case 0x47: return "HE AAC receiver mix audio description for the visually impaired";
        case 0x48: return "HE AAC broadcaster mix audio description for the visually impaired";
        case 0x49: return "HE AAC v2 receiver mix audio description for the visually impaired";
        case 0x4A: return "HE AAC v2 broadcaster mix audio description for the visually impaired";
        case 0xA0: return "HE AAC, or HE AAC v2 with SAOC-DE ancillary data";
        default: return "HE AAC audio";
      }
    case 0x7: return "DTS/DTS-HD audio";
    case 0x8: return ct == 0x01 ? "DVB SRM data" : "reserved for DVB CPCM";
    case 0x9:
      switch (scExt) {
        case 0x0:
          switch (ct) {
            case 0x00: return "HEVC Main Profile HD video, 50 Hz";
            case 0x01: return "HEVC Main 10 Profile HD video, 50 Hz";
            case 0x02: return "HEVC Main Profile HD video, 60 Hz";
            case 0x03: return "HEVC Main 10 Profile HD video, 60 Hz";
            case 0x04: return "HEVC UHD video, SDR, up to 60 Hz";
            case 0x05: return "HEVC UHD video, SDR, 100/120 Hz (temporal scalability)";
            case 0x06: return "HEVC UHD video, PQ10 HDR, up to 60 Hz";
            case 0x07: return "HEVC UHD video, PQ10 HDR, 100/120 Hz (temporal scalability)";
            case 0x08: return "HEVC UHD video, HLG10 HDR, up to 60 Hz";
            case 0x09: return "HEVC UHD video, HLG10 HDR, 100/120 Hz (temporal scalability)";
            default: return "HEVC video";
          }
        case 0x1:
          switch (ct) {
            case 0x00: return "AC-4 main audio, mono";
            case 0x01: return "AC-4 main audio, mono, dialogue enhancement enabled";
            case 0x02: return "AC-4 main audio, stereo";
            case 0x03: return "AC-4 main audio, stereo, dialogue enhancement enabled";
            case 0x04: return "AC-4 main audio, multichannel";
            case 0x05: return "AC-4 main audio, multichannel, dialogue enhancement enabled";
            case 0x06: return "AC-4 broadcast-mix audio description, mono";
            case 0x08: return "AC-4 broadcast-mix audio description, stereo";
            case 0x0A: return "AC-4 broadcast-mix audio description, multichannel";
            case 0x0C: return "AC-4 receiver-mix audio description, mono";
            case 0x0D: return "AC-4 receiver-mix audio description, stereo";
            case 0x0E: return "AC-4 Part-2";
            case 0x0F: return "MPEG-H Audio LC Profile";
            case 0x10: return "DTS-UHD main audio, mono";
            default: return "AC-4 / MPEG-H / DTS-UHD audio";
          }
        case 0x2:
          switch (ct) {
            case 0x00: return "TTML subtitles";
            default: return "TTML";
          }
        case 0x3:
          switch (ct) {
            case 0x00: return "VVC Main 10 Profile HD video (<= 1080p), SDR";
            case 0x01: return "VVC Main 10 Profile HD video, HDR";
            case 0x02: return "VVC Main 10 Profile UHD video, SDR";
            case 0x03: return "VVC Main 10 Profile UHD video, HDR";
            default: return "VVC video";
          }
        default: return "stream_content 0x9 (extension)";
      }
    case 0xB:
      switch (scExt) {
        case 0xE:
          switch (ct) {
            case 0x00: return "less than 16:9 aspect ratio";
            case 0x01: return "16:9 aspect ratio";
            case 0x02: return "greater than 16:9 aspect ratio";
            case 0x03: return "plano-stereoscopic top and bottom (TaB) frame-packing";
            case 0x04: return "HDR HLG10 (ITU-R BT.2100 HLG)";
            case 0x05: return "HDR PQ10 (ITU-R BT.2100 PQ)";
            case 0x06: return "HDR SL-HDR1";
            default: return "video characteristics";
          }
        case 0xF:
          return "NGA audio (next generation audio) characteristics";
        default: return "stream_content 0xB (extension)";
      }
    default: break;
  }
  if (sc >= 0xC) return "user defined";
  return "reserved";
}

std::string caSystemName(uint16_t id) {
  if (id >= 0x0100 && id <= 0x01FF) return "Mediaguard (SECA/Nagra France)";
  if (id >= 0x0500 && id <= 0x05FF) return "Viaccess";
  if (id >= 0x0600 && id <= 0x06FF) return "Irdeto";
  if (id >= 0x0700 && id <= 0x07FF) return "DigiCipher 2";
  if (id >= 0x0900 && id <= 0x09FF) return "NDS Videoguard";
  if (id >= 0x0B00 && id <= 0x0BFF) return "Conax";
  if (id >= 0x0D00 && id <= 0x0DFF) return "Cryptoworks";
  if (id >= 0x0E00 && id <= 0x0EFF) return "PowerVu";
  if (id >= 0x1000 && id <= 0x10FF) return "RAS (Tandberg)";
  if (id >= 0x1700 && id <= 0x17FF) return "BetaCrypt";
  if (id >= 0x1800 && id <= 0x18FF) return "Nagravision";
  if (id >= 0x2600 && id <= 0x26FF) return "BISS";
  if (id >= 0x4A00 && id <= 0x4AFF) {
    switch (id) {
      case 0x4A20: return "AlphaCrypt";
      case 0x4AD4: return "OmniCrypt";
      case 0x4AE0:
      case 0x4AE1: return "DRE-Crypt";
      case 0x4AEE: return "Bulcrypt";
      default: return "small/misc CA system";
    }
  }
  if (id >= 0x5600 && id <= 0x56FF) return "Verimatrix";
  if (id == 0x0000) return "reserved";
  return "unknown CA system";
}

std::string teletextTypeName(uint8_t t) {
  switch (t) {
    case 0x01: return "initial Teletext page";
    case 0x02: return "Teletext subtitle page";
    case 0x03: return "additional information page";
    case 0x04: return "programme schedule page";
    case 0x05: return "Teletext subtitle page for hearing impaired people";
    default: return "reserved";
  }
}

std::string audioTypeName(uint8_t t) {
  switch (t) {
    case 0x00: return "undefined";
    case 0x01: return "clean effects";
    case 0x02: return "hearing impaired";
    case 0x03: return "visual impaired commentary";
    default: return t >= 0x80 ? "user private" : "reserved";
  }
}

std::string mpegVideoFormatName(uint8_t frc) {
  switch (frc) {
    case 1: return "23.976";
    case 2: return "24";
    case 3: return "25";
    case 4: return "29.97";
    case 5: return "30";
    case 6: return "50";
    case 7: return "59.94";
    case 8: return "60";
    default: return "forbidden";
  }
}

std::string countryCodeString(const uint8_t* p) { return ascii(p, 3); }
std::string languageCodeString(const uint8_t* p) { return ascii(p, 3); }

std::string bcdString(const uint8_t* p, size_t n) {
  std::string s;
  for (size_t i = 0; i < n; ++i) {
    s.push_back(char('0' + ((p[i] >> 4) & 0xF)));
    s.push_back(char('0' + (p[i] & 0xF)));
  }
  return s;
}

}  // namespace ts
}  // namespace mats
