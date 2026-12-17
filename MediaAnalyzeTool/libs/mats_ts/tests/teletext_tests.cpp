#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "TeletextTestUtil.h"
#include "mats/ts/Pes.h"
#include "mats/ts/Teletext.h"

using namespace mats;
using namespace mats::ts;
using namespace ttxutil;

namespace {

std::string pad40(const std::string& s) { return s + std::string(40 - s.size(), ' '); }

std::string utf8(uint32_t cp) {
  std::string s;
  if (cp < 0x80) {
    s.push_back(char(cp));
  } else if (cp < 0x800) {
    s.push_back(char(0xC0 | (cp >> 6)));
    s.push_back(char(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    s.push_back(char(0xE0 | (cp >> 12)));
    s.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    s.push_back(char(0x80 | (cp & 0x3F)));
  } else {
    s.push_back(char(0xF0 | (cp >> 18)));
    s.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
    s.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    s.push_back(char(0x80 | (cp & 0x3F)));
  }
  return s;
}

HeaderSpec hdr(int mag, uint8_t page, uint16_t subcode = 0) {
  HeaderSpec h;
  h.magazine = mag;
  h.page = page;
  h.subcode = subcode;
  return h;
}

// Feeds packets as one PES each (realistic: several packets per PES are tested separately).
void feed(TeletextDecoder& d, const std::vector<Bytes>& packets) {
  ASSERT_TRUE(d.feedPes(pesPayload(packets), 900000, 1).ok());
}

}  // namespace

// ------------------------------------------------------------------------------------------------ primitives

TEST(TeletextCoding, Hamming84Table) {
  EXPECT_EQ(hamming84Encode(0x0), 0x15);
  EXPECT_EQ(hamming84Encode(0x1), 0x02);
  EXPECT_EQ(hamming84Encode(0x8), 0xD0);
  EXPECT_EQ(hamming84Encode(0xF), 0xEA);
  int valid = 0, correctable = 0, errors = 0;
  for (int b = 0; b < 256; ++b) {
    bool corr = false;
    int v = hamming84Decode(uint8_t(b), &corr);
    if (v < 0) ++errors;
    else if (corr) ++correctable;
    else ++valid;
  }
  EXPECT_EQ(valid, 16);
  EXPECT_EQ(correctable, 128);
  EXPECT_EQ(errors, 112);
  for (int n = 0; n < 16; ++n) {
    const uint8_t c = hamming84Encode(uint8_t(n));
    EXPECT_TRUE(teletextParityOk(c)) << n;  // Hamming 8/4 bytes have odd parity
    bool corr = true;
    EXPECT_EQ(hamming84Decode(c, &corr), n);
    EXPECT_FALSE(corr);
    for (int bit = 0; bit < 8; ++bit) {
      EXPECT_EQ(hamming84Decode(uint8_t(c ^ (1 << bit)), &corr), n);
      EXPECT_TRUE(corr);
      for (int bit2 = bit + 1; bit2 < 8; ++bit2) EXPECT_EQ(hamming84Decode(uint8_t(c ^ (1 << bit) ^ (1 << bit2))), -1);
    }
  }
}

TEST(TeletextCoding, Hamming2418) {
  const uint32_t samples[] = {0, 1, 0x3FFFF, 0x2AAAA, 0x15555, 0x12345, 0x0F0F0, 0x30001};
  for (uint32_t d : samples) {
    const uint32_t v = hamming2418Encode(d);
    EXPECT_EQ(v >> 24, 0u);
    bool corr = true;
    EXPECT_EQ(hamming2418Decode(v, &corr), int32_t(d));
    EXPECT_FALSE(corr);
    for (int bit = 0; bit < 24; ++bit) {
      EXPECT_EQ(hamming2418Decode(v ^ (1u << bit), &corr), int32_t(d)) << "data " << d << " bit " << bit;
      EXPECT_TRUE(corr);
    }
    for (int bit = 0; bit < 24; bit += 3)
      for (int bit2 = bit + 1; bit2 < 24; bit2 += 5) EXPECT_EQ(hamming2418Decode(v ^ (1u << bit) ^ (1u << bit2)), -1);
  }
}

TEST(TeletextCoding, ParityAndBitReversal) {
  int ok = 0;
  for (int b = 0; b < 256; ++b) ok += teletextParityOk(uint8_t(b)) ? 1 : 0;
  EXPECT_EQ(ok, 128);
  EXPECT_TRUE(teletextParityOk(0x01));
  EXPECT_FALSE(teletextParityOk(0x03));
  for (int c = 0; c < 128; ++c) {
    const uint8_t p = teletextAddParity(uint8_t(c));
    EXPECT_TRUE(teletextParityOk(p));
    EXPECT_EQ(p & 0x7F, c);
  }
  EXPECT_EQ(teletextAddParity('A'), 0xC1);  // 'A' = 0x41 has two bits set
  EXPECT_EQ(teletextReverseBits(0xE4), 0x27);  // framing code
  EXPECT_EQ(teletextReverseBits(0x01), 0x80);
  EXPECT_EQ(teletextReverseBits(0xF0), 0x0F);
}

TEST(TeletextCoding, CharsetsAndMosaics) {
  using S = TeletextNationalSubset;
  EXPECT_EQ(teletextSubsetFor(0, 0), S::English);
  EXPECT_EQ(teletextSubsetFor(0, 4), S::German);  // C14 set
  EXPECT_EQ(teletextSubsetFor(0, 1), S::French);
  EXPECT_EQ(teletextSubsetFor(0, 3), S::CzechSlovak);
  EXPECT_EQ(teletextSubsetFor(1, 0), S::Polish);
  EXPECT_EQ(teletextSubsetFor(2, 3), S::Turkish);
  EXPECT_EQ(teletextSubsetFor(3, 7), S::Romanian);
  EXPECT_EQ(teletextG0ToUnicode('A', S::German), uint32_t('A'));
  EXPECT_EQ(teletextG0ToUnicode(0x7E, S::German), 0xDFu);   // ß
  EXPECT_EQ(teletextG0ToUnicode(0x23, S::English), 0xA3u);  // £
  EXPECT_EQ(teletextG0ToUnicode(0x40, S::French), 0xE0u);   // à
  EXPECT_EQ(teletextG0ToUnicode(0x7B, S::Polish), 0x17Cu);  // ż
  EXPECT_EQ(teletextG0ToUnicode(0x7F, S::English), 0x25A0u);
  EXPECT_EQ(teletextG2ToUnicode(0x23), 0xA3u);
  EXPECT_EQ(teletextPrecompose('e', 2), 0xE9u);
  EXPECT_EQ(teletextPrecompose('S', 15), 0x160u);
  EXPECT_EQ(teletextPrecompose('q', 2), 0u);
  EXPECT_EQ(teletextCombiningMark(2), 0x301u);
  EXPECT_EQ(teletextMosaicToUnicode(0), 0x20u);
  EXPECT_EQ(teletextMosaicToUnicode(1), 0x1FB00u);
  EXPECT_EQ(teletextMosaicToUnicode(0x15), 0x258Cu);
  EXPECT_EQ(teletextMosaicToUnicode(0x2A), 0x2590u);
  EXPECT_EQ(teletextMosaicToUnicode(0x3F), 0x2588u);
  EXPECT_EQ(teletextMosaicToUnicode(0x3E), 0x1FB3Bu);  // last sextant
  EXPECT_EQ(teletextPageString(0x100), "100");
  EXPECT_EQ(teletextPageString(0x0FF), "8FF");
  EXPECT_EQ(teletextPageFromDecimal(888), 0x888);
  EXPECT_EQ(teletextColorRgb(1), 0xFF0000u);
}

// --------------------------------------------------------------------------------------------- page decoding

TEST(Teletext, HeaderAndRowsParallel) {
  TeletextDecoder d;
  std::vector<TeletextPage> got;
  d.setPageCallback([&](const TeletextPage& p) { got.push_back(p); });
  HeaderSpec h = hdr(1, 0x00);
  h.text = "MATS 100 Mo 18 Sep 13:01:41";
  // several packets in one PES
  ASSERT_TRUE(d.feedPes(pesPayload({header(h), row(1, 1, "Hello World"), row(1, 23, "Last row")}), 1234, 5).ok());
  EXPECT_TRUE(got.empty());  // page is still being assembled
  feed(d, {header(hdr(1, 0x01))});
  ASSERT_EQ(got.size(), 1u);
  const TeletextPage& p = got[0];
  EXPECT_TRUE(p.valid);
  EXPECT_EQ(p.pageNo, 0x100);
  EXPECT_EQ(p.magazine, 1);
  EXPECT_EQ(p.subcode, 0);
  EXPECT_FALSE(p.serialMode);
  EXPECT_EQ(p.headerText.substr(0, 27), "MATS 100 Mo 18 Sep 13:01:41");
  auto rows = teletextPageText(p);
  ASSERT_EQ(rows.size(), 25u);
  EXPECT_EQ(rows[1], pad40("Hello World"));
  EXPECT_EQ(rows[23], pad40("Last row"));
  EXPECT_EQ(rows[2], pad40(""));
  EXPECT_EQ(rows[0].substr(0, 8), "        ");
  EXPECT_TRUE(p.rowPresent[1]);
  EXPECT_FALSE(p.rowPresent[2]);
  EXPECT_EQ(p.cell(1, 0).fg, 7);
  EXPECT_EQ(p.cell(1, 0).bg, 0);
  EXPECT_EQ(teletextSubtitleText(p), "Hello World\nLast row");

  TeletextPage q;
  ASSERT_TRUE(d.page(0x100, -1, &q));
  EXPECT_EQ(teletextPageText(q)[1], pad40("Hello World"));
  EXPECT_FALSE(d.page(0x555, -1, &q));
  EXPECT_FALSE(d.page(0x555).valid);
  auto st = d.stats();
  EXPECT_EQ(st.headers, 2u);
  EXPECT_EQ(st.rowPackets, 2u);
  EXPECT_EQ(st.dataUnits, 4u);
  EXPECT_EQ(st.pagesCompleted, 1u);
  EXPECT_EQ(st.hammingErrors, 0u);
  EXPECT_EQ(st.parityErrors, 0u);
  EXPECT_EQ(st.packetsPerMagazine[0], 4u);
  EXPECT_EQ(st.pagesPerMagazine[0], 1u);
  // flush completes page 101
  d.flush();
  EXPECT_EQ(got.size(), 2u);
  EXPECT_EQ(d.pageList().size(), 2u);
  Json j = d.toJson(true);
  EXPECT_EQ(j["pages"].size(), 2u);
  EXPECT_EQ(j["pages"][0]["page"].asString(), "100");
}

TEST(Teletext, GermanNationalSubset) {
  TeletextDecoder d;
  HeaderSpec h = hdr(1, 0x50);
  h.nos = 4;  // C14: German
  feed(d, {header(h), row(1, 1, "\x5B\x5C\x5D\x7B\x7C\x7D\x7E\x40\x60 Stra\x7E" "e")});
  d.flush();
  TeletextPage p = d.page(0x150);
  ASSERT_TRUE(p.valid);
  EXPECT_EQ(p.subset, TeletextNationalSubset::German);
  EXPECT_EQ(p.nationalOption, 4);
  EXPECT_EQ(teletextSubtitleText(p), "ÄÖÜäöüß§° Straße");
  // forced subset overrides the header bits
  TeletextDecoder::Options o;
  o.forcedSubset = int(TeletextNationalSubset::English);
  TeletextDecoder e(o);
  feed(e, {header(h), row(1, 1, "\x23\x7E")});
  e.flush();
  EXPECT_EQ(teletextSubtitleText(e.page(0x150)), "£÷");
}

TEST(Teletext, ColoursAndBackground) {
  TeletextDecoder d;
  // col0 alpha red (set-after), "Red", col4 new background (set-at: bg = red), col5 alpha yellow, "Txt",
  // col9 flash, "F", col11 steady, col12 black background, col13 conceal, "Hid", col17 alpha green
  feed(d, {header(hdr(2, 0x00)), row(2, 1, "\x01Red\x1D\x03Txt\x08" "F\x09\x1C\x18Hid\x02" "ok")});
  d.flush();
  TeletextPage p = d.page(0x200);
  ASSERT_TRUE(p.valid);
  EXPECT_TRUE(p.cell(1, 0).control);
  EXPECT_EQ(p.cell(1, 0).fg, 7);  // set-after: the control cell keeps the old colour
  EXPECT_EQ(p.cell(1, 1).fg, 1);
  EXPECT_EQ(p.cell(1, 1).ch, uint32_t('R'));
  EXPECT_EQ(p.cell(1, 3).bg, 0);
  EXPECT_EQ(p.cell(1, 4).bg, 1);  // set-at new background
  EXPECT_EQ(p.cell(1, 6).fg, 3);
  EXPECT_EQ(p.cell(1, 6).bg, 1);
  EXPECT_FALSE(p.cell(1, 9).flash);
  EXPECT_TRUE(p.cell(1, 10).flash);
  EXPECT_FALSE(p.cell(1, 11).flash);  // steady is set-at
  EXPECT_EQ(p.cell(1, 12).bg, 0);
  EXPECT_TRUE(p.cell(1, 13).conceal);
  EXPECT_TRUE(p.cell(1, 14).conceal);
  EXPECT_TRUE(p.cell(1, 17).conceal);   // alpha colour cancels conceal after the code
  EXPECT_FALSE(p.cell(1, 18).conceal);
  EXPECT_EQ(p.cell(1, 18).fg, 2);
  EXPECT_EQ(teletextPageText(p)[1].substr(0, 20), " Red  Txt F   Hid ok");
  Json cj = p.toJson(true);
  EXPECT_EQ(cj["cells"][1][1]["fg"].asInt(), 1);
}

TEST(Teletext, DoubleHeightAndBoxes) {
  TeletextDecoder d;
  feed(d, {header(hdr(3, 0x00)), row(3, 3, "\x0D" "Big\x0C" "n"), row(3, 4, "hidden by double height"),
           row(3, 5, "\x0B\x0B" "Boxed\x0A\x0A" "x")});
  d.flush();
  TeletextPage p = d.page(0x300);
  ASSERT_TRUE(p.valid);
  EXPECT_FALSE(p.cell(3, 0).doubleHeight);  // set-after
  EXPECT_TRUE(p.cell(3, 1).doubleHeight);
  EXPECT_TRUE(p.cell(3, 3).doubleHeight);
  EXPECT_FALSE(p.cell(3, 4).doubleHeight);  // normal size is set-at
  EXPECT_FALSE(p.cell(3, 5).doubleHeight);
  EXPECT_TRUE(p.cell(4, 1).lowerHalf);
  EXPECT_EQ(p.cell(4, 1).ch, uint32_t('B'));
  EXPECT_FALSE(p.cell(4, 5).lowerHalf);
  EXPECT_EQ(p.cell(4, 5).ch, 0x20u);
  auto rows = teletextPageText(p);
  EXPECT_EQ(rows[3].substr(0, 6), " Big n");
  EXPECT_EQ(rows[4], pad40(""));  // row below double height is replaced
  EXPECT_TRUE(p.cell(5, 2).boxed);
  EXPECT_TRUE(p.cell(5, 7).boxed);
  EXPECT_FALSE(p.cell(5, 9).boxed);
}

TEST(Teletext, MosaicsAndHold) {
  TeletextDecoder d;
  // row 5: mosaic green, full block (0x7F), sextant 1 (0x21), separated, sextant 3 (0x23), blast-through 'A'
  // row 6: mosaic red, left half (0x35), hold, contiguous (held), release (held, set-after), alpha white (space)
  // row 7: same without hold
  feed(d, {header(hdr(4, 0x00)), row(4, 5, "\x12\x7F\x21\x1A\x23" "A"), row(4, 6, "\x11\x35\x1E\x19\x1F\x07"),
           row(4, 7, "\x11\x35\x19\x07")});
  d.flush();
  TeletextPage p = d.page(0x400);
  ASSERT_TRUE(p.valid);
  EXPECT_TRUE(p.cell(5, 1).mosaic);
  EXPECT_EQ(p.cell(5, 1).mosaicPattern, 0x3F);
  EXPECT_EQ(p.cell(5, 1).ch, 0x2588u);
  EXPECT_EQ(p.cell(5, 1).fg, 2);
  EXPECT_EQ(p.cell(5, 2).ch, 0x1FB00u);
  EXPECT_FALSE(p.cell(5, 2).separated);
  EXPECT_TRUE(p.cell(5, 4).mosaic);
  EXPECT_TRUE(p.cell(5, 4).separated);
  EXPECT_EQ(p.cell(5, 4).mosaicPattern, 0x03);
  EXPECT_FALSE(p.cell(5, 5).mosaic);  // blast-through capital
  EXPECT_EQ(p.cell(5, 5).ch, uint32_t('A'));
  // hold mosaics
  EXPECT_EQ(p.cell(6, 1).ch, 0x258Cu);
  EXPECT_TRUE(p.cell(6, 2).mosaic);  // hold is set-at
  EXPECT_EQ(p.cell(6, 2).mosaicPattern, 0x15);
  EXPECT_TRUE(p.cell(6, 3).mosaic);
  EXPECT_TRUE(p.cell(6, 4).mosaic);   // release is set-after
  EXPECT_FALSE(p.cell(6, 5).mosaic);
  EXPECT_FALSE(p.cell(7, 2).mosaic);  // no hold: control codes are spaces
  EXPECT_EQ(teletextPageText(p)[5].substr(0, 6), "     A");
}

TEST(Teletext, SerialVersusParallel) {
  // parallel: magazines interleave, a header only ends the page of its own magazine
  {
    TeletextDecoder d;
    std::vector<TeletextPage> got;
    d.setPageCallback([&](const TeletextPage& p) { got.push_back(p); });
    feed(d, {header(hdr(1, 0x00)), row(1, 1, "A100"), header(hdr(2, 0x00)), row(1, 2, "B100"), row(2, 1, "A200"),
             header(hdr(1, 0x01))});
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].pageNo, 0x100);
    EXPECT_EQ(teletextSubtitleText(got[0]), "A100\nB100");
    feed(d, {header(hdr(2, 0x01))});
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[1].pageNo, 0x200);
    EXPECT_EQ(teletextSubtitleText(got[1]), "A200");
    EXPECT_EQ(d.stats().orphanPackets, 0u);
    EXPECT_FALSE(d.stats().serialMode);
  }
  // serial: any header ends the page in transmission
  {
    TeletextDecoder d;
    std::vector<TeletextPage> got;
    d.setPageCallback([&](const TeletextPage& p) { got.push_back(p); });
    HeaderSpec h1 = hdr(1, 0x00), h2 = hdr(2, 0x00);
    h1.serial = h2.serial = true;
    feed(d, {header(h1), row(1, 1, "S100"), header(h2)});
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].pageNo, 0x100);
    EXPECT_TRUE(got[0].serialMode);
    feed(d, {row(1, 2, "LATE"), row(2, 1, "S200")});
    EXPECT_EQ(d.stats().orphanPackets, 1u);
    d.flush();
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(teletextSubtitleText(got[0]), "S100");
    EXPECT_EQ(teletextSubtitleText(got[1]), "S200");
    EXPECT_TRUE(d.stats().serialMode);
  }
}

TEST(Teletext, SubpageCycleAndErase) {
  TeletextDecoder d;
  for (int pass = 0; pass < 2; ++pass)
    for (uint16_t sc = 1; sc <= 3; ++sc) {
      HeaderSpec h = hdr(3, 0x00, sc);
      h.erase = true;
      feed(d, {header(h), row(3, 1, "Sub " + std::to_string(sc) + (pass ? " v2" : ""))});
    }
  d.flush();
  auto list = d.pageList();
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].pageNo, 0x300);
  ASSERT_EQ(list[0].subcodes.size(), 3u);
  EXPECT_EQ(list[0].subcodes[0], 1);
  EXPECT_EQ(list[0].subcodes[2], 3);
  TeletextPage p = d.page(0x300, 2);
  ASSERT_TRUE(p.valid);
  EXPECT_EQ(teletextSubtitleText(p), "Sub 2 v2");
  EXPECT_EQ(p.receptions, 2u);
  EXPECT_EQ(teletextSubtitleText(d.page(0x300)), "Sub 3 v2");  // latest subpage
  EXPECT_FALSE(d.page(0x300, 4).valid);

  // C4 clear: rows not retransmitted are kept; C4 set: page erased
  TeletextDecoder e;
  feed(e, {header(hdr(1, 0x23)), row(1, 1, "one"), row(1, 2, "two"), header(hdr(1, 0x24))});
  feed(e, {header(hdr(1, 0x23)), row(1, 1, "ONE"), header(hdr(1, 0x24))});
  EXPECT_EQ(teletextSubtitleText(e.page(0x123)), "ONE\ntwo");
  HeaderSpec er = hdr(1, 0x23);
  er.erase = true;
  feed(e, {header(er), row(1, 1, "new"), header(hdr(1, 0x24))});
  EXPECT_EQ(teletextSubtitleText(e.page(0x123)), "new");
}

TEST(Teletext, X26Enhancements) {
  TeletextDecoder d;
  // row 1 "Cafe e" : X/26 -> row 1 col 3 'e' + acute, col 5 G2 0x23 (pound), col 4 'z' + caron
  std::vector<uint32_t> t = {triplet(41, 0x04, 0), triplet(3, 0x12, 'e'), triplet(5, 0x0F, 0x23), triplet(4, 0x1F, 'q'),
                             triplet(6, 0x1F, 'z')};
  feed(d, {header(hdr(5, 0x00)), row(5, 1, "Cafe  zz"), x26(5, 0, t)});
  d.flush();
  TeletextPage p = d.page(0x500);
  ASSERT_TRUE(p.valid);
  EXPECT_TRUE(p.enhanced);
  EXPECT_TRUE(p.cell(1, 3).enhanced);
  EXPECT_EQ(p.cell(1, 3).ch, 0xE9u);
  EXPECT_EQ(p.cell(1, 5).ch, 0xA3u);
  EXPECT_EQ(p.cell(1, 4).ch, uint32_t('q'));  // no precomposed q-caron: base + combining mark
  EXPECT_EQ(p.cell(1, 4).combining, 0x30Cu);
  EXPECT_EQ(p.cell(1, 6).ch, 0x17Eu);  // ž
  EXPECT_EQ(teletextSubtitleText(p), "Café" + std::string("q") + utf8(0x30C) + "£žz");
  EXPECT_EQ(d.stats().x26Packets, 1u);
  // enhancements disabled
  TeletextDecoder::Options o;
  o.applyEnhancements = false;
  TeletextDecoder e(o);
  feed(e, {header(hdr(5, 0x00)), row(5, 1, "Cafe"), x26(5, 0, t)});
  e.flush();
  EXPECT_EQ(teletextSubtitleText(e.page(0x500)), "Cafe");
}

TEST(Teletext, ErrorsAndSkippedPackets) {
  TeletextDecoder d;
  Bytes r = row(1, 1, "Parity");
  r[2 + 1] ^= 0x80;  // 'a' with a broken parity bit
  Bytes h = header(hdr(1, 0x00));
  h[2] ^= 0x01;  // single bit error in page units: corrected
  Bytes x27;
  addr(x27, 1, 27);
  x27.resize(42, 0x15);
  Bytes x28;
  addr(x28, 1, 28);
  x28.resize(42, 0x15);
  Bytes m29;
  addr(m29, 1, 29);
  m29.resize(42, 0x15);
  Bytes m830;
  addr(m830, 8, 30);
  m830.resize(42, 0x15);
  feed(d, {h, r, x27, x28, m29, m830});
  Bytes bad = header(hdr(2, 0x00));
  bad[3] ^= 0x03;  // double error in page tens: uncorrectable
  feed(d, {bad});
  Bytes badAddr = row(1, 2, "x");
  badAddr[0] ^= 0x03;
  feed(d, {badAddr});
  d.flush();
  auto st = d.stats();
  EXPECT_EQ(st.parityErrors, 1u);
  EXPECT_GE(st.hammingCorrected, 1u);
  EXPECT_GE(st.hammingErrors, 1u);
  EXPECT_EQ(st.addressErrors, 1u);
  EXPECT_EQ(st.x27Packets, 1u);
  EXPECT_EQ(st.x28Packets, 1u);
  EXPECT_EQ(st.m29Packets, 1u);
  EXPECT_EQ(st.m30Packets, 1u);
  TeletextPage p = d.page(0x100);
  ASSERT_TRUE(p.valid);
  EXPECT_EQ(p.parityErrors, 1u);
  EXPECT_EQ(teletextSubtitleText(p), "P rity");
}

TEST(Teletext, PesLevelHandling) {
  TeletextDecoder d;
  EventRecorder rec;
  d.setEventSink(&rec, "test", 0x123);
  // invalid data identifier
  Bytes bad = pesPayload({header(hdr(1, 0))}, 0x02, 0x20);
  EXPECT_FALSE(d.feedPes(bad).ok());
  EXPECT_EQ(d.stats().invalidDataIdentifier, 1u);
  EXPECT_EQ(rec.countByCode("teletext_invalid_data_identifier"), 1u);
  // wrong framing code
  Bytes fr = pesPayload({header(hdr(1, 0))});
  fr[4] = 0xE5;
  EXPECT_TRUE(d.feedPes(fr).ok());
  EXPECT_EQ(d.stats().framingErrors, 1u);
  // truncated data unit
  Bytes tr = pesPayload({header(hdr(1, 0))});
  tr.resize(20);
  EXPECT_FALSE(d.feedPes(tr).ok());
  EXPECT_EQ(d.stats().truncatedPes, 1u);
  // stuffing + non-teletext units are skipped, 0x03 subtitle units counted, inverted framing accepted
  Bytes ok = pesPayload({header(hdr(1, 0x88))}, 0x03);
  ok.push_back(0xFF);
  ok.push_back(0x02);
  ok.push_back(0xFF);
  ok.push_back(0xFF);
  ok.push_back(0xC3);  // VPS unit
  ok.push_back(0x01);
  ok.push_back(0x00);
  EXPECT_TRUE(d.feedPes(ok).ok());
  Bytes inv = pesPayload({row(1, 1, "inverted")}, 0xC0, 0x10, true);
  EXPECT_TRUE(d.feedPes(inv).ok());
  d.flush();
  auto st = d.stats();
  EXPECT_EQ(st.subtitleDataUnits, 1u);
  EXPECT_EQ(st.stuffingUnits, 1u);
  EXPECT_EQ(st.otherUnits, 1u);
  TeletextPage p = d.page(0x188);
  ASSERT_TRUE(p.valid);
  EXPECT_EQ(p.dataUnitId, 0x03);
  EXPECT_EQ(teletextSubtitleText(p), "inverted");

  // EN 300 472 PES conformance (PesPacket entry point)
  PesPacket pk;
  pk.payload = pesPayload({header(hdr(1, 0x00)), header(hdr(1, 0x01)), header(hdr(1, 0x02))});  // 1 + 3 * 46 bytes
  pk.header.headerDataLength = 0x24;
  pk.header.packetLength = uint16_t(3 + 0x24 + pk.payload.size());  // 184 - 6
  EXPECT_TRUE(d.feedPes(pk).ok());
  EXPECT_EQ(d.stats().pesSizeViolations, 0u);
  EXPECT_EQ(d.stats().pesHeaderLengthViolations, 0u);
  pk.header.headerDataLength = 5;
  pk.header.packetLength = 100;
  EXPECT_TRUE(d.feedPes(pk).ok());
  EXPECT_EQ(d.stats().pesSizeViolations, 1u);
  EXPECT_EQ(d.stats().pesHeaderLengthViolations, 1u);
  EXPECT_EQ(rec.countByCode("teletext_pes_not_en300472"), 1u);
}

TEST(Teletext, SubtitlePagesFromDescriptorAndC6) {
  // teletext_descriptor: deu initial page 100, deu subtitle 150, eng hearing impaired 888
  const uint8_t desc[] = {'d', 'e', 'u', uint8_t((1 << 3) | 1), 0x00, 'd', 'e', 'u', uint8_t((2 << 3) | 1), 0x50,
                          'e', 'n', 'g', uint8_t((5 << 3) | 0), 0x88};
  auto entries = parseTeletextDescriptor(desc, sizeof(desc));
  ASSERT_EQ(entries.size(), 3u);
  EXPECT_EQ(entries[0].pageNo, 0x100);
  EXPECT_EQ(entries[0].type, 1);
  EXPECT_EQ(entries[2].pageNo, 0x888);
  EXPECT_EQ(entries[2].language, "eng");
  EXPECT_TRUE(entries[2].isSubtitle());
  EXPECT_FALSE(entries[0].isSubtitle());

  TeletextDecoder d;
  EventRecorder rec;
  d.setEventSink(&rec, "test", 0x200);
  d.setDescriptorEntries(entries);
  HeaderSpec h = hdr(8, 0x88);
  h.subtitle = true;
  h.newsflash = true;
  HeaderSpec h2 = hdr(7, 0x77);
  h2.subtitle = true;
  feed(d, {header(h), row(8, 20, "\x0B\x0B" "Untertitel"), header(h2), row(7, 22, "detected")});
  d.flush();
  auto subs = d.subtitlePages();
  ASSERT_EQ(subs.size(), 3u);
  EXPECT_EQ(subs[0].entry.pageNo, 0x150);
  EXPECT_TRUE(subs[0].announced);
  EXPECT_FALSE(subs[0].received);
  EXPECT_EQ(subs[1].entry.pageNo, 0x888);
  EXPECT_TRUE(subs[1].received);
  EXPECT_EQ(subs[2].entry.pageNo, 0x777);
  EXPECT_FALSE(subs[2].announced);
  EXPECT_EQ(subs[2].entry.type, 0);
  TeletextPage p = d.page(0x888);
  EXPECT_TRUE(p.subtitle);
  EXPECT_TRUE(p.newsflash);
  EXPECT_EQ(teletextSubtitleText(p), "Untertitel");
  EXPECT_TRUE(p.cell(20, 2).boxed);
  EXPECT_EQ(rec.countByCode("teletext_subtitle_page"), 2u);
}

TEST(Teletext, TimeFillingHeaderAndMaxSubpages) {
  TeletextDecoder::Options o;
  o.maxSubpagesPerPage = 2;
  TeletextDecoder d(o);
  HeaderSpec tf = hdr(1, 0xFF);
  tf.text = "CLOCK 12:34:56";
  feed(d, {header(hdr(1, 0x00, 1)), row(1, 1, "a"), header(tf)});
  EXPECT_EQ(d.stats().timeFillingHeaders, 1u);
  TeletextPage lh;
  ASSERT_TRUE(d.lastHeader(1, &lh));
  EXPECT_EQ(lh.headerText.substr(0, 14), "CLOCK 12:34:56");
  EXPECT_TRUE(d.page(0x100, 1).valid);  // terminated by the time filling header
  feed(d, {header(hdr(1, 0x00, 2)), header(hdr(1, 0x00, 3)), header(tf)});
  auto list = d.pageList();
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].subcodes.size(), 2u);
  d.reset();
  EXPECT_TRUE(d.pageList().empty());
  EXPECT_EQ(d.stats().headers, 0u);
}

TEST(Teletext, RandomAndMutatedInput) {
  uint32_t seed = 777;
  auto rnd = [&seed]() {
    seed = seed * 1103515245u + 12345u;
    return uint8_t(seed >> 16);
  };
  TeletextDecoder d;
  size_t pages = 0;
  d.setPageCallback([&](const TeletextPage& p) {
    pages += p.valid ? 1 : 0;
    (void)teletextPageText(p);
  });
  for (int iter = 0; iter < 4000; ++iter) {
    std::vector<Bytes> packets;
    const int n = 1 + rnd() % 5;
    for (int k = 0; k < n; ++k) {
      const int mag = 1 + rnd() % 8;
      const int kind = rnd() % 4;
      Bytes pk;
      if (kind == 0) {
        HeaderSpec h = hdr(mag, rnd(), uint16_t(rnd() | (rnd() << 8)));
        h.serial = rnd() & 1;
        h.erase = rnd() & 1;
        pk = header(h);
      } else if (kind == 3) {
        std::vector<uint32_t> t;
        for (int i = 0; i < 13; ++i) t.push_back(uint32_t(rnd()) | (uint32_t(rnd()) << 8) | (uint32_t(rnd() & 3) << 16));
        pk = x26(mag, rnd() & 15, t);
      } else {
        std::string text(40, ' ');
        for (auto& c : text) c = char(rnd() & 0x7F);
        pk = row(mag, 1 + rnd() % 31, text);
      }
      for (int e = rnd() % 3; e > 0; --e) pk[size_t(rnd()) % pk.size()] ^= uint8_t(1 << (rnd() % 8));
      packets.push_back(pk);
    }
    Bytes pl = pesPayload(packets, rnd() % 2 ? 0x02 : 0x03);
    if (rnd() % 20 == 0) pl.resize(size_t(rnd()) % pl.size());
    (void)d.feedPes(pl);
  }
  d.flush();
  EXPECT_GT(pages, 0u);
  for (const auto& e : d.pageList())
    for (uint16_t sc : e.subcodes) EXPECT_TRUE(d.page(e.pageNo, sc).valid);
  EXPECT_GT(d.stats().hammingCorrected, 0u);
}
