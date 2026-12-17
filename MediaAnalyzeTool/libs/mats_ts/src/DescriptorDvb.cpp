// DVB SI descriptors (EN 300 468) 0x40..0x7E and extension descriptor 0x7F.
#include "DescriptorInternal.h"
#include "mats/core/BitReader.h"
#include "mats/core/Time.h"

namespace mats {
namespace ts {
namespace detail {

const char* dvbDescriptorName(uint8_t tag) {
  switch (tag) {
    case 0x40: return "network_name_descriptor";
    case 0x41: return "service_list_descriptor";
    case 0x42: return "stuffing_descriptor";
    case 0x43: return "satellite_delivery_system_descriptor";
    case 0x44: return "cable_delivery_system_descriptor";
    case 0x45: return "VBI_data_descriptor";
    case 0x46: return "VBI_teletext_descriptor";
    case 0x47: return "bouquet_name_descriptor";
    case 0x48: return "service_descriptor";
    case 0x49: return "country_availability_descriptor";
    case 0x4A: return "linkage_descriptor";
    case 0x4B: return "NVOD_reference_descriptor";
    case 0x4C: return "time_shifted_service_descriptor";
    case 0x4D: return "short_event_descriptor";
    case 0x4E: return "extended_event_descriptor";
    case 0x4F: return "time_shifted_event_descriptor";
    case 0x50: return "component_descriptor";
    case 0x51: return "mosaic_descriptor";
    case 0x52: return "stream_identifier_descriptor";
    case 0x53: return "CA_identifier_descriptor";
    case 0x54: return "content_descriptor";
    case 0x55: return "parental_rating_descriptor";
    case 0x56: return "teletext_descriptor";
    case 0x57: return "telephone_descriptor";
    case 0x58: return "local_time_offset_descriptor";
    case 0x59: return "subtitling_descriptor";
    case 0x5A: return "terrestrial_delivery_system_descriptor";
    case 0x5B: return "multilingual_network_name_descriptor";
    case 0x5C: return "multilingual_bouquet_name_descriptor";
    case 0x5D: return "multilingual_service_name_descriptor";
    case 0x5E: return "multilingual_component_descriptor";
    case 0x5F: return "private_data_specifier_descriptor";
    case 0x60: return "service_move_descriptor";
    case 0x61: return "short_smoothing_buffer_descriptor";
    case 0x62: return "frequency_list_descriptor";
    case 0x63: return "partial_transport_stream_descriptor";
    case 0x64: return "data_broadcast_descriptor";
    case 0x65: return "scrambling_descriptor";
    case 0x66: return "data_broadcast_id_descriptor";
    case 0x67: return "transport_stream_descriptor";
    case 0x68: return "DSNG_descriptor";
    case 0x69: return "PDC_descriptor";
    case 0x6A: return "AC-3_descriptor";
    case 0x6B: return "ancillary_data_descriptor";
    case 0x6C: return "cell_list_descriptor";
    case 0x6D: return "cell_frequency_link_descriptor";
    case 0x6E: return "announcement_support_descriptor";
    case 0x6F: return "application_signalling_descriptor";
    case 0x70: return "adaptation_field_data_descriptor";
    case 0x71: return "service_identifier_descriptor";
    case 0x72: return "service_availability_descriptor";
    case 0x73: return "default_authority_descriptor";
    case 0x74: return "related_content_descriptor";
    case 0x75: return "TVA_id_descriptor";
    case 0x76: return "content_identifier_descriptor";
    case 0x77: return "time_slice_fec_identifier_descriptor";
    case 0x78: return "ECM_repetition_rate_descriptor";
    case 0x79: return "S2_satellite_delivery_system_descriptor";
    case 0x7A: return "enhanced_AC-3_descriptor";
    case 0x7B: return "DTS_descriptor";
    case 0x7C: return "AAC_descriptor";
    case 0x7D: return "XAIT_location_descriptor";
    case 0x7E: return "FTA_content_management_descriptor";
    case 0x7F: return "extension_descriptor";
    default: return nullptr;
  }
}

const char* dvbExtensionDescriptorName(uint8_t t) {
  switch (t) {
    case 0x00: return "image_icon_descriptor";
    case 0x01: return "cpcm_delivery_signalling_descriptor";
    case 0x02: return "CP_descriptor";
    case 0x03: return "CP_identifier_descriptor";
    case 0x04: return "T2_delivery_system_descriptor";
    case 0x05: return "SH_delivery_system_descriptor";
    case 0x06: return "supplementary_audio_descriptor";
    case 0x07: return "network_change_notify_descriptor";
    case 0x08: return "message_descriptor";
    case 0x09: return "target_region_descriptor";
    case 0x0A: return "target_region_name_descriptor";
    case 0x0B: return "service_relocated_descriptor";
    case 0x0C: return "XAIT_PID_descriptor";
    case 0x0D: return "C2_delivery_system_descriptor";
    case 0x0E: return "DTS-HD_audio_stream_descriptor";
    case 0x0F: return "DTS_Neural_descriptor";
    case 0x10: return "video_depth_range_descriptor";
    case 0x11: return "T2MI_descriptor";
    case 0x13: return "URI_linkage_descriptor";
    case 0x14: return "CI_ancillary_data_descriptor";
    case 0x15: return "AC-4_descriptor";
    case 0x16: return "C2_bundle_delivery_system_descriptor";
    case 0x17: return "S2X_satellite_delivery_system_descriptor";
    case 0x18: return "protection_message_descriptor";
    case 0x19: return "audio_preselection_descriptor";
    case 0x20: return "TTML_subtitling_descriptor";
    case 0x21: return "DTS-UHD_descriptor";
    case 0x22: return "service_prominence_descriptor";
    case 0x23: return "vvc_subpictures_descriptor";
    case 0x24: return "S2Xv2_satellite_delivery_system_descriptor";
    default: return nullptr;
  }
}

static const char* polarizationName(int p) {
  switch (p) {
    case 0: return "linear horizontal";
    case 1: return "linear vertical";
    case 2: return "circular left";
    default: return "circular right";
  }
}
static const char* fecInnerName(int f) {
  switch (f) {
    case 0: return "not defined";
    case 1: return "1/2";
    case 2: return "2/3";
    case 3: return "3/4";
    case 4: return "5/6";
    case 5: return "7/8";
    case 6: return "8/9";
    case 7: return "3/5";
    case 8: return "4/5";
    case 9: return "9/10";
    case 15: return "none";
    default: return "reserved";
  }
}
static const char* satModulationName(int sys, int m) {
  if (sys == 0) {
    switch (m) {
      case 0: return "auto";
      case 1: return "QPSK";
      case 2: return "8PSK";
      case 3: return "16-QAM";
      default: break;
    }
  } else {
    switch (m) {
      case 0: return "auto";
      case 1: return "QPSK";
      case 2: return "8PSK";
      case 3: return "16-APSK";
      default: break;
    }
  }
  return "?";
}
static const char* cableModulationName(int m) {
  switch (m) {
    case 0: return "not defined";
    case 1: return "16-QAM";
    case 2: return "32-QAM";
    case 3: return "64-QAM";
    case 4: return "128-QAM";
    case 5: return "256-QAM";
    default: return "reserved";
  }
}
static const char* terrBandwidthName(int b) {
  switch (b) {
    case 0: return "8 MHz";
    case 1: return "7 MHz";
    case 2: return "6 MHz";
    case 3: return "5 MHz";
    default: return "reserved";
  }
}
static const char* terrConstellationName(int c) {
  switch (c) {
    case 0: return "QPSK";
    case 1: return "16-QAM";
    case 2: return "64-QAM";
    default: return "reserved";
  }
}
static const char* terrHierarchyName(int h) {
  switch (h) {
    case 0: return "non-hierarchical, native interleaver";
    case 1: return "alpha=1, native interleaver";
    case 2: return "alpha=2, native interleaver";
    case 3: return "alpha=4, native interleaver";
    case 4: return "non-hierarchical, in-depth interleaver";
    case 5: return "alpha=1, in-depth interleaver";
    case 6: return "alpha=2, in-depth interleaver";
    default: return "alpha=4, in-depth interleaver";
  }
}
static const char* terrCodeRateName(int r) {
  switch (r) {
    case 0: return "1/2";
    case 1: return "2/3";
    case 2: return "3/4";
    case 3: return "5/6";
    case 4: return "7/8";
    default: return "reserved";
  }
}
static const char* terrGuardName(int g) {
  switch (g) {
    case 0: return "1/32";
    case 1: return "1/16";
    case 2: return "1/8";
    default: return "1/4";
  }
}
static const char* terrModeName(int m) {
  switch (m) {
    case 0: return "2k";
    case 1: return "8k";
    case 2: return "4k";
    default: return "reserved";
  }
}
static const char* t2BandwidthName(int b) {
  switch (b) {
    case 0: return "8 MHz";
    case 1: return "7 MHz";
    case 2: return "6 MHz";
    case 3: return "5 MHz";
    case 4: return "10 MHz";
    case 5: return "1.712 MHz";
    default: return "reserved";
  }
}
static const char* t2GuardName(int g) {
  switch (g) {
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
static const char* t2ModeName(int m) {
  switch (m) {
    case 0: return "2k";
    case 1: return "8k";
    case 2: return "4k";
    case 3: return "1k";
    case 4: return "16k";
    case 5: return "32k";
    default: return "reserved";
  }
}
static const char* rollOffName(int r) {
  switch (r) {
    case 0: return "0.35";
    case 1: return "0.25";
    case 2: return "0.20";
    default: return "reserved";
  }
}
static const char* dataBroadcastIdName(uint16_t id) {
  switch (id) {
    case 0x0001: return "Data pipe";
    case 0x0002: return "Asynchronous data stream";
    case 0x0003: return "Synchronous data stream";
    case 0x0004: return "Synchronised data stream";
    case 0x0005: return "Multi protocol encapsulation";
    case 0x0006: return "Data Carousel";
    case 0x0007: return "Object Carousel";
    case 0x0008: return "DVB ATM streams";
    case 0x0009: return "Higher Protocols based on asynchronous data streams";
    case 0x000A: return "System Software Update service";
    case 0x000B: return "IP/MAC Notification service";
    case 0x00F0: return "MHP Object Carousel";
    case 0x00F1: return "MHP Multiprotocol Encapsulation";
    case 0x0123: return "HbbTV carousel";
    default: return id >= 0x0100 ? "user defined" : "reserved";
  }
}

bool decodeDvbDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info) {
  (void)ctx;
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
  switch (d.tag) {
    case 0x40:  // network_name
    case 0x47:  // bouquet_name
    case 0x68:  // DSNG
    {
      std::string s = dvbText(b, n);
      f["name"] = s;
      info.summary = s;
      return true;
    }
    case 0x41: {  // service_list
      Json arr = Json::array();
      for (size_t i = 0; i + 3 <= n; i += 3) {
        Json e = Json::object();
        e["service_id"] = int(rd16(b + i));
        e["service_type"] = hex8(b[i + 2]);
        e["service_type_name"] = serviceTypeName(b[i + 2]);
        arr.push_back(e);
      }
      f["services"] = arr;
      info.summary = strf("%d services", int(n / 3));
      return true;
    }
    case 0x42: return true;  // stuffing
    case 0x43: {             // satellite_delivery_system
      if (!need(11)) return true;
      std::string freq = bcdString(b, 4);  // GHz: 3 digits . 5 digits
      f["frequency_ghz"] = freq.substr(0, 3) + "." + freq.substr(3);
      std::string orb = bcdString(b + 4, 2);
      bool east = (b[6] & 0x80) != 0;
      f["orbital_position"] = orb.substr(0, 3) + "." + orb.substr(3) + (east ? " E" : " W");
      int pol = (b[6] >> 5) & 3;
      f["polarization"] = polarizationName(pol);
      int sys = (b[6] >> 2) & 1;
      int ro = (b[6] >> 3) & 3;
      f["modulation_system"] = sys ? "DVB-S2" : "DVB-S";
      if (sys) f["roll_off"] = rollOffName(ro);
      int mod = b[6] & 3;
      f["modulation_type"] = satModulationName(sys, mod);
      std::string sr = bcdString(b + 7, 4).substr(0, 7);
      f["symbol_rate_msps"] = sr.substr(0, 3) + "." + sr.substr(3);
      f["FEC_inner"] = fecInnerName(b[10] & 0x0F);
      info.summary = f["frequency_ghz"].asString() + " GHz " + std::string(polarizationName(pol)) + " " +
                     f["symbol_rate_msps"].asString() + " Msym/s " + f["modulation_system"].asString();
      return true;
    }
    case 0x44: {  // cable_delivery_system
      if (!need(11)) return true;
      std::string freq = bcdString(b, 4);  // MHz: 4 . 4
      f["frequency_mhz"] = freq.substr(0, 4) + "." + freq.substr(4);
      int fo = b[5] & 0x0F;
      f["FEC_outer"] = fo == 2 ? "RS(204/188)" : (fo == 1 ? "none" : "not defined");
      f["modulation"] = cableModulationName(b[6]);
      std::string sr = bcdString(b + 7, 4).substr(0, 7);
      f["symbol_rate_msps"] = sr.substr(0, 3) + "." + sr.substr(3);
      f["FEC_inner"] = fecInnerName(b[10] & 0x0F);
      info.summary = f["frequency_mhz"].asString() + " MHz " + f["modulation"].asString() + " " + f["symbol_rate_msps"].asString() + " Msym/s";
      return true;
    }
    case 0x45: {  // VBI_data
      Json arr = Json::array();
      size_t i = 0;
      while (i + 2 <= n) {
        Json e = Json::object();
        uint8_t id = b[i];
        size_t len = b[i + 1];
        e["data_service_id"] = int(id);
        const char* nm = "reserved";
        switch (id) {
          case 1: nm = "EBU teletext"; break;
          case 2: nm = "inverted teletext"; break;
          case 4: nm = "VPS"; break;
          case 5: nm = "WSS"; break;
          case 6: nm = "closed captioning"; break;
          case 7: nm = "monochrome 4:2:2 samples"; break;
          default: break;
        }
        e["name"] = nm;
        i += 2;
        if (i + len > n) break;
        if (id >= 1 && id <= 7) {
          Json lines = Json::array();
          for (size_t k = 0; k < len; ++k) {
            Json l = Json::object();
            l["field_parity"] = int((b[i + k] >> 5) & 1);
            l["line_offset"] = int(b[i + k] & 0x1F);
            lines.push_back(l);
          }
          e["lines"] = lines;
        } else {
          e["data"] = toHex(b + i, len);
        }
        i += len;
        arr.push_back(e);
      }
      f["services"] = arr;
      return true;
    }
    case 0x46:    // VBI_teletext
    case 0x56: {  // teletext
      Json arr = Json::array();
      std::string sum;
      for (size_t i = 0; i + 5 <= n; i += 5) {
        Json e = Json::object();
        e["language"] = languageCodeString(b + i);
        uint8_t type = uint8_t(b[i + 3] >> 3);
        int mag = b[i + 3] & 7;
        e["teletext_type"] = int(type);
        e["teletext_type_name"] = teletextTypeName(type);
        e["magazine_number"] = mag;
        e["page_number"] = strf("%02X", b[i + 4]);
        e["page"] = strf("%d%02X", mag == 0 ? 8 : mag, b[i + 4]);
        arr.push_back(e);
        if (!sum.empty()) sum += ", ";
        sum += languageCodeString(b + i) + " p" + e["page"].asString();
      }
      f["entries"] = arr;
      info.summary = sum;
      return true;
    }
    case 0x48: {  // service
      if (!need(3)) return true;
      f["service_type"] = hex8(b[0]);
      f["service_type_name"] = serviceTypeName(b[0]);
      size_t i = 1;
      size_t pl = b[i++];
      if (i + pl > n) {
        info.valid = false;
        return true;
      }
      std::string prov = dvbText(b + i, pl);
      i += pl;
      if (i >= n) {
        info.valid = false;
        return true;
      }
      size_t nl = b[i++];
      if (i + nl > n) {
        info.valid = false;
        return true;
      }
      std::string name = dvbText(b + i, nl);
      f["provider_name"] = prov;
      f["service_name"] = name;
      info.summary = name + " (" + prov + ")";
      return true;
    }
    case 0x49: {  // country_availability
      if (!need(1)) return true;
      f["country_availability_flag"] = (b[0] & 0x80) != 0;
      Json arr = Json::array();
      for (size_t i = 1; i + 3 <= n; i += 3) arr.push_back(countryCodeString(b + i));
      f["countries"] = arr;
      return true;
    }
    case 0x4A: {  // linkage
      if (!need(7)) return true;
      f["transport_stream_id"] = int(rd16(b));
      f["original_network_id"] = int(rd16(b + 2));
      f["service_id"] = int(rd16(b + 4));
      uint8_t lt = b[6];
      f["linkage_type"] = hex8(lt);
      f["linkage_type_name"] = linkageTypeName(lt);
      size_t i = 7;
      if (lt == 0x08) {
        if (!need(8)) return true;
        int hot = b[7] >> 4;
        int origin = b[7] & 1;
        f["hand-over_type"] = hot;
        f["origin_type"] = origin ? "SDT" : "NIT";
        i = 8;
        if (hot >= 1 && hot <= 3) {
          if (!need(i + 2)) return true;
          f["network_id"] = int(rd16(b + i));
          i += 2;
        }
        if (origin == 0) {
          if (!need(i + 2)) return true;
          f["initial_service_id"] = int(rd16(b + i));
          i += 2;
        }
      } else if (lt == 0x0D) {
        if (!need(10)) return true;
        f["target_event_id"] = int(rd16(b + 7));
        f["target_listed"] = (b[9] & 0x80) != 0;
        f["event_simulcast"] = (b[9] & 0x40) != 0;
        i = 10;
      } else if (lt >= 0x0E && lt <= 0x1F) {
        if (!need(8)) return true;
        size_t loopLen = b[7];
        i = 8;
        size_t end = i + loopLen;
        if (end > n) {
          info.valid = false;
          return true;
        }
        Json arr = Json::array();
        while (i + 3 <= end) {
          Json e = Json::object();
          e["target_event_id"] = int(rd16(b + i));
          uint8_t fl = b[i + 2];
          e["target_listed"] = (fl & 0x80) != 0;
          e["event_simulcast"] = (fl & 0x40) != 0;
          e["link_type"] = int((fl >> 4) & 3);
          int tit = (fl >> 2) & 3;
          e["target_id_type"] = tit;
          bool onidF = (fl & 2) != 0, sidF = (fl & 1) != 0;
          i += 3;
          if (tit == 3) {
            if (i + 2 > end) break;
            e["user_defined_id"] = int(rd16(b + i));
            i += 2;
          } else {
            if (tit == 1) {
              if (i + 2 > end) break;
              e["target_transport_stream_id"] = int(rd16(b + i));
              i += 2;
            }
            if (onidF) {
              if (i + 2 > end) break;
              e["target_original_network_id"] = int(rd16(b + i));
              i += 2;
            }
            if (sidF) {
              if (i + 2 > end) break;
              e["target_service_id"] = int(rd16(b + i));
              i += 2;
            }
          }
          arr.push_back(e);
        }
        f["extended_event_linkage"] = arr;
        i = end;
      } else if (lt == 0x81 || lt == 0x0B || lt == 0x0C) {
        // SSU / INT variants carry a selector; expose raw selector bytes
      }
      if (i < n) f["private_data"] = toHex(b + i, n - i);
      info.summary = strf("%s -> onid %d tsid %d sid %d", linkageTypeName(lt).c_str(), rd16(b + 2), rd16(b), rd16(b + 4));
      return true;
    }
    case 0x4B: {  // NVOD_reference
      Json arr = Json::array();
      for (size_t i = 0; i + 6 <= n; i += 6) {
        Json e = Json::object();
        e["transport_stream_id"] = int(rd16(b + i));
        e["original_network_id"] = int(rd16(b + i + 2));
        e["service_id"] = int(rd16(b + i + 4));
        arr.push_back(e);
      }
      f["references"] = arr;
      return true;
    }
    case 0x4C: {
      if (!need(2)) return true;
      f["reference_service_id"] = int(rd16(b));
      return true;
    }
    case 0x4D: {  // short_event
      if (!need(5)) return true;
      f["language"] = languageCodeString(b);
      size_t i = 3;
      size_t nl = b[i++];
      if (i + nl > n) {
        info.valid = false;
        return true;
      }
      std::string name = dvbText(b + i, nl);
      i += nl;
      std::string text;
      if (i < n) {
        size_t tl = b[i++];
        if (i + tl <= n) text = dvbText(b + i, tl);
      }
      f["event_name"] = name;
      f["text"] = text;
      info.summary = name;
      return true;
    }
    case 0x4E: {  // extended_event
      if (!need(5)) return true;
      f["descriptor_number"] = int(b[0] >> 4);
      f["last_descriptor_number"] = int(b[0] & 0x0F);
      f["language"] = languageCodeString(b + 1);
      size_t i = 4;
      size_t itemsLen = b[i++];
      size_t end = i + itemsLen;
      if (end > n) {
        info.valid = false;
        return true;
      }
      Json items = Json::array();
      while (i < end) {
        size_t dl = b[i++];
        if (i + dl > end) break;
        std::string desc = dvbText(b + i, dl);
        i += dl;
        if (i >= end) break;
        size_t il = b[i++];
        if (i + il > end) break;
        std::string item = dvbText(b + i, il);
        i += il;
        Json e = Json::object();
        e["description"] = desc;
        e["item"] = item;
        items.push_back(e);
      }
      f["items"] = items;
      i = end;
      if (i < n) {
        size_t tl = b[i++];
        if (i + tl <= n) {
          f["text"] = dvbText(b + i, tl);
          info.summary = f["text"].asString();
        }
      }
      return true;
    }
    case 0x4F: {
      if (!need(4)) return true;
      f["reference_service_id"] = int(rd16(b));
      f["reference_event_id"] = int(rd16(b + 2));
      return true;
    }
    case 0x50: {  // component
      if (!need(6)) return true;
      uint8_t scExt = uint8_t(b[0] >> 4), sc = uint8_t(b[0] & 0x0F), ct = b[1];
      f["stream_content_ext"] = int(scExt);
      f["stream_content"] = int(sc);
      f["component_type"] = hex8(ct);
      f["component_name"] = componentName(sc, scExt, ct);
      f["component_tag"] = int(b[2]);
      f["language"] = languageCodeString(b + 3);
      f["text"] = dvbText(b + 6, n - 6);
      info.summary = componentName(sc, scExt, ct);
      return true;
    }
    case 0x51: {  // mosaic
      if (!need(1)) return true;
      f["mosaic_entry_point"] = (b[0] & 0x80) != 0;
      f["number_of_horizontal_elementary_cells"] = int((b[0] >> 4) & 7) + 1;
      f["number_of_vertical_elementary_cells"] = int(b[0] & 7) + 1;
      Json cells = Json::array();
      size_t i = 1;
      while (i + 3 <= n) {
        Json c = Json::object();
        c["logical_cell_id"] = int(b[i] >> 2);
        c["logical_cell_presentation_info"] = int(b[i + 1] & 7);
        size_t ll = b[i + 2];
        i += 3;
        if (i + ll > n) break;
        Json el = Json::array();
        for (size_t k = 0; k < ll; ++k) el.push_back(int(b[i + k] & 0x3F));
        c["elementary_cell_ids"] = el;
        i += ll;
        if (i >= n) break;
        uint8_t cli = b[i++];
        c["cell_linkage_info"] = int(cli);
        if (cli == 1 && i + 2 <= n) {
          c["bouquet_id"] = int(rd16(b + i));
          i += 2;
        } else if ((cli == 2 || cli == 3) && i + 6 <= n) {
          c["original_network_id"] = int(rd16(b + i));
          c["transport_stream_id"] = int(rd16(b + i + 2));
          c["service_id"] = int(rd16(b + i + 4));
          i += 6;
        } else if (cli == 4 && i + 8 <= n) {
          c["original_network_id"] = int(rd16(b + i));
          c["transport_stream_id"] = int(rd16(b + i + 2));
          c["service_id"] = int(rd16(b + i + 4));
          c["event_id"] = int(rd16(b + i + 6));
          i += 8;
        }
        cells.push_back(c);
      }
      f["cells"] = cells;
      return true;
    }
    case 0x52: {
      if (!need(1)) return true;
      f["component_tag"] = int(b[0]);
      info.summary = strf("tag %d", b[0]);
      return true;
    }
    case 0x53: {
      Json arr = Json::array();
      for (size_t i = 0; i + 2 <= n; i += 2) {
        Json e = Json::object();
        e["CA_system_ID"] = hex16(rd16(b + i));
        e["name"] = caSystemName(rd16(b + i));
        arr.push_back(e);
      }
      f["CA_systems"] = arr;
      return true;
    }
    case 0x54: {  // content
      Json arr = Json::array();
      std::string sum;
      for (size_t i = 0; i + 2 <= n; i += 2) {
        Json e = Json::object();
        uint8_t n1 = uint8_t(b[i] >> 4), n2 = uint8_t(b[i] & 0x0F);
        e["content_nibble_level_1"] = int(n1);
        e["content_nibble_level_2"] = int(n2);
        e["name"] = contentNibbleName(n1, n2);
        e["user_byte"] = hex8(b[i + 1]);
        arr.push_back(e);
        if (!sum.empty()) sum += ", ";
        sum += contentNibbleName(n1, n2);
      }
      f["content"] = arr;
      info.summary = sum;
      return true;
    }
    case 0x55: {  // parental_rating
      Json arr = Json::array();
      std::string sum;
      for (size_t i = 0; i + 4 <= n; i += 4) {
        Json e = Json::object();
        e["country_code"] = countryCodeString(b + i);
        uint8_t r = b[i + 3];
        e["rating"] = int(r);
        std::string txt = r == 0 ? "undefined" : (r <= 0x0F ? strf("minimum age %d", r + 3) : "broadcaster defined");
        e["rating_text"] = txt;
        arr.push_back(e);
        if (!sum.empty()) sum += ", ";
        sum += countryCodeString(b + i) + ": " + txt;
      }
      f["ratings"] = arr;
      info.summary = sum;
      return true;
    }
    case 0x57: {  // telephone
      if (!need(3)) return true;
      f["foreign_availability"] = (b[0] & 0x20) != 0;
      f["connection_type"] = int(b[0] & 0x1F);
      size_t cpl = (b[1] >> 5) & 3, ipl = b[1] & 0x1F, opl = (b[2] >> 4) & 7, ncl = b[2] & 0x0F;
      size_t i = 3;
      if (!need(i + cpl + ipl + opl + ncl)) return true;
      f["country_prefix"] = ascii(b + i, cpl);
      i += cpl;
      f["international_area_code"] = ascii(b + i, ipl);
      i += ipl;
      f["operator_code"] = ascii(b + i, opl);
      i += opl;
      f["national_area_code"] = ascii(b + i, ncl);
      i += ncl;
      if (i < n) f["core_number"] = ascii(b + i, n - i);
      return true;
    }
    case 0x58: {  // local_time_offset
      Json arr = Json::array();
      std::string sum;
      for (size_t i = 0; i + 13 <= n; i += 13) {
        Json e = Json::object();
        e["country_code"] = countryCodeString(b + i);
        e["country_region_id"] = int(b[i + 3] >> 2);
        bool neg = (b[i + 3] & 1) != 0;
        std::string off = bcdString(b + i + 4, 2);
        std::string offs = std::string(neg ? "-" : "+") + off.substr(0, 2) + ":" + off.substr(2);
        e["local_time_offset"] = offs;
        e["time_of_change"] = mjdUtcToString(b + i + 6);
        std::string nxt = bcdString(b + i + 11, 2);
        e["next_time_offset"] = std::string(neg ? "-" : "+") + nxt.substr(0, 2) + ":" + nxt.substr(2);
        arr.push_back(e);
        if (!sum.empty()) sum += ", ";
        sum += countryCodeString(b + i) + " " + offs;
      }
      f["offsets"] = arr;
      info.summary = sum;
      return true;
    }
    case 0x59: {  // subtitling
      Json arr = Json::array();
      std::string sum;
      for (size_t i = 0; i + 8 <= n; i += 8) {
        Json e = Json::object();
        e["language"] = languageCodeString(b + i);
        e["subtitling_type"] = hex8(b[i + 3]);
        e["subtitling_type_name"] = componentName(3, 0, b[i + 3]);
        e["composition_page_id"] = int(rd16(b + i + 4));
        e["ancillary_page_id"] = int(rd16(b + i + 6));
        arr.push_back(e);
        if (!sum.empty()) sum += ", ";
        sum += languageCodeString(b + i);
      }
      f["entries"] = arr;
      info.summary = sum;
      return true;
    }
    case 0x5A: {  // terrestrial_delivery_system
      if (!need(11)) return true;
      double freqHz = double(rd32(b)) * 10.0;
      f["centre_frequency_hz"] = freqHz;
      f["bandwidth"] = terrBandwidthName(b[4] >> 5);
      f["priority"] = (b[4] & 0x10) ? "HP" : "LP";
      f["time_slicing_indicator"] = (b[4] & 0x08) == 0;  // 0 = used
      f["MPE-FEC_indicator"] = (b[4] & 0x04) == 0;
      f["constellation"] = terrConstellationName(b[5] >> 6);
      f["hierarchy_information"] = terrHierarchyName((b[5] >> 3) & 7);
      f["code_rate_HP"] = terrCodeRateName(b[5] & 7);
      f["code_rate_LP"] = terrCodeRateName(b[6] >> 5);
      f["guard_interval"] = terrGuardName((b[6] >> 3) & 3);
      f["transmission_mode"] = terrModeName((b[6] >> 1) & 3);
      f["other_frequency_flag"] = (b[6] & 1) != 0;
      info.summary = strf("%.3f MHz %s %s GI %s", freqHz / 1e6, terrConstellationName(b[5] >> 6), terrModeName((b[6] >> 1) & 3), terrGuardName((b[6] >> 3) & 3));
      return true;
    }
    case 0x5B:    // multilingual_network_name
    case 0x5C: {  // multilingual_bouquet_name
      Json arr = Json::array();
      size_t i = 0;
      while (i + 4 <= n) {
        Json e = Json::object();
        e["language"] = languageCodeString(b + i);
        size_t l = b[i + 3];
        i += 4;
        if (i + l > n) break;
        e["name"] = dvbText(b + i, l);
        i += l;
        arr.push_back(e);
      }
      f["names"] = arr;
      return true;
    }
    case 0x5D: {  // multilingual_service_name
      Json arr = Json::array();
      size_t i = 0;
      while (i + 4 <= n) {
        Json e = Json::object();
        e["language"] = languageCodeString(b + i);
        size_t pl = b[i + 3];
        i += 4;
        if (i + pl + 1 > n) break;
        e["provider_name"] = dvbText(b + i, pl);
        i += pl;
        size_t nl = b[i++];
        if (i + nl > n) break;
        e["service_name"] = dvbText(b + i, nl);
        i += nl;
        arr.push_back(e);
      }
      f["names"] = arr;
      return true;
    }
    case 0x5E: {  // multilingual_component
      if (!need(1)) return true;
      f["component_tag"] = int(b[0]);
      Json arr = Json::array();
      size_t i = 1;
      while (i + 4 <= n) {
        Json e = Json::object();
        e["language"] = languageCodeString(b + i);
        size_t l = b[i + 3];
        i += 4;
        if (i + l > n) break;
        e["text"] = dvbText(b + i, l);
        i += l;
        arr.push_back(e);
      }
      f["texts"] = arr;
      return true;
    }
    case 0x5F: {
      if (!need(4)) return true;
      uint32_t pds = rd32(b);
      f["private_data_specifier"] = hex32(pds);
      const char* nm = nullptr;
      switch (pds) {
        case 0x00000001: nm = "SES"; break;
        case 0x00000002: nm = "BSkyB 1"; break;
        case 0x00000003: nm = "BSkyB 2"; break;
        case 0x00000004: nm = "BSkyB 3"; break;
        case 0x00000006: nm = "Italian Broadcasting"; break;
        case 0x00000009: nm = "BSkyB 4"; break;
        case 0x00000010: nm = "TPS"; break;
        case 0x00000028: nm = "EICTA / EACEM"; break;
        case 0x00000029: nm = "NorDig"; break;
        case 0x0000002F: nm = "Conax"; break;
        case 0x00000031: nm = "Easy Cable"; break;
        case 0x00000035: nm = "Hungarian Cable"; break;
        case 0x00000040: nm = "CI Plus LLP"; break;
        case 0x000000A0: nm = "Nagravision"; break;
        case 0x000000A1: nm = "Astra"; break;
        case 0x00000600: nm = "UPC 1"; break;
        case 0x00000601: nm = "UPC 2"; break;
        case 0x0000233A: nm = "DTG (UK)"; break;
        case 0x00003200: nm = "Free TV Australia"; break;
        case 0x00006000: nm = "News Datacom"; break;
        case 0x00006001: nm = "NDS France"; break;
        case 0x000020A0: nm = "RAI"; break;
        case 0x00362275: nm = "Irdeto"; break;
        case 0x41525445: nm = "ARTE"; break;
        case 0x46545600: nm = "Finnish Telecom (FTV)"; break;
        case 0x4F545600: nm = "OpenTV"; break;
        case 0x50484900: nm = "Philips"; break;
        case 0x56444700: nm = "VDG"; break;
        case 0x55415441: nm = "Eutelsat"; break;
        case 0x44544731: nm = "DTG 1"; break;
        case 0x4A4F4A4F: nm = "JOJO"; break;
        default: break;
      }
      if (nm) f["name"] = nm;
      info.summary = nm ? nm : hex32(pds);
      return true;
    }
    case 0x60: {
      if (!need(6)) return true;
      f["new_original_network_id"] = int(rd16(b));
      f["new_transport_stream_id"] = int(rd16(b + 2));
      f["new_service_id"] = int(rd16(b + 4));
      return true;
    }
    case 0x61: {
      if (!need(1)) return true;
      f["sb_size"] = int(b[0] >> 6);
      f["sb_leak_rate"] = int(b[0] & 0x3F);
      return true;
    }
    case 0x62: {  // frequency_list
      if (!need(1)) return true;
      int ct = b[0] & 3;
      f["coding_type"] = ct == 1 ? "satellite" : (ct == 2 ? "cable" : (ct == 3 ? "terrestrial" : "not defined"));
      Json arr = Json::array();
      for (size_t i = 1; i + 4 <= n; i += 4) {
        if (ct == 3) arr.push_back(double(rd32(b + i)) * 10.0);
        else {
          std::string s = bcdString(b + i, 4);
          arr.push_back(ct == 1 ? s.substr(0, 3) + "." + s.substr(3) + " GHz" : s.substr(0, 4) + "." + s.substr(4) + " MHz");
        }
      }
      f["frequencies"] = arr;
      return true;
    }
    case 0x63: {  // partial_transport_stream
      Json arr = Json::array();
      for (size_t i = 0; i + 3 <= n; i += 3) {
        Json e = Json::object();
        int sel = (b[i] >> 2) & 0x3F;
        uint32_t v = rd24(b + i) & 0x3FFFFF;
        e["selector"] = sel;
        e["value"] = double(v);
        if (sel == 1) e["name"] = "peak_rate (400 bit/s units)";
        else if (sel == 2) e["name"] = "minimum_overall_smoothing_rate (400 bit/s units)";
        else if (sel == 3) e["name"] = "maximum_overall_smoothing_buffer (bytes)";
        arr.push_back(e);
      }
      f["entries"] = arr;
      return true;
    }
    case 0x64: {  // data_broadcast
      if (!need(4)) return true;
      uint16_t id = rd16(b);
      f["data_broadcast_id"] = hex16(id);
      f["data_broadcast_id_name"] = dataBroadcastIdName(id);
      f["component_tag"] = int(b[2]);
      size_t sl = b[3];
      size_t i = 4;
      if (!need(i + sl + 4)) return true;
      f["selector"] = toHex(b + i, sl);
      i += sl;
      f["language"] = languageCodeString(b + i);
      i += 3;
      size_t tl = b[i++];
      if (i + tl <= n) f["text"] = dvbText(b + i, tl);
      info.summary = dataBroadcastIdName(id);
      return true;
    }
    case 0x65: {
      if (!need(1)) return true;
      f["scrambling_mode"] = hex8(b[0]);
      const char* nm = "reserved";
      if (b[0] == 0x01) nm = "DVB-CSA1";
      else if (b[0] == 0x02) nm = "DVB-CSA2";
      else if (b[0] == 0x03) nm = "DVB-CSA3 standard mode";
      else if (b[0] == 0x04) nm = "DVB-CSA3 minimally enhanced mode";
      else if (b[0] == 0x05) nm = "DVB-CSA3 fully enhanced mode";
      else if (b[0] == 0x10) nm = "DVB-CISSA version 1";
      else if (b[0] >= 0x70 && b[0] <= 0x7F) nm = "ATIS IIF default scrambling";
      else if (b[0] >= 0x80) nm = "user defined";
      f["scrambling_mode_name"] = nm;
      info.summary = nm;
      return true;
    }
    case 0x66: {  // data_broadcast_id
      if (!need(2)) return true;
      uint16_t id = rd16(b);
      f["data_broadcast_id"] = hex16(id);
      f["data_broadcast_id_name"] = dataBroadcastIdName(id);
      if (n > 2) {
        if (id == 0x000A && n >= 3) {  // SSU: OUI loop
          size_t ol = b[2];
          size_t i = 3;
          Json ouis = Json::array();
          size_t end = i + ol;
          while (i + 6 <= end && end <= n) {
            Json o = Json::object();
            o["OUI"] = strf("0x%06X", rd24(b + i));
            o["update_type"] = int(b[i + 3] & 0x0F);
            o["update_versioning_flag"] = (b[i + 4] & 0x20) != 0;
            o["update_version"] = int(b[i + 4] & 0x1F);
            size_t sl = b[i + 5];
            i += 6;
            if (i + sl > end) break;
            if (sl) o["selector"] = toHex(b + i, sl);
            i += sl;
            ouis.push_back(o);
          }
          f["OUIs"] = ouis;
        } else if (id == 0x0123 && n >= 4) {  // HbbTV application type loop
          Json apps = Json::array();
          for (size_t i = 2; i + 2 <= n; i += 2) apps.push_back(hex16(rd16(b + i) & 0x7FFF));
          f["application_types"] = apps;
        } else {
          f["id_selector"] = toHex(b + 2, n - 2);
        }
      }
      info.summary = dataBroadcastIdName(id);
      return true;
    }
    case 0x67: return true;  // transport_stream descriptor (just "TS" marker)
    case 0x69: {             // PDC
      if (!need(3)) return true;
      uint32_t pil = rd24(b) & 0xFFFFF;
      int day = int((pil >> 15) & 0x1F), month = int((pil >> 11) & 0x0F), hour = int((pil >> 6) & 0x1F), minute = int(pil & 0x3F);
      f["programme_identification_label"] = strf("0x%05X", pil);
      f["day"] = day;
      f["month"] = month;
      f["hour"] = hour;
      f["minute"] = minute;
      info.summary = strf("%02d-%02d %02d:%02d", month, day, hour, minute);
      return true;
    }
    case 0x6A: {  // AC-3
      if (!need(1)) return true;
      bool ctf = (b[0] & 0x80) != 0, bsf = (b[0] & 0x40) != 0, mif = (b[0] & 0x20) != 0, asf = (b[0] & 0x10) != 0;
      size_t i = 1;
      if (ctf && i < n) {
        uint8_t ct = b[i++];
        f["component_type"] = hex8(ct);
        f["enhanced_ac3"] = (ct & 0x80) != 0;
        f["full_service"] = (ct & 0x40) != 0;
        int st = (ct >> 3) & 7;
        const char* stn[] = {"complete main", "music and effects", "visually impaired", "hearing impaired", "dialogue", "commentary", "emergency", "voice over / karaoke"};
        f["service_type"] = stn[st];
        int nc = ct & 7;
        const char* ncn[] = {"mono", "1+1", "2 channel (stereo)", "2 channel Dolby surround", "multichannel (>2)", "multichannel (>5.1)", "multiple substreams", "reserved"};
        f["number_of_channels"] = ncn[nc];
      }
      if (bsf && i < n) f["bsid"] = int(b[i++] & 0x1F);
      if (mif && i < n) f["mainid"] = int(b[i++] & 7);
      if (asf && i < n) f["asvc"] = hex8(b[i++]);
      if (i < n) f["additional_info"] = toHex(b + i, n - i);
      return true;
    }
    case 0x6B: {  // ancillary_data
      if (!need(1)) return true;
      f["ancillary_data_identifier"] = hex8(b[0]);
      Json arr = Json::array();
      if (b[0] & 0x01) arr.push_back("DVD-Video ancillary data");
      if (b[0] & 0x02) arr.push_back("Extended ancillary data");
      if (b[0] & 0x04) arr.push_back("Announcement switching data");
      if (b[0] & 0x08) arr.push_back("DAB ancillary data");
      if (b[0] & 0x10) arr.push_back("Scale factor error check");
      if (b[0] & 0x20) arr.push_back("MPEG-4 ancillary data");
      if (b[0] & 0x40) arr.push_back("RDS via UECP");
      f["types"] = arr;
      return true;
    }
    case 0x6C: {  // cell_list
      Json arr = Json::array();
      size_t i = 0;
      while (i + 10 <= n) {
        Json c = Json::object();
        c["cell_id"] = int(rd16(b + i));
        c["cell_latitude"] = double(int16_t(rd16(b + i + 2))) * 90.0 / 32768.0;
        c["cell_longitude"] = double(int16_t(rd16(b + i + 4))) * 180.0 / 32768.0;
        uint32_t ext = rd24(b + i + 6);
        c["cell_extent_of_latitude"] = double(ext >> 12) * 90.0 / 4096.0;
        c["cell_extent_of_longitude"] = double(ext & 0xFFF) * 180.0 / 4096.0;
        size_t sl = b[i + 9];
        i += 10;
        if (i + sl > n) break;
        Json subs = Json::array();
        for (size_t k = 0; k + 8 <= sl; k += 8) {
          Json s = Json::object();
          s["cell_id_extension"] = int(b[i + k]);
          s["subcell_latitude"] = double(int16_t(rd16(b + i + k + 1))) * 90.0 / 32768.0;
          s["subcell_longitude"] = double(int16_t(rd16(b + i + k + 3))) * 180.0 / 32768.0;
          uint32_t se = rd24(b + i + k + 5);
          s["subcell_extent_of_latitude"] = double(se >> 12) * 90.0 / 4096.0;
          s["subcell_extent_of_longitude"] = double(se & 0xFFF) * 180.0 / 4096.0;
          subs.push_back(s);
        }
        c["subcells"] = subs;
        i += sl;
        arr.push_back(c);
      }
      f["cells"] = arr;
      return true;
    }
    case 0x6D: {  // cell_frequency_link
      Json arr = Json::array();
      size_t i = 0;
      while (i + 7 <= n) {
        Json c = Json::object();
        c["cell_id"] = int(rd16(b + i));
        c["frequency_hz"] = double(rd32(b + i + 2)) * 10.0;
        size_t sl = b[i + 6];
        i += 7;
        if (i + sl > n) break;
        Json subs = Json::array();
        for (size_t k = 0; k + 5 <= sl; k += 5) {
          Json s = Json::object();
          s["cell_id_extension"] = int(b[i + k]);
          s["transposer_frequency_hz"] = double(rd32(b + i + k + 1)) * 10.0;
          subs.push_back(s);
        }
        c["subcells"] = subs;
        i += sl;
        arr.push_back(c);
      }
      f["cells"] = arr;
      return true;
    }
    case 0x6E: {  // announcement_support
      if (!need(2)) return true;
      uint16_t ind = rd16(b);
      f["announcement_support_indicator"] = hex16(ind);
      const char* names[] = {"Emergency alarm", "Road Traffic flash", "Public Transport flash", "Warning message", "News flash", "Weather flash", "Event announcement", "Personal call"};
      Json supported = Json::array();
      for (int k = 0; k < 8; ++k)
        if (ind & (1 << k)) supported.push_back(names[k]);
      f["supported"] = supported;
      Json arr = Json::array();
      size_t i = 2;
      while (i < n) {
        Json e = Json::object();
        int at = b[i] >> 4;
        int rt = b[i] & 7;
        e["announcement_type"] = at < 8 ? names[at] : "reserved";
        e["reference_type"] = rt;
        i += 1;
        if (rt >= 1 && rt <= 3) {
          if (i + 7 > n) break;
          e["original_network_id"] = int(rd16(b + i));
          e["transport_stream_id"] = int(rd16(b + i + 2));
          e["service_id"] = int(rd16(b + i + 4));
          e["component_tag"] = int(b[i + 6]);
          i += 7;
        }
        arr.push_back(e);
      }
      f["announcements"] = arr;
      return true;
    }
    case 0x6F: {  // application_signalling
      Json arr = Json::array();
      for (size_t i = 0; i + 3 <= n; i += 3) {
        Json e = Json::object();
        uint16_t at = uint16_t(rd16(b + i) & 0x7FFF);
        e["application_type"] = hex16(at);
        e["application_type_name"] = at == 0x0010 ? "HbbTV" : (at == 0x0001 ? "MHP DVB-J" : (at == 0x0002 ? "MHP DVB-HTML" : "other"));
        e["AIT_version_number"] = int(b[i + 2] & 0x1F);
        arr.push_back(e);
      }
      f["applications"] = arr;
      return true;
    }
    case 0x70: {
      if (!need(1)) return true;
      f["adaptation_field_data_identifier"] = hex8(b[0]);
      Json arr = Json::array();
      if (b[0] & 0x01) arr.push_back("announcement switching data");
      if (b[0] & 0x02) arr.push_back("AU_information data");
      if (b[0] & 0x04) arr.push_back("PVR_assist_information data");
      if (b[0] & 0x08) arr.push_back("tsap_timeline");
      f["types"] = arr;
      return true;
    }
    case 0x71: {
      f["textual_service_identifier"] = dvbText(b, n);
      return true;
    }
    case 0x72: {
      if (!need(1)) return true;
      f["availability_flag"] = (b[0] & 0x80) != 0;
      Json arr = Json::array();
      for (size_t i = 1; i + 2 <= n; i += 2) arr.push_back(int(rd16(b + i)));
      f["cell_ids"] = arr;
      return true;
    }
    case 0x73: {
      f["default_authority"] = ascii(b, n);
      info.summary = ascii(b, n);
      return true;
    }
    case 0x74: return true;
    case 0x75: {
      Json arr = Json::array();
      for (size_t i = 0; i + 3 <= n; i += 3) {
        Json e = Json::object();
        e["TVA_id"] = int(rd16(b + i));
        e["running_status"] = runningStatusName(b[i + 2] & 7);
        arr.push_back(e);
      }
      f["TVA_ids"] = arr;
      return true;
    }
    case 0x76: {  // content_identifier
      Json arr = Json::array();
      size_t i = 0;
      while (i < n) {
        Json e = Json::object();
        int type = b[i] >> 2;
        int loc = b[i] & 3;
        e["crid_type"] = type;
        const char* tn = "reserved";
        if (type == 0x01) tn = "programme CRID";
        else if (type == 0x02) tn = "series CRID";
        else if (type == 0x03) tn = "recommendation CRID";
        else if (type == 0x31) tn = "programme CRID (UK)";
        else if (type == 0x32) tn = "series CRID (UK)";
        else if (type >= 0x20) tn = "user defined";
        e["crid_type_name"] = tn;
        e["crid_location"] = loc;
        i += 1;
        if (loc == 0) {
          if (i >= n) break;
          size_t l = b[i++];
          if (i + l > n) break;
          e["crid"] = ascii(b + i, l);
          i += l;
        } else if (loc == 1) {
          if (i + 2 > n) break;
          e["crid_ref"] = int(rd16(b + i));
          i += 2;
        } else {
          break;
        }
        arr.push_back(e);
      }
      f["crids"] = arr;
      return true;
    }
    case 0x77: {
      if (!need(2)) return true;
      f["time_slicing"] = (b[0] & 0x80) != 0;
      int mpe = (b[0] >> 5) & 3;
      f["mpe_fec"] = mpe == 0 ? "none" : (mpe == 1 ? "RS(255,191)" : "reserved");
      f["frame_size"] = int(b[0] & 7);
      f["max_burst_duration"] = int(b[1]);
      if (n >= 3) {
        f["max_average_rate"] = int(b[2] >> 4);
        f["time_slice_fec_id"] = int(b[2] & 0x0F);
      }
      if (n > 3) f["id_selector"] = toHex(b + 3, n - 3);
      return true;
    }
    case 0x78: {
      if (!need(4)) return true;
      f["CA_system_ID"] = hex16(rd16(b));
      f["ECM_repetition_rate_ms"] = int(rd16(b + 2));
      if (n > 4) f["private_data"] = toHex(b + 4, n - 4);
      return true;
    }
    case 0x79: {  // S2_satellite_delivery_system
      if (!need(1)) return true;
      bool sss = (b[0] & 0x80) != 0, mis = (b[0] & 0x40) != 0;
      f["scrambling_sequence_selector"] = sss;
      f["multiple_input_stream_flag"] = mis;
      f["backwards_compatibility_indicator"] = (b[0] & 0x20) != 0;
      size_t i = 1;
      if (sss) {
        if (!need(i + 3)) return true;
        f["scrambling_sequence_index"] = double(rd24(b + i) & 0x3FFFF);
        i += 3;
      }
      if (mis) {
        if (!need(i + 1)) return true;
        f["input_stream_identifier"] = int(b[i]);
      }
      return true;
    }
    case 0x7A: {  // enhanced_AC-3
      if (!need(1)) return true;
      uint8_t fl = b[0];
      f["mixinfoexists"] = (fl & 0x08) != 0;
      size_t i = 1;
      if ((fl & 0x80) && i < n) {
        uint8_t ct = b[i++];
        f["component_type"] = hex8(ct);
        f["full_service"] = (ct & 0x40) != 0;
        int st = (ct >> 3) & 7;
        const char* stn[] = {"complete main", "music and effects", "visually impaired", "hearing impaired", "dialogue", "commentary", "emergency", "voice over / karaoke"};
        f["service_type"] = stn[st];
        int nc = ct & 7;
        const char* ncn[] = {"mono", "1+1", "2 channel (stereo)", "2 channel Dolby surround", "multichannel (>2)", "multichannel (>5.1)", "multiple substreams", "reserved"};
        f["number_of_channels"] = ncn[nc];
      }
      if ((fl & 0x40) && i < n) f["bsid"] = int(b[i++] & 0x1F);
      if ((fl & 0x20) && i < n) f["mainid"] = int(b[i++] & 7);
      if ((fl & 0x10) && i < n) f["asvc"] = hex8(b[i++]);
      if ((fl & 0x04) && i < n) f["substream1"] = hex8(b[i++]);
      if ((fl & 0x02) && i < n) f["substream2"] = hex8(b[i++]);
      if ((fl & 0x01) && i < n) f["substream3"] = hex8(b[i++]);
      if (i < n) f["additional_info"] = toHex(b + i, n - i);
      return true;
    }
    case 0x7B: {  // DTS
      if (!need(5)) return true;
      BitReader br(b, n);
      f["sample_rate_code"] = int(br.u(4));
      f["bit_rate_code"] = int(br.u(6));
      f["nblks"] = int(br.u(7));
      f["fsize"] = int(br.u(14));
      f["surround_mode"] = int(br.u(6));
      f["lfe_flag"] = br.flag();
      f["extended_surround_flag"] = int(br.u(2));
      if (n > 5) f["additional_info"] = toHex(b + 5, n - 5);
      return true;
    }
    case 0x7C: {  // AAC
      if (!need(1)) return true;
      f["profile_and_level"] = hex8(b[0]);
      const char* pl = "reserved";
      switch (b[0]) {
        case 0x10: pl = "Main profile, level 1"; break;
        case 0x11: pl = "Main profile, level 2"; break;
        case 0x12: pl = "Main profile, level 3"; break;
        case 0x13: pl = "Main profile, level 4"; break;
        case 0x18: pl = "Scalable Profile, level 1"; break;
        case 0x19: pl = "Scalable Profile, level 2"; break;
        case 0x1A: pl = "Scalable Profile, level 3"; break;
        case 0x1B: pl = "Scalable Profile, level 4"; break;
        case 0x20: pl = "Speech profile, level 1"; break;
        case 0x21: pl = "Speech profile, level 2"; break;
        case 0x28: pl = "Synthesis profile, level 1"; break;
        case 0x29: pl = "Synthesis profile, level 2"; break;
        case 0x2A: pl = "Synthesis profile, level 3"; break;
        case 0x30: pl = "High quality audio profile, level 1"; break;
        case 0x31: pl = "High quality audio profile, level 2"; break;
        case 0x32: pl = "High quality audio profile, level 3"; break;
        case 0x33: pl = "High quality audio profile, level 4"; break;
        case 0x34: pl = "High quality audio profile, level 5"; break;
        case 0x35: pl = "High quality audio profile, level 6"; break;
        case 0x36: pl = "High quality audio profile, level 7"; break;
        case 0x37: pl = "High quality audio profile, level 8"; break;
        case 0x38: pl = "Low delay audio profile, level 1"; break;
        case 0x40: pl = "Natural audio profile, level 1"; break;
        case 0x48: pl = "Mobile audio internetworking profile, level 1"; break;
        case 0x50: pl = "AAC profile, level 1"; break;
        case 0x51: pl = "AAC profile, level 2"; break;
        case 0x52: pl = "AAC profile, level 4"; break;
        case 0x53: pl = "AAC profile, level 5"; break;
        case 0x58: pl = "High efficiency AAC profile, level 2"; break;
        case 0x59: pl = "High efficiency AAC profile, level 3"; break;
        case 0x5A: pl = "High efficiency AAC profile, level 4"; break;
        case 0x5B: pl = "High efficiency AAC profile, level 5"; break;
        case 0x60: pl = "High efficiency AAC v2 profile, level 2"; break;
        case 0x61: pl = "High efficiency AAC v2 profile, level 3"; break;
        case 0x62: pl = "High efficiency AAC v2 profile, level 4"; break;
        case 0x63: pl = "High efficiency AAC v2 profile, level 5"; break;
        default: break;
      }
      f["profile_and_level_name"] = pl;
      size_t i = 1;
      if (n > 1) {
        bool tf = (b[1] & 0x80) != 0;
        f["AAC_type_flag"] = tf;
        f["SAOC_DE_flag"] = (b[1] & 0x40) != 0;
        i = 2;
        if (tf && i < n) {
          f["AAC_type"] = hex8(b[i]);
          f["AAC_type_name"] = componentName(6, 0, b[i]);
          ++i;
        }
      }
      if (i < n) f["additional_info"] = toHex(b + i, n - i);
      info.summary = pl;
      return true;
    }
    case 0x7D: {
      if (!need(5)) return true;
      f["xait_original_network_id"] = int(rd16(b));
      f["xait_service_id"] = int(rd16(b + 2));
      f["xait_version_number"] = int(b[4] >> 3);
      f["xait_update_policy"] = int(b[4] & 7);
      return true;
    }
    case 0x7E: {
      if (!need(1)) return true;
      f["do_not_scramble"] = (b[0] & 0x40) != 0;
      f["control_remote_access_over_internet"] = int((b[0] >> 4) & 3);
      f["do_not_apply_revocation"] = (b[0] & 0x08) != 0;
      return true;
    }
    default:
      return false;
  }
}

bool decodeDvbExtensionDescriptor(const Descriptor& d, const DescriptorContext& ctx, DescriptorInfo& info) {
  (void)ctx;
  ByteView p = d.payload();
  if (p.size < 1) {
    info.valid = false;
    return true;
  }
  const uint8_t ext = p[0];
  const uint8_t* b = p.data + 1;
  const size_t n = p.size - 1;
  Json& f = info.fields;
  f["extension_tag"] = hex8(ext);
  auto need = [&](size_t k) {
    if (n < k) {
      info.valid = false;
      return false;
    }
    return true;
  };
  switch (ext) {
    case 0x00: {  // image_icon
      if (!need(2)) return true;
      int dn = b[0] >> 4, ldn = b[0] & 0x0F;
      f["descriptor_number"] = dn;
      f["last_descriptor_number"] = ldn;
      f["icon_id"] = int(b[1] & 7);
      size_t i = 2;
      if (dn == 0) {
        if (!need(3)) return true;
        int tm = b[2] >> 6;
        bool pos = (b[2] & 0x20) != 0;
        f["icon_transport_mode"] = tm == 0 ? "inline" : (tm == 1 ? "URL" : "reserved");
        f["position_flag"] = pos;
        i = 3;
        if (pos) {
          if (!need(6)) return true;
          f["coordinate_system"] = int(b[2] >> 2 & 7);
          uint32_t v = rd24(b + 3);
          f["icon_horizontal_origin"] = int(v >> 12);
          f["icon_vertical_origin"] = int(v & 0xFFF);
          i = 6;
        }
        if (!need(i + 1)) return true;
        size_t tl = b[i++];
        if (!need(i + tl)) return true;
        f["icon_type"] = ascii(b + i, tl);
        i += tl;
        if (!need(i + 1)) return true;
        size_t dl = b[i++];
        if (!need(i + dl)) return true;
        if (tm == 0) f["icon_data_length"] = int(dl);
        else f["url"] = ascii(b + i, dl);
      } else {
        if (!need(3)) return true;
        f["icon_data_length"] = int(b[2]);
      }
      return true;
    }
    case 0x02: {  // CP
      if (!need(4)) return true;
      f["CP_system_id"] = hex16(rd16(b));
      f["CP_PID"] = hex16(rd16(b + 2) & 0x1FFF);
      if (n > 4) f["private_data"] = toHex(b + 4, n - 4);
      return true;
    }
    case 0x03: {
      Json arr = Json::array();
      for (size_t i = 0; i + 2 <= n; i += 2) arr.push_back(hex16(rd16(b + i)));
      f["CP_system_ids"] = arr;
      return true;
    }
    case 0x04: {  // T2_delivery_system
      if (!need(3)) return true;
      f["plp_id"] = int(b[0]);
      f["T2_system_id"] = hex16(rd16(b + 1));
      if (n > 3) {
        if (!need(5)) return true;
        f["SISO_MISO"] = (b[3] >> 6) == 0 ? "SISO" : ((b[3] >> 6) == 1 ? "MISO" : "reserved");
        f["bandwidth"] = t2BandwidthName((b[3] >> 2) & 0x0F);
        f["guard_interval"] = t2GuardName(b[4] >> 5);
        f["transmission_mode"] = t2ModeName((b[4] >> 2) & 7);
        f["other_frequency_flag"] = (b[4] & 2) != 0;
        bool tfs = (b[4] & 1) != 0;
        f["tfs_flag"] = tfs;
        Json cells = Json::array();
        size_t i = 5;
        while (i + 2 <= n) {
          Json c = Json::object();
          c["cell_id"] = int(rd16(b + i));
          i += 2;
          if (tfs) {
            if (i >= n) break;
            size_t fl = b[i++];
            Json fr = Json::array();
            for (size_t k = 0; k + 4 <= fl && i + k + 4 <= n; k += 4) fr.push_back(double(rd32(b + i + k)) * 10.0);
            c["centre_frequencies_hz"] = fr;
            i += fl;
          } else {
            if (i + 4 > n) break;
            c["centre_frequency_hz"] = double(rd32(b + i)) * 10.0;
            i += 4;
          }
          if (i >= n) {
            cells.push_back(c);
            break;
          }
          size_t sl = b[i++];
          Json subs = Json::array();
          for (size_t k = 0; k + 5 <= sl && i + k + 5 <= n; k += 5) {
            Json s = Json::object();
            s["cell_id_extension"] = int(b[i + k]);
            s["transposer_frequency_hz"] = double(rd32(b + i + k + 1)) * 10.0;
            subs.push_back(s);
          }
          c["subcells"] = subs;
          i += sl;
          cells.push_back(c);
        }
        f["cells"] = cells;
      }
      info.summary = strf("PLP %d T2 system 0x%04X", b[0], rd16(b + 1));
      return true;
    }
    case 0x05: {  // SH_delivery_system
      if (!need(1)) return true;
      f["diversity_mode"] = int(b[0] >> 4);
      Json mods = Json::array();
      size_t i = 1;
      while (i + 1 <= n) {
        Json m = Json::object();
        bool ofdm = (b[i] & 0x80) != 0;
        bool ip = (b[i] & 0x40) != 0;
        int it = (b[i] >> 5) & 1;
        m["modulation_type"] = ofdm ? "OFDM" : "TDM";
        m["interleaver_presence"] = ip;
        i += 1;
        if (i + 2 > n) break;
        uint16_t v = rd16(b + i);
        if (!ofdm) {
          m["polarization"] = polarizationName(v >> 14);
          m["roll_off"] = rollOffName((v >> 12) & 3);
          int mm = (v >> 10) & 3;
          m["modulation_mode"] = mm == 0 ? "QPSK" : (mm == 1 ? "8PSK" : (mm == 2 ? "16APSK" : "reserved"));
          m["code_rate"] = int((v >> 6) & 0x0F);
          m["symbol_rate"] = int((v >> 1) & 0x1F);
        } else {
          m["bandwidth"] = int(v >> 13);
          m["priority"] = int((v >> 12) & 1);
          m["constellation"] = terrConstellationName((v >> 10) & 3);
          m["hierarchy"] = int((v >> 7) & 7);
          m["code_rate"] = int((v >> 3) & 0x0F);
          m["guard_interval"] = terrGuardName((v >> 1) & 3);
          m["transmission_mode"] = int(v & 1);
        }
        i += 2;
        if (ip) {
          if (it == 0) {
            if (i + 4 > n) break;
            uint32_t w = rd32(b + i);
            m["common_multiplier"] = int(w >> 26);
            m["nof_late_taps"] = int((w >> 20) & 0x3F);
            m["nof_slices"] = int((w >> 14) & 0x3F);
            m["slice_distance"] = int((w >> 6) & 0xFF);
            m["non_late_increments"] = int(w & 0x3F);
            i += 4;
          } else {
            if (i + 1 > n) break;
            m["common_multiplier"] = int(b[i] >> 2);
            i += 1;
          }
        }
        mods.push_back(m);
      }
      f["modulations"] = mods;
      return true;
    }
    case 0x06: {  // supplementary_audio
      if (!need(1)) return true;
      f["mix_type"] = (b[0] & 0x80) ? "complete and independent" : "supplementary stream";
      int ec = (b[0] >> 2) & 0x1F;
      const char* en = "reserved";
      switch (ec) {
        case 0: en = "main audio"; break;
        case 1: en = "audio description for the visually impaired"; break;
        case 2: en = "clean audio for the hearing impaired"; break;
        case 3: en = "spoken subtitles for the visually impaired"; break;
        case 4: en = "dependent parametric data stream"; break;
        default: break;
      }
      f["editorial_classification"] = en;
      bool lp = (b[0] & 1) != 0;
      size_t i = 1;
      if (lp && n >= 4) {
        f["language"] = languageCodeString(b + 1);
        i = 4;
      }
      if (i < n) f["private_data"] = toHex(b + i, n - i);
      info.summary = en;
      return true;
    }
    case 0x07: {  // network_change_notify
      Json cells = Json::array();
      size_t i = 0;
      while (i + 3 <= n) {
        Json c = Json::object();
        c["cell_id"] = int(rd16(b + i));
        size_t ll = b[i + 2];
        i += 3;
        size_t end = i + ll;
        if (end > n) break;
        Json changes = Json::array();
        while (i + 12 <= end) {
          Json ch = Json::object();
          ch["network_change_id"] = int(b[i]);
          ch["network_change_version"] = int(b[i + 1]);
          ch["start_time_of_change"] = mjdUtcToString(b + i + 2);
          ch["change_duration"] = bcdString(b + i + 7, 3);
          ch["receiver_category"] = int(b[i + 10] >> 5);
          bool inv = (b[i + 10] & 0x10) != 0;
          ch["change_type"] = int(b[i + 10] & 0x0F);
          ch["message_id"] = int(b[i + 11]);
          i += 12;
          if (inv) {
            if (i + 4 > end) break;
            ch["invariant_ts_tsid"] = int(rd16(b + i));
            ch["invariant_ts_onid"] = int(rd16(b + i + 2));
            i += 4;
          }
          changes.push_back(ch);
        }
        c["changes"] = changes;
        i = end;
        cells.push_back(c);
      }
      f["cells"] = cells;
      return true;
    }
    case 0x08: {  // message
      if (!need(4)) return true;
      f["message_id"] = int(b[0]);
      f["language"] = languageCodeString(b + 1);
      f["text"] = dvbText(b + 4, n - 4);
      info.summary = f["text"].asString();
      return true;
    }
    case 0x09: {  // target_region
      if (!need(3)) return true;
      f["country_code"] = countryCodeString(b);
      Json arr = Json::array();
      size_t i = 3;
      while (i < n) {
        Json r = Json::object();
        bool ccf = (b[i] & 0x04) != 0;
        int depth = b[i] & 3;
        i += 1;
        if (ccf) {
          if (i + 3 > n) break;
          r["country_code"] = countryCodeString(b + i);
          i += 3;
        }
        if (depth >= 1) {
          if (i >= n) break;
          r["primary_region_code"] = int(b[i++]);
        }
        if (depth >= 2) {
          if (i >= n) break;
          r["secondary_region_code"] = int(b[i++]);
        }
        if (depth == 3) {
          if (i + 2 > n) break;
          r["tertiary_region_code"] = int(rd16(b + i));
          i += 2;
        }
        arr.push_back(r);
      }
      f["regions"] = arr;
      return true;
    }
    case 0x0A: {  // target_region_name
      if (!need(6)) return true;
      f["country_code"] = countryCodeString(b);
      f["language"] = languageCodeString(b + 3);
      Json arr = Json::array();
      size_t i = 6;
      while (i < n) {
        Json r = Json::object();
        int depth = b[i] >> 6;
        size_t nl = b[i] & 0x3F;
        i += 1;
        if (i + nl > n) break;
        r["region_name"] = dvbText(b + i, nl);
        i += nl;
        if (i >= n) break;
        r["primary_region_code"] = int(b[i++]);
        if (depth >= 2) {
          if (i >= n) break;
          r["secondary_region_code"] = int(b[i++]);
        }
        if (depth == 3) {
          if (i + 2 > n) break;
          r["tertiary_region_code"] = int(rd16(b + i));
          i += 2;
        }
        arr.push_back(r);
      }
      f["regions"] = arr;
      return true;
    }
    case 0x0B: {
      if (!need(6)) return true;
      f["old_original_network_id"] = int(rd16(b));
      f["old_transport_stream_id"] = int(rd16(b + 2));
      f["old_service_id"] = int(rd16(b + 4));
      return true;
    }
    case 0x0C: {
      if (!need(2)) return true;
      f["xait_PID"] = hex16(rd16(b) & 0x1FFF);
      return true;
    }
    case 0x0D: {  // C2_delivery_system
      if (!need(7)) return true;
      f["plp_id"] = int(b[0]);
      f["data_slice_id"] = int(b[1]);
      f["C2_system_tuning_frequency_hz"] = double(rd32(b + 2));
      int ft = b[6] >> 6;
      f["C2_system_tuning_frequency_type"] = ft == 0 ? "data slice centre" : (ft == 1 ? "C2 system centre" : (ft == 2 ? "initial data slice centre" : "reserved"));
      int sd = (b[6] >> 3) & 7;
      f["active_OFDM_symbol_duration"] = sd == 0 ? "448 us (8 MHz)" : (sd == 1 ? "597 us (6 MHz)" : "reserved");
      int gi = b[6] & 7;
      f["guard_interval"] = gi == 0 ? "1/128" : (gi == 1 ? "1/64" : "reserved");
      return true;
    }
    case 0x0E: {  // DTS-HD
      if (!need(1)) return true;
      f["substream_core_flag"] = (b[0] & 0x80) != 0;
      f["substream_0_flag"] = (b[0] & 0x40) != 0;
      f["substream_1_flag"] = (b[0] & 0x20) != 0;
      f["substream_2_flag"] = (b[0] & 0x10) != 0;
      f["substream_3_flag"] = (b[0] & 0x08) != 0;
      if (n > 1) f["substream_info"] = toHex(b + 1, n - 1);
      return true;
    }
    case 0x0F: {
      if (!need(1)) return true;
      f["config_id"] = int(b[0]);
      if (n > 1) f["additional_info"] = toHex(b + 1, n - 1);
      return true;
    }
    case 0x10: {  // video_depth_range
      Json arr = Json::array();
      size_t i = 0;
      while (i + 2 <= n) {
        Json r = Json::object();
        int type = b[i];
        size_t len = b[i + 1];
        r["range_type"] = type;
        i += 2;
        if (i + len > n) break;
        if (type == 0 && len >= 3) {
          uint32_t v = rd24(b + i);
          int maxd = int(v >> 12), mind = int(v & 0xFFF);
          if (maxd & 0x800) maxd -= 0x1000;
          if (mind & 0x800) mind -= 0x1000;
          r["video_max_disparity_hint"] = maxd;
          r["video_min_disparity_hint"] = mind;
        } else if (len) {
          r["data"] = toHex(b + i, len);
        }
        i += len;
        arr.push_back(r);
      }
      f["ranges"] = arr;
      return true;
    }
    case 0x11: {  // T2MI
      if (!need(3)) return true;
      f["t2mi_stream_id"] = int(b[0] & 7);
      f["num_t2mi_streams_minus_one"] = int(b[1] & 7);
      f["pcr_iscr_common_clock_flag"] = (b[2] & 1) != 0;
      info.summary = strf("T2-MI stream %d", b[0] & 7);
      return true;
    }
    case 0x13: {  // URI_linkage
      if (!need(2)) return true;
      int t = b[0];
      f["uri_linkage_type"] = t;
      f["uri_linkage_type_name"] = t == 0 ? "online SDT" : (t == 1 ? "IPTV SD&S" : (t == 2 ? "material resolution server" : (t == 3 ? "DVB-I service list" : "reserved/user")));
      size_t ul = b[1];
      if (!need(2 + ul)) return true;
      f["uri"] = ascii(b + 2, ul);
      size_t i = 2 + ul;
      if ((t == 0 || t == 1) && i + 2 <= n) {
        f["min_polling_interval"] = int(rd16(b + i));
        i += 2;
      }
      if (i < n) f["private_data"] = toHex(b + i, n - i);
      info.summary = f["uri"].asString();
      return true;
    }
    case 0x14: {
      f["ci_ancillary_data"] = toHex(b, n);
      return true;
    }
    case 0x15: {  // AC-4
      if (!need(1)) return true;
      bool cf = (b[0] & 0x80) != 0, tf = (b[0] & 0x40) != 0;
      f["ac4_config_flag"] = cf;
      f["ac4_toc_flag"] = tf;
      size_t i = 1;
      if (cf) {
        if (!need(2)) return true;
        f["ac4_dialog_enhancement_enabled"] = (b[1] & 0x80) != 0;
        int cm = (b[1] >> 5) & 3;
        f["ac4_channel_mode"] = cm == 0 ? "mono" : (cm == 1 ? "stereo" : (cm == 2 ? "multichannel" : "reserved"));
        i = 2;
      }
      if (tf) {
        if (!need(i + 1)) return true;
        size_t tl = b[i++];
        if (!need(i + tl)) return true;
        f["ac4_dsi_toc"] = toHex(b + i, tl);
        i += tl;
      }
      if (i < n) f["additional_info"] = toHex(b + i, n - i);
      return true;
    }
    case 0x16: {  // C2_bundle_delivery_system
      Json arr = Json::array();
      for (size_t i = 0; i + 8 <= n; i += 8) {
        Json e = Json::object();
        e["plp_id"] = int(b[i]);
        e["data_slice_id"] = int(b[i + 1]);
        e["C2_system_tuning_frequency_hz"] = double(rd32(b + i + 2));
        e["C2_system_tuning_frequency_type"] = int(b[i + 6] >> 6);
        e["active_OFDM_symbol_duration"] = int((b[i + 6] >> 3) & 7);
        e["guard_interval"] = int(b[i + 6] & 7);
        e["master_channel"] = (b[i + 7] & 0x80) != 0;
        arr.push_back(e);
      }
      f["systems"] = arr;
      return true;
    }
    case 0x17: {  // S2X_satellite_delivery_system
      if (!need(2)) return true;
      f["receiver_profiles"] = hex8(b[0] >> 3);
      int mode = b[1] >> 6;
      f["S2X_mode"] = mode;
      bool sss = (b[1] & 0x10) != 0;
      f["scrambling_sequence_selector"] = sss;
      f["TS_GS_S2X_mode"] = int(b[1] & 3);
      size_t i = 2;
      if (sss) {
        if (!need(i + 3)) return true;
        f["scrambling_sequence_index"] = double(rd24(b + i) & 0x3FFFF);
        i += 3;
      }
      if (!need(i + 11)) return true;
      std::string freq = bcdString(b + i, 4);
      f["frequency_ghz"] = freq.substr(0, 3) + "." + freq.substr(3);
      std::string orb = bcdString(b + i + 4, 2);
      bool east = (b[i + 6] & 0x80) != 0;
      f["orbital_position"] = orb.substr(0, 3) + "." + orb.substr(3) + (east ? " E" : " W");
      f["polarization"] = polarizationName((b[i + 6] >> 5) & 3);
      bool mis = (b[i + 6] & 0x10) != 0;
      f["multiple_input_stream_flag"] = mis;
      int ro = b[i + 6] & 7;
      const char* ron = "reserved";
      switch (ro) {
        case 0: ron = "0.35"; break;
        case 1: ron = "0.25"; break;
        case 2: ron = "0.20"; break;
        case 4: ron = "0.15"; break;
        case 5: ron = "0.10"; break;
        case 6: ron = "0.05"; break;
        default: break;
      }
      f["roll_off"] = ron;
      std::string sr = bcdString(b + i + 7, 4).substr(0, 7);
      f["symbol_rate_msps"] = sr.substr(0, 3) + "." + sr.substr(3);
      i += 11;
      if (mis && i < n) f["input_stream_identifier"] = int(b[i++]);
      if (mode == 2 && i < n) f["timeslice_number"] = int(b[i++]);
      if (mode == 3 && i < n) {
        int ncb = (b[i] >> 7) + 1;
        i += 1;
        Json fr = Json::array();
        for (int k = 0; k < ncb && i + 4 <= n; ++k, i += 4) {
          std::string fq = bcdString(b + i, 4);
          fr.push_back(fq.substr(0, 3) + "." + fq.substr(3));
        }
        f["channel_bond_frequencies_ghz"] = fr;
      }
      if (i < n) f["reserved"] = toHex(b + i, n - i);
      return true;
    }
    case 0x19: {  // audio_preselection
      if (!need(1)) return true;
      int np = b[0] >> 3;
      f["num_preselections"] = np;
      Json arr = Json::array();
      size_t i = 1;
      for (int k = 0; k < np && i + 2 <= n; ++k) {
        Json e = Json::object();
        e["preselection_id"] = int(b[i] >> 3);
        int ari = b[i] & 7;
        e["audio_rendering_indication"] = ari == 0 ? "no preference" : (ari == 1 ? "stereo" : (ari == 2 ? "two-dimensional" : (ari == 3 ? "three-dimensional" : (ari == 4 ? "headphones" : "reserved"))));
        uint8_t fl = b[i + 1];
        e["audio_description"] = (fl & 0x80) != 0;
        e["spoken_subtitles"] = (fl & 0x40) != 0;
        e["dialogue_enhancement"] = (fl & 0x20) != 0;
        e["interactivity_enabled"] = (fl & 0x10) != 0;
        bool lcp = (fl & 0x08) != 0, tlp = (fl & 0x04) != 0, msi = (fl & 0x02) != 0, fe = (fl & 0x01) != 0;
        i += 2;
        if (lcp) {
          if (i + 3 > n) break;
          e["language"] = languageCodeString(b + i);
          i += 3;
        }
        if (tlp) {
          if (i >= n) break;
          e["message_id"] = int(b[i++]);
        }
        if (msi) {
          if (i >= n) break;
          int nac = b[i] >> 5;
          i += 1;
          Json tags = Json::array();
          for (int q = 0; q < nac && i < n; ++q) tags.push_back(int(b[i++]));
          e["component_tags"] = tags;
        }
        if (fe) {
          if (i >= n) break;
          size_t fl2 = b[i] & 0x1F;
          i += 1;
          if (i + fl2 > n) break;
          e["future_extension"] = toHex(b + i, fl2);
          i += fl2;
        }
        arr.push_back(e);
      }
      f["preselections"] = arr;
      return true;
    }
    case 0x20: {  // TTML_subtitling
      if (!need(5)) return true;
      f["language"] = languageCodeString(b);
      int purpose = b[3] >> 2;
      const char* pn = "reserved";
      switch (purpose) {
        case 0x00: pn = "same language subtitles"; break;
        case 0x01: pn = "other language subtitles"; break;
        case 0x02: pn = "all language subtitles"; break;
        case 0x10: pn = "hard of hearing (same language)"; break;
        case 0x11: pn = "hard of hearing (other language)"; break;
        case 0x12: pn = "hard of hearing (all)"; break;
        case 0x30: pn = "audio description text"; break;
        case 0x31: pn = "content related commentary"; break;
        default: break;
      }
      f["subtitle_purpose"] = pn;
      int tts = b[3] & 3;
      f["TTS_suitability"] = tts == 0 ? "unknown" : (tts == 1 ? "suitable" : (tts == 2 ? "not suitable" : "reserved"));
      bool efu = (b[4] & 0x80) != 0, qp = (b[4] & 0x40) != 0;
      f["essential_font_usage_flag"] = efu;
      f["qualifier_present_flag"] = qp;
      int pc = b[4] & 0x0F;
      size_t i = 5;
      Json profiles = Json::array();
      for (int k = 0; k < pc && i < n; ++k) profiles.push_back(hex8(b[i++]));
      f["dvb_ttml_profiles"] = profiles;
      if (qp) {
        if (i + 4 > n) {
          info.valid = false;
          return true;
        }
        f["qualifier"] = hex32(rd32(b + i));
        i += 4;
      }
      if (efu) {
        if (i >= n) {
          info.valid = false;
          return true;
        }
        int fc = b[i++];
        Json fonts = Json::array();
        for (int k = 0; k < fc && i < n; ++k) fonts.push_back(int(b[i++] & 0x7F));
        f["font_ids"] = fonts;
      }
      if (i < n) {
        size_t tl = b[i++];
        if (i + tl <= n) f["text"] = dvbText(b + i, tl);
      }
      info.summary = std::string(pn) + " (" + f["language"].asString() + ")";
      return true;
    }
    case 0x21: {  // DTS-UHD
      if (!need(1)) return true;
      f["DecoderProfileCode"] = int(b[0] >> 2);
      f["FrameDurationCode"] = int(b[0] & 3);
      if (n > 1) {
        f["MaxPayloadCode"] = int(b[1] >> 5);
        f["StreamIndex"] = int(b[1] & 7);
      }
      if (n > 2) f["codec_selector"] = toHex(b + 2, n - 2);
      return true;
    }
    case 0x22: {  // service_prominence
      if (!need(1)) return true;
      size_t sl = b[0];
      Json arr = Json::array();
      size_t i = 1;
      size_t end = i + sl;
      while (i + 1 <= end && end <= n) {
        Json e = Json::object();
        bool sf = (b[i] & 0x80) != 0;
        e["SOGI_flag"] = sf;
        e["SOGI_priority"] = int(rd16(b + i) & 0xFFF);
        i += 2;
        if (sf) {
          if (i + 2 > end) break;
          e["service_id"] = int(rd16(b + i));
          i += 2;
        }
        arr.push_back(e);
      }
      f["entries"] = arr;
      return true;
    }
    default:
      f["data"] = toHex(b, n);
      return true;
  }
}

}  // namespace detail
}  // namespace ts
}  // namespace mats
