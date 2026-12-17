#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "TeletextTestUtil.h"
#include "TsTestUtil.h"
#include "mats/ts/DvbSubtitle.h"
#include "mats/ts/Epg.h"
#include "mats/ts/Section.h"
#include "mats/ts/Teletext.h"
#include "mats/ts/TsAnalyzer.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

namespace {

int64_t unixOf(int y, int m, int d, int hh, int mm, int ss) {
  // days from civil (H. Hinnant)
  if (m <= 2) --y;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const int64_t days = era * 146097 + doe - 719468;
  return days * 86400 + hh * 3600 + mm * 60 + ss;
}

uint8_t bcd(int v) { return uint8_t(((v / 10) << 4) | (v % 10)); }

void putMjdTime(Bytes& b, int64_t t) {
  const int64_t mjd = 40587 + t / 86400;
  const int64_t s = t % 86400;
  b.push_back(uint8_t(mjd >> 8));
  b.push_back(uint8_t(mjd));
  b.push_back(bcd(int(s / 3600)));
  b.push_back(bcd(int((s / 60) % 60)));
  b.push_back(bcd(int(s % 60)));
}

void putDuration(Bytes& b, int sec) {
  b.push_back(bcd(sec / 3600));
  b.push_back(bcd((sec / 60) % 60));
  b.push_back(bcd(sec % 60));
}

Bytes shortEvent(const std::string& lang, const std::string& name, const std::string& text) {
  Bytes d = {0x4D, 0};
  d.insert(d.end(), lang.begin(), lang.end());
  d.push_back(uint8_t(name.size()));
  d.insert(d.end(), name.begin(), name.end());
  d.push_back(uint8_t(text.size()));
  d.insert(d.end(), text.begin(), text.end());
  d[1] = uint8_t(d.size() - 2);
  return d;
}

Bytes extendedEvent(int num, int last, const std::string& lang, const std::vector<std::pair<std::string, std::string>>& items, const std::string& text) {
  Bytes d = {0x4E, 0, uint8_t((num << 4) | last)};
  d.insert(d.end(), lang.begin(), lang.end());
  Bytes it;
  for (auto& p : items) {
    it.push_back(uint8_t(p.first.size()));
    it.insert(it.end(), p.first.begin(), p.first.end());
    it.push_back(uint8_t(p.second.size()));
    it.insert(it.end(), p.second.begin(), p.second.end());
  }
  d.push_back(uint8_t(it.size()));
  d.insert(d.end(), it.begin(), it.end());
  d.push_back(uint8_t(text.size()));
  d.insert(d.end(), text.begin(), text.end());
  d[1] = uint8_t(d.size() - 2);
  return d;
}

struct Ev {
  uint16_t id;
  int64_t start;
  int duration;
  int running;
  Bytes descriptors;
};

Bytes eit(uint8_t tid, uint16_t sid, uint8_t version, uint8_t sec, uint8_t last, uint16_t tsid, uint16_t onid, const std::vector<Ev>& evs) {
  Bytes body;
  body.push_back(uint8_t(tsid >> 8));
  body.push_back(uint8_t(tsid));
  body.push_back(uint8_t(onid >> 8));
  body.push_back(uint8_t(onid));
  body.push_back(last);  // segment_last_section_number
  body.push_back(tid);   // last_table_id
  for (auto& e : evs) {
    body.push_back(uint8_t(e.id >> 8));
    body.push_back(uint8_t(e.id));
    putMjdTime(body, e.start);
    putDuration(body, e.duration);
    body.push_back(uint8_t((e.running << 5) | ((e.descriptors.size() >> 8) & 0x0F)));
    body.push_back(uint8_t(e.descriptors.size()));
    body.insert(body.end(), e.descriptors.begin(), e.descriptors.end());
  }
  return makeSection(tid, sid, version, sec, last, body);
}

Bytes sdt(uint8_t tid, uint16_t tsid, uint16_t onid, uint16_t sid, const std::string& provider, const std::string& name) {
  Bytes body = {uint8_t(onid >> 8), uint8_t(onid), 0xFF};
  Bytes desc = {0x48, 0, 0x19, uint8_t(provider.size())};
  desc.insert(desc.end(), provider.begin(), provider.end());
  desc.push_back(uint8_t(name.size()));
  desc.insert(desc.end(), name.begin(), name.end());
  desc[1] = uint8_t(desc.size() - 2);
  body.push_back(uint8_t(sid >> 8));
  body.push_back(uint8_t(sid));
  body.push_back(0xFD);
  body.push_back(uint8_t(0x80 | ((desc.size() >> 8) & 0x0F)));
  body.push_back(uint8_t(desc.size()));
  body.insert(body.end(), desc.begin(), desc.end());
  return makeSection(tid, tsid, 0, 0, 0, body);
}

Bytes tdt(int64_t t) {
  Bytes s = {0x70, 0x70, 0x05};
  putMjdTime(s, t);
  return s;
}

const EpgServiceKey k3sat(1, 1010, 11150);
const EpgServiceKey kZdfInfo(1, 1079, 11170);

Bytes presentSection(uint8_t version, const std::string& name) {
  const int64_t t0 = unixOf(2026, 9, 18, 12, 34, 0);
  Bytes d = shortEvent("deu", name, "Australien und Ozeanien");
  Bytes eng = shortEvent("eng", "Wild Continents", "Australia");
  Bytes ext = extendedEvent(0, 0, "deu", {{"Regie", "Max Muster"}}, "Lange Beschreibung");
  Bytes content = {0x54, 0x02, 0x23, 0x00};
  Bytes pr = {0x55, 0x04, 'D', 'E', 'U', 0x09};
  Bytes all = eng;
  all.insert(all.end(), d.begin(), d.end());
  all.insert(all.end(), ext.begin(), ext.end());
  all.insert(all.end(), content.begin(), content.end());
  all.insert(all.end(), pr.begin(), pr.end());
  return eit(0x4E, k3sat.sid, version, 0, 1, k3sat.tsid, k3sat.onid, {{100, t0, 44 * 60, 4, all}});
}

Bytes followingSection(uint8_t version) {
  const int64_t t1 = unixOf(2026, 9, 18, 13, 18, 0);
  // ISO 6937: 0xC8 = diaeresis + base letter
  return eit(0x4E, k3sat.sid, version, 1, 1, k3sat.tsid, k3sat.onid,
             {{101, t1, 44 * 60, 1, shortEvent("deu", "H\xC8ollenfl\xC8uge - Panik", "")}});
}

bool feedRaw(EpgModel& m, const Bytes& s) { return m.addSection(s.data(), s.size(), 1000); }

}  // namespace

TEST(Epg, DvbStringDecoding) {
  auto dec = [](const std::string& s) { return dvbStringToUtf8(reinterpret_cast<const uint8_t*>(s.data()), s.size()); };
  EXPECT_EQ(dec("H\xC8ollenfl\xC8uge"), "Höllenflüge");
  EXPECT_EQ(dec("Dvo\xCFr\xC2" "ak"), "Dvořák");
  EXPECT_EQ(dec("\xC6g \xCAu \xCB" "s \xCF" "d \xC5" "a"), "ğ ů ş ď ā");  // marks the core table does not precompose
  EXPECT_EQ(dec("\xC2q"), "q\xCC\x81");                                // no precomposed form: base + U+0301
  EXPECT_EQ(dec("A\x8A" "B\x86" "C\x87"), "A\nBC");                    // CR/LF, emphasis codes dropped
  EXPECT_EQ(dec("\x15" "caf\xC3\xA9"), "café");                       // UTF-8 selector -> core decoder
  EXPECT_EQ(dec(std::string("\x10\x00\x01" "caf\xE9", 7)), "café");   // ISO 8859-1 -> core decoder
  EXPECT_EQ(dec(""), "");
  EXPECT_EQ(epgUtcString(unixOf(2026, 9, 18, 12, 34, 0)), "2026-09-18 12:34:00");
  EXPECT_EQ(epgUtcString(0), "1970-01-01 00:00:00");
  EXPECT_EQ(epgUtcString(-1), "");
}

TEST(Epg, PresentFollowingAndVersions) {
  EpgModel::Options o;
  o.preferredLanguage = "deu";
  EpgModel m(o);
  EventRecorder rec;
  m.setEventSink(&rec, "test");
  std::vector<EpgChange> changes;
  m.setChangeCallback([&](const EpgChange& c) { changes.push_back(c); });

  EXPECT_TRUE(feedRaw(m, presentSection(3, "Unsere Kontinente (2/6)")));
  EXPECT_TRUE(feedRaw(m, followingSection(3)));
  EXPECT_FALSE(feedRaw(m, presentSection(3, "Unsere Kontinente (2/6)")));  // repetition
  ASSERT_EQ(changes.size(), 3u);  // new service + 2x p/f
  EXPECT_EQ(changes[0].kind, EpgChangeKind::NewService);
  EXPECT_EQ(changes[1].kind, EpgChangeKind::PresentFollowing);

  EpgNowNext nn;
  ASSERT_TRUE(m.nowNext(k3sat, &nn));
  ASSERT_TRUE(nn.hasPresent);
  ASSERT_TRUE(nn.hasFollowing);
  EXPECT_TRUE(nn.actual);
  const EpgEvent& p = nn.present;
  EXPECT_EQ(p.eventId, 100);
  EXPECT_EQ(p.name, "Unsere Kontinente (2/6)");  // preferred language over the first (eng) descriptor
  EXPECT_EQ(p.language, "deu");
  EXPECT_EQ(p.shortText, "Australien und Ozeanien");
  EXPECT_EQ(p.extendedText, "Lange Beschreibung");
  ASSERT_EQ(p.items.size(), 1u);
  EXPECT_EQ(p.items[0].description, "Regie");
  EXPECT_EQ(p.items[0].item, "Max Muster");
  EXPECT_EQ(p.startUtc(), "2026-09-18 12:34:00");
  EXPECT_EQ(p.durationSec, 44 * 60);
  EXPECT_EQ(p.runningStatus, 4);
  EXPECT_EQ(p.runningStatusName(), "running");
  ASSERT_EQ(p.content.size(), 1u);
  EXPECT_EQ(p.content[0].nibble1, 2);
  EXPECT_EQ(p.content[0].nibble2, 3);
  EXPECT_FALSE(p.content[0].name().empty());
  ASSERT_EQ(p.parentalRatings.size(), 1u);
  EXPECT_EQ(p.parentalRatings[0].country, "DEU");
  EXPECT_EQ(p.parentalRatings[0].minimumAge(), 12);
  EXPECT_TRUE(p.containsTime(unixOf(2026, 9, 18, 13, 0, 0)));
  EXPECT_FALSE(p.containsTime(unixOf(2026, 9, 18, 13, 18, 0)));
  EXPECT_EQ(nn.following.name, "Höllenflüge - Panik");
  EXPECT_EQ(nn.following.runningStatus, 1);
  EXPECT_EQ(rec.countByCode("epg_now_changed"), 1u);

  // new version: present event changes
  EXPECT_TRUE(feedRaw(m, presentSection(4, "Unsere Kontinente (3/6)")));
  ASSERT_TRUE(m.nowNext(k3sat, &nn));
  EXPECT_EQ(nn.present.name, "Unsere Kontinente (3/6)");
  EXPECT_EQ(nn.version, 4);  // version of the present section
  auto st = m.stats();
  EXPECT_EQ(st.versionChanges, 1u);
  EXPECT_EQ(st.unchanged, 1u);
  EXPECT_EQ(st.eitPfActual, 4u);
  EXPECT_EQ(rec.countByCode("epg_now_changed"), 1u);  // same event_id -> no new "now" event

  // without preferred language the first short_event_descriptor wins
  EpgModel m2;
  feedRaw(m2, presentSection(1, "X"));
  ASSERT_TRUE(m2.nowNext(k3sat, &nn));
  EXPECT_EQ(nn.present.name, "Wild Continents");
  EXPECT_EQ(nn.present.extendedText, "Lange Beschreibung");  // no English extended event: all are used
}

TEST(Epg, ScheduleOtherSdtAndTime) {
  EpgModel::Options mo;
  mo.preferredLanguage = "deu";
  EpgModel m(mo);
  const int64_t day = unixOf(2026, 9, 18, 0, 0, 0);
  feedRaw(m, presentSection(1, "Unsere Kontinente (2/6)"));
  feedRaw(m, followingSection(1));
  // schedule actual: segment 0 (sections 0) and segment 1 (section 8)
  auto se = [](const std::string& n) { return shortEvent("deu", n, ""); };
  EXPECT_TRUE(feedRaw(m, eit(0x50, k3sat.sid, 2, 0, 0, k3sat.tsid, k3sat.onid,
                             {{100, day + 12 * 3600 + 34 * 60, 2640, 0, se("sched name")},
                              {102, day + 14 * 3600 + 2 * 60, 3480, 0, se("Kulturzeit")},
                              {103, day + 15 * 3600, 1800, 0, se("Nachrichten")}})));
  EXPECT_TRUE(feedRaw(m, eit(0x50, k3sat.sid, 2, 8, 8, k3sat.tsid, k3sat.onid, {{104, day + 27 * 3600, 600, 0, se("Nacht")}})));
  auto evs = m.events(k3sat, day + 12 * 3600, day + 16 * 3600);
  ASSERT_EQ(evs.size(), 4u);
  EXPECT_EQ(evs[0].eventId, 100);
  EXPECT_EQ(evs[0].name, "Unsere Kontinente (2/6)");  // p/f wins over the schedule copy
  EXPECT_EQ(evs[1].eventId, 101);
  EXPECT_EQ(evs[2].name, "Kulturzeit");
  EXPECT_EQ(evs[3].name, "Nachrichten");
  EXPECT_EQ(m.events(k3sat, day + 24 * 3600, day + 48 * 3600).size(), 1u);
  EXPECT_EQ(m.events(k3sat, day + 13 * 3600, day + 13 * 3600 + 60).size(), 1u);  // overlap with the running event
  // schedule version update replaces the section content
  feedRaw(m, eit(0x50, k3sat.sid, 3, 0, 0, k3sat.tsid, k3sat.onid, {{102, day + 14 * 3600 + 2 * 60, 3480, 0, se("Kulturzeit neu")}}));
  evs = m.events(k3sat, day + 14 * 3600 + 2 * 60, day + 15 * 3600 + 10);
  ASSERT_EQ(evs.size(), 1u);
  EXPECT_EQ(evs[0].name, "Kulturzeit neu");

  // EIT p/f other + SDT
  feedRaw(m, eit(0x4F, kZdfInfo.sid, 0, 0, 1, kZdfInfo.tsid, kZdfInfo.onid,
                 {{7, day + 12 * 3600 + 20 * 60, 2700, 4, se("H\xC8ollenfl\xC8uge")}}));
  feedRaw(m, sdt(0x42, k3sat.tsid, k3sat.onid, k3sat.sid, "ZDFvision", "3sat HD"));
  feedRaw(m, sdt(0x46, kZdfInfo.tsid, kZdfInfo.onid, kZdfInfo.sid, "ZDFvision", "ZDFinfo HD"));
  auto svcs = m.services();
  ASSERT_EQ(svcs.size(), 2u);
  EXPECT_EQ(svcs[0], k3sat);
  EXPECT_EQ(svcs[1], kZdfInfo);
  auto infos = m.serviceInfos();
  EXPECT_TRUE(infos[0].actual);
  EXPECT_EQ(infos[0].name, "3sat HD");
  EXPECT_EQ(infos[0].provider, "ZDFvision");
  EXPECT_EQ(infos[0].scheduleEvents, 2u);  // section 0 (1 event, new version) + section 8 (1 event)
  EXPECT_FALSE(infos[1].actual);
  EXPECT_EQ(infos[1].name, "ZDFinfo HD");
  auto all = m.nowNextAll();
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[1].present.name, "Höllenflüge");
  EXPECT_EQ(all[1].serviceName, "ZDFinfo HD");
  EXPECT_EQ(m.nowNextAll(true).size(), 1u);
  ASSERT_EQ(m.servicesWithId(11170).size(), 1u);

  // TDT
  EXPECT_EQ(m.currentUtc(), -1);
  feedRaw(m, tdt(day + 13 * 3600 + 1 * 60 + 41));
  EXPECT_EQ(epgUtcString(m.currentUtc()), "2026-09-18 13:01:41");

  // CRC error / unrelated sections
  Bytes bad = presentSection(9, "broken");
  bad[20] ^= 0x01;
  EXPECT_FALSE(feedRaw(m, bad));
  EXPECT_EQ(m.stats().crcErrors, 1u);
  Bytes pat = makePat(1, 0, {{1, 0x100}});
  EXPECT_FALSE(feedRaw(m, pat));
  EXPECT_EQ(m.stats().ignored, 1u);

  Json j = m.toJson(true);
  EXPECT_EQ(j["current_utc"].asString(), "2026-09-18 13:01:41");
  ASSERT_EQ(j["services"].size(), 2u);
  EXPECT_EQ(j["services"][0]["service_name"].asString(), "3sat HD");
  EXPECT_EQ(j["services"][0]["present"]["name"].asString(), "Unsere Kontinente (2/6)");
  EXPECT_EQ(j["services"][0]["events"].size(), 4u);
  EXPECT_EQ(j["services"][0]["present"]["start"].asString(), "2026-09-18 12:34:00");

  // options: other and schedule disabled
  EpgModel::Options o;
  o.includeOther = false;
  o.includeSchedule = false;
  EpgModel m2(o);
  feedRaw(m2, eit(0x4F, kZdfInfo.sid, 0, 0, 1, kZdfInfo.tsid, kZdfInfo.onid, {{7, day, 60, 4, se("x")}}));
  feedRaw(m2, eit(0x50, k3sat.sid, 0, 0, 0, k3sat.tsid, k3sat.onid, {{7, day, 60, 4, se("x")}}));
  EXPECT_TRUE(m2.services().empty());
  m.clear();
  EXPECT_TRUE(m.services().empty());
}

TEST(Epg, SectionObjectInput) {
  EpgModel m;
  Bytes raw = presentSection(0, "Name");
  Section s;
  s.raw = raw;
  ASSERT_TRUE(s.parseHeader());
  s.crcValid = true;
  s.currentNext = false;  // "next" version is ignored
  EXPECT_FALSE(m.addSection(s));
  s.currentNext = true;
  s.crcValid = false;
  EXPECT_FALSE(m.addSection(s));
  s.crcValid = true;
  EXPECT_TRUE(m.addSection(s));
  EpgNowNext nn;
  ASSERT_TRUE(m.nowNext(k3sat, &nn));
  EXPECT_EQ(nn.present.name, "Wild Continents");
}

// ------------------------------------------------------------------------------------------ analyzer integration

namespace {

Bytes buildContentStream() {
  Bytes ts;
  uint8_t ccPat = 0, ccPmt = 0, ccTtx = 0, ccSub = 0, ccEit = 0, ccSdt = 0;
  const Bytes ttxDesc = {0x56, 0x05, 'd', 'e', 'u', uint8_t((2 << 3) | 1), 0x50};
  const Bytes subDesc = {0x59, 0x08, 'd', 'e', 'u', 0x10, 0x00, 0x01, 0x00, 0x01};
  append(ts, packetizeSection(0x0000, makePat(1010, 0, {{11150, 0x100}}), ccPat));
  append(ts, packetizeSection(0x100, makePmt(11150, 0, 0x101, {{0x1B, 0x101, {}}, {0x06, 0x102, ttxDesc}, {0x06, 0x103, subDesc}}), ccPmt));
  append(ts, packetizeSection(0x0011, sdt(0x42, k3sat.tsid, k3sat.onid, k3sat.sid, "ZDFvision", "3sat HD"), ccSdt));
  append(ts, packetizeSection(0x0012, presentSection(1, "Unsere Kontinente (2/6)"), ccEit));
  // teletext subtitle page 150 (C6) in one PES, terminated by the next header in a second PES
  ttxutil::HeaderSpec h;
  h.magazine = 1;
  h.page = 0x50;
  h.subtitle = true;
  h.erase = true;
  ttxutil::HeaderSpec h2 = h;
  h2.page = 0x51;
  h2.subtitle = false;
  append(ts, packetizePes(0x102, makePes(0xBD, 90000, -1, ttxutil::pesPayload({ttxutil::header(h), ttxutil::row(1, 22, "\x0B\x0B" "Hallo Welt")})), ccTtx));
  append(ts, packetizePes(0x102, makePes(0xBD, 93600, -1, ttxutil::pesPayload({ttxutil::header(h2)})), ccTtx));
  // DVB subtitle display set: 4x2 region with a 4-bit object (pixel 3)
  Bytes sub = {0x20, 0x00};
  const Bytes segs[] = {
      {0x0F, 0x10, 0x00, 0x01, 0x00, 0x08, 0x05, 0x0B, 0x00, 0xFF, 0x00, 0x10, 0x00, 0x20},
      {0x0F, 0x11, 0x00, 0x01, 0x00, 0x10, 0x00, 0x0F, 0x00, 0x04, 0x00, 0x02, 0x4B, 0x00, 0x00, 0x03, 0x00, 0x01, 0x00, 0x00, 0xF0, 0x00},
      {0x0F, 0x13, 0x00, 0x01, 0x00, 0x0B, 0x00, 0x01, 0x01, 0x00, 0x04, 0x00, 0x00, 0x11, 0x30, 0x00, 0xF0},
      {0x0F, 0x80, 0x00, 0x01, 0x00, 0x00}};
  for (auto& sg : segs) sub.insert(sub.end(), sg.begin(), sg.end());
  sub.push_back(0xFF);
  append(ts, packetizePes(0x103, makePes(0xBD, 90000, -1, sub), ccSub));
  return ts;
}

}  // namespace

TEST(ContentDecoders, TsAnalyzerIntegration) {
  const Bytes ts = buildContentStream();
  {
    TsAnalyzer plain;
    plain.feed(ts.data(), ts.size());
    plain.flush();
    EXPECT_TRUE(plain.teletextPids().empty());
    EXPECT_EQ(plain.subtitleDecoder(0x103), nullptr);
    EXPECT_EQ(plain.epg(), nullptr);
  }
  TsAnalyzer::Options o;
  o.decodeTeletext = true;
  o.decodeSubtitles = true;
  o.buildEpg = true;
  TsAnalyzer a(o);
  EventRecorder rec;
  a.setEventSink(&rec);
  a.feed(ts.data(), ts.size());
  a.flush();
  ASSERT_EQ(a.teletextPids(), std::vector<uint16_t>{0x102});
  auto ttx = a.teletextDecoder(0x102);
  ASSERT_NE(ttx, nullptr);
  TeletextPage p = ttx->page(0x150);
  ASSERT_TRUE(p.valid);
  EXPECT_EQ(teletextSubtitleText(p), "Hallo Welt");
  EXPECT_EQ(p.pts, 93600);  // completed by the header in the second PES
  auto subs = ttx->subtitlePages();
  ASSERT_EQ(subs.size(), 1u);
  EXPECT_TRUE(subs[0].announced);
  EXPECT_TRUE(subs[0].received);
  EXPECT_EQ(subs[0].entry.language, "deu");
  EXPECT_EQ(ttx->stats().pesPackets, 2u);
  EXPECT_EQ(ttx->stats().pesHeaderLengthViolations, 2u);  // the synthetic PES use a 5 byte PES header

  ASSERT_EQ(a.subtitlePids(), std::vector<uint16_t>{0x103});
  auto sd = a.subtitleDecoder(0x103);
  ASSERT_NE(sd, nullptr);
  EXPECT_EQ(sd->options().compositionPageId, 1);
  DvbSubtitlePage sp;
  ASSERT_TRUE(sd->currentPage(&sp));
  ASSERT_EQ(sp.regions.size(), 1u);
  EXPECT_EQ(sp.regions[0].x, 16);
  EXPECT_EQ(sp.regions[0].y, 32);
  EXPECT_EQ(sp.regions[0].indices[0], 3);
  EXPECT_EQ(sp.pts, 90000);

  auto epg = a.epg();
  ASSERT_NE(epg, nullptr);
  EpgNowNext nn;
  ASSERT_TRUE(epg->nowNext(k3sat, &nn));
  EXPECT_EQ(nn.serviceName, "3sat HD");
  EXPECT_EQ(nn.present.eventId, 100);
  EXPECT_EQ(rec.countByCode("teletext_subtitle_page"), 1u);
  EXPECT_EQ(rec.countByCode("dvbsub_epoch_start"), 1u);
  EXPECT_EQ(rec.countByCode("epg_now_changed"), 1u);

  a.reset();
  EXPECT_TRUE(a.teletextPids().empty());
  EXPECT_NE(a.epg(), nullptr);  // fresh model
  EXPECT_TRUE(a.epg()->services().empty());
  EXPECT_TRUE(ttx->page(0x150).valid);  // old decoder objects stay usable for their holders
}

TEST(Epg, RandomAndMutatedInput) {
  uint32_t seed = 4242;
  auto rnd = [&seed]() {
    seed = seed * 1103515245u + 12345u;
    return uint8_t(seed >> 16);
  };
  EpgModel::Options o;
  o.checkCrc = false;  // let mutated sections reach the parsers
  EpgModel m(o);
  const Bytes base = presentSection(1, "Unsere Kontinente (2/6)");
  for (int iter = 0; iter < 5000; ++iter) {
    Bytes s = base;
    s[5] = uint8_t((s[5] & 0xC1) | ((iter & 31) << 1));  // new version each time
    for (int e = 1 + rnd() % 6; e > 0; --e) s[8 + size_t(rnd()) % (s.size() - 8)] = rnd();
    if (rnd() % 8 == 0) s.resize(8 + size_t(rnd()) % (s.size() - 8));
    if (rnd() % 4 == 0) s[0] = uint8_t(0x4E + rnd() % 0x22);
    (void)m.addSection(s.data(), s.size());
    Section sec;
    sec.raw = s;
    if (sec.parseHeader()) (void)m.addSection(sec);
  }
  for (const auto& k : m.services()) (void)m.events(k, INT64_MIN, INT64_MAX);
  (void)m.toJson(true);
  EXPECT_GT(m.stats().sections, 0u);
}
