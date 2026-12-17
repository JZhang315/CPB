#include "mats/st2110/PcapIo.h"

#include <cstring>

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace st2110 {

namespace {

constexpr uint32_t kPcapMagicMicro = 0xA1B2C3D4u;
constexpr uint32_t kPcapMagicNano = 0xA1B23C4Du;
constexpr uint32_t kPcapngShb = 0x0A0D0D0Au;
constexpr uint32_t kPcapngBom = 0x1A2B3C4Du;
constexpr uint32_t kPcapngIdb = 1;
constexpr uint32_t kPcapngOpb = 2;  // obsolete packet block
constexpr uint32_t kPcapngSpb = 3;
constexpr uint32_t kPcapngEpb = 6;
constexpr size_t kMaxBlock = 64u * 1024u * 1024u;

uint32_t bswap32(uint32_t v) {
  return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}

int64_t ticksToNs(uint64_t ticks, uint64_t perSecond) {
  if (perSecond == 0) perSecond = 1000000;
  uint64_t sec = ticks / perSecond;
  uint64_t rem = ticks % perSecond;
  int64_t frac;
  if (perSecond <= 1000000000ull) {
    frac = int64_t(rem * (1000000000ull / perSecond));
    if (1000000000ull % perSecond) frac = int64_t(double(rem) * 1e9 / double(perSecond));
  } else {
    frac = int64_t(double(rem) * 1e9 / double(perSecond));
  }
  return int64_t(sec) * 1000000000LL + frac;
}

DecodeResult decodeIpv4(const uint8_t* p, size_t size, PacketView* out) {
  if (size < 20) return DecodeResult::Truncated;
  if ((p[0] >> 4) == 6) return DecodeResult::Ipv6;
  if ((p[0] >> 4) != 4) return DecodeResult::NotIp;
  size_t ihl = size_t(p[0] & 0x0F) * 4;
  if (ihl < 20 || ihl > size) return DecodeResult::Truncated;
  uint16_t totalLen = rd16(p + 2);
  uint16_t frag = rd16(p + 6);
  if ((frag & 0x2000) || (frag & 0x1FFF)) return DecodeResult::Fragment;
  if (p[9] != 17) return DecodeResult::NotUdp;
  size_t ipEnd = totalLen >= ihl && totalLen <= size ? totalLen : size;
  if (ipEnd < ihl + 8) return DecodeResult::Truncated;
  const uint8_t* udp = p + ihl;
  uint16_t udpLen = rd16(udp + 4);
  if (udpLen < 8) return DecodeResult::Truncated;
  size_t avail = ipEnd - ihl;
  if (udpLen > avail) return DecodeResult::Truncated;  // snap length cut the datagram
  out->src = Endpoint(rd32(p + 12), rd16(udp));
  out->dst = Endpoint(rd32(p + 16), rd16(udp + 2));
  out->dscp = uint8_t(p[1] >> 2);
  out->ttl = p[8];
  out->payload = udp + 8;
  out->payloadSize = size_t(udpLen) - 8;
  return DecodeResult::Ok;
}

DecodeResult decodeEtherType(uint16_t etherType, const uint8_t* p, size_t size, PacketView* out) {
  if (etherType == 0x86DD) return DecodeResult::Ipv6;
  if (etherType != 0x0800) return DecodeResult::NotIp;
  return decodeIpv4(p, size, out);
}

}  // namespace

DecodeResult decodeFrame(int linkType, const uint8_t* data, size_t size, PacketView* out) {
  out->vlanId = -1;
  switch (linkType) {
    case kLinkTypeEthernet: {
      if (size < 14) return DecodeResult::Truncated;
      size_t off = 12;
      uint16_t et = rd16(data + off);
      off += 2;
      while (et == 0x8100 || et == 0x88A8 || et == 0x9100) {
        if (size < off + 4) return DecodeResult::Truncated;
        if (out->vlanId < 0) out->vlanId = rd16(data + off) & 0x0FFF;
        et = rd16(data + off + 2);
        off += 4;
      }
      return decodeEtherType(et, data + off, size - off, out);
    }
    case kLinkTypeLinuxSll:
      if (size < 16) return DecodeResult::Truncated;
      return decodeEtherType(rd16(data + 14), data + 16, size - 16, out);
    case kLinkTypeLinuxSll2:
      if (size < 20) return DecodeResult::Truncated;
      return decodeEtherType(rd16(data), data + 20, size - 20, out);
    case kLinkTypeNull: {
      if (size < 4) return DecodeResult::Truncated;
      uint32_t fam = rd32le(data);
      if (fam > 0xFFFF) fam = bswap32(fam);
      if (fam == 24 || fam == 28 || fam == 30) return DecodeResult::Ipv6;
      if (fam != 2) return DecodeResult::NotIp;
      return decodeIpv4(data + 4, size - 4, out);
    }
    case kLinkTypeRaw:
    case kLinkTypeRawAlt:
    case kLinkTypeIpv4:
      return decodeIpv4(data, size, out);
    default:
      return DecodeResult::UnsupportedLink;
  }
}

// ------------------------------------------------------------------------------------------------ reader

PcapReader::~PcapReader() { close(); }

void PcapReader::close() {
  if (file_) std::fclose(file_);
  file_ = nullptr;
}

uint32_t PcapReader::u32(const uint8_t* p) const { return swapped_ ? rd32(p) : rd32le(p); }
uint16_t PcapReader::u16(const uint8_t* p) const { return swapped_ ? rd16(p) : rd16le(p); }

bool PcapReader::readExact(void* dst, size_t n) {
  if (n == 0) return true;
  size_t got = std::fread(dst, 1, n, file_);
  bytesRead_ += got;
  return got == n;
}

Status PcapReader::open(const std::string& path) {
  close();
  status_ = Status::Ok();
  stats_ = PcapStats();
  interfaces_.clear();
  bytesRead_ = 0;
  file_ = std::fopen(path.c_str(), "rb");
  if (!file_) return status_ = Status::Error("cannot open " + path);
#if defined(_WIN32)
  if (_fseeki64(file_, 0, SEEK_END) == 0) {
    long long sz = _ftelli64(file_);
    fileSize_ = sz > 0 ? uint64_t(sz) : 0;
    _fseeki64(file_, 0, SEEK_SET);
  }
#else
  if (std::fseek(file_, 0, SEEK_END) == 0) {
    long sz = std::ftell(file_);
    fileSize_ = sz > 0 ? uint64_t(sz) : 0;
    std::fseek(file_, 0, SEEK_SET);
  }
#endif
  uint8_t hdr[24];
  if (!readExact(hdr, 4)) {
    close();
    return status_ = Status::Error("file too short: " + path);
  }
  uint32_t magicLe = rd32le(hdr);
  if (magicLe == kPcapngShb) {
    pcapng_ = true;
    uint8_t rest[8];
    if (!readExact(rest, 8)) {
      close();
      return status_ = Status::Error("truncated pcapng section header");
    }
    uint32_t bom = rd32le(rest + 4);
    if (bom == kPcapngBom) swapped_ = false;
    else if (bswap32(bom) == kPcapngBom) swapped_ = true;
    else {
      close();
      return status_ = Status::Error("bad pcapng byte-order magic");
    }
    uint32_t len = u32(rest);
    if (len < 28 || len > kMaxBlock || (len % 4) != 0) {
      close();
      return status_ = Status::Error("bad pcapng section header length");
    }
    buffer_.resize(len - 12);
    if (!readExact(buffer_.data(), buffer_.size())) {
      close();
      return status_ = Status::Error("truncated pcapng section header");
    }
    return Status::Ok();
  }
  pcapng_ = false;
  if (magicLe == kPcapMagicMicro || magicLe == kPcapMagicNano) {
    swapped_ = false;
    classicNano_ = magicLe == kPcapMagicNano;
  } else if (bswap32(magicLe) == kPcapMagicMicro || bswap32(magicLe) == kPcapMagicNano) {
    swapped_ = true;
    classicNano_ = bswap32(magicLe) == kPcapMagicNano;
  } else {
    close();
    return status_ = Status::Error("not a pcap/pcapng file: " + path);
  }
  if (!readExact(hdr + 4, 20)) {
    close();
    return status_ = Status::Error("truncated pcap header");
  }
  classicLinkType_ = int(u32(hdr + 20) & 0x0FFFFFFF);
  return Status::Ok();
}

bool PcapReader::deliver(int linkType, int64_t tsNs, uint64_t tsPerSecond, const uint8_t* data, size_t caplen,
                         uint32_t origLen, PacketView* out) {
  ++stats_.frames;
  PacketView v;
  DecodeResult r = decodeFrame(linkType, data, caplen, &v);
  switch (r) {
    case DecodeResult::Ok: break;
    case DecodeResult::NotIp: ++stats_.nonIp; return false;
    case DecodeResult::Ipv6: ++stats_.ipv6Skipped; return false;
    case DecodeResult::Fragment: ++stats_.fragmentsSkipped; return false;
    case DecodeResult::NotUdp: ++stats_.nonUdp; return false;
    case DecodeResult::Truncated: ++stats_.truncated; return false;
    case DecodeResult::UnsupportedLink: ++stats_.unsupportedLink; return false;
  }
  bool precise = assumePrecise_ == 1 || (assumePrecise_ < 0 && tsPerSecond >= 1000000000ull);
  v.timestampNs = tsNs;
  v.tsSource = precise ? TimestampSource::PcapNano : TimestampSource::PcapMicro;
  v.inputId = inputId_;
  v.wireLength = origLen;
  lastTsSource_ = v.tsSource;
  ++stats_.udpPackets;
  *out = v;
  return true;
}

bool PcapReader::nextClassic(PacketView* out) {
  for (;;) {
    uint8_t rec[16];
    size_t got = std::fread(rec, 1, 16, file_);
    bytesRead_ += got;
    if (got == 0) return false;
    if (got != 16) {
      ++stats_.truncated;
      return false;
    }
    uint32_t sec = u32(rec), frac = u32(rec + 4), incl = u32(rec + 8), orig = u32(rec + 12);
    if (incl > kMaxBlock) {
      status_ = Status::Error(strf("corrupt pcap record (caplen %u)", incl));
      return false;
    }
    buffer_.resize(incl);
    if (!readExact(buffer_.data(), incl)) {
      ++stats_.truncated;
      return false;
    }
    int64_t ts = int64_t(sec) * 1000000000LL + (classicNano_ ? int64_t(frac) : int64_t(frac) * 1000);
    if (deliver(classicLinkType_, ts, classicNano_ ? 1000000000ull : 1000000ull, buffer_.data(), incl, orig, out))
      return true;
  }
}

bool PcapReader::parseSectionHeader(const uint8_t* body, size_t size) {
  // body begins after the block-total-length field: [BOM][major][minor][section len 8]...
  (void)body;
  (void)size;
  interfaces_.clear();
  return true;
}

void PcapReader::parseInterface(const uint8_t* body, size_t size) {
  Interface itf;
  if (size >= 8) itf.linkType = int(u16(body));
  size_t off = 8;
  while (off + 4 <= size) {
    uint16_t code = u16(body + off);
    uint16_t len = u16(body + off + 2);
    off += 4;
    if (code == 0) break;
    if (off + len > size) break;
    if (code == 9 && len >= 1) {  // if_tsresol
      uint8_t v = body[off];
      uint64_t tps = 1;
      if (v & 0x80) {
        int e = v & 0x7F;
        tps = e >= 63 ? (1ull << 62) : (1ull << e);
      } else {
        int e = v > 19 ? 19 : v;
        for (int i = 0; i < e; ++i) tps *= 10;
      }
      itf.tsPerSecond = tps;
    } else if (code == 14 && len >= 8) {  // if_tsoffset
      uint64_t raw = swapped_ ? rd64(body + off) : rd64le(body + off);
      itf.tsOffsetSec = int64_t(raw);
    }
    off += (size_t(len) + 3u) & ~size_t(3);
  }
  interfaces_.push_back(itf);
}

bool PcapReader::nextPcapng(PacketView* out) {
  for (;;) {
    uint8_t bh[8];
    size_t got = std::fread(bh, 1, 8, file_);
    bytesRead_ += got;
    if (got == 0) return false;
    if (got != 8) {
      ++stats_.truncated;
      return false;
    }
    uint32_t type = u32(bh);
    if (rd32le(bh) == kPcapngShb) {
      // new section: re-detect endianness
      uint8_t bom[4];
      if (!readExact(bom, 4)) return false;
      uint32_t b = rd32le(bom);
      if (b == kPcapngBom) swapped_ = false;
      else if (bswap32(b) == kPcapngBom) swapped_ = true;
      else {
        status_ = Status::Error("bad pcapng byte-order magic");
        return false;
      }
      uint32_t len = u32(bh + 4);
      if (len < 28 || len > kMaxBlock) {
        status_ = Status::Error("bad pcapng section length");
        return false;
      }
      buffer_.resize(len - 12);
      if (!readExact(buffer_.data(), buffer_.size())) return false;
      parseSectionHeader(buffer_.data(), buffer_.size());
      continue;
    }
    uint32_t len = u32(bh + 4);
    if (len < 12 || len > kMaxBlock || (len % 4) != 0) {
      status_ = Status::Error(strf("corrupt pcapng block (type %u, length %u)", type, len));
      return false;
    }
    buffer_.resize(len - 8);
    if (!readExact(buffer_.data(), buffer_.size())) {
      ++stats_.truncated;
      return false;
    }
    const uint8_t* b = buffer_.data();
    size_t bodySize = buffer_.size() - 4;  // without trailing length
    if (type == kPcapngIdb) {
      parseInterface(b, bodySize);
    } else if (type == kPcapngEpb && bodySize >= 20) {
      uint32_t ifId = u32(b);
      uint64_t ticks = (uint64_t(u32(b + 4)) << 32) | u32(b + 8);
      uint32_t cap = u32(b + 12), orig = u32(b + 16);
      if (20 + size_t(cap) > bodySize) {
        ++stats_.truncated;
        continue;
      }
      Interface itf = ifId < interfaces_.size() ? interfaces_[ifId] : Interface();
      int64_t ts = ticksToNs(ticks, itf.tsPerSecond) + itf.tsOffsetSec * 1000000000LL;
      if (deliver(itf.linkType, ts, itf.tsPerSecond, b + 20, cap, orig, out)) {
        out->inputId = inputId_ + int(ifId);
        return true;
      }
    } else if (type == kPcapngOpb && bodySize >= 20) {
      uint32_t ifId = u16(b);
      uint64_t ticks = (uint64_t(u32(b + 4)) << 32) | u32(b + 8);
      uint32_t cap = u32(b + 12), orig = u32(b + 16);
      if (20 + size_t(cap) > bodySize) {
        ++stats_.truncated;
        continue;
      }
      Interface itf = ifId < interfaces_.size() ? interfaces_[ifId] : Interface();
      int64_t ts = ticksToNs(ticks, itf.tsPerSecond) + itf.tsOffsetSec * 1000000000LL;
      if (deliver(itf.linkType, ts, itf.tsPerSecond, b + 20, cap, orig, out)) {
        out->inputId = inputId_ + int(ifId);
        return true;
      }
    } else {
      // SPB has no timestamp: unusable for timing analysis; NRB/ISB/DSB/custom blocks carry no packets.
      ++stats_.otherBlocks;
      (void)kPcapngSpb;
    }
  }
}

bool PcapReader::next(PacketView* out) {
  if (!file_ || !status_.ok()) return false;
  return pcapng_ ? nextPcapng(out) : nextClassic(out);
}

// ------------------------------------------------------------------------------------------------ writer

std::vector<uint8_t> buildUdpFrame(const Endpoint& src, const Endpoint& dst, const uint8_t* payload, size_t size,
                                   int vlanId, uint16_t ipId, uint8_t ttl, uint8_t dscp) {
  size_t eth = vlanId >= 0 ? 18 : 14;
  std::vector<uint8_t> f(eth + 28 + size);
  uint8_t* p = f.data();
  if (dst.isMulticast()) {
    p[0] = 0x01; p[1] = 0x00; p[2] = 0x5E;
    p[3] = uint8_t((dst.ip >> 16) & 0x7F); p[4] = uint8_t(dst.ip >> 8); p[5] = uint8_t(dst.ip);
  } else {
    p[0] = 0x02; p[1] = 0x00;
    wr32(p + 2, dst.ip);
  }
  p[6] = 0x02; p[7] = 0x00;
  wr32(p + 8, src.ip);
  size_t off = 12;
  if (vlanId >= 0) {
    wr16(p + off, 0x8100);
    wr16(p + off + 2, uint16_t(vlanId & 0x0FFF));
    off += 4;
  }
  wr16(p + off, 0x0800);
  off += 2;
  uint8_t* ip = p + off;
  ip[0] = 0x45;
  ip[1] = uint8_t(dscp << 2);
  wr16(ip + 2, uint16_t(28 + size));
  wr16(ip + 4, ipId);
  wr16(ip + 6, 0x4000);  // DF
  ip[8] = ttl;
  ip[9] = 17;
  wr16(ip + 10, 0);
  wr32(ip + 12, src.ip);
  wr32(ip + 16, dst.ip);
  uint32_t sum = 0;
  for (int i = 0; i < 20; i += 2) sum += rd16(ip + i);
  while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
  wr16(ip + 10, uint16_t(~sum));
  uint8_t* udp = ip + 20;
  wr16(udp, src.port);
  wr16(udp + 2, dst.port);
  wr16(udp + 4, uint16_t(8 + size));
  wr16(udp + 6, 0);
  if (size) std::memcpy(udp + 8, payload, size);
  return f;
}

PcapWriter::~PcapWriter() { close(); }

void PcapWriter::close() {
  if (file_) std::fclose(file_);
  file_ = nullptr;
}

Status PcapWriter::open(const std::string& path, bool nanosecond, uint32_t snapLen) {
  close();
  nano_ = nanosecond;
  packets_ = 0;
  file_ = std::fopen(path.c_str(), "wb");
  if (!file_) return Status::Error("cannot create " + path);
  uint8_t h[24];
  uint32_t magic = nano_ ? kPcapMagicNano : kPcapMagicMicro;
  h[0] = uint8_t(magic); h[1] = uint8_t(magic >> 8); h[2] = uint8_t(magic >> 16); h[3] = uint8_t(magic >> 24);
  h[4] = 2; h[5] = 0; h[6] = 4; h[7] = 0;
  std::memset(h + 8, 0, 8);
  h[16] = uint8_t(snapLen); h[17] = uint8_t(snapLen >> 8); h[18] = uint8_t(snapLen >> 16); h[19] = uint8_t(snapLen >> 24);
  h[20] = 1; h[21] = 0; h[22] = 0; h[23] = 0;
  if (std::fwrite(h, 1, 24, file_) != 24) return Status::Error("write failed: " + path);
  return Status::Ok();
}

Status PcapWriter::writeFrame(int64_t timestampNs, const uint8_t* frame, size_t size) {
  if (!file_) return Status::Error("pcap writer not open");
  if (timestampNs < 0) timestampNs = 0;
  uint32_t sec = uint32_t(timestampNs / 1000000000LL);
  uint32_t frac = uint32_t(timestampNs % 1000000000LL);
  if (!nano_) frac /= 1000;
  uint8_t r[16];
  auto put = [](uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); p[3] = uint8_t(v >> 24);
  };
  put(r, sec);
  put(r + 4, frac);
  put(r + 8, uint32_t(size));
  put(r + 12, uint32_t(size));
  if (std::fwrite(r, 1, 16, file_) != 16 || std::fwrite(frame, 1, size, file_) != size)
    return Status::Error("pcap write failed");
  ++packets_;
  return Status::Ok();
}

Status PcapWriter::writeUdp(int64_t timestampNs, const Endpoint& src, const Endpoint& dst, const uint8_t* payload,
                            size_t size, int vlanId) {
  std::vector<uint8_t> f = buildUdpFrame(src, dst, payload, size, vlanId, ipId_++);
  return writeFrame(timestampNs, f.data(), f.size());
}

}  // namespace st2110
}  // namespace mats
