// ATSC (A/65, A/52), SCTE and DVB private (private_data_specifier scoped) descriptors in the 0x80..0xFE range.
#include "DescriptorInternal.h"
#include "mats/core/BitReader.h"
#include "mats/ts/Psip.h"

namespace mats {
namespace ts {
namespace detail {

const char* atscDescriptorName(uint8_t tag) {
  switch (tag) {
    case 0x80: return "stuffing_descriptor";
    case 0x81: return "AC-3_audio_stream_descriptor";
    case 0x86: return "caption_service_descriptor";
    case 0x87: return "content_advisory_descriptor";
    case 0xA0: return "extended_channel_name_descriptor";
    case 0xA1: return "service_location_descriptor";
    case 0xA2: return "time_shifted_service_descriptor";
    case 0xA3: return "component_name_descriptor";
    case 0xA7: return "data_service_descriptor";
    case 0xA8: return "DCC_departing_request_descriptor";
    case 0xA9: return "DCC_arriving_request_descriptor";
    case 0xAA: return "redistribution_control_descriptor";
    case 0xAB: return "genre_descriptor";
    case 0xAD: return "ATSC_private_information_descriptor";
    case 0xB3: return "MPEG-2_AAC_audio? (reserved)";
    case 0xB4: return "module_link_descriptor";
    case 0xB5: return "CRC32_descriptor";
    case 0xB6: return "content_identifier_descriptor";
    case 0xB2: return "enhanced_signaling_descriptor";
    case 0xBB: return "component_list_descriptor";
    case 0xCC: return "E-AC-3_audio_stream_descriptor";
    default: return nullptr;
  }
}

const char* scteDescriptorName(uint8_t tag) {
  switch (tag) {
    case 0x8A: return "cue_identifier_descriptor";
    default: return nullptr;
  }
}

const char* dvbPrivateDescriptorName(uint32_t pds, uint8_t tag) {
  switch (pds) {
    case 0x00000028:  // EICTA
    case 0x0000233A:  // DTG UK
    case 0x00003200:  // Free TV Australia
    case 0x55415441:  // Eutelsat
      switch (tag) {
        case 0x83: return "logical_channel_descriptor";
        case 0x84: return "preferred_name_list_descriptor";
        case 0x85: return "preferred_name_identifier_descriptor";
        case 0x86: return "eacem_stream_identifier_descriptor";
        case 0x88: return "HD_simulcast_logical_channel_descriptor";
        default: return nullptr;
      }
    case 0x00000029:  // NorDig
      switch (tag) {
        case 0x83: return "nordig_logical_channel_descriptor_v1";
        case 0x87: return "nordig_logical_channel_descriptor_v2";
        default: return nullptr;
      }
    case 0x00000002:
    case 0x00000003:
    case 0x00000004:
    case 0x00000009:  // BSkyB
      switch (tag) {
        case 0xB1: return "sky_logical_channel_descriptor";
        case 0xB2: return "sky_service_descriptor";
        default: return nullptr;
      }
    case 0x00000010:  // TPS
      if (tag == 0x83) return "tps_logical_channel_descriptor";
      return nullptr;
    case 0x00000040:  // CI Plus
      if (tag == 0xCE) return "ci_protection_descriptor";
      return nullptr;
    case 0x000000A0:  // Nagravision
    default:
      return nullptr;
  }
}

static const char* genreName(uint8_t g) {
  static const char* names[] = {
      "Education", "Entertainment", "Movie", "News", "Religious", "Sports", "Other", "Action", "Advertisement", "Animated",
      "Anthology", "Automobile", "Awards", "Baseball", "Basketball", "Bulletin", "Business", "Classical", "College",
      "Combat", "Comedy", "Commentary", "Concert", "Consumer", "Contemporary", "Crime", "Dance", "Documentary", "Drama",
      "Elementary", "Erotica", "Exercise", "Fantasy", "Farm", "Fashion", "Fiction", "Food", "Football", "Foreign",
      "Fund Raiser", "Game/Quiz", "Garden", "Golf", "Government", "Health", "High School", "History", "Hobby", "Hockey",
      "Home", "Horror", "Information", "Instruction", "International", "Interview", "Language", "Legal", "Live", "Local",
      "Math", "Medical", "Meeting", "Military", "Miniseries", "Music", "Mystery", "National", "Nature", "Police",
      "Politics", "Premiere", "Prerecorded", "Product", "Professional", "Public", "Racing", "Reading", "Repair", "Repeat",
      "Review", "Romance", "Science", "Series", "Service", "Shopping", "Soap Opera", "Special", "Suspense", "Talk",
      "Technical", "Tennis", "Travel", "Variety", "Video", "Weather", "Western", "Art", "Auto Racing", "Aviation",
      "Biography", "Boating", "Bowling", "Boxing", "Cartoon", "Children", "Classic Film", "Community", "Computers",
      "Country Music", "Court", "Extreme Sports", "Family", "Financial", "Gymnastics", "Headlines", "Horse Racing",
      "Hunting/Fishing/Outdoors", "Independent", "Jazz", "Magazine", "Motorcycle Racing", "Music/Film/Books",
      "News-International", "News-Local", "News-National", "News-Regional", "Olympics", "Original", "Performing Arts",
      "Pets/Animals", "Pop", "Rock & Roll", "Sci-Fi", "Self Improvement", "Sitcom", "Skating", "Skiing", "Soccer",
      "Track/Field", "True", "Volleyball", "Wrestling"};
  if (g < 0x20) return "reserved";
  size_t idx = size_t(g - 0x20);
  if (idx < sizeof(names) / sizeof(names[0])) return names[idx];
  return g >= 0xAE ? "reserved/user" : "reserved";
}

static const char* ac3SampleRateName(int c) {
  switch (c) {
    case 0: return "48 kHz";
    case 1: return "44.1 kHz";
    case 2: return "32 kHz";
    case 4: return "48 or 44.1 kHz";
    case 5: return "48 or 32 kHz";
    case 6: return "44.1 or 32 kHz";
    case 7: return "48, 44.1 or 32 kHz";
    default: return "reserved";
  }
}
static const char* ac3NumChannelsName(int c) {
  switch (c) {
    case 0: return "1 + 1";
    case 1: return "1/0";
    case 2: return "2/0";
    case 3: return "3/0";
    case 4: return "2/1";
    case 5: return "3/1";
    case 6: return "2/2";
    case 7: return "3/2";
    case 8: return "1";
    case 9: return "<= 2";
    case 10: return "<= 3";
    case 11: return "<= 4";
    case 12: return "<= 5";
    case 13: return "<= 6";
    default: return "reserved";
  }
}
static const char* ac3BsmodName(int m, int acmod) {
  switch (m) {
    case 0: return "complete main (CM)";
    case 1: return "music and effects (ME)";
    case 2: return "visually impaired (VI)";
    case 3: return "hearing impaired (HI)";
    case 4: return "dialogue (D)";
    case 5: return "commentary (C)";
    case 6: return "emergency (E)";
    default: return acmod == 1 ? "voice over (VO)" : "karaoke";
  }
}
static int ac3BitrateKbps(int code) {
  static const int rates[] = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640};
  if (code >= 0 && code < 19) return rates[code];
  return 0;
}

bool decodeAtscDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info) {
  ByteView p = d.payload();
  const uint8_t* b = p.data;
  const size_t n = p.size;
  Json& f = info.fields;
  auto need = [&](size_t k) {
    if (n < k) {
      info.valid = false;
      return false;
    }
    return true;
  };
  const bool pmtCtx = ctx.table == TableContext::Mpeg;
  switch (d.tag) {
    case 0x80:
      if (!pmtCtx || ctx.registration == 0x41563031 /*AV01*/) {
        if (pmtCtx) {  // AV1 video descriptor (AV1 in MPEG-2 TS spec)
          if (!need(4)) return true;
          info.name = "AV1_video_descriptor";
          f["version"] = int(b[0] & 0x7F);
          f["seq_profile"] = int(b[1] >> 5);
          f["seq_level_idx_0"] = int(b[1] & 0x1F);
          f["seq_tier_0"] = (b[2] & 0x80) != 0;
          f["high_bitdepth"] = (b[2] & 0x40) != 0;
          f["twelve_bit"] = (b[2] & 0x20) != 0;
          f["monochrome"] = (b[2] & 0x10) != 0;
          f["chroma_subsampling_x"] = (b[2] & 0x08) != 0;
          f["chroma_subsampling_y"] = (b[2] & 0x04) != 0;
          f["chroma_sample_position"] = int(b[2] & 3);
          f["hdr_wcg_idc"] = int(b[3] >> 6);
          f["initial_presentation_delay_present"] = (b[3] & 0x10) != 0;
          if (b[3] & 0x10) f["initial_presentation_delay_minus_one"] = int(b[3] & 0x0F);
          return true;
        }
        return true;  // ATSC stuffing
      }
      return false;
    case 0x81: {  // AC-3 audio stream descriptor (A/52 Annex A)
      if (pmtCtx && !(ctx.registration == 0x41432D33 || ctx.streamType == 0x81 || ctx.streamType == 0x87 || ctx.streamType == 0x06)) return false;
      if (!need(3)) return true;
      info.name = "ATSC_AC-3_audio_descriptor";
      BitReader br(b, n);
      int src = int(br.u(3));
      f["sample_rate_code"] = int(src);
      f["sample_rate"] = ac3SampleRateName(src);
      f["bsid"] = int(br.u(5));
      int brc = int(br.u(6));
      f["bit_rate_code"] = brc;
      bool upper = (brc & 0x20) != 0;
      int kbps = ac3BitrateKbps(brc & 0x1F);
      f["bit_rate_kbps"] = kbps;
      f["bit_rate_is_upper_limit"] = upper;
      int sm = int(br.u(2));
      f["surround_mode"] = sm == 0 ? "not indicated" : (sm == 1 ? "not Dolby surround" : (sm == 2 ? "Dolby surround encoded" : "reserved"));
      int bsmod = int(br.u(3));
      int nch = int(br.u(4));
      f["bsmod"] = bsmod;
      f["bsmod_name"] = ac3BsmodName(bsmod, nch);
      f["num_channels"] = ac3NumChannelsName(nch);
      f["full_svc"] = br.flag();
      if (br.bitsLeft() >= 8) f["langcod"] = int(br.u(8));
      if (nch == 0 && br.bitsLeft() >= 8) f["langcod2"] = int(br.u(8));
      if (br.bitsLeft() >= 8) {
        if (bsmod < 2) {
          f["mainid"] = int(br.u(3));
          f["priority"] = int(br.u(2));
          br.skip(3);
        } else {
          f["asvcflags"] = hex8(br.u(8));
        }
      }
      if (br.bitsLeft() >= 8) {
        int textlen = int(br.u(7));
        bool latin1 = br.flag();
        if (textlen > 0 && br.bitsLeft() >= size_t(textlen) * 8) {
          std::string txt;
          if (latin1) {
            for (int i = 0; i < textlen; ++i) txt.push_back(char(br.u(8)));
          } else {
            for (int i = 0; i + 1 < textlen; i += 2) {
              uint32_t cp = br.u(16);
              if (cp < 0x80) txt.push_back(char(cp));
              else txt += "?";
            }
          }
          f["text"] = txt;
        }
      }
      if (br.bitsLeft() >= 8) {
        bool l1 = br.flag(), l2 = br.flag();
        br.skip(6);
        if (l1 && br.bitsLeft() >= 24) {
          std::string s;
          for (int i = 0; i < 3; ++i) s.push_back(char(br.u(8)));
          f["language"] = s;
        }
        if (l2 && br.bitsLeft() >= 24) {
          std::string s;
          for (int i = 0; i < 3; ++i) s.push_back(char(br.u(8)));
          f["language_2"] = s;
        }
      }
      info.summary = strf("AC-3 %s %s %d kbit/s", ac3NumChannelsName(nch), ac3SampleRateName(src), kbps);
      return true;
    }
    case 0x86: {  // caption_service
      if (!need(1)) return true;
      info.name = "caption_service_descriptor";
      int ns = b[0] & 0x1F;
      Json arr = Json::array();
      for (int k = 0; k < ns && 1 + size_t(k) * 6 + 6 <= n; ++k) {
        const uint8_t* e = b + 1 + size_t(k) * 6;
        Json s = Json::object();
        s["language"] = languageCodeString(e);
        bool digital = (e[3] & 0x80) != 0;
        s["digital_cc"] = digital;
        if (digital) s["caption_service_number"] = int(e[3] & 0x3F);
        else s["line21_field"] = int(e[3] & 1);
        s["easy_reader"] = (e[4] & 0x80) != 0;
        s["wide_aspect_ratio"] = (e[4] & 0x40) != 0;
        arr.push_back(s);
      }
      f["services"] = arr;
      info.summary = strf("%d caption services", ns);
      return true;
    }
    case 0x87: {  // content_advisory
      if (!need(1)) return true;
      info.name = "content_advisory_descriptor";
      int rc = b[0] & 0x3F;
      Json regions = Json::array();
      size_t i = 1;
      for (int k = 0; k < rc && i + 2 <= n; ++k) {
        Json r = Json::object();
        r["rating_region"] = int(b[i]);
        int rd = b[i + 1];
        i += 2;
        Json dims = Json::array();
        for (int q = 0; q < rd && i + 2 <= n; ++q) {
          Json dd = Json::object();
          dd["rating_dimension"] = int(b[i]);
          dd["rating_value"] = int(b[i + 1] & 0x0F);
          dims.push_back(dd);
          i += 2;
        }
        r["dimensions"] = dims;
        if (i < n) {
          size_t tl = b[i++];
          if (i + tl <= n) r["rating_description"] = atscMultipleString(b + i, tl);
          i += tl;
        }
        regions.push_back(r);
      }
      f["regions"] = regions;
      return true;
    }
    case 0xA0: {
      info.name = "extended_channel_name_descriptor";
      Json det;
      std::string s = atscMultipleString(b, n, nullptr, &det);
      f["long_channel_name"] = s;
      f["strings"] = det;
      info.summary = s;
      return true;
    }
    case 0xA1: {  // service_location
      if (!need(3)) return true;
      info.name = "service_location_descriptor";
      f["PCR_PID"] = hex16(rd16(b) & 0x1FFF);
      int ne = b[2];
      Json arr = Json::array();
      for (int k = 0; k < ne && 3 + size_t(k) * 6 + 6 <= n; ++k) {
        const uint8_t* e = b + 3 + size_t(k) * 6;
        Json s = Json::object();
        s["stream_type"] = hex8(e[0]);
        s["elementary_PID"] = hex16(rd16(e + 1) & 0x1FFF);
        s["language"] = languageCodeString(e + 3);
        arr.push_back(s);
      }
      f["elements"] = arr;
      return true;
    }
    case 0xA2: {  // time_shifted_service
      if (!need(1)) return true;
      info.name = "time_shifted_service_descriptor";
      int ns = b[0] & 0x1F;
      Json arr = Json::array();
      for (int k = 0; k < ns && 1 + size_t(k) * 5 + 5 <= n; ++k) {
        const uint8_t* e = b + 1 + size_t(k) * 5;
        Json s = Json::object();
        s["time_shift_minutes"] = int(rd16(e) & 0x3FF);
        uint32_t v = rd24(e + 2);
        s["major_channel_number"] = int((v >> 10) & 0x3FF);
        s["minor_channel_number"] = int(v & 0x3FF);
        arr.push_back(s);
      }
      f["services"] = arr;
      return true;
    }
    case 0xA3: {
      info.name = "component_name_descriptor";
      std::string s = atscMultipleString(b, n);
      f["component_name"] = s;
      info.summary = s;
      return true;
    }
    case 0xA8:
    case 0xA9: {
      if (!need(2)) return true;
      f["dcc_request_type"] = int(b[0]);
      size_t tl = b[1];
      if (2 + tl <= n) f["text"] = atscMultipleString(b + 2, tl);
      return true;
    }
    case 0xAA: {
      info.name = "redistribution_control_descriptor";
      f["rc_information"] = toHex(b, n);
      return true;
    }
    case 0xAB: {
      if (!need(1)) return true;
      info.name = "genre_descriptor";
      int ac = b[0] & 0x1F;
      Json arr = Json::array();
      std::string sum;
      for (int k = 0; k < ac && 1 + size_t(k) < n; ++k) {
        Json g = Json::object();
        g["attribute"] = hex8(b[1 + k]);
        g["name"] = genreName(b[1 + k]);
        arr.push_back(g);
        if (!sum.empty()) sum += ", ";
        sum += genreName(b[1 + k]);
      }
      f["genres"] = arr;
      info.summary = sum;
      return true;
    }
    case 0xAD: {
      if (!need(4)) return true;
      info.name = "ATSC_private_information_descriptor";
      f["format_identifier"] = fourccString(rd32(b));
      if (n > 4) f["private_data"] = toHex(b + 4, n - 4);
      return true;
    }
    case 0xB2: {
      if (!pmtCtx && ctx.table != TableContext::Atsc) return false;
      info.name = "enhanced_signaling_descriptor";
      f["data"] = toHex(b, n);
      return true;
    }
    case 0xCC: {  // E-AC-3 audio stream descriptor (A/52 Annex G)
      if (pmtCtx && !(ctx.streamType == 0x87 || ctx.registration == 0x45414333 /*EAC3*/)) return false;
      if (!need(2)) return true;
      info.name = "ATSC_E-AC-3_audio_descriptor";
      uint8_t fl = b[0];
      bool bsidF = (fl & 0x40) != 0, mainidF = (fl & 0x20) != 0, asvcF = (fl & 0x10) != 0;
      f["mixinfoexists"] = (fl & 0x08) != 0;
      bool s1 = (fl & 0x04) != 0, s2 = (fl & 0x02) != 0, s3 = (fl & 0x01) != 0;
      f["full_service"] = (b[1] & 0x40) != 0;
      f["audio_service_type"] = ac3BsmodName((b[1] >> 3) & 7, 0);
      int nch = b[1] & 7;
      const char* ncn[] = {"mono", "1+1", "2 channel", "2 channel Dolby surround", "multichannel (>2)", "multichannel (>5.1)", "multiple substreams", "reserved"};
      f["number_of_channels"] = ncn[nch];
      size_t i = 2;
      bool langF = false, lang2F = false;
      if (i < n) {
        langF = (b[i] & 0x80) != 0;
        lang2F = (b[i] & 0x40) != 0;
        if (bsidF) f["bsid"] = int(b[i] & 0x1F);
        ++i;
      }
      if (mainidF && i < n) {
        f["priority"] = int((b[i] >> 3) & 3);
        f["mainid"] = int(b[i] & 7);
        ++i;
      }
      if (asvcF && i < n) f["asvc"] = hex8(b[i++]);
      if (s1 && i < n) f["substream1"] = hex8(b[i++]);
      if (s2 && i < n) f["substream2"] = hex8(b[i++]);
      if (s3 && i < n) f["substream3"] = hex8(b[i++]);
      if (langF && i + 3 <= n) {
        f["language"] = languageCodeString(b + i);
        i += 3;
      }
      if (lang2F && i + 3 <= n) {
        f["language_2"] = languageCodeString(b + i);
        i += 3;
      }
      if (s1 && i + 3 <= n) {
        f["substream1_lang"] = languageCodeString(b + i);
        i += 3;
      }
      if (s2 && i + 3 <= n) {
        f["substream2_lang"] = languageCodeString(b + i);
        i += 3;
      }
      if (s3 && i + 3 <= n) {
        f["substream3_lang"] = languageCodeString(b + i);
        i += 3;
      }
      if (i < n) f["additional_info"] = toHex(b + i, n - i);
      return true;
    }
    default:
      return false;
  }
}

bool decodeScteDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info) {
  (void)ctx;
  ByteView p = d.payload();
  Json& f = info.fields;
  switch (d.tag) {
    case 0x8A: {  // cue_identifier (SCTE 35)
      if (p.size < 1) {
        info.valid = false;
        return true;
      }
      info.name = "cue_identifier_descriptor";
      uint8_t t = p[0];
      f["cue_stream_type"] = hex8(t);
      const char* nm = "reserved";
      switch (t) {
        case 0x00: nm = "splice_insert, splice_null, splice_schedule"; break;
        case 0x01: nm = "all commands"; break;
        case 0x02: nm = "segmentation"; break;
        case 0x03: nm = "tiered splicing"; break;
        case 0x04: nm = "tiered segmentation"; break;
        default: if (t >= 0x80) nm = "user defined"; break;
      }
      f["cue_stream_type_name"] = nm;
      info.summary = nm;
      return true;
    }
    default:
      return false;
  }
}

bool decodeDvbPrivateDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info) {
  ByteView p = d.payload();
  const uint8_t* b = p.data;
  const size_t n = p.size;
  Json& f = info.fields;
  const uint32_t pds = ctx.privateDataSpecifier;
  const bool eicta = pds == 0x00000028 || pds == 0x0000233A || pds == 0x00003200 || pds == 0x55415441;
  const bool nordig = pds == 0x00000029;
  if ((eicta && (d.tag == 0x83 || d.tag == 0x88)) || (nordig && d.tag == 0x83)) {
    Json arr = Json::array();
    for (size_t i = 0; i + 4 <= n; i += 4) {
      Json e = Json::object();
      e["service_id"] = int(rd16(b + i));
      e["visible_service"] = (b[i + 2] & 0x80) != 0;
      e["logical_channel_number"] = nordig ? int(rd16(b + i + 2) & 0x3FFF) : int(rd16(b + i + 2) & 0x3FF);
      arr.push_back(e);
    }
    f["channels"] = arr;
    info.summary = strf("%d LCN entries", int(n / 4));
    return true;
  }
  if (nordig && d.tag == 0x87) {  // NorDig LCN v2
    Json lists = Json::array();
    size_t i = 0;
    while (i + 2 <= n) {
      Json l = Json::object();
      l["channel_list_id"] = int(b[i]);
      size_t nl = b[i + 1];
      i += 2;
      if (i + nl + 4 > n) break;
      l["channel_list_name"] = dvbText(b + i, nl);
      i += nl;
      l["country_code"] = countryCodeString(b + i);
      i += 3;
      size_t ll = b[i++];
      Json ch = Json::array();
      for (size_t k = 0; k + 4 <= ll && i + k + 4 <= n; k += 4) {
        Json e = Json::object();
        e["service_id"] = int(rd16(b + i + k));
        e["visible_service"] = (b[i + k + 2] & 0x80) != 0;
        e["logical_channel_number"] = int(rd16(b + i + k + 2) & 0x3FF);
        ch.push_back(e);
      }
      l["channels"] = ch;
      i += ll;
      lists.push_back(l);
    }
    f["channel_lists"] = lists;
    return true;
  }
  if (eicta && d.tag == 0x84) {  // preferred_name_list
    Json arr = Json::array();
    size_t i = 0;
    while (i + 4 <= n) {
      Json e = Json::object();
      e["language"] = languageCodeString(b + i);
      int cnt = b[i + 3];
      i += 4;
      Json names = Json::array();
      for (int k = 0; k < cnt && i + 2 <= n; ++k) {
        Json nm = Json::object();
        nm["name_id"] = int(b[i]);
        size_t l = b[i + 1];
        i += 2;
        if (i + l > n) break;
        nm["name"] = dvbText(b + i, l);
        i += l;
        names.push_back(nm);
      }
      e["names"] = names;
      arr.push_back(e);
    }
    f["entries"] = arr;
    return true;
  }
  if (eicta && d.tag == 0x85) {
    if (n < 1) {
      info.valid = false;
      return true;
    }
    f["name_id"] = int(b[0]);
    return true;
  }
  if (eicta && d.tag == 0x86) {
    if (n < 1) {
      info.valid = false;
      return true;
    }
    f["version_byte"] = int(b[0]);
    return true;
  }
  return false;
}

}  // namespace detail
}  // namespace ts
}  // namespace mats
