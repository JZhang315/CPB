#include "mats/codec/Nal.h"

#include <cstring>

#include "mats/core/BitReader.h"

namespace mats {
namespace codec {

const char* nalCodecName(NalCodec c) {
  switch (c) {
    case NalCodec::AVC: return "H.264";
    case NalCodec::HEVC: return "HEVC";
    case NalCodec::VVC: return "VVC";
  }
  return "?";
}

size_t findStartCode(const uint8_t* data, size_t size, size_t from, int* startCodeLen) {
  if (startCodeLen) *startCodeLen = 0;
  if (!data || size < 3) return size;
  size_t i = from;
  while (i + 2 < size) {
    // fast skip using the third byte: if data[i+2] > 1 the start code cannot begin at i, i+1 or i+2
    uint8_t b2 = data[i + 2];
    if (b2 > 1) {
      i += 3;
      continue;
    }
    if (b2 == 1 && data[i] == 0 && data[i + 1] == 0) {
      if (startCodeLen) *startCodeLen = (i > 0 && data[i - 1] == 0) ? 4 : 3;
      return i;
    }
    ++i;
  }
  return size;
}

size_t findNalUnits(const uint8_t* data, size_t size, std::vector<NalUnitRef>* out) {
  if (!data || !out) return 0;
  size_t added = 0;
  int scLen = 0;
  size_t pos = findStartCode(data, size, 0, &scLen);
  while (pos < size) {
    size_t nalStart = pos + 3;
    int nextLen = 0;
    size_t next = findStartCode(data, size, nalStart, &nextLen);
    size_t nalEnd = next;
    // trailing zero bytes belong to the byte stream (or are the zero_byte of a 4 byte start code)
    while (nalEnd > nalStart && data[nalEnd - 1] == 0) --nalEnd;
    if (nalEnd > nalStart) {
      NalUnitRef ref;
      ref.offset = nalStart;
      ref.size = nalEnd - nalStart;
      ref.startCodeLen = scLen;
      out->push_back(ref);
      ++added;
    }
    pos = next;
    scLen = nextLen;
  }
  return added;
}

size_t splitLengthPrefixedNalUnits(const uint8_t* data, size_t size, int lengthSize, std::vector<NalUnitRef>* out,
                                   bool* truncated) {
  if (truncated) *truncated = false;
  if (!data || !out || lengthSize < 1 || lengthSize > 4) return 0;
  size_t added = 0;
  size_t pos = 0;
  while (pos + size_t(lengthSize) <= size) {
    uint32_t len = 0;
    for (int i = 0; i < lengthSize; ++i) len = (len << 8) | data[pos + size_t(i)];
    size_t start = pos + size_t(lengthSize);
    if (len == 0) {
      pos = start;
      continue;
    }
    if (start + len > size) {
      if (truncated) *truncated = true;
      break;
    }
    NalUnitRef ref;
    ref.offset = start;
    ref.size = len;
    ref.startCodeLen = lengthSize;
    out->push_back(ref);
    ++added;
    pos = start + len;
  }
  if (pos < size && pos + size_t(lengthSize) > size && truncated) *truncated = true;
  return added;
}

const char* nalTypeName(NalCodec codec, int type) {
  switch (codec) {
    case NalCodec::AVC:
      switch (type) {
        case 0: return "Unspecified";
        case 1: return "Slice (non-IDR)";
        case 2: return "Slice data partition A";
        case 3: return "Slice data partition B";
        case 4: return "Slice data partition C";
        case 5: return "Slice (IDR)";
        case 6: return "SEI";
        case 7: return "SPS";
        case 8: return "PPS";
        case 9: return "AUD";
        case 10: return "End of sequence";
        case 11: return "End of stream";
        case 12: return "Filler data";
        case 13: return "SPS extension";
        case 14: return "Prefix NAL unit";
        case 15: return "Subset SPS";
        case 16: return "DPS";
        case 19: return "Slice (auxiliary)";
        case 20: return "Slice extension (SVC/MVC)";
        case 21: return "Slice extension (3D-AVC)";
        default: return (type >= 24 && type <= 31) ? "Unspecified" : "Reserved";
      }
    case NalCodec::HEVC:
      switch (type) {
        case 0: return "TRAIL_N";
        case 1: return "TRAIL_R";
        case 2: return "TSA_N";
        case 3: return "TSA_R";
        case 4: return "STSA_N";
        case 5: return "STSA_R";
        case 6: return "RADL_N";
        case 7: return "RADL_R";
        case 8: return "RASL_N";
        case 9: return "RASL_R";
        case 10: case 12: case 14: return "RSV_VCL_N";
        case 11: case 13: case 15: return "RSV_VCL_R";
        case 16: return "BLA_W_LP";
        case 17: return "BLA_W_RADL";
        case 18: return "BLA_N_LP";
        case 19: return "IDR_W_RADL";
        case 20: return "IDR_N_LP";
        case 21: return "CRA_NUT";
        case 22: case 23: return "RSV_IRAP_VCL";
        case 32: return "VPS";
        case 33: return "SPS";
        case 34: return "PPS";
        case 35: return "AUD";
        case 36: return "EOS";
        case 37: return "EOB";
        case 38: return "FD";
        case 39: return "PREFIX_SEI";
        case 40: return "SUFFIX_SEI";
        default:
          if (type >= 24 && type <= 31) return "RSV_VCL";
          if (type >= 41 && type <= 47) return "RSV_NVCL";
          return "Unspecified";
      }
    case NalCodec::VVC:
      switch (type) {
        case 0: return "TRAIL_NUT";
        case 1: return "STSA_NUT";
        case 2: return "RADL_NUT";
        case 3: return "RASL_NUT";
        case 4: case 5: case 6: return "RSV_VCL";
        case 7: return "IDR_W_RADL";
        case 8: return "IDR_N_LP";
        case 9: return "CRA_NUT";
        case 10: return "GDR_NUT";
        case 11: return "RSV_IRAP_11";
        case 12: return "OPI_NUT";
        case 13: return "DCI_NUT";
        case 14: return "VPS_NUT";
        case 15: return "SPS_NUT";
        case 16: return "PPS_NUT";
        case 17: return "PREFIX_APS_NUT";
        case 18: return "SUFFIX_APS_NUT";
        case 19: return "PH_NUT";
        case 20: return "AUD_NUT";
        case 21: return "EOS_NUT";
        case 22: return "EOB_NUT";
        case 23: return "PREFIX_SEI_NUT";
        case 24: return "SUFFIX_SEI_NUT";
        case 25: return "FD_NUT";
        case 26: case 27: return "RSV_NVCL";
        default: return "UNSPEC";
      }
  }
  return "?";
}

bool isVclNalType(NalCodec codec, int type) {
  switch (codec) {
    case NalCodec::AVC: return (type >= 1 && type <= 5) || type == 19 || type == 20 || type == 21;
    case NalCodec::HEVC: return type >= 0 && type <= 31;
    case NalCodec::VVC: return type >= 0 && type <= 11;
  }
  return false;
}

bool isIrapNalType(NalCodec codec, int type) {
  switch (codec) {
    case NalCodec::AVC: return type == 5;
    case NalCodec::HEVC: return type >= 16 && type <= 23;
    case NalCodec::VVC: return type >= 7 && type <= 10;
  }
  return false;
}

std::string NalUnit::typeName() const { return nalTypeName(codec, type); }
bool NalUnit::isVcl() const { return isVclNalType(codec, type); }
bool NalUnit::isParameterSet() const {
  switch (codec) {
    case NalCodec::AVC: return type == 7 || type == 8 || type == 13 || type == 15;
    case NalCodec::HEVC: return type == 32 || type == 33 || type == 34;
    case NalCodec::VVC: return type == 13 || type == 14 || type == 15 || type == 16 || type == 17 || type == 18;
  }
  return false;
}
bool NalUnit::isSei() const {
  switch (codec) {
    case NalCodec::AVC: return type == 6;
    case NalCodec::HEVC: return type == 39 || type == 40;
    case NalCodec::VVC: return type == 23 || type == 24;
  }
  return false;
}
bool NalUnit::isAud() const {
  switch (codec) {
    case NalCodec::AVC: return type == 9;
    case NalCodec::HEVC: return type == 35;
    case NalCodec::VVC: return type == 20;
  }
  return false;
}

bool parseNalHeader(NalCodec codec, const uint8_t* data, size_t size, NalUnit* out) {
  if (!out) return false;
  out->codec = codec;
  out->type = -1;
  out->refIdc = 0;
  out->layerId = 0;
  out->temporalId = 0;
  out->forbiddenZeroBit = false;
  out->raw = data;
  out->rawSize = size;
  out->headerSize = 0;
  if (!data) return false;
  switch (codec) {
    case NalCodec::AVC:
      if (size < 1) return false;
      out->forbiddenZeroBit = (data[0] & 0x80) != 0;
      out->refIdc = (data[0] >> 5) & 3;
      out->type = data[0] & 0x1f;
      out->headerSize = 1;
      return true;
    case NalCodec::HEVC:
      if (size < 2) return false;
      out->forbiddenZeroBit = (data[0] & 0x80) != 0;
      out->type = (data[0] >> 1) & 0x3f;
      out->layerId = ((data[0] & 1) << 5) | (data[1] >> 3);
      out->temporalId = (data[1] & 7) - 1;
      if (out->temporalId < 0) out->temporalId = 0;
      out->headerSize = 2;
      return true;
    case NalCodec::VVC:
      if (size < 2) return false;
      out->forbiddenZeroBit = (data[0] & 0x80) != 0;
      out->layerId = data[0] & 0x3f;  // forbidden(1) reserved(1) layer(6)
      out->type = (data[1] >> 3) & 0x1f;
      out->temporalId = (data[1] & 7) - 1;
      if (out->temporalId < 0) out->temporalId = 0;
      out->headerSize = 2;
      return true;
  }
  return false;
}

bool parseNalUnit(NalCodec codec, const uint8_t* data, size_t size, NalUnit* out) {
  if (!parseNalHeader(codec, data, size, out)) {
    if (out) out->rbsp.clear();
    return false;
  }
  size_t hs = size_t(out->headerSize);
  if (size > hs) out->rbsp = removeEmulationPrevention(data + hs, size - hs);
  else out->rbsp.clear();
  return true;
}

// ---------------------------------------------------------------- AnnexBSplitter

AnnexBSplitter::AnnexBSplitter(size_t maxNalSize) : maxNalSize_(maxNalSize ? maxNalSize : (size_t(64) << 20)) {}

void AnnexBSplitter::reset() {
  buffer_.clear();
  bufferStreamOffset_ = 0;
  bytesFed_ = 0;
  discarded_ = 0;
  haveStart_ = false;
  startCodeLen_ = 0;
  scanPos_ = 0;
}

void AnnexBSplitter::feed(const uint8_t* data, size_t size, std::vector<Output>* out) {
  feed(data, size, [out](const Output& o) { if (out) out->push_back(o); });
}

void AnnexBSplitter::flush(std::vector<Output>* out) {
  flush([out](const Output& o) { if (out) out->push_back(o); });
}

void AnnexBSplitter::feed(const uint8_t* data, size_t size, const Callback& cb) {
  if (!data || size == 0) return;
  buffer_.insert(buffer_.end(), data, data + size);
  bytesFed_ += int64_t(size);
  process(cb, false);
}

void AnnexBSplitter::flush(const Callback& cb) {
  process(cb, true);
  if (haveStart_ && buffer_.size() > size_t(startCodeLen_)) {
    size_t end = buffer_.size();
    while (end > size_t(startCodeLen_) && buffer_[end - 1] == 0) --end;
    if (end > size_t(startCodeLen_)) {
      Output o;
      o.offset = bufferStreamOffset_ + startCodeLen_;
      o.startCodeLen = startCodeLen_;
      o.data.assign(buffer_.begin() + startCodeLen_, buffer_.begin() + long(end));
      if (cb) cb(o);
    }
  } else {
    discarded_ += int64_t(buffer_.size());
  }
  bufferStreamOffset_ += int64_t(buffer_.size());
  buffer_.clear();
  haveStart_ = false;
  startCodeLen_ = 0;
  scanPos_ = 0;
}

void AnnexBSplitter::process(const Callback& cb, bool flushing) {
  (void)flushing;
  const uint8_t* d = buffer_.data();
  size_t n = buffer_.size();
  if (!haveStart_) {
    int len = 0;
    size_t p = findStartCode(d, n, 0, &len);
    if (p >= n) {
      // keep the last 3 bytes (a start code could straddle the chunk boundary); discard the rest
      size_t keep = n < 3 ? n : 3;
      size_t drop = n - keep;
      if (drop) {
        buffer_.erase(buffer_.begin(), buffer_.begin() + long(drop));
        bufferStreamOffset_ += int64_t(drop);
        discarded_ += int64_t(drop);
      }
      scanPos_ = 0;
      return;
    }
    // the start code may be 4 bytes: include the zero_byte if present directly before
    size_t scStart = (len == 4) ? p - 1 : p;
    if (scStart) {
      buffer_.erase(buffer_.begin(), buffer_.begin() + long(scStart));
      bufferStreamOffset_ += int64_t(scStart);
      discarded_ += int64_t(scStart);
    }
    haveStart_ = true;
    startCodeLen_ = len;
    scanPos_ = size_t(len);
    d = buffer_.data();
    n = buffer_.size();
  }
  // emit all complete NAL units
  for (;;) {
    int nextLen = 0;
    size_t from = scanPos_ > size_t(startCodeLen_) ? scanPos_ : size_t(startCodeLen_);
    size_t p = findStartCode(d, n, from, &nextLen);
    if (p >= n) {
      // no further start code; remember where to resume (back up 3 bytes for straddling codes)
      scanPos_ = n > from + 3 ? n - 3 : from;
      if (n > maxNalSize_) {
        // oversized garbage: drop everything but keep searching for a start code
        discarded_ += int64_t(n);
        bufferStreamOffset_ += int64_t(n);
        buffer_.clear();
        haveStart_ = false;
        startCodeLen_ = 0;
        scanPos_ = 0;
      }
      return;
    }
    size_t nalStart = size_t(startCodeLen_);
    size_t nalEnd = p;
    while (nalEnd > nalStart && d[nalEnd - 1] == 0) --nalEnd;
    if (nalEnd > nalStart) {
      Output o;
      o.offset = bufferStreamOffset_ + int64_t(nalStart);
      o.startCodeLen = startCodeLen_;
      o.data.assign(d + nalStart, d + nalEnd);
      if (cb) cb(o);
    }
    size_t scStart = (nextLen == 4) ? p - 1 : p;
    buffer_.erase(buffer_.begin(), buffer_.begin() + long(scStart));
    bufferStreamOffset_ += int64_t(scStart);
    startCodeLen_ = nextLen;
    scanPos_ = size_t(nextLen);
    d = buffer_.data();
    n = buffer_.size();
  }
}

}  // namespace codec
}  // namespace mats
