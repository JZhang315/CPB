#include <gtest/gtest.h>
#include <array>

#include <string>
#include <vector>

#include "mats/ts/DvbSubtitle.h"

using namespace mats;
using namespace mats::ts;

namespace {

using Bytes = std::vector<uint8_t>;

struct BitWriter {
  Bytes out;
  int bits = 0;
  void put(uint32_t v, int n) {
    for (int i = n - 1; i >= 0; --i) {
      if (bits % 8 == 0) out.push_back(0);
      if ((v >> i) & 1) out.back() = uint8_t(out.back() | (0x80 >> (bits % 8)));
      ++bits;
    }
  }
  void align() { bits = int(out.size()) * 8; }
};

void put16(Bytes& b, int v) {
  b.push_back(uint8_t(v >> 8));
  b.push_back(uint8_t(v));
}

Bytes segment(uint8_t type, uint16_t pageId, const Bytes& data) {
  Bytes s = {0x0F, type};
  put16(s, pageId);
  put16(s, int(data.size()));
  s.insert(s.end(), data.begin(), data.end());
  return s;
}

Bytes pcs(int timeout, int version, int state, const std::vector<std::array<int, 3>>& regions) {
  Bytes d = {uint8_t(timeout), uint8_t((version << 4) | (state << 2) | 0x03)};
  for (auto& r : regions) {
    d.push_back(uint8_t(r[0]));
    d.push_back(0xFF);
    put16(d, r[1]);
    put16(d, r[2]);
  }
  return d;
}

struct ObjRef {
  int id, x, y;
};

// depthCode: 1 = 2-bit, 2 = 4-bit, 3 = 8-bit
Bytes rcs(int id, int version, bool fill, int w, int h, int depthCode, int clutId, int bg, const std::vector<ObjRef>& objs) {
  Bytes d = {uint8_t(id), uint8_t((version << 4) | (fill ? 0x08 : 0) | 0x07)};
  put16(d, w);
  put16(d, h);
  d.push_back(uint8_t((depthCode << 5) | (depthCode << 2) | 0x03));
  d.push_back(uint8_t(clutId));
  d.push_back(uint8_t(depthCode == 3 ? bg : 0));                                                   // 8-bit pixel code
  d.push_back(uint8_t(((depthCode == 2 ? bg : 0) << 4) | ((depthCode == 1 ? bg : 0) << 2) | 0x03));  // 4 / 2-bit
  for (auto& o : objs) {
    put16(d, o.id);
    put16(d, (0 << 14) | (0 << 12) | o.x);  // type 0 bitmap, provider 0
    put16(d, 0xF000 | o.y);
  }
  return d;
}

Bytes ods(int id, int version, const Bytes& top, const Bytes& bottom, bool nonModifying = false) {
  Bytes d;
  put16(d, id);
  d.push_back(uint8_t((version << 4) | (0 << 2) | (nonModifying ? 0x02 : 0) | 0x01));
  put16(d, int(top.size()));
  put16(d, int(bottom.size()));
  d.insert(d.end(), top.begin(), top.end());
  d.insert(d.end(), bottom.begin(), bottom.end());
  return d;
}

Bytes pes(const std::vector<Bytes>& segs, bool marker = true) {
  Bytes p = {0x20, 0x00};
  for (auto& s : segs) p.insert(p.end(), s.begin(), s.end());
  if (marker) p.push_back(0xFF);
  return p;
}

// Top field: line 0 = 4-bit string [1, 2,2,2,2], line 1 (field line 2) = 2-bit string [3, 1]
Bytes topFieldData() {
  Bytes d;
  d.push_back(0x11);
  BitWriter w;
  w.put(1, 4);                                  // pixel code 1
  w.put(0, 4), w.put(1, 1), w.put(0, 1), w.put(0, 2), w.put(2, 4);  // run 4 of code 2
  w.put(0, 4), w.put(0, 1), w.put(0, 3);        // end of string
  w.align();
  d.insert(d.end(), w.out.begin(), w.out.end());
  d.push_back(0xF0);
  d.push_back(0x10);
  BitWriter w2;
  w2.put(3, 2), w2.put(1, 2);                   // codes 3, 1
  w2.put(0, 2), w2.put(0, 1), w2.put(0, 1), w2.put(0, 2);  // end
  w2.align();
  d.insert(d.end(), w2.out.begin(), w2.out.end());
  d.push_back(0xF0);
  return d;
}

std::array<int, 4> px(const DvbSubtitleRegion& r, int x, int y) {
  const size_t k = (size_t(y) * size_t(r.width) + size_t(x)) * 4;
  return {r.rgba[k], r.rgba[k + 1], r.rgba[k + 2], r.rgba[k + 3]};
}

}  // namespace

TEST(DvbSubtitle, SubtitlingDescriptor) {
  const uint8_t d[] = {'d', 'e', 'u', 0x10, 0x00, 0x01, 0x00, 0x02, 'e', 'n', 'g', 0x20, 0x00, 0x03, 0x00, 0x03};
  auto e = parseSubtitlingDescriptor(d, sizeof(d));
  ASSERT_EQ(e.size(), 2u);
  EXPECT_EQ(e[0].language, "deu");
  EXPECT_EQ(e[0].subtitlingType, 0x10);
  EXPECT_EQ(e[0].compositionPageId, 1);
  EXPECT_EQ(e[0].ancillaryPageId, 2);
  EXPECT_EQ(e[1].subtitlingType, 0x20);
}

TEST(DvbSubtitle, DisplaySetWith4BitRegion) {
  DvbSubtitleDecoder dec;
  std::vector<DvbSubtitlePage> got;
  dec.setPageCallback([&](const DvbSubtitlePage& p) { got.push_back(p); });
  Bytes clut = {0x00, 0x00};
  // entry 1: 4-bit, full range white; entry 2: 4-bit, reduced grey; entry 3: 4-bit Y=0 (transparent)
  clut.insert(clut.end(), {0x01, 0x41, 235, 128, 128, 0});
  clut.insert(clut.end(), {0x02, 0x40, uint8_t(0x80 | (8 >> 2)), uint8_t(((8 & 3) << 6) | (8 << 2) | 0)});
  clut.insert(clut.end(), {0x03, 0x41, 0, 128, 128, 0});
  Bytes payload = pes({segment(kDvbSubSegDisplayDefinition, 1, {0x00, 0x07, 0x7F, 0x04, 0x37}),
                       segment(kDvbSubSegPageComposition, 1, pcs(10, 0, 2, {{0, 100, 400}})),
                       segment(kDvbSubSegRegionComposition, 1, rcs(0, 0, true, 8, 4, 2, 0, 0, {{7, 1, 0}})),
                       segment(kDvbSubSegClutDefinition, 1, clut),
                       segment(kDvbSubSegObjectData, 1, ods(7, 0, topFieldData(), {})),
                       segment(kDvbSubSegEndOfDisplaySet, 1, {})});
  ASSERT_TRUE(dec.feedPes(payload, 900000, 1).ok());
  ASSERT_EQ(got.size(), 1u);
  const DvbSubtitlePage& p = got[0];
  EXPECT_EQ(p.pageId, 1);
  EXPECT_EQ(p.timeoutSec, 10);
  EXPECT_EQ(p.pageState, 2);
  EXPECT_EQ(p.pts, 900000);
  EXPECT_EQ(p.displayWidth, 1920);
  EXPECT_EQ(p.displayHeight, 1080);
  ASSERT_EQ(p.regions.size(), 1u);
  const DvbSubtitleRegion& r = p.regions[0];
  EXPECT_EQ(r.x, 100);
  EXPECT_EQ(r.y, 400);
  EXPECT_EQ(r.width, 8);
  EXPECT_EQ(r.height, 4);
  EXPECT_EQ(r.depth, 4);
  // object at x=1: top field line 0 -> row 0, bottom field (repeat of top) line 0 -> row 1 ...
  const std::vector<uint8_t> row0 = {0, 1, 2, 2, 2, 2, 0, 0};
  const std::vector<uint8_t> row2 = {0, 15, 7, 0, 0, 0, 0, 0};  // 2-bit codes mapped 3->15, 1->7
  for (int x = 0; x < 8; ++x) {
    EXPECT_EQ(r.indices[size_t(x)], row0[size_t(x)]) << x;
    EXPECT_EQ(r.indices[size_t(8 + x)], row0[size_t(x)]) << x;
    EXPECT_EQ(r.indices[size_t(16 + x)], row2[size_t(x)]) << x;
    EXPECT_EQ(r.indices[size_t(24 + x)], row2[size_t(x)]) << x;
  }
  EXPECT_EQ(px(r, 1, 0), (std::array<int, 4>{255, 255, 255, 255}));  // CLUT white
  auto grey = px(r, 2, 0);
  EXPECT_NEAR(grey[0], 130, 3);
  EXPECT_NEAR(grey[1], 130, 3);
  EXPECT_EQ(grey[3], 255);
  EXPECT_EQ(px(r, 0, 0)[3], 0);                                       // index 0: default transparent
  EXPECT_EQ(px(r, 1, 2), (std::array<int, 4>{127, 127, 127, 255}));  // default 4-bit entry 15
  EXPECT_EQ(px(r, 2, 2), (std::array<int, 4>{255, 255, 255, 255}));  // default 4-bit entry 7
  EXPECT_FALSE(p.empty());
  auto st = dec.stats();
  EXPECT_EQ(st.displaySets, 1u);
  EXPECT_EQ(st.epochs, 1u);
  EXPECT_EQ(st.modeChanges, 1u);
  EXPECT_TRUE(st.acquired);
  EXPECT_EQ(st.objectData, 1u);
  EXPECT_EQ(st.pixelDecodeErrors, 0u);
  EXPECT_EQ(st.compositionPageId, 1);
  Json j = p.toJson();
  EXPECT_EQ(j["regions"][0]["width"].asInt(), 8);
  DvbSubtitlePage cur;
  ASSERT_TRUE(dec.currentPage(&cur));
  EXPECT_EQ(cur.displaySetIndex, 1u);

  // structural parse
  std::vector<DvbSubtitleSegmentInfo> segs;
  ASSERT_TRUE(parseDvbSubtitleSegments(payload.data(), payload.size(), &segs).ok());
  ASSERT_EQ(segs.size(), 6u);
  EXPECT_EQ(segs[1].fields["segment_name"].asString(), "page_composition_segment");
  EXPECT_EQ(segs[1].fields["page_composition"]["page_state_name"].asString(), "mode change");
  EXPECT_EQ(segs[2].fields["region_composition"]["region_depth"].asString(), "4-bit");
  EXPECT_EQ(segs[3].fields["CLUT_definition"]["entries"].size(), 3u);
  EXPECT_EQ(segs[4].fields["object_data"]["object_id"].asInt(), 7);
  EXPECT_EQ(segs[0].fields["display_definition"]["display_width"].asInt(), 1920);
  for (auto& s : segs) EXPECT_TRUE(s.valid);
}

TEST(DvbSubtitle, EightBitAndTwoBitRuns) {
  DvbSubtitleDecoder dec;
  std::vector<DvbSubtitlePage> got;
  dec.setPageCallback([&](const DvbSubtitlePage& p) { got.push_back(p); });
  // 8-bit line: code 5, run 10 of code 9, run 3 of code 0, code 200, end
  Bytes top = {0x12};
  BitWriter w;
  w.put(5, 8);
  w.put(0, 8), w.put(1, 1), w.put(10, 7), w.put(9, 8);
  w.put(0, 8), w.put(0, 1), w.put(3, 7);
  w.put(200, 8);
  w.put(0, 8), w.put(0, 1), w.put(0, 7);
  top.insert(top.end(), w.out.begin(), w.out.end());
  top.push_back(0xF0);
  // 2-bit line into the 8-bit region: run of 40 pixels code 2 (switch_3 '11': 29..284), 2->8 map -> 0x88
  top.push_back(0x10);
  BitWriter w2;
  w2.put(0, 2), w2.put(0, 1), w2.put(0, 1), w2.put(3, 2), w2.put(40 - 29, 8), w2.put(2, 2);
  w2.put(0, 2), w2.put(0, 1), w2.put(1, 1);  // one pixel of code 0
  w2.put(0, 2), w2.put(0, 1), w2.put(0, 1), w2.put(0, 2);
  top.insert(top.end(), w2.out.begin(), w2.out.end());
  top.push_back(0xF0);
  Bytes bottom = {0x12, 0x07, 0x00, 0x00, 0xF0};  // bottom field line 0: one pixel of code 7
  Bytes payload = pes({segment(0x10, 5, pcs(5, 1, 1, {{3, 0, 0}})),
                       segment(0x11, 5, rcs(3, 0, true, 64, 4, 3, 1, 0, {{1, 0, 0}})),
                       segment(0x13, 5, ods(1, 0, top, bottom))});
  ASSERT_TRUE(dec.feedPes(payload).ok());
  ASSERT_EQ(got.size(), 1u);  // emitted at the end of the PES (no end_of_display_set)
  const DvbSubtitleRegion& r = got[0].regions[0];
  EXPECT_EQ(r.depth, 8);
  EXPECT_EQ(r.indices[0], 5);
  for (int x = 1; x <= 10; ++x) EXPECT_EQ(r.indices[size_t(x)], 9);
  EXPECT_EQ(r.indices[11], 0);
  EXPECT_EQ(r.indices[14], 200);
  EXPECT_EQ(r.indices[64 + 0], 7);   // bottom field line 0 = row 1
  EXPECT_EQ(r.indices[64 + 1], 0);
  for (int x = 0; x < 40; ++x) EXPECT_EQ(r.indices[size_t(128 + x)], 0x88) << x;
  EXPECT_EQ(r.indices[128 + 40], 0);
  EXPECT_EQ(dec.stats().acquisitionPoints, 1u);
  // default 8-bit CLUT (no CLUT segment): entry 5 has alpha 63, entry 0x88 is opaque
  EXPECT_EQ(r.rgba[3], 63);
  EXPECT_EQ(r.rgba[(128) * 4 + 3], 255);
}

TEST(DvbSubtitle, EpochAndAcquisition) {
  DvbSubtitleDecoder dec;
  std::vector<DvbSubtitlePage> got;
  dec.setPageCallback([&](const DvbSubtitlePage& p) { got.push_back(p); });
  // a normal case before any acquisition point is ignored
  ASSERT_TRUE(dec.feedPes(pes({segment(0x10, 1, pcs(5, 0, 0, {{0, 0, 0}})), segment(0x80, 1, {})})).ok());
  EXPECT_TRUE(got.empty());
  EXPECT_EQ(dec.stats().ignoredBeforeAcquisition, 1u);
  EXPECT_FALSE(dec.stats().acquired);
  // acquisition point: region with an object
  Bytes top = {0x11, 0x30, 0x00, 0xF0};  // 4-bit: pixel 3, end ("0000 0 000")
  ASSERT_TRUE(dec.feedPes(pes({segment(0x10, 1, pcs(5, 0, 1, {{0, 10, 20}})), segment(0x11, 1, rcs(0, 0, true, 4, 2, 2, 0, 0, {{1, 0, 0}})),
                               segment(0x13, 1, ods(1, 0, top, {})), segment(0x80, 1, {})}))
                  .ok());
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got[0].regions[0].indices[0], 3);
  // normal case: empty region list = clear screen, region memory is retained in the epoch
  ASSERT_TRUE(dec.feedPes(pes({segment(0x10, 1, pcs(5, 1, 0, {})), segment(0x80, 1, {})})).ok());
  ASSERT_EQ(got.size(), 2u);
  EXPECT_TRUE(got[1].regions.empty());
  EXPECT_TRUE(got[1].empty());
  // normal case showing the region again without resending it
  ASSERT_TRUE(dec.feedPes(pes({segment(0x10, 1, pcs(5, 2, 0, {{0, 10, 20}})), segment(0x80, 1, {})})).ok());
  ASSERT_EQ(got.size(), 3u);
  ASSERT_EQ(got[2].regions.size(), 1u);
  EXPECT_EQ(got[2].regions[0].indices[0], 3);
  EXPECT_EQ(got[2].epoch, 1u);
  // mode change: new epoch, region memory cleared
  ASSERT_TRUE(dec.feedPes(pes({segment(0x10, 1, pcs(5, 3, 2, {{0, 10, 20}})), segment(0x80, 1, {})})).ok());
  ASSERT_EQ(got.size(), 4u);
  EXPECT_TRUE(got[3].regions.empty());
  EXPECT_EQ(got[3].epoch, 2u);
  auto st = dec.stats();
  EXPECT_EQ(st.epochs, 2u);
  EXPECT_EQ(st.normalCases, 3u);
  EXPECT_EQ(st.endOfDisplaySets, 5u);
}

TEST(DvbSubtitle, PageSelectionAndErrors) {
  DvbSubtitleDecoder::Options o;
  o.compositionPageId = 2;
  o.ancillaryPageId = 9;
  DvbSubtitleDecoder dec(o);
  EventRecorder rec;
  dec.setEventSink(&rec, "test", 0x55);
  std::vector<DvbSubtitlePage> got;
  dec.setPageCallback([&](const DvbSubtitlePage& p) { got.push_back(p); });
  Bytes top = {0x11, 0x50, 0x00, 0xF0};
  // page 1 is ignored, page 2 composes, the CLUT comes from the ancillary page 9
  Bytes clut = {0x04, 0x00, 0x05, 0x41, 81, 240, 90, 0};  // entry 5: Y Cr Cb T of red
  ASSERT_TRUE(dec.feedPes(pes({segment(0x10, 1, pcs(5, 0, 2, {{0, 0, 0}})), segment(0x10, 2, pcs(5, 0, 2, {{0, 0, 0}})),
                               segment(0x11, 2, rcs(0, 0, true, 2, 2, 2, 4, 0, {{1, 0, 0}})), segment(0x12, 9, clut),
                               segment(0x13, 2, ods(1, 0, top, {})), segment(0x80, 2, {})}))
                  .ok());
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got[0].pageId, 2);
  const auto& r = got[0].regions[0];
  EXPECT_EQ(r.indices[0], 5);
  EXPECT_GT(r.rgba[0], 200);  // R
  EXPECT_LT(r.rgba[2], 60);   // B
  auto st = dec.stats();
  EXPECT_EQ(st.otherPageSegments, 1u);
  ASSERT_EQ(st.pageIds.size(), 3u);
  // errors
  EXPECT_FALSE(dec.feedPes(Bytes{0x21, 0x00}).ok());
  EXPECT_EQ(dec.stats().invalidDataIdentifier, 1u);
  EXPECT_FALSE(dec.feedPes(Bytes{0x20, 0x00, 0x0E, 0x10}).ok());  // bad sync byte
  Bytes trunc = pes({segment(0x10, 2, pcs(5, 1, 0, {}))}, false);
  trunc.resize(trunc.size() - 1);
  EXPECT_FALSE(dec.feedPes(trunc).ok());
  // malformed pixel data: run-length string without an end code
  Bytes badTop = {0x11, 0x11, 0x11};
  ASSERT_TRUE(dec.feedPes(pes({segment(0x10, 2, pcs(5, 2, 1, {{0, 0, 0}})), segment(0x13, 2, ods(1, 1, badTop, {})),
                               segment(0x80, 2, {})}))
                  .ok());
  st = dec.stats();
  EXPECT_EQ(st.syntaxErrors, 2u);
  EXPECT_EQ(st.pixelDecodeErrors, 1u);
  EXPECT_EQ(rec.countByCode("dvbsub_pixel_error"), 1u);
  EXPECT_EQ(rec.countByCode("dvbsub_epoch_start"), 1u);
  Json j = dec.toJson();
  EXPECT_EQ(j["stats"]["pixel_decode_errors"].asInt(), 1);
}

TEST(DvbSubtitle, CharacterCodedObjectAndNonModifyingColour) {
  DvbSubtitleDecoder dec;
  DvbSubtitlePage last;
  dec.setPageCallback([&](const DvbSubtitlePage& p) { last = p; });
  Bytes chars;
  put16(chars, 2);
  chars.push_back(uint8_t((0 << 4) | (1 << 2) | 0x01));  // version 0, coding method 1
  chars.push_back(3);
  put16(chars, 'H'), put16(chars, 'i'), put16(chars, 0xFC);  // "Hiü"
  Bytes top = {0x11, 0x12, 0x30, 0x00, 0xF0};             // 4-bit: 1, 2, 3, end
  Bytes payload = pes({segment(0x10, 1, pcs(5, 0, 2, {{0, 0, 0}})),
                       segment(0x11, 1, rcs(0, 0, true, 4, 2, 2, 0, 9, {{1, 0, 0}, {2, 0, 0}})),
                       segment(0x13, 1, ods(1, 0, top, {}, true)), segment(0x13, 1, chars), segment(0x80, 1, {})});
  ASSERT_TRUE(dec.feedPes(payload).ok());
  ASSERT_TRUE(last.valid);
  const auto& r = last.regions[0];
  EXPECT_EQ(r.indices[0], 9);  // code 1 is non-modifying: region fill colour stays
  EXPECT_EQ(r.indices[1], 2);
  EXPECT_EQ(r.indices[2], 3);
  ASSERT_EQ(r.texts.size(), 1u);
  EXPECT_EQ(r.texts[0], "Hiü");
}

// Random / mutated inputs must never crash or hang (run under ASan/UBSan in CI).
TEST(ContentDecoderRobustness, RandomAndMutatedInput) {
  uint32_t seed = 12345;
  auto rnd = [&seed]() {
    seed = seed * 1103515245u + 12345u;
    return uint8_t(seed >> 16);
  };
  DvbSubtitleDecoder sub;
  for (int iter = 0; iter < 3000; ++iter) {
    Bytes p = {0x20, 0x00};
    const int nseg = 1 + rnd() % 6;
    for (int s = 0; s < nseg; ++s) {
      const uint8_t types[] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x80, 0x15, 0x42};
      Bytes data(size_t(rnd() % 40));
      for (auto& b : data) b = rnd();
      if (types[rnd() % 8] == 0x10 && data.size() >= 2) data[1] = uint8_t((data[1] & 0xF3) | 0x08);  // mode change
      Bytes seg = segment(types[rnd() % 8], 1, data);
      if (rnd() % 10 == 0 && !seg.empty()) seg[size_t(rnd()) % seg.size()] = rnd();  // corrupt framing
      p.insert(p.end(), seg.begin(), seg.end());
    }
    (void)sub.feedPes(p);
  }
  // structurally valid display sets with random pixel data
  for (int iter = 0; iter < 2000; ++iter) {
    Bytes top(size_t(rnd() % 64));
    for (auto& b : top) b = rnd();
    if (!top.empty()) top[0] = uint8_t(0x10 + rnd() % 3);
    const int w = 1 + rnd() % 64, h = 1 + rnd() % 16;
    (void)sub.feedPes(pes({segment(0x10, 1, pcs(5, iter & 15, 2, {{0, rnd(), rnd()}})),
                           segment(0x11, 1, rcs(0, 0, true, w, h, 1 + rnd() % 3, 0, 0, {{1, rnd() % 70, rnd() % 20}})),
                           segment(0x13, 1, ods(1, 0, top, {})), segment(0x80, 1, {})}));
  }
  EXPECT_GT(sub.stats().displaySets, 0u);
  std::vector<DvbSubtitleSegmentInfo> segs;
  for (int iter = 0; iter < 500; ++iter) {
    Bytes p(size_t(rnd() % 80));
    for (auto& b : p) b = rnd();
    if (p.size() > 2) {
      p[0] = 0x20;
      p[2] = 0x0F;
    }
    (void)parseDvbSubtitleSegments(p.data(), p.size(), &segs);
  }
}
