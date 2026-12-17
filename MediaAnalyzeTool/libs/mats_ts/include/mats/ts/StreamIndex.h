#pragma once
// Syntax-level stream index ("Stream view" of a packet analyzer): a compact, offset ordered list of items across the
// TS / PSI / PES / ES layers. Items are ~40 bytes; display strings and full field trees are produced on demand, the
// latter by re-reading the input through a ByteSource (designed for multi-GB files).
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/core/Time.h"
#include "mats/ts/Pes.h"
#include "mats/ts/Section.h"
#include "mats/ts/TsPacket.h"

namespace mats {
namespace ts {

// ------------------------------------------------------------------------------------------------ byte sources

// Random access to the analysed bytes (file offsets as reported by the analyzer).
class ByteSource {
 public:
  virtual ~ByteSource() = default;
  // Reads up to n bytes at offset; returns the number of bytes read (0 at/after the end).
  virtual size_t read(int64_t offset, uint8_t* dst, size_t n) = 0;
  virtual int64_t size() const = 0;
};

class FileByteSource : public ByteSource {
 public:
  FileByteSource();
  ~FileByteSource() override;
  Status open(const std::string& path);
  bool isOpen() const;
  size_t read(int64_t offset, uint8_t* dst, size_t n) override;
  int64_t size() const override { return size_; }

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  int64_t size_ = 0;
};

class MemoryByteSource : public ByteSource {
 public:
  MemoryByteSource(const uint8_t* data, size_t size) : data_(data), size_(size) {}
  size_t read(int64_t offset, uint8_t* dst, size_t n) override;
  int64_t size() const override { return int64_t(size_); }

 private:
  const uint8_t* data_;
  size_t size_;
};

// ------------------------------------------------------------------------------------------------ field trees

// "name = value" tree for a property panel.
struct FieldNode {
  std::string name;
  std::string value;
  std::vector<FieldNode> children;

  FieldNode() = default;
  explicit FieldNode(std::string n, std::string v = std::string()) : name(std::move(n)), value(std::move(v)) {}
  FieldNode& add(const std::string& n, const std::string& v = std::string());
  FieldNode& add(const std::string& n, const char* v) { return add(n, std::string(v ? v : "")); }
  FieldNode& addInt(const std::string& n, int64_t v);
  FieldNode& addBool(const std::string& n, bool v) { return add(n, v ? "1" : "0"); }
  FieldNode& addHex(const std::string& n, uint64_t v, int digits);  // "0x0100 (256)"
  const FieldNode* find(const std::string& n) const;                 // depth-first by name
  Json toJson() const;                                               // {"name", "value", "children": [...]}
  static FieldNode fromJson(const std::string& name, const Json& j); // generic conversion of a decoded Json tree
};

FieldNode tsPacketFieldTree(const TsPacket& p);
FieldNode pesHeaderFieldTree(const PesHeader& h);
FieldNode sectionFieldTree(const Section& s);  // header + decoded table (descriptors included)

// "4 552 188 982 (14:02:59:877)" for a 90 kHz value / "1 365 633 998 195 (14:02:59:036)" for 27 MHz.
std::string formatPtsValue(int64_t pts90k);
std::string formatPcrValue(int64_t pcr27m);

// ------------------------------------------------------------------------------------------------ positions

// Maps file offsets to packet indices. One checkpoint per contiguous run of packets (sync loss / garbage / size
// change start a new run), so the memory is independent of the stream length.
class PacketPositionMap {
 public:
  // Registers the next packet; returns its index.
  int64_t onPacket(int64_t offset, int packetSize);
  int64_t packetIndexOf(int64_t offset) const;  // -1 when unknown
  int64_t offsetOf(int64_t packetIndex) const;  // -1 when unknown
  int64_t packetCount() const { return count_; }
  int packetSizeAt(int64_t offset) const;
  void clear();

 private:
  struct Cp {
    int64_t offset;
    int64_t index;
    int size;
  };
  std::vector<Cp> cps_;
  int64_t next_ = -1;
  int64_t count_ = 0;
};

// ES byte offset (PES payload bytes of one PID counted from the start) -> exact file offset of that byte.
// Fed with PesPacket::esOffset/layout. Keeps at most maxEntries chunks (one per TS packet): it is a sliding window,
// ES units are expected to be resolved shortly after the corresponding PES-payload callback.
class EsOffsetMap {
 public:
  explicit EsOffsetMap(size_t maxEntries = size_t(1) << 20) : max_(maxEntries) {}
  // The bytes [esOffset, next entry) are contiguous in the file starting at fileOffset; packetOffset is the
  // file offset of the TS packet carrying them.
  void add(int64_t esOffset, int64_t fileOffset, int64_t packetOffset);
  void addPes(const PesPacket& p);
  int64_t fileOffsetFor(int64_t esOffset) const;    // -1 when not covered
  int64_t packetOffsetFor(int64_t esOffset) const;  // -1 when not covered
  int64_t firstEsOffset() const { return e_.empty() ? -1 : e_.front().es; }
  int64_t endEsOffset() const { return end_; }
  void trimBefore(int64_t esOffset);
  size_t size() const { return e_.size(); }
  void clear() {
    e_.clear();
    end_ = 0;
  }

 private:
  struct E {
    int64_t es;
    int64_t file;
    int64_t packet;
  };
  const E* findEntry(int64_t esOffset) const;
  std::deque<E> e_;
  size_t max_;
  int64_t end_ = 0;
};

// ------------------------------------------------------------------------------------------------ index

enum class IndexLayer : uint8_t { TS = 0, PSI = 1, PES = 2, ES = 3 };
constexpr uint8_t indexLayerBit(IndexLayer l) { return uint8_t(1u << unsigned(l)); }
constexpr uint8_t kAllIndexLayers = 0x0F;
const char* indexLayerName(IndexLayer l);

enum class IndexKind : uint8_t { TsPacket, Section, PesPacket, EsUnit, Error };
const char* indexKindName(IndexKind k);

enum class IndexColor : uint8_t { TsPacket, Psi, Pes, ParameterSet, Sei, SliceI, SliceP, SliceB, AudioFrame, Data, Error, Other };
const char* indexColorName(IndexColor c);

// IndexItem::flags
constexpr uint8_t kIdxFlagPcr = 0x01;
constexpr uint8_t kIdxFlagDiscontinuity = 0x02;
constexpr uint8_t kIdxFlagRandomAccess = 0x04;
constexpr uint8_t kIdxFlagTei = 0x08;
constexpr uint8_t kIdxFlagScrambled = 0x10;
constexpr uint8_t kIdxFlagLongSection = 0x20;  // section items: section_syntax_indicator
constexpr uint8_t kIdxFlagCrcError = 0x40;     // section items

struct IndexItem {
  int64_t offset = 0;        // file offset (TS/PSI/PES: packet sync byte; ES: exact first byte of the unit)
  int64_t packetIndex = -1;
  int64_t value = kInvalidTimestamp;   // TS: PCR | PES: PTS | PSI: table_id<<32 | version<<16 | section<<8 | last | ES: PTS
  int64_t value2 = kInvalidTimestamp;  // PES: DTS | ES: DTS | PSI: n-th section starting in that packet
  uint32_t aux = 0;          // PES: stream_id | PSI: table_id_extension | ES/Error: label id (display string)
  uint32_t seq = 0;          // insertion number (stable order within one offset)
  uint16_t pid = 0;
  IndexLayer layer = IndexLayer::TS;
  IndexKind kind = IndexKind::TsPacket;
  IndexColor color = IndexColor::TsPacket;
  uint8_t flags = 0;
  // PSI helpers
  uint8_t tableId() const { return uint8_t(uint64_t(value) >> 32); }
  uint8_t version() const { return uint8_t((uint64_t(value) >> 16) & 0xFF); }
  uint8_t sectionNumber() const { return uint8_t((uint64_t(value) >> 8) & 0xFF); }
  uint8_t lastSectionNumber() const { return uint8_t(uint64_t(value) & 0xFF); }
};

struct StreamIndexOptions {
  bool allTsPackets = false;    // one TS item per packet (large: ~40 bytes x packets); otherwise only flagged ones
  bool pcrPackets = true;       // TS items for packets with PCR
  bool flaggedPackets = true;   // TS items for discontinuity / random_access / TEI packets
  bool sections = true;
  bool pes = true;
  bool errors = true;           // ETR 290 occurrences as Error items
  size_t maxItems = 50000000;   // hard cap (items beyond are counted in droppedItems())
  size_t esMapMaxEntries = size_t(1) << 20;  // per PID
};

struct IndexFilter {
  std::map<uint16_t, uint8_t> pidLayers;  // PID -> layer bit mask; PIDs not listed use defaultLayers
  uint8_t defaultLayers = kAllIndexLayers;
  std::string text;                       // case-insensitive substring of the display string
  int64_t fromOffset = 0;
  int64_t toOffset = INT64_MAX;
  bool errorsOnly = false;
};

struct IndexPidCounts {
  uint64_t items[4] = {0, 0, 0, 0};  // per IndexLayer
  uint64_t errors = 0;
};

struct IndexItemDetails {
  bool ok = false;
  std::string error;
  std::string title;           // display string of the item
  FieldNode tree;
  std::vector<uint8_t> raw;    // hex view bytes (TS packet / section / PES packet, capped)
  int64_t rawOffset = -1;      // file offset of raw[0] when raw is a contiguous file range, else -1
  Json toJson() const;
};

class StreamIndex {
 public:
  explicit StreamIndex(const StreamIndexOptions& options = StreamIndexOptions());
  const StreamIndexOptions& options() const { return opt_; }

  // ---- building (TsAnalyzer calls these; all methods are thread-safe)
  void setPacketSize(int packetSize);
  int packetSize() const;
  // Registers a packet position (all packets, in input order) and adds a TS item when the packet qualifies.
  int64_t onPacket(int64_t offset, int packetSize, const TsPacket* p);
  void addSection(const Section& s, bool crcOk);
  void addPes(uint16_t pid, const PesHeader& h, int64_t offset);
  void addError(int64_t offset, int64_t packetIndex, int pid, const std::string& text);
  void addEsLayout(const PesPacket& p);  // feeds the PID's EsOffsetMap
  // ES integration (mats_codec output): the unit starting at ES byte esOffset of `pid`. Returns false when the ES
  // offset is not (or no longer) covered by the EsOffsetMap.
  bool addEsItem(uint16_t pid, int64_t esOffset, const std::string& label, IndexColor color, int64_t pts = kInvalidTimestamp,
                 int64_t dts = kInvalidTimestamp);
  int64_t esToFileOffset(uint16_t pid, int64_t esOffset) const;
  int64_t esToPacketOffset(uint16_t pid, int64_t esOffset) const;
  void trimEsMap(uint16_t pid, int64_t beforeEsOffset);
  int64_t packetIndexOf(int64_t offset) const;
  void clear();

  // ---- queries (positions are in offset order; they stay valid until revision() changes)
  uint64_t revision() const;
  size_t size() const;
  uint64_t droppedItems() const;
  IndexItem item(size_t pos) const;
  std::vector<IndexItem> items(size_t pos, size_t count) const;
  std::string describe(const IndexItem& it) const;
  size_t lowerBound(int64_t offset) const;  // first position with offset >= given offset (size() if none)
  std::vector<uint32_t> filter(const IndexFilter& f) const;
  std::map<uint16_t, IndexPidCounts> pidCounts() const;
  // Decodes an item by re-reading the input.
  IndexItemDetails details(const IndexItem& it, ByteSource& src) const;

 private:
  void push(IndexItem it);
  void sortLocked() const;
  uint32_t label(const std::string& s);
  std::string describeLocked(const IndexItem& it) const;
  bool readPacket(ByteSource& src, int64_t offset, std::vector<uint8_t>* pkt, int* prefix) const;

  StreamIndexOptions opt_;
  mutable std::mutex mtx_;
  mutable std::vector<IndexItem> items_;
  mutable size_t sortedCount_ = 0;
  uint32_t seq_ = 0;
  uint64_t revision_ = 0;
  uint64_t dropped_ = 0;
  int packetSize_ = kTsPacketSize;
  PacketPositionMap pos_;
  std::map<uint16_t, EsOffsetMap> esMaps_;
  std::vector<std::string> labels_;
  std::unordered_map<std::string, uint32_t> labelIds_;
  std::map<uint16_t, IndexPidCounts> counts_;
  int64_t lastSectionOffset_ = -1;
  uint32_t sectionSub_ = 0;
};

}  // namespace ts
}  // namespace mats
