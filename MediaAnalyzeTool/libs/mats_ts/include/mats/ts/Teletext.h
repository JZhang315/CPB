#pragma once
// EBU Teletext: ETSI EN 300 472 / EN 301 775 carriage in PES and EN 300 706 Level 1.5 page decoding.
//
// Supported: PES data units 0x02 (non-subtitle), 0x03 (subtitle), 0xC0 / 0xC1 (inverted framing code 0x1B is
// accepted as well), Hamming 8/4 and 24/18 with single-bit correction, odd parity per character, X/0 header
// (page, subcode, C4..C14), rows X/1..X/25, X/26 Level 1.5 enhancements (G0 characters with diacritical marks,
// G2 characters), serial and parallel magazine transmission, page/subpage cache, Latin G0 national option subsets,
// Level 1 spacing attributes (colours, flash, conceal, box, double height, mosaics incl. separated and hold).
// Not decoded (counted only): X/27 (editorial links), X/28 and M/29 (page / magazine enhancement data, i.e. the
// default G0/G2 designation; use TeletextDecoderOptions::charsetGroup instead), M/30 broadcast service data, M/31.
// Level 2.5 / 3.5 features (objects, DRCS, extended colour maps, non-Latin G0 sets) are not implemented.
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/core/Time.h"

namespace mats {
namespace ts {

struct PesPacket;

// ------------------------------------------------------------------------------------------- coding primitives
// Reverses the bit order of a byte (EN 300 472 data fields carry teletext bytes MSB first).
uint8_t teletextReverseBits(uint8_t b);
// Hamming 8/4 (EN 300 706 8.2). Returns the 4 data bits, or -1 when the byte has an uncorrectable (double) error.
// *corrected is set when a single bit error was corrected.
int hamming84Decode(uint8_t b, bool* corrected = nullptr);
uint8_t hamming84Encode(uint8_t nibble);
// Hamming 24/18 (EN 300 706 8.3). `v` holds the three bytes as received (byte 0 in bits 0..7). Returns the 18 data
// bits (D1 = bit 0) or -1 on an uncorrectable error.
int32_t hamming2418Decode(uint32_t v, bool* corrected = nullptr);
uint32_t hamming2418Encode(uint32_t data18);
// Odd parity (EN 300 706 8.1): true when the byte has an odd number of set bits.
bool teletextParityOk(uint8_t b);
// Adds the odd parity bit (bit 7) to a 7-bit character.
uint8_t teletextAddParity(uint8_t c7);

// ----------------------------------------------------------------------------------------------- character sets
// Latin G0 national option subsets (EN 300 706 table 36 / 15.2).
enum class TeletextNationalSubset : uint8_t {
  English = 0,
  German,
  SwedishFinnishHungarian,
  Italian,
  French,
  PortugueseSpanish,
  CzechSlovak,
  Polish,
  Turkish,
  Romanian,
  SerbianCroatianSlovenian,
  Estonian,
  LettishLithuanian,
  Count
};
const char* teletextNationalSubsetName(TeletextNationalSubset s);
// Default G0 designation (EN 300 706 table 32): `group` is the 4-bit character set group (0..3 Latin groups,
// normally signalled in X/28 / M/29; 0 = Western Europe), `nos` the national option bits C12..C14 (C12 = bit 0).
TeletextNationalSubset teletextSubsetFor(int group, int nos);
// G0 Latin character with the national option subset applied (c = 0x20..0x7F) -> Unicode.
uint32_t teletextG0ToUnicode(uint8_t c, TeletextNationalSubset subset);
// Latin G2 supplementary set character (0x20..0x7F) -> Unicode.
uint32_t teletextG2ToUnicode(uint8_t c);
// Precomposes `base` with diacritical mark `mark` (1..15 = G2 0x41..0x4F: grave, acute, circumflex, tilde, macron,
// breve, dot above, diaeresis, dot below, ring, cedilla, underline, double acute, ogonek, caron). Returns 0 when
// no precomposed Unicode character exists.
uint32_t teletextPrecompose(uint32_t base, int mark);
// Unicode combining character for diacritical mark 1..15 (0 for 0 / out of range).
uint32_t teletextCombiningMark(int mark);
// Unicode for a 2x3 block mosaic pattern (bit0 top-left, bit1 top-right, bit2 mid-left, bit3 mid-right,
// bit4 bottom-left, bit5 bottom-right): U+1FB00.. sextants, U+258C/U+2590/U+2588 for the half/full blocks.
uint32_t teletextMosaicToUnicode(uint8_t pattern6);

// ------------------------------------------------------------------------------------------------- page model
enum class TeletextColor : uint8_t { Black = 0, Red, Green, Yellow, Blue, Magenta, Cyan, White };
// 0xRRGGBB of the 8 Level 1 colours.
uint32_t teletextColorRgb(int colorIndex);
const char* teletextColorName(int colorIndex);

struct TeletextCell {
  uint32_t ch = 0x20;        // Unicode scalar (UTF-32); mosaics: U+1FB00.. sextant or block element
  uint32_t combining = 0;    // combining diacritic (U+03xx) when no precomposed form exists, else 0
  uint8_t fg = 7;            // TeletextColor index
  uint8_t bg = 0;
  bool flash = false;
  bool conceal = false;
  bool boxed = false;
  bool doubleHeight = false; // upper half of a double height character (row below shows lowerHalf)
  bool doubleWidth = false;  // Level 2.5 attribute; the cell to the right is covered
  bool lowerHalf = false;    // bottom half of the double height character of the row above (same ch)
  bool mosaic = false;       // block mosaic character
  bool separated = false;    // separated mosaic (no Unicode equivalent - render the pattern with gaps)
  bool control = false;      // cell held a spacing attribute (shown as space or held mosaic)
  bool enhanced = false;     // character replaced by an X/26 enhancement
  uint8_t mosaicPattern = 0; // 6-bit sextant pattern when mosaic
  uint8_t code = 0x20;       // 7-bit character code as transmitted (after parity strip)
};

constexpr int kTeletextRows = 25;
constexpr int kTeletextCols = 40;

// Page numbers use the conventional hex form 0xMPP: magazine 1..8 (8 for magazine 0) and two page digits,
// e.g. 0x100 for page 100, 0x888 for 888. Subcode is the 13-bit S4..S1 value (0x0000..0x3F7F).
std::string teletextPageString(uint16_t pageNo);  // "100", "1FF"
uint16_t teletextPageFromDecimal(int page);       // 100 -> 0x100 (returns 0 when out of range 100..899)

struct TeletextPage {
  bool valid = false;
  uint16_t pageNo = 0;       // 0xMPP
  uint16_t subcode = 0;
  int magazine = 0;          // 1..8
  std::vector<TeletextCell> cells;  // kTeletextRows * kTeletextCols cells (row major) when valid
  std::array<std::array<uint8_t, kTeletextCols>, kTeletextRows> raw{};  // 7-bit codes (parity stripped)
  std::array<bool, kTeletextRows> rowPresent{};
  bool hasPacket25 = false;  // X/25 (alternative header / Level 2.5 side panel data) kept raw, not rendered
  std::array<uint8_t, kTeletextCols> packet25{};
  std::string headerText;    // UTF-8 of header columns 8..39
  int64_t wallNs = 0;        // reception (completion) wall time
  int64_t pts = kInvalidTimestamp;  // PTS of the PES that completed the page
  // control bits
  bool erasePage = false;            // C4
  bool newsflash = false;            // C5
  bool subtitle = false;             // C6
  bool suppressHeader = false;       // C7
  bool updateIndicator = false;      // C8
  bool interruptedSequence = false;  // C9
  bool inhibitDisplay = false;       // C10
  bool serialMode = false;           // C11
  uint8_t nationalOption = 0;        // C12..C14 (C12 = bit 0)
  TeletextNationalSubset subset = TeletextNationalSubset::English;
  bool enhanced = false;             // X/26 triplets were applied
  uint32_t receptions = 0;           // how often this page/subpage was received
  uint32_t hammingErrors = 0;        // uncorrectable Hamming errors in the packets of this reception
  uint32_t parityErrors = 0;         // characters with parity errors in this reception
  int dataUnitId = 0;                // 0x02 / 0x03 / 0xC0 / 0xC1 of the header packet

  const TeletextCell& cell(int row, int col) const { return cells[size_t(row * kTeletextCols + col)]; }
  TeletextCell& cell(int row, int col) { return cells[size_t(row * kTeletextCols + col)]; }
  bool isHexPage() const { return ((pageNo >> 4) & 0xF) > 9 || (pageNo & 0xF) > 9; }
  // {page, subcode, flags..., rows:[text], cells?: [[{ch,fg,bg,...}]]}
  Json toJson(bool withCells = false) const;
};

// Plain text rows (UTF-8, 25 rows, 40 columns each; row 0 = header with columns 0..7 blank). Concealed text is
// included, mosaic and control cells are spaces, lower halves of double height characters are spaces.
std::vector<std::string> teletextPageText(const TeletextPage& page);
// Subtitle style text: non-empty rows 1..24, trimmed, joined with '\n'.
std::string teletextSubtitleText(const TeletextPage& page);

// ------------------------------------------------------------------------------------- descriptor information
struct TeletextDescriptorEntry {
  std::string language;  // ISO 639-2
  uint8_t type = 0;      // teletext_type: 1 initial, 2 subtitle, 3 additional info, 4 schedule, 5 subtitle (HoH)
  uint16_t pageNo = 0;   // 0xMPP
  std::string typeName() const;
  bool isSubtitle() const { return type == 0x02 || type == 0x05; }
};
// Parses the payload (after tag/length) of a teletext_descriptor (0x56) or VBI_teletext_descriptor (0x46).
std::vector<TeletextDescriptorEntry> parseTeletextDescriptor(const uint8_t* payload, size_t size);

struct TeletextSubtitleInfo {
  TeletextDescriptorEntry entry;  // type 0 when only detected through the C6 subtitle flag
  bool announced = false;         // listed in the teletext_descriptor
  bool received = false;          // at least one reception seen
  int64_t lastWallNs = 0;
};

struct TeletextPageEntry {
  uint16_t pageNo = 0;
  std::vector<uint16_t> subcodes;  // ascending
  int64_t lastWallNs = 0;
  bool subtitle = false;
};

// ----------------------------------------------------------------------------------------------------- stats
struct TeletextStats {
  uint64_t pesPackets = 0;
  uint64_t invalidDataIdentifier = 0;  // PES with data_identifier outside 0x10..0x1F / 0x99..0x9B
  uint64_t truncatedPes = 0;           // data unit running past the PES end
  // EN 300 472 conformance (checked by feedPes(const PesPacket&) only): PES_packet_length + 6 must be a multiple of
  // 184 and PES_header_data_length must be 0x24. Several decoders (e.g. ffmpeg/libzvbi) drop violating PES packets.
  uint64_t pesSizeViolations = 0;
  uint64_t pesHeaderLengthViolations = 0;
  uint64_t dataUnits = 0;              // teletext data units (0x02/0x03/0xC0/0xC1)
  uint64_t subtitleDataUnits = 0;      // 0x03
  uint64_t stuffingUnits = 0;          // 0xFF
  uint64_t otherUnits = 0;             // VPS/WSS/CC/... or bad length
  uint64_t framingErrors = 0;          // framing code not 0xE4 (nor inverted 0x1B)
  uint64_t packets = 0;                // teletext packets with a valid address
  uint64_t addressErrors = 0;          // uncorrectable magazine/packet address
  uint64_t hammingErrors = 0;          // uncorrectable Hamming 8/4 or 24/18 words (address excluded)
  uint64_t hammingCorrected = 0;       // single bit errors corrected
  uint64_t parityErrors = 0;           // characters with a parity error
  uint64_t headers = 0;                // X/0
  uint64_t timeFillingHeaders = 0;     // X/0 with page FF
  uint64_t rowPackets = 0;             // X/1..X/25
  uint64_t x26Packets = 0;
  uint64_t x27Packets = 0;             // skipped
  uint64_t x28Packets = 0;             // skipped
  uint64_t m29Packets = 0;             // skipped
  uint64_t m30Packets = 0;             // skipped (8/30 broadcast service data)
  uint64_t m31Packets = 0;             // skipped (independent data lines)
  uint64_t orphanPackets = 0;          // rows received while no page of that magazine was being assembled
  uint64_t pagesCompleted = 0;         // page receptions stored in the cache
  bool serialMode = false;             // C11 of the last header
  std::array<uint64_t, 8> packetsPerMagazine{};  // index 0 = magazine 1 ... 7 = magazine 8
  std::array<uint32_t, 8> pagesPerMagazine{};    // distinct pages cached per magazine
  Json toJson() const;
};

struct TeletextDecoderOptions {
  int charsetGroup = 0;           // EN 300 706 table 32 group used with C12..C14 (0 = Western Europe default)
  int forcedSubset = -1;          // TeletextNationalSubset value forcing the G0 subset (-1 = header bits)
  size_t maxSubpagesPerPage = 128;  // oldest subpages are evicted (time-coded subcodes)
  bool applyEnhancements = true;  // apply X/26 Level 1.5 triplets
  bool storeTimeFillingHeaders = true;  // keep the last header row (clock) per magazine, see lastHeader()
};

// Decoder for one teletext PID. Thread-safe: feeding and queries may happen on different threads; the page
// callback is invoked from the feeding thread without the internal lock held.
class TeletextDecoder {
 public:
  using Options = TeletextDecoderOptions;
  using PageCallback = std::function<void(const TeletextPage&)>;

  explicit TeletextDecoder(const Options& options = Options());
  ~TeletextDecoder();
  TeletextDecoder(const TeletextDecoder&) = delete;
  TeletextDecoder& operator=(const TeletextDecoder&) = delete;

  void setOptions(const Options& options);
  Options options() const;
  void setPageCallback(PageCallback cb);
  // Events (category "Teletext"): subtitle page found, invalid data_identifier, framing / Hamming error bursts.
  void setEventSink(EventSink* sink, const std::string& source = std::string(), int pid = -1);
  // Announced pages from the PMT teletext_descriptor (used by subtitlePages()).
  void setDescriptorEntries(const std::vector<TeletextDescriptorEntry>& entries);

  // PES payload (bytes after the PES header, starting with data_identifier).
  Status feedPes(const uint8_t* payload, size_t size, int64_t pts = kInvalidTimestamp, int64_t wallNs = nowWallNs());
  Status feedPes(const std::vector<uint8_t>& payload, int64_t pts = kInvalidTimestamp, int64_t wallNs = nowWallNs()) {
    return feedPes(payload.data(), payload.size(), pts, wallNs);
  }
  Status feedPes(const PesPacket& pkt);
  // One 42-byte teletext packet in transmission order (byte 0 = first MRAG byte, LSB = first bit; T42 format).
  void feedPacket42(const uint8_t* packet, int64_t pts = kInvalidTimestamp, int64_t wallNs = nowWallNs(), int dataUnitId = 0x02);
  // Terminates the pages being assembled (end of stream) and stores them.
  void flush();
  void reset();

  // Page lookup: subcode -1 = most recently received subpage. Returns false when not cached.
  bool page(uint16_t pageNo, int subcode, TeletextPage* out) const;
  TeletextPage page(uint16_t pageNo, int subcode = -1) const;  // valid == false when not cached
  std::vector<TeletextPageEntry> pageList() const;
  // Header row of the last X/0 of a magazine (incl. time filling headers): rolling clock / page counter display.
  bool lastHeader(int magazine, TeletextPage* out) const;
  // Subtitle pages: announced ones (teletext_descriptor type 2 / 5) plus pages received with the C6 subtitle flag.
  std::vector<TeletextSubtitleInfo> subtitlePages() const;
  std::vector<TeletextDescriptorEntry> descriptorEntries() const;
  TeletextStats stats() const;
  Json toJson(bool withPages = false) const;  // {stats, pages:[...]} (page texts when withPages)

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ts
}  // namespace mats
