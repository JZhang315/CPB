#include "mats/ts/Pes.h"

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace ts {

std::string pesStreamIdName(uint8_t id) {
  if (id >= 0xC0 && id <= 0xDF) return strf("audio stream %d", id - 0xC0);
  if (id >= 0xE0 && id <= 0xEF) return strf("video stream %d", id - 0xE0);
  switch (id) {
    case 0xB9: return "MPEG_program_end_code";
    case 0xBA: return "pack_header";
    case 0xBB: return "system_header";
    case 0xBC: return "program_stream_map";
    case 0xBD: return "private_stream_1";
    case 0xBE: return "padding_stream";
    case 0xBF: return "private_stream_2";
    case 0xF0: return "ECM_stream";
    case 0xF1: return "EMM_stream";
    case 0xF2: return "DSMCC_stream";
    case 0xF3: return "ISO/IEC 13522 stream";
    case 0xF4: return "H.222.1 type A";
    case 0xF5: return "H.222.1 type B";
    case 0xF6: return "H.222.1 type C";
    case 0xF7: return "H.222.1 type D";
    case 0xF8: return "H.222.1 type E";
    case 0xF9: return "ancillary_stream";
    case 0xFA: return "SL-packetized stream";
    case 0xFB: return "FlexMux stream";
    case 0xFC: return "metadata stream";
    case 0xFD: return "extended_stream_id";
    case 0xFE: return "reserved data stream";
    case 0xFF: return "program_stream_directory";
    default: return strf("stream_id 0x%02X", id);
  }
}

std::string PesHeader::streamIdName() const { return pesStreamIdName(streamId); }

static bool hasOptionalPesHeader(uint8_t id) {
  switch (id) {
    case kStreamIdProgramStreamMap:
    case kStreamIdPadding:
    case kStreamIdPrivate2:
    case kStreamIdEcm:
    case kStreamIdEmm:
    case kStreamIdDsmcc:
    case kStreamIdH222Type_E:
    case kStreamIdProgramStreamDirectory:
      return false;
    default:
      return true;
  }
}

static int64_t read33(const uint8_t* p) {
  return (int64_t(p[0] & 0x0E) << 29) | (int64_t(p[1]) << 22) | (int64_t(p[2] & 0xFE) << 14) | (int64_t(p[3]) << 7) | (p[4] >> 1);
}

static int64_t readEscr(const uint8_t* p) {
  int64_t base = (int64_t(p[0] & 0x38) << 27) | (int64_t(p[0] & 0x03) << 28) | (int64_t(p[1]) << 20) | (int64_t(p[2] & 0xF8) << 12) |
                 (int64_t(p[2] & 0x03) << 13) | (int64_t(p[3]) << 5) | (p[4] >> 3);
  int ext = ((p[4] & 0x03) << 7) | (p[5] >> 1);
  return base * 300 + ext;
}

int parsePesHeader(const uint8_t* d, size_t n, PesHeader* h) {
  *h = PesHeader();
  if (n < 6) return 0;
  if (d[0] != 0 || d[1] != 0 || d[2] != 1) return -1;
  h->streamId = d[3];
  h->packetLength = rd16(d + 4);
  h->hasOptionalHeader = hasOptionalPesHeader(h->streamId);
  if (!h->hasOptionalHeader) {
    h->headerLength = 6;
    return 6;
  }
  if (n < 9) return 0;
  if ((d[6] & 0xC0) != 0x80) {
    // Not an MPEG-2 PES header ('10' marker missing): could be MPEG-1 style
    int r = parseMpeg1PesHeader(d, n, h);
    return r;
  }
  h->scrambling = uint8_t((d[6] >> 4) & 3);
  h->priority = (d[6] & 0x08) != 0;
  h->dataAlignment = (d[6] & 0x04) != 0;
  h->copyright = (d[6] & 0x02) != 0;
  h->original = (d[6] & 0x01) != 0;
  uint8_t flags = d[7];
  h->headerDataLength = d[8];
  size_t total = 9 + size_t(h->headerDataLength);
  if (n < total) return 0;
  const uint8_t* p = d + 9;
  const uint8_t* end = d + total;
  int ptsDts = flags >> 6;
  if (ptsDts == 2) {
    if (p + 5 > end) return int(total);
    h->hasPts = true;
    h->pts = read33(p);
    p += 5;
  } else if (ptsDts == 3) {
    if (p + 10 > end) return int(total);
    h->hasPts = h->hasDts = true;
    h->pts = read33(p);
    h->dts = read33(p + 5);
    p += 10;
  }
  if (flags & 0x20) {
    if (p + 6 > end) return int(total);
    h->hasEscr = true;
    h->escr = readEscr(p);
    p += 6;
  }
  if (flags & 0x10) {
    if (p + 3 > end) return int(total);
    h->hasEsRate = true;
    h->esRate = (rd24(p) >> 1) & 0x3FFFFF;
    p += 3;
  }
  if (flags & 0x08) {
    if (p + 1 > end) return int(total);
    h->hasDsmTrickMode = true;
    h->trickModeControl = uint8_t(p[0] >> 5);
    h->trickModeField = uint8_t(p[0] & 0x1F);
    p += 1;
  }
  if (flags & 0x04) {
    if (p + 1 > end) return int(total);
    h->hasAdditionalCopyInfo = true;
    h->additionalCopyInfo = uint8_t(p[0] & 0x7F);
    p += 1;
  }
  if (flags & 0x02) {
    if (p + 2 > end) return int(total);
    h->hasCrc = true;
    h->previousPesCrc = rd16(p);
    p += 2;
  }
  if (flags & 0x01) {
    if (p + 1 > end) return int(total);
    h->hasExtension = true;
    uint8_t ef = p[0];
    p += 1;
    if (ef & 0x80) {
      if (p + 16 > end) return int(total);
      h->hasPrivateData = true;
      for (int i = 0; i < 16; ++i) h->privateData[i] = p[i];
      p += 16;
    }
    if (ef & 0x40) {
      if (p + 1 > end) return int(total);
      h->hasPackHeader = true;
      h->packFieldLength = p[0];
      p += 1 + h->packFieldLength;
      if (p > end) return int(total);
    }
    if (ef & 0x20) {
      if (p + 2 > end) return int(total);
      h->hasProgramPacketSequenceCounter = true;
      h->programPacketSequenceCounter = uint8_t(p[0] & 0x7F);
      h->mpeg1Mpeg2Identifier = (p[1] & 0x40) != 0;
      h->originalStuffLength = uint8_t(p[1] & 0x3F);
      p += 2;
    }
    if (ef & 0x10) {
      if (p + 2 > end) return int(total);
      h->hasPStdBuffer = true;
      h->pStdBufferScale = (p[0] & 0x20) != 0;
      h->pStdBufferSize = uint16_t(rd16(p) & 0x1FFF);
      p += 2;
    }
    if (ef & 0x01) {
      if (p + 1 > end) return int(total);
      h->hasExtension2 = true;
      h->extension2Length = uint8_t(p[0] & 0x7F);
      const uint8_t* e2 = p + 1;
      const uint8_t* e2end = e2 + h->extension2Length;
      if (e2end > end) return int(total);
      if (h->extension2Length >= 1) {
        h->streamIdExtensionFlag = (e2[0] & 0x80) != 0;
        if (!h->streamIdExtensionFlag) {
          h->streamIdExtension = uint8_t(e2[0] & 0x7F);
        } else if (h->extension2Length >= 6 && (e2[0] & 0x01)) {
          // tref_extension_flag == 0 means TREF present (inverted flag in spec)
        }
        if (h->streamIdExtensionFlag && h->extension2Length >= 6) {
          bool trefExtFlag = (e2[0] & 0x01) != 0;
          if (!trefExtFlag) {
            h->hasTref = true;
            h->tref = read33(e2 + 1);
          }
        }
      }
      p = e2end;
    }
  }
  h->headerLength = int(total);
  return int(total);
}

int parseMpeg1PesHeader(const uint8_t* d, size_t n, PesHeader* h) {
  *h = PesHeader();
  if (n < 6) return 0;
  if (d[0] != 0 || d[1] != 0 || d[2] != 1) return -1;
  h->streamId = d[3];
  h->packetLength = rd16(d + 4);
  h->hasOptionalHeader = hasOptionalPesHeader(h->streamId);
  size_t i = 6;
  if (!h->hasOptionalHeader) {
    h->headerLength = 6;
    return 6;
  }
  // stuffing bytes
  while (i < n && d[i] == 0xFF) ++i;
  if (i >= n) return 0;
  if ((d[i] & 0xC0) == 0x40) {  // STD buffer
    if (i + 2 > n) return 0;
    h->hasPStdBuffer = true;
    h->pStdBufferScale = (d[i] & 0x20) != 0;
    h->pStdBufferSize = uint16_t(rd16(d + i) & 0x1FFF);
    i += 2;
  }
  if (i >= n) return 0;
  uint8_t c = d[i];
  if ((c & 0xF0) == 0x20) {
    if (i + 5 > n) return 0;
    h->hasPts = true;
    h->pts = read33(d + i);
    i += 5;
  } else if ((c & 0xF0) == 0x30) {
    if (i + 10 > n) return 0;
    h->hasPts = h->hasDts = true;
    h->pts = read33(d + i);
    h->dts = read33(d + i + 5);
    i += 10;
  } else if (c == 0x0F) {
    i += 1;
  } else {
    return -1;
  }
  h->headerLength = int(i);
  return int(i);
}

Json PesHeader::toJson() const {
  Json j = Json::object();
  j["stream_id"] = strf("0x%02X", streamId);
  j["stream_id_name"] = streamIdName();
  j["PES_packet_length"] = int(packetLength);
  if (hasOptionalHeader) {
    j["scrambling_control"] = int(scrambling);
    j["PES_priority"] = priority;
    j["data_alignment_indicator"] = dataAlignment;
    j["copyright"] = copyright;
    j["original_or_copy"] = original;
    if (hasPts) {
      j["PTS"] = double(pts);
      j["PTS_time"] = ptsToString(pts);
    }
    if (hasDts) {
      j["DTS"] = double(dts);
      j["DTS_time"] = ptsToString(dts);
    }
    if (hasEscr) j["ESCR"] = double(escr);
    if (hasEsRate) j["ES_rate_bps"] = double(esRate) * 400.0;
    if (hasDsmTrickMode) {
      j["trick_mode_control"] = int(trickModeControl);
      j["trick_mode_field"] = int(trickModeField);
    }
    if (hasAdditionalCopyInfo) j["additional_copy_info"] = int(additionalCopyInfo);
    if (hasCrc) j["previous_PES_packet_CRC"] = strf("0x%04X", previousPesCrc);
    if (hasExtension) {
      Json e = Json::object();
      if (hasPrivateData) e["PES_private_data"] = toHex(privateData, 16);
      if (hasPackHeader) e["pack_field_length"] = int(packFieldLength);
      if (hasProgramPacketSequenceCounter) {
        e["program_packet_sequence_counter"] = int(programPacketSequenceCounter);
        e["MPEG1_MPEG2_identifier"] = mpeg1Mpeg2Identifier;
        e["original_stuff_length"] = int(originalStuffLength);
      }
      if (hasPStdBuffer) {
        e["P-STD_buffer_scale"] = pStdBufferScale;
        e["P-STD_buffer_size"] = int(pStdBufferSize) * (pStdBufferScale ? 1024 : 128);
      }
      if (hasExtension2) {
        e["PES_extension_field_length"] = int(extension2Length);
        if (!streamIdExtensionFlag) e["stream_id_extension"] = strf("0x%02X", streamIdExtension);
        if (hasTref) e["TREF"] = double(tref);
      }
      j["extension"] = e;
    }
    j["PES_header_data_length"] = int(headerDataLength);
  }
  j["header_length"] = headerLength;
  return j;
}

// ---------------------------------------------------------------------------------------- reassembler

PesReassembler::PesReassembler() { head_.reserve(300); }

void PesReassembler::reset() {
  active_ = false;
  headerDone_ = false;
  expectedTotal_ = 0;
  lastCc_ = -1;
  esCount_ = 0;
  head_.clear();
  pkt_.payload.clear();
  pkt_.layout.clear();
}

void PesReassembler::finish(bool complete) {
  if (!active_) return;
  active_ = false;
  if (!headerDone_) {
    // never got a full header: try once more with what we have
    int r = parsePesHeader(head_.data(), head_.size(), &pkt_.header);
    if (r <= 0) {
      ++headerErrors_;
      ++discarded_;
      head_.clear();
      pkt_.payload.clear();
      return;
    }
    headerDone_ = true;
    pkt_.pts = pkt_.header.hasPts ? pkt_.header.pts : kInvalidTimestamp;
    pkt_.dts = pkt_.header.hasDts ? pkt_.header.dts : kInvalidTimestamp;
    pkt_.esOffset = esCount_;
    if (head_.size() > size_t(r)) addPayload(head_.data() + r, head_.size() - size_t(r), pkt_.byteOffset, 0);
    if (hcb_) hcb_(pkt_.header, pkt_.byteOffset, pkt_.streamTimeNs, pkt_.pcrAtStart);
  }
  pkt_.complete = complete;
  if (expectedTotal_ && pkt_.totalBytes != expectedTotal_) {
    ++lengthMismatch_;
    pkt_.complete = false;
  }
  ++count_;
  if (cb_) cb_(pkt_);
  head_.clear();
  pkt_.payload.clear();
  pkt_.layout.clear();
}

void PesReassembler::addPayload(const uint8_t* d, size_t n, int64_t packetOffset, int posInPacket) {
  if (!n) return;
  if (recordLayout_) {
    const uint32_t at = uint32_t(esCount_ - pkt_.esOffset);
    if (pkt_.layout.empty() || pkt_.layout.back().packetOffset != packetOffset) {
      PesPacket::EsChunk c;
      c.payloadOffset = at;
      c.packetOffset = packetOffset;
      c.posInPacket = uint16_t(posInPacket < 0 ? 0 : posInPacket);
      pkt_.layout.push_back(c);
    }
  }
  esCount_ += int64_t(n);
  if (!collect_) return;
  if (pkt_.payload.size() + n > maxPayload_) {
    pkt_.truncated = true;
    size_t room = maxPayload_ > pkt_.payload.size() ? maxPayload_ - pkt_.payload.size() : 0;
    pkt_.payload.insert(pkt_.payload.end(), d, d + room);
  } else {
    pkt_.payload.insert(pkt_.payload.end(), d, d + n);
  }
}

void PesReassembler::append(const uint8_t* d, int n, int64_t packetOffset, int posInPacket) {
  if (n <= 0) return;
  pkt_.totalBytes += size_t(n);
  if (!headerDone_) {
    head_.insert(head_.end(), d, d + n);
    int r = parsePesHeader(head_.data(), head_.size(), &pkt_.header);
    if (r < 0) {
      ++headerErrors_;
      ++discarded_;
      active_ = false;
      head_.clear();
      return;
    }
    if (r == 0) {
      if (head_.size() > 512) {  // header cannot be that long: corrupt
        ++headerErrors_;
        ++discarded_;
        active_ = false;
        head_.clear();
      }
      return;
    }
    headerDone_ = true;
    pkt_.pts = pkt_.header.hasPts ? pkt_.header.pts : kInvalidTimestamp;
    pkt_.dts = pkt_.header.hasDts ? pkt_.header.dts : kInvalidTimestamp;
    if (pkt_.header.packetLength) expectedTotal_ = 6 + size_t(pkt_.header.packetLength);
    pkt_.esOffset = esCount_;
    if (hcb_) hcb_(pkt_.header, pkt_.byteOffset, pkt_.streamTimeNs, pkt_.pcrAtStart);
    // header bytes may span packets: the remaining bytes of head_ belong to the current packet
    if (head_.size() > size_t(r)) {
      const size_t tail = head_.size() - size_t(r);  // all from the current packet
      addPayload(head_.data() + r, tail, packetOffset, posInPacket + n - int(tail));
    }
    head_.clear();
    return;
  }
  addPayload(d, size_t(n), packetOffset, posInPacket);
}

void PesReassembler::start(const TsPacket& pkt, const uint8_t* d, int n, int64_t byteOffset, int64_t streamTimeNs,
                           int64_t arrivalWallNs, int64_t pcr) {
  active_ = true;
  headerDone_ = false;
  expectedTotal_ = 0;
  head_.clear();
  pkt_.payload.clear();
  pkt_.header = PesHeader();
  pkt_.pts = pkt_.dts = kInvalidTimestamp;
  pkt_.byteOffset = byteOffset;
  pkt_.arrivalWallNs = arrivalWallNs;
  pkt_.streamTimeNs = streamTimeNs;
  pkt_.pcrAtStart = pcr;
  pkt_.tsPacketCount = 1;
  pkt_.totalBytes = 0;
  pkt_.complete = true;
  pkt_.truncated = false;
  pkt_.layout.clear();
  pkt_.esOffset = esCount_;
  append(d, n, byteOffset, int(d - pkt.raw));
  if (active_ && expectedTotal_ && pkt_.totalBytes >= expectedTotal_) finish(true);
}

void PesReassembler::feed(const TsPacket& pkt, int64_t byteOffset, int64_t streamTimeNs, int64_t arrivalWallNs, int64_t currentPcr) {
  if (!pkt.hasPayload() || pkt.payloadSize <= 0) {
    if (pkt.pusi && active_) finish(false);
    return;
  }
  if (lastCc_ >= 0 && !pkt.af.discontinuity) {
    int expect = (lastCc_ + 1) & 0x0F;
    if (pkt.cc == lastCc_) return;  // duplicate
    if (pkt.cc != expect && active_) {
      // CC break: terminate current PES as incomplete
      finish(false);
      if (!pkt.pusi) {
        lastCc_ = pkt.cc;
        return;
      }
    }
  }
  lastCc_ = pkt.cc;
  if (pkt.pusi) {
    if (active_) finish(expectedTotal_ == 0);  // unbounded PES terminated by next PUSI is complete
    start(pkt, pkt.payload, pkt.payloadSize, byteOffset, streamTimeNs, arrivalWallNs, currentPcr);
    return;
  }
  if (!active_) return;
  ++pkt_.tsPacketCount;
  append(pkt.payload, pkt.payloadSize, byteOffset, int(pkt.payload - pkt.raw));
  if (active_ && expectedTotal_ && pkt_.totalBytes >= expectedTotal_) finish(true);
}

void PesReassembler::flush() {
  if (active_) finish(expectedTotal_ == 0 ? false : pkt_.totalBytes >= expectedTotal_);
}

}  // namespace ts
}  // namespace mats
