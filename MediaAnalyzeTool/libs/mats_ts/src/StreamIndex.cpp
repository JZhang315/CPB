#include "mats/ts/StreamIndex.h"

#include <algorithm>
#include <cctype>
#include <fstream>

#include "mats/core/Bytes.h"
#include "mats/core/StringUtil.h"
#include "mats/ts/Tables.h"

namespace mats {
namespace ts {

// ================================================================================================ byte sources

struct FileByteSource::Impl {
  std::ifstream f;
  std::mutex m;
};

FileByteSource::FileByteSource() : impl_(new Impl()) {}
FileByteSource::~FileByteSource() = default;

Status FileByteSource::open(const std::string& path) {
  std::lock_guard<std::mutex> lock(impl_->m);
  impl_->f.close();
  impl_->f.clear();
  impl_->f.open(path, std::ios::binary);
  if (!impl_->f) return Status::Error("cannot open " + path);
  impl_->f.seekg(0, std::ios::end);
  size_ = int64_t(impl_->f.tellg());
  impl_->f.seekg(0, std::ios::beg);
  return Status::Ok();
}

bool FileByteSource::isOpen() const { return impl_->f.is_open(); }

size_t FileByteSource::read(int64_t offset, uint8_t* dst, size_t n) {
  std::lock_guard<std::mutex> lock(impl_->m);
  if (!impl_->f.is_open() || offset < 0 || offset >= size_) return 0;
  impl_->f.clear();
  impl_->f.seekg(std::streamoff(offset), std::ios::beg);
  impl_->f.read(reinterpret_cast<char*>(dst), std::streamsize(n));
  return size_t(impl_->f.gcount());
}

size_t MemoryByteSource::read(int64_t offset, uint8_t* dst, size_t n) {
  if (offset < 0 || size_t(offset) >= size_) return 0;
  const size_t avail = size_ - size_t(offset);
  const size_t k = n < avail ? n : avail;
  std::copy(data_ + offset, data_ + offset + std::ptrdiff_t(k), dst);
  return k;
}

// ================================================================================================ formatting

namespace {
std::string groupDigits(int64_t v) {
  std::string s = std::to_string(v < 0 ? -v : v);
  std::string out;
  int n = 0;
  for (size_t i = s.size(); i-- > 0;) {
    out.insert(out.begin(), s[i]);
    if (++n % 3 == 0 && i > 0) out.insert(out.begin(), ' ');
  }
  return v < 0 ? "-" + out : out;
}

std::string clockTime(int64_t ms) {
  int64_t h = ms / 3600000, m = (ms / 60000) % 60, sec = (ms / 1000) % 60, milli = ms % 1000;
  return strf("%02lld:%02lld:%02lld:%03lld", static_cast<long long>(h), static_cast<long long>(m), static_cast<long long>(sec),
              static_cast<long long>(milli));
}

std::string lower(std::string s) {
  for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
}  // namespace

std::string formatPtsValue(int64_t pts) {
  if (pts == kInvalidTimestamp) return "-";
  return groupDigits(pts) + " (" + clockTime(pts / 90) + ")";
}

std::string formatPcrValue(int64_t pcr) {
  if (pcr == kInvalidTimestamp) return "-";
  return groupDigits(pcr) + " (" + clockTime(pcr / 27000) + ")";
}

// ================================================================================================ field trees

FieldNode& FieldNode::add(const std::string& n, const std::string& v) {
  children.emplace_back(n, v);
  return children.back();
}

FieldNode& FieldNode::addInt(const std::string& n, int64_t v) { return add(n, std::to_string(v)); }

FieldNode& FieldNode::addHex(const std::string& n, uint64_t v, int digits) {
  return add(n, strf("0x%0*llX (%llu)", digits, static_cast<unsigned long long>(v), static_cast<unsigned long long>(v)));
}

const FieldNode* FieldNode::find(const std::string& n) const {
  if (name == n) return this;
  for (auto& c : children)
    if (const FieldNode* f = c.find(n)) return f;
  return nullptr;
}

Json FieldNode::toJson() const {
  Json j = Json::object();
  j["name"] = name;
  j["value"] = value;
  if (!children.empty()) {
    Json arr = Json::array();
    for (auto& c : children) arr.push_back(c.toJson());
    j["children"] = arr;
  }
  return j;
}

FieldNode FieldNode::fromJson(const std::string& name, const Json& j) {
  FieldNode n(name);
  switch (j.type()) {
    case Json::Type::Null: n.value = "null"; break;
    case Json::Type::Bool: n.value = j.asBool() ? "1" : "0"; break;
    case Json::Type::Number: {
      double d = j.asDouble();
      if (d == double(int64_t(d)) && d > -9e15 && d < 9e15) n.value = std::to_string(int64_t(d));
      else n.value = strf("%g", d);
      break;
    }
    case Json::Type::String: n.value = j.asString(); break;
    case Json::Type::Array: {
      n.value = strf("[%zu]", j.size());
      size_t i = 0;
      for (auto& e : j.asArray()) {
        // name array entries after a "name"/"tag" member when present
        std::string en = strf("[%zu]", i++);
        if (e.isObject()) {
          const Json* nm = e.find("name");
          if (nm && nm->isString()) en += " " + nm->asString();
        }
        n.children.push_back(fromJson(en, e));
      }
      break;
    }
    case Json::Type::Object:
      for (auto& kv : j.asObject()) n.children.push_back(fromJson(kv.first, kv.second));
      break;
  }
  return n;
}

FieldNode tsPacketFieldTree(const TsPacket& p) {
  FieldNode n("Transport Packet");
  n.addHex("sync_byte", p.raw ? p.raw[0] : 0x47, 2);
  n.addBool("transport_error_indicator", p.tei);
  n.addBool("payload_unit_start_indicator", p.pusi);
  n.addBool("transport_priority", p.priority);
  n.addHex("PID", p.pid, 4);
  n.addInt("transport_scrambling_control", p.scrambling);
  n.addInt("adaptation_field_control", p.afc);
  n.addInt("continuity_counter", p.cc);
  if (p.prefix) n.add("TP_extra_header", toHex(p.prefix, 4, true, " "));
  if (p.hasAdaptationField()) {
    const TsAdaptationField& a = p.af;
    FieldNode& af = n.add("adaptation_field");
    af.addInt("adaptation_field_length", a.length);
    if (a.length > 0) {
      af.addBool("discontinuity_indicator", a.discontinuity);
      af.addBool("random_access_indicator", a.randomAccess);
      af.addBool("elementary_stream_priority_indicator", a.esPriority);
      af.addBool("PCR_flag", a.hasPcr);
      af.addBool("OPCR_flag", a.hasOpcr);
      af.addBool("splicing_point_flag", a.hasSplicing);
      af.addBool("transport_private_data_flag", a.hasPrivateData);
      af.addBool("adaptation_field_extension_flag", a.hasExtension);
      if (a.hasPcr && a.pcr != kInvalidTimestamp) {
        FieldNode& pc = af.add("program_clock_reference", formatPcrValue(a.pcr));
        pc.addInt("program_clock_reference_base", a.pcr / 300);
        pc.addInt("program_clock_reference_extension", a.pcr % 300);
      }
      if (a.hasOpcr && a.opcr != kInvalidTimestamp) {
        FieldNode& pc = af.add("original_program_clock_reference", formatPcrValue(a.opcr));
        pc.addInt("original_program_clock_reference_base", a.opcr / 300);
        pc.addInt("original_program_clock_reference_extension", a.opcr % 300);
      }
      if (a.hasSplicing) af.addInt("splice_countdown", a.spliceCountdown);
      if (a.hasPrivateData) {
        FieldNode& pd = af.add("transport_private_data", toHex(a.privateData.data, a.privateData.size, true, " "));
        pd.addInt("transport_private_data_length", int64_t(a.privateData.size));
      }
      if (a.hasExtension) {
        FieldNode& ex = af.add("adaptation_field_extension");
        ex.addBool("ltw_valid_flag", a.ltwValid);
        if (a.ltwValid) ex.addInt("ltw_offset", a.ltwOffset);
        if (a.piecewiseRateValid) ex.addInt("piecewise_rate", a.piecewiseRate);
        if (a.seamlessSpliceValid) {
          ex.addInt("splice_type", a.spliceType);
          ex.add("DTS_next_AU", formatPtsValue(a.dtsNextAu));
        }
      }
    }
  }
  if (p.hasPayload()) n.addInt("payload_bytes", p.payloadSize);
  return n;
}

FieldNode pesHeaderFieldTree(const PesHeader& h) {
  std::string title = "PES Packet";
  if (h.hasPts) title += " { PTS = " + formatPtsValue(h.pts) + " }";
  FieldNode n(title);
  n.add("packet_start_code_prefix", "0x000001");
  n.addHex("stream_id", h.streamId, 2).add("name", h.streamIdName());
  n.addInt("PES_packet_length", h.packetLength);
  if (!h.hasOptionalHeader) return n;
  n.addInt("PES_scrambling_control", h.scrambling);
  n.addBool("PES_priority", h.priority);
  n.addBool("data_alignment_indicator", h.dataAlignment);
  n.addBool("copyright", h.copyright);
  n.addBool("original_or_copy", h.original);
  n.addInt("PTS_DTS_flags", (h.hasPts ? 2 : 0) | (h.hasDts ? 1 : 0));
  n.addBool("ESCR_flag", h.hasEscr);
  n.addBool("ES_rate_flag", h.hasEsRate);
  n.addBool("DSM_trick_mode_flag", h.hasDsmTrickMode);
  n.addBool("additional_copy_info_flag", h.hasAdditionalCopyInfo);
  n.addBool("PES_CRC_flag", h.hasCrc);
  n.addBool("PES_extension_flag", h.hasExtension);
  FieldNode& hd = n.addInt("PES_header_data_length", h.headerDataLength);
  if (h.hasPts) hd.add("PTS", formatPtsValue(h.pts));
  if (h.hasDts) hd.add("DTS", formatPtsValue(h.dts));
  if (h.hasEscr) hd.add("ESCR", formatPcrValue(h.escr));
  if (h.hasEsRate) hd.add("ES_rate", strf("%u (%.0f bit/s)", h.esRate, double(h.esRate) * 400.0));
  if (h.hasDsmTrickMode) {
    FieldNode& t = hd.addInt("trick_mode_control", h.trickModeControl);
    t.addInt("trick_mode_field", h.trickModeField);
  }
  if (h.hasAdditionalCopyInfo) hd.addInt("additional_copy_info", h.additionalCopyInfo);
  if (h.hasCrc) hd.addHex("previous_PES_packet_CRC", h.previousPesCrc, 4);
  if (h.hasExtension) {
    FieldNode& e = hd.add("PES_extension");
    e.addBool("PES_private_data_flag", h.hasPrivateData);
    e.addBool("pack_header_field_flag", h.hasPackHeader);
    e.addBool("program_packet_sequence_counter_flag", h.hasProgramPacketSequenceCounter);
    e.addBool("P-STD_buffer_flag", h.hasPStdBuffer);
    e.addBool("PES_extension_flag_2", h.hasExtension2);
    if (h.hasPrivateData) e.add("PES_private_data", toHex(h.privateData, 16, true, " "));
    if (h.hasPackHeader) e.addInt("pack_field_length", h.packFieldLength);
    if (h.hasProgramPacketSequenceCounter) {
      e.addInt("program_packet_sequence_counter", h.programPacketSequenceCounter);
      e.addBool("MPEG1_MPEG2_identifier", h.mpeg1Mpeg2Identifier);
      e.addInt("original_stuff_length", h.originalStuffLength);
    }
    if (h.hasPStdBuffer) {
      e.addBool("P-STD_buffer_scale", h.pStdBufferScale);
      e.add("P-STD_buffer_size", strf("%u (%u bytes)", unsigned(h.pStdBufferSize), unsigned(h.pStdBufferSize) * (h.pStdBufferScale ? 1024u : 128u)));
    }
    if (h.hasExtension2) {
      e.addInt("PES_extension_field_length", h.extension2Length);
      e.addBool("stream_id_extension_flag", h.streamIdExtensionFlag);
      if (!h.streamIdExtensionFlag) e.addHex("stream_id_extension", h.streamIdExtension, 2);
      if (h.hasTref) e.add("TREF", formatPtsValue(h.tref));
    }
  }
  return n;
}

FieldNode sectionFieldTree(const Section& s) {
  Json j = sectionToJson(s);
  std::string title = tableIdName(s.tableId, s.pid);
  FieldNode n = FieldNode::fromJson(title, j);
  n.value = s.syntaxIndicator ? strf("version %d, section %d/%d", s.version, s.sectionNumber, s.lastSectionNumber) : std::string();
  if (s.syntaxIndicator || s.raw.size() >= 4) {
    if (s.raw.size() >= 4) n.add("CRC_32", strf("0x%08X%s", rd32(s.raw.data() + s.raw.size() - 4), s.crcValid ? "" : " (error)"));
  }
  return n;
}

// ================================================================================================ positions

int64_t PacketPositionMap::onPacket(int64_t offset, int packetSize) {
  if (cps_.empty() || offset != next_ || cps_.back().size != packetSize) {
    Cp c;
    c.offset = offset;
    c.index = count_;
    c.size = packetSize;
    cps_.push_back(c);
  }
  next_ = offset + packetSize;
  return count_++;
}

int64_t PacketPositionMap::packetIndexOf(int64_t offset) const {
  if (cps_.empty() || offset < cps_.front().offset) return -1;
  auto it = std::upper_bound(cps_.begin(), cps_.end(), offset, [](int64_t o, const Cp& c) { return o < c.offset; });
  const Cp& c = *(it - 1);
  const int64_t nextIndex = (it == cps_.end()) ? count_ : it->index;
  const int64_t k = (offset - c.offset) / c.size;
  if (c.index + k >= nextIndex) return -1;
  return c.index + k;
}

int64_t PacketPositionMap::offsetOf(int64_t index) const {
  if (cps_.empty() || index < 0 || index >= count_) return -1;
  auto it = std::upper_bound(cps_.begin(), cps_.end(), index, [](int64_t i, const Cp& c) { return i < c.index; });
  const Cp& c = *(it - 1);
  return c.offset + (index - c.index) * c.size;
}

int PacketPositionMap::packetSizeAt(int64_t offset) const {
  if (cps_.empty()) return kTsPacketSize;
  auto it = std::upper_bound(cps_.begin(), cps_.end(), offset, [](int64_t o, const Cp& c) { return o < c.offset; });
  if (it == cps_.begin()) return cps_.front().size;
  return (it - 1)->size;
}

void PacketPositionMap::clear() {
  cps_.clear();
  next_ = -1;
  count_ = 0;
}

void EsOffsetMap::add(int64_t esOffset, int64_t fileOffset, int64_t packetOffset) {
  if (!e_.empty() && esOffset < e_.back().es) return;  // must be non-decreasing
  if (!e_.empty() && esOffset == e_.back().es) e_.pop_back();
  E e;
  e.es = esOffset;
  e.file = fileOffset;
  e.packet = packetOffset;
  e_.push_back(e);
  while (e_.size() > max_) e_.pop_front();
  if (esOffset > end_) end_ = esOffset;
}

void EsOffsetMap::addPes(const PesPacket& p) {
  for (auto& c : p.layout) add(p.esOffset + int64_t(c.payloadOffset), c.packetOffset + c.posInPacket, c.packetOffset);
  const int64_t payloadBytes = int64_t(p.totalBytes) - int64_t(p.header.headerLength);
  if (payloadBytes > 0 && p.esOffset + payloadBytes > end_) end_ = p.esOffset + payloadBytes;
}

const EsOffsetMap::E* EsOffsetMap::findEntry(int64_t es) const {
  if (e_.empty() || es < e_.front().es || es >= end_) return nullptr;
  auto it = std::upper_bound(e_.begin(), e_.end(), es, [](int64_t v, const E& e) { return v < e.es; });
  return &*(it - 1);
}

int64_t EsOffsetMap::fileOffsetFor(int64_t es) const {
  const E* e = findEntry(es);
  return e ? e->file + (es - e->es) : -1;
}

int64_t EsOffsetMap::packetOffsetFor(int64_t es) const {
  const E* e = findEntry(es);
  return e ? e->packet : -1;
}

void EsOffsetMap::trimBefore(int64_t es) {
  // keep the entry covering `es`
  while (e_.size() > 1 && e_[1].es <= es) e_.pop_front();
}

// ================================================================================================ index

const char* indexLayerName(IndexLayer l) {
  switch (l) {
    case IndexLayer::TS: return "TS";
    case IndexLayer::PSI: return "PSI";
    case IndexLayer::PES: return "PES";
    case IndexLayer::ES: return "ES";
  }
  return "?";
}

const char* indexKindName(IndexKind k) {
  switch (k) {
    case IndexKind::TsPacket: return "ts_packet";
    case IndexKind::Section: return "section";
    case IndexKind::PesPacket: return "pes_packet";
    case IndexKind::EsUnit: return "es_unit";
    case IndexKind::Error: return "error";
  }
  return "?";
}

const char* indexColorName(IndexColor c) {
  switch (c) {
    case IndexColor::TsPacket: return "ts_packet";
    case IndexColor::Psi: return "psi";
    case IndexColor::Pes: return "pes";
    case IndexColor::ParameterSet: return "parameter_set";
    case IndexColor::Sei: return "sei";
    case IndexColor::SliceI: return "slice_i";
    case IndexColor::SliceP: return "slice_p";
    case IndexColor::SliceB: return "slice_b";
    case IndexColor::AudioFrame: return "audio_frame";
    case IndexColor::Data: return "data";
    case IndexColor::Error: return "error";
    case IndexColor::Other: return "other";
  }
  return "?";
}

Json IndexItemDetails::toJson() const {
  Json j = Json::object();
  j["ok"] = ok;
  if (!error.empty()) j["error"] = error;
  j["title"] = title;
  j["tree"] = tree.toJson();
  j["raw_hex"] = toHex(raw.data(), raw.size());
  j["raw_offset"] = double(rawOffset);
  return j;
}

StreamIndex::StreamIndex(const StreamIndexOptions& o) : opt_(o) {}

void StreamIndex::setPacketSize(int ps) {
  std::lock_guard<std::mutex> lock(mtx_);
  packetSize_ = ps;
}

int StreamIndex::packetSize() const {
  std::lock_guard<std::mutex> lock(mtx_);
  return packetSize_;
}

void StreamIndex::push(IndexItem it) {
  if (items_.size() >= opt_.maxItems) {
    ++dropped_;
    return;
  }
  it.seq = seq_++;
  IndexPidCounts& c = counts_[it.pid];
  ++c.items[int(it.layer)];
  if (it.kind == IndexKind::Error) ++c.errors;
  items_.push_back(it);
  ++revision_;
}

namespace {
bool itemLess(const IndexItem& a, const IndexItem& b) {
  if (a.offset != b.offset) return a.offset < b.offset;
  if (a.layer != b.layer) return a.layer < b.layer;
  return a.seq < b.seq;
}
}  // namespace

void StreamIndex::sortLocked() const {
  if (sortedCount_ == items_.size()) return;
  auto mid = items_.begin() + std::ptrdiff_t(sortedCount_);
  std::stable_sort(mid, items_.end(), itemLess);
  std::inplace_merge(items_.begin(), mid, items_.end(), itemLess);
  sortedCount_ = items_.size();
}

uint32_t StreamIndex::label(const std::string& s) {
  auto it = labelIds_.find(s);
  if (it != labelIds_.end()) return it->second;
  uint32_t id = uint32_t(labels_.size());
  labels_.push_back(s);
  labelIds_.emplace(s, id);
  return id;
}

int64_t StreamIndex::onPacket(int64_t offset, int ps, const TsPacket* p) {
  std::lock_guard<std::mutex> lock(mtx_);
  packetSize_ = ps;
  const int64_t idx = pos_.onPacket(offset, ps);
  if (!p) return idx;
  const bool flagged = p->af.discontinuity || p->af.randomAccess || p->tei;
  if (opt_.allTsPackets || (opt_.pcrPackets && p->af.hasPcr) || (opt_.flaggedPackets && flagged)) {
    IndexItem it;
    it.offset = offset;
    it.packetIndex = idx;
    it.pid = p->pid;
    it.layer = IndexLayer::TS;
    it.kind = IndexKind::TsPacket;
    it.color = p->tei ? IndexColor::Error : IndexColor::TsPacket;
    it.value = p->af.hasPcr ? p->af.pcr : kInvalidTimestamp;
    it.flags = uint8_t((p->af.hasPcr ? kIdxFlagPcr : 0) | (p->af.discontinuity ? kIdxFlagDiscontinuity : 0) |
                       (p->af.randomAccess ? kIdxFlagRandomAccess : 0) | (p->tei ? kIdxFlagTei : 0) | (p->scrambling ? kIdxFlagScrambled : 0));
    push(it);
  }
  return idx;
}

void StreamIndex::addSection(const Section& s, bool crcOk) {
  if (!opt_.sections) return;
  std::lock_guard<std::mutex> lock(mtx_);
  IndexItem it;
  it.offset = s.startOffset >= 0 ? s.startOffset : s.byteOffset;
  it.packetIndex = pos_.packetIndexOf(it.offset);
  it.pid = s.pid;
  it.layer = IndexLayer::PSI;
  it.kind = IndexKind::Section;
  it.color = crcOk ? IndexColor::Psi : IndexColor::Error;
  it.value = int64_t((uint64_t(s.tableId) << 32) | (uint64_t(s.version) << 16) | (uint64_t(s.sectionNumber) << 8) | s.lastSectionNumber);
  it.aux = s.tableIdExtension;
  // which section starting in that packet (several sections may start in one packet)
  if (it.offset == lastSectionOffset_) ++sectionSub_;
  else sectionSub_ = 0;
  lastSectionOffset_ = it.offset;
  it.value2 = sectionSub_;
  it.flags = uint8_t((s.syntaxIndicator ? kIdxFlagLongSection : 0) | (crcOk ? 0 : kIdxFlagCrcError));
  push(it);
}

void StreamIndex::addPes(uint16_t pid, const PesHeader& h, int64_t offset) {
  if (!opt_.pes) return;
  std::lock_guard<std::mutex> lock(mtx_);
  IndexItem it;
  it.offset = offset;
  it.packetIndex = pos_.packetIndexOf(offset);
  it.pid = pid;
  it.layer = IndexLayer::PES;
  it.kind = IndexKind::PesPacket;
  it.color = IndexColor::Pes;
  it.value = h.hasPts ? h.pts : kInvalidTimestamp;
  it.value2 = h.hasDts ? h.dts : kInvalidTimestamp;
  it.aux = h.streamId;
  push(it);
}

void StreamIndex::addError(int64_t offset, int64_t packetIndex, int pid, const std::string& text) {
  if (!opt_.errors) return;
  std::lock_guard<std::mutex> lock(mtx_);
  IndexItem it;
  it.offset = offset;
  it.packetIndex = packetIndex >= 0 ? packetIndex : pos_.packetIndexOf(offset);
  it.pid = uint16_t(pid >= 0 && pid < 8192 ? pid : kPidNull);
  it.layer = IndexLayer::TS;
  it.kind = IndexKind::Error;
  it.color = IndexColor::Error;
  it.aux = label(text);
  push(it);
}

void StreamIndex::addEsLayout(const PesPacket& p) {
  std::lock_guard<std::mutex> lock(mtx_);
  auto it = esMaps_.find(p.pid);
  if (it == esMaps_.end()) it = esMaps_.emplace(p.pid, EsOffsetMap(opt_.esMapMaxEntries)).first;
  it->second.addPes(p);
}

bool StreamIndex::addEsItem(uint16_t pid, int64_t esOffset, const std::string& text, IndexColor color, int64_t pts, int64_t dts) {
  std::lock_guard<std::mutex> lock(mtx_);
  auto m = esMaps_.find(pid);
  if (m == esMaps_.end()) return false;
  const int64_t file = m->second.fileOffsetFor(esOffset);
  if (file < 0) return false;
  IndexItem it;
  it.offset = file;
  it.packetIndex = pos_.packetIndexOf(m->second.packetOffsetFor(esOffset));
  it.pid = pid;
  it.layer = IndexLayer::ES;
  it.kind = IndexKind::EsUnit;
  it.color = color;
  it.value = pts;
  it.value2 = dts;
  it.aux = label(text);
  push(it);
  return true;
}

int64_t StreamIndex::esToFileOffset(uint16_t pid, int64_t esOffset) const {
  std::lock_guard<std::mutex> lock(mtx_);
  auto m = esMaps_.find(pid);
  return m == esMaps_.end() ? -1 : m->second.fileOffsetFor(esOffset);
}

int64_t StreamIndex::esToPacketOffset(uint16_t pid, int64_t esOffset) const {
  std::lock_guard<std::mutex> lock(mtx_);
  auto m = esMaps_.find(pid);
  return m == esMaps_.end() ? -1 : m->second.packetOffsetFor(esOffset);
}

void StreamIndex::trimEsMap(uint16_t pid, int64_t before) {
  std::lock_guard<std::mutex> lock(mtx_);
  auto m = esMaps_.find(pid);
  if (m != esMaps_.end()) m->second.trimBefore(before);
}

int64_t StreamIndex::packetIndexOf(int64_t offset) const {
  std::lock_guard<std::mutex> lock(mtx_);
  return pos_.packetIndexOf(offset);
}

void StreamIndex::clear() {
  std::lock_guard<std::mutex> lock(mtx_);
  items_.clear();
  sortedCount_ = 0;
  seq_ = 0;
  ++revision_;
  dropped_ = 0;
  pos_.clear();
  esMaps_.clear();
  labels_.clear();
  labelIds_.clear();
  counts_.clear();
  lastSectionOffset_ = -1;
  sectionSub_ = 0;
}

uint64_t StreamIndex::revision() const {
  std::lock_guard<std::mutex> lock(mtx_);
  return revision_;
}

size_t StreamIndex::size() const {
  std::lock_guard<std::mutex> lock(mtx_);
  return items_.size();
}

uint64_t StreamIndex::droppedItems() const {
  std::lock_guard<std::mutex> lock(mtx_);
  return dropped_;
}

IndexItem StreamIndex::item(size_t pos) const {
  std::lock_guard<std::mutex> lock(mtx_);
  sortLocked();
  return pos < items_.size() ? items_[pos] : IndexItem();
}

std::vector<IndexItem> StreamIndex::items(size_t pos, size_t count) const {
  std::lock_guard<std::mutex> lock(mtx_);
  sortLocked();
  std::vector<IndexItem> v;
  for (size_t i = pos; i < items_.size() && v.size() < count; ++i) v.push_back(items_[i]);
  return v;
}

std::string StreamIndex::describe(const IndexItem& it) const {
  std::lock_guard<std::mutex> lock(mtx_);
  return describeLocked(it);
}

std::string StreamIndex::describeLocked(const IndexItem& it) const {
  switch (it.kind) {
    case IndexKind::TsPacket: {
      std::vector<std::string> parts;
      if (it.flags & kIdxFlagPcr) parts.push_back("PCR = " + formatPcrValue(it.value));
      if (it.flags & kIdxFlagDiscontinuity) parts.push_back("discontinuity");
      if (it.flags & kIdxFlagRandomAccess) parts.push_back("random access");
      if (it.flags & kIdxFlagTei) parts.push_back("transport error");
      if (it.flags & kIdxFlagScrambled) parts.push_back("scrambled");
      return parts.empty() ? std::string("Transport Packet") : "Transport Packet { " + join(parts, ", ") + " }";
    }
    case IndexKind::Section: {
      const uint8_t tid = it.tableId();
      std::string s = tableIdName(tid, it.pid);
      if (tid == 0x02) s += strf(" program %u", unsigned(it.aux));
      else if (isEitTableId(tid)) s += strf(" service %u", unsigned(it.aux));
      if (it.flags & kIdxFlagLongSection) s += strf(" v%d sec %d/%d", it.version(), it.sectionNumber(), it.lastSectionNumber());
      if (it.flags & kIdxFlagCrcError) s += " (CRC error)";
      return s;
    }
    case IndexKind::PesPacket: {
      std::string s = "PES Packet";
      if (it.value != kInvalidTimestamp) {
        s += " { PTS = " + formatPtsValue(it.value);
        if (it.value2 != kInvalidTimestamp) s += ", DTS = " + formatPtsValue(it.value2);
        s += " }";
      } else {
        s += " { " + pesStreamIdName(uint8_t(it.aux)) + " }";
      }
      return s;
    }
    case IndexKind::EsUnit:
    case IndexKind::Error:
      return it.aux < labels_.size() ? labels_[it.aux] : std::string();
  }
  return std::string();
}

size_t StreamIndex::lowerBound(int64_t offset) const {
  std::lock_guard<std::mutex> lock(mtx_);
  sortLocked();
  auto it = std::lower_bound(items_.begin(), items_.end(), offset, [](const IndexItem& a, int64_t o) { return a.offset < o; });
  return size_t(it - items_.begin());
}

std::vector<uint32_t> StreamIndex::filter(const IndexFilter& f) const {
  std::lock_guard<std::mutex> lock(mtx_);
  sortLocked();
  std::vector<uint32_t> out;
  const std::string needle = lower(f.text);
  auto first = std::lower_bound(items_.begin(), items_.end(), f.fromOffset, [](const IndexItem& a, int64_t o) { return a.offset < o; });
  for (auto it = first; it != items_.end() && it->offset <= f.toOffset; ++it) {
    if (f.errorsOnly && it->kind != IndexKind::Error && it->color != IndexColor::Error) continue;
    auto pl = f.pidLayers.find(it->pid);
    const uint8_t mask = pl != f.pidLayers.end() ? pl->second : f.defaultLayers;
    if (!(mask & indexLayerBit(it->layer))) continue;
    if (!needle.empty() && lower(describeLocked(*it)).find(needle) == std::string::npos) continue;
    out.push_back(uint32_t(it - items_.begin()));
  }
  return out;
}

std::map<uint16_t, IndexPidCounts> StreamIndex::pidCounts() const {
  std::lock_guard<std::mutex> lock(mtx_);
  return counts_;
}

bool StreamIndex::readPacket(ByteSource& src, int64_t offset, std::vector<uint8_t>* pkt, int* prefix) const {
  const int ps = pos_.packetSizeAt(offset);
  const int pre = ps == kTsPacketSize192 ? 4 : 0;
  pkt->resize(size_t(ps));
  if (offset - pre < 0) return false;
  if (src.read(offset - pre, pkt->data(), size_t(ps)) != size_t(ps)) return false;
  *prefix = pre;
  return (*pkt)[size_t(pre)] == kTsSyncByte;
}

IndexItemDetails StreamIndex::details(const IndexItem& it, ByteSource& src) const {
  std::lock_guard<std::mutex> lock(mtx_);
  IndexItemDetails d;
  d.title = describeLocked(it);
  std::vector<uint8_t> pkt;
  int pre = 0;
  if (it.kind == IndexKind::TsPacket || it.kind == IndexKind::Error || it.kind == IndexKind::EsUnit) {
    int64_t off = it.offset;
    if (it.kind == IndexKind::EsUnit) off = it.packetIndex >= 0 ? pos_.offsetOf(it.packetIndex) : -1;
    if (off < 0 || !readPacket(src, off, &pkt, &pre)) {
      d.error = "cannot read the packet at the item offset";
      return d;
    }
    TsPacket p;
    parseTsPacket(pkt.data() + pre, &p, int(pkt.size()));
    p.prefix = pre ? pkt.data() : nullptr;
    d.tree = tsPacketFieldTree(p);
    if (it.kind != IndexKind::TsPacket) {
      FieldNode top(d.title);
      top.add("PID", strf("0x%04X", it.pid));
      top.addInt("offset", it.offset);
      top.children.push_back(d.tree);
      d.tree = top;
    }
    d.raw = pkt;
    d.rawOffset = off - pre;
    d.ok = true;
    return d;
  }
  // Sections / PES: re-read packets of the PID starting at the item offset and reassemble.
  const int64_t maxScan = 64ll * 1024 * 1024;
  int64_t off = it.offset;
  const int ps = pos_.packetSizeAt(off);
  if (it.kind == IndexKind::Section) {
    std::vector<Section> found;
    SectionReassembler r;
    r.setPid(it.pid);
    r.setCallback([&](const Section& s) {
      if (s.startOffset == it.offset) found.push_back(s);
    });
    while (off - it.offset < maxScan && found.size() <= size_t(it.value2)) {
      if (!readPacket(src, off, &pkt, &pre)) break;
      TsPacket p;
      if (parseTsPacket(pkt.data() + pre, &p, ps) && p.pid == it.pid) {
        if (off == it.offset && !p.pusi) break;
        r.feed(p, off, 0, 0);
      }
      off += ps;
    }
    if (found.size() <= size_t(it.value2)) {
      d.error = "section could not be reassembled from the input";
      return d;
    }
    const Section& s = found[size_t(it.value2)];
    d.tree = sectionFieldTree(s);
    d.raw = s.raw;
    d.ok = true;
    return d;
  }
  // PES
  bool done = false;
  PesPacket out;
  PesReassembler r;
  r.setPid(it.pid);
  r.setMaxPayload(1u << 20);
  r.setCallback([&](const PesPacket& p) {
    if (!done && p.byteOffset == it.offset) {
      out = p;
      done = true;
    }
  });
  bool started = false;
  while (!done && off - it.offset < maxScan) {
    if (!readPacket(src, off, &pkt, &pre)) break;
    TsPacket p;
    if (parseTsPacket(pkt.data() + pre, &p, ps) && p.pid == it.pid && p.hasPayload()) {
      if (!started) {
        if (!p.pusi) break;
        started = true;
      } else if (p.pusi) {
        r.flush();
        break;
      }
      r.feed(p, off, 0, 0, kInvalidTimestamp);
    }
    off += ps;
  }
  if (!done) r.flush();
  if (!done) {
    d.error = "PES packet could not be reassembled from the input";
    return d;
  }
  d.tree = pesHeaderFieldTree(out.header);
  d.tree.name = d.title;
  d.tree.addInt("payload_bytes", int64_t(out.totalBytes) - out.header.headerLength);
  d.tree.addInt("ts_packets", out.tsPacketCount);
  if (!out.complete) d.tree.add("warning", "incomplete PES packet");
  // raw: re-serialised PES (header bytes from the first packet + payload)
  std::vector<uint8_t> first;
  if (readPacket(src, it.offset, &first, &pre)) {
    TsPacket p;
    if (parseTsPacket(first.data() + pre, &p, ps) && p.payloadSize >= out.header.headerLength)
      d.raw.assign(p.payload, p.payload + out.header.headerLength);
  }
  d.raw.insert(d.raw.end(), out.payload.begin(), out.payload.end());
  d.ok = true;
  return d;
}

}  // namespace ts
}  // namespace mats
