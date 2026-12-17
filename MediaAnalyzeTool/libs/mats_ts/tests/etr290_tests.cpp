#include <gtest/gtest.h>
#include <cmath>

#include "TsTestUtil.h"
#include "mats/core/Event.h"
#include "mats/ts/Etr290.h"
#include "mats/ts/TsAnalyzer.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

namespace {

struct Result {
  TsSnapshot snap;
  std::vector<Event> events;
  uint64_t count(const std::string& id) const {
    for (auto& e : snap.etr290)
      if (e.id == id) return e.count;
    return 0;
  }
  size_t eventCount(const std::string& code) const {
    size_t n = 0;
    for (auto& e : events)
      if (e.code == code) ++n;
    return n;
  }
};

Result run(const Bytes& data, TsAnalyzer::Options o = TsAnalyzer::Options()) {
  o.maxEventsPerSecond = 0;
  TsAnalyzer a(o);
  EventRecorder rec;
  a.setEventSink(&rec);
  a.feed(data.data(), data.size(), 0);
  a.flush();
  Result r;
  r.snap = a.snapshot();
  r.events = rec.events();
  return r;
}

bool inWindow(double t, double a, double b) { return t >= a && t < b; }

void setPcr(Bytes& pkt, int64_t pcr) {
  int64_t base = pcr / 300, ext = pcr % 300;
  uint8_t* q = &pkt[6];
  q[0] = uint8_t(base >> 25);
  q[1] = uint8_t(base >> 17);
  q[2] = uint8_t(base >> 9);
  q[3] = uint8_t(base >> 1);
  q[4] = uint8_t(((base & 1) << 7) | 0x7E | ((ext >> 8) & 1));
  q[5] = uint8_t(ext);
}

int64_t getPcr(const Bytes& pkt) {
  const uint8_t* q = &pkt[6];
  int64_t base = (int64_t(q[0]) << 25) | (int64_t(q[1]) << 17) | (int64_t(q[2]) << 9) | (int64_t(q[3]) << 1) | (q[4] >> 7);
  return base * 300 + (((q[4] & 1) << 8) | q[5]);
}

}  // namespace

TEST(Etr290, CleanSyntheticStream) {
  SynthStream ss;
  Result r = run(ss.build(4.0));
  for (auto& e : r.snap.etr290) {
    if (e.priority <= 2) {
      EXPECT_EQ(e.count, 0u) << e.id << " " << e.lastMessage;
    }
  }
  // no DVB SI present and requireDvbSiTables = false: no SI timeouts
  EXPECT_EQ(r.count("SDT_actual_error"), 0u);
  EXPECT_EQ(r.count("NIT_actual_error"), 0u);
}

TEST(Etr290, ContinuityCountError) {
  SynthStream ss;
  int vcount = 0;
  ss.mutate = [&](size_t, char kind, Bytes& pkt) {
    if (kind == 'V' && ++vcount == 20) pkt[3] = uint8_t((pkt[3] & 0xF0) | ((pkt[3] + 1) & 0x0F));  // skip one CC value
  };
  Result r = run(ss.build(2.0));
  EXPECT_EQ(r.count("Continuity_count_error"), 1u);
  EXPECT_EQ(r.snap.ccErrors, 1u);
  ASSERT_EQ(r.eventCount("Continuity_count_error"), 1u);
  for (auto& e : r.events)
    if (e.code == "Continuity_count_error") {
      EXPECT_EQ(e.pid, 0x101);
      EXPECT_EQ(e.category, "ETR290.P1");
      EXPECT_GE(e.byteOffset, 0);
    }
  const PidInfo* v = r.snap.findPid(0x101);
  ASSERT_NE(v, nullptr);
  EXPECT_EQ(v->ccErrors, 1u);
}

TEST(Etr290, DuplicatePacketAllowedOnce) {
  Bytes data;
  auto pkt = [&](uint8_t cc) {
    PacketSpec s;
    s.pid = 0x200;
    s.cc = cc;
    s.data = Bytes(20, 0x11);
    append(data, makePacket(s));
  };
  pkt(0);
  pkt(1);
  pkt(1);  // duplicate: OK
  pkt(2);
  pkt(2);
  pkt(2);  // third occurrence: error
  pkt(3);
  Result r = run(data);
  EXPECT_EQ(r.count("Continuity_count_error"), 1u);
}

TEST(Etr290, PatAndPmtTimeout) {
  SynthStream ss;
  ss.keep = [](char kind, double t) { return !((kind == 'A' || kind == 'M') && inWindow(t, 1.0, 2.0)); };
  Result r = run(ss.build(3.0));
  EXPECT_GE(r.count("PAT_error"), 1u);
  EXPECT_GE(r.count("PAT_error_2"), 1u);
  EXPECT_GE(r.count("PMT_error"), 1u);
  EXPECT_GE(r.count("PMT_error_2"), 1u);
  EXPECT_EQ(r.count("Continuity_count_error"), 0u);
}

TEST(Etr290, WrongTableOnPatPid) {
  SynthStream ss;
  int n = 0;
  ss.mutate = [&](size_t, char kind, Bytes& pkt) {
    if (kind == 'A' && ++n == 5) {
      // replace PAT by a CAT-like table on PID 0 (valid CRC)
      Bytes sec = makeSection(0x01, 0xFFFF, 0, 0, 0, Bytes());
      uint8_t cc = uint8_t(pkt[3] & 0x0F);
      pkt = packetizeSection(0, sec, cc)[0];
    }
  };
  Result r = run(ss.build(2.0));
  EXPECT_GE(r.count("PAT_error_2"), 1u);
}

TEST(Etr290, CrcError) {
  SynthStream ss;
  int n = 0;
  ss.mutate = [&](size_t, char kind, Bytes& pkt) {
    if (kind == 'A' && ++n == 3) pkt[5 + 8] ^= 0x01;  // corrupt the PAT body (pointer_field at 4)
  };
  Result r = run(ss.build(2.0));
  EXPECT_EQ(r.count("CRC_error"), 1u);
  EXPECT_EQ(r.snap.crcErrors, 1u);
  const PidInfo* pat = r.snap.findPid(0);
  ASSERT_NE(pat, nullptr);
  EXPECT_EQ(pat->crcErrors, 1u);
}

TEST(Etr290, PcrRepetitionError) {
  SynthStream ss;
  ss.keep = [](char kind, double t) { return !(kind == 'C' && inWindow(t, 1.0, 1.05)); };
  Result r = run(ss.build(2.0));
  EXPECT_GE(r.count("PCR_repetition_error"), 1u);
  EXPECT_GE(r.count("PCR_error"), 1u);
  EXPECT_EQ(r.count("PCR_discontinuity_indicator_error"), 0u);
  const PidInfo* v = r.snap.findPid(0x101);
  ASSERT_NE(v, nullptr);
  EXPECT_GE(v->pcr.repetitionErrors, 1u);
  EXPECT_GT(v->pcr.interval.maxMs, 40.0);
}

TEST(Etr290, PcrDiscontinuityWithoutIndicator) {
  for (bool signalled : {false, true}) {
    SynthStream ss;
    bool first = true;
    ss.mutate = [&](size_t i, char kind, Bytes& pkt) {
      (void)i;
      if (kind != 'C') return;
      int64_t pcr = getPcr(pkt);
      if (pcr > ss.pcrBase + int64_t(1.5 * 27e6)) {
        setPcr(pkt, pcr + 10 * kPcrClockHz);
        if (first && signalled) pkt[5] |= 0x80;  // discontinuity_indicator
        first = false;
      }
    };
    Result r = run(ss.build(3.0));
    if (signalled) {
      EXPECT_EQ(r.count("PCR_discontinuity_indicator_error"), 0u);
      const PidInfo* v = r.snap.findPid(0x101);
      ASSERT_NE(v, nullptr);
      EXPECT_EQ(v->pcr.signalledDiscontinuities, 1u);
    } else {
      EXPECT_EQ(r.count("PCR_discontinuity_indicator_error"), 1u);
      EXPECT_GE(r.count("PCR_error"), 1u);
    }
    // the stream clock must stay continuous across the jump
    EXPECT_NEAR(double(r.snap.durationNs) / 1e9, 3.0, 0.1);
  }
}

TEST(Etr290, PcrAccuracy) {
  for (int jitterTicks : {3, 30}) {  // ~111 ns (ok) / ~1111 ns (error)
    SynthStream ss;
    int n = 0;
    ss.mutate = [&](size_t, char kind, Bytes& pkt) {
      if (kind == 'C') setPcr(pkt, getPcr(pkt) + ((n++ & 1) ? jitterTicks : -jitterTicks));
    };
    Result r = run(ss.build(3.0));
    const PidInfo* v = r.snap.findPid(0x101);
    ASSERT_NE(v, nullptr);
    if (jitterTicks == 3) {
      EXPECT_EQ(r.count("PCR_accuracy_error"), 0u);
      EXPECT_LT(v->pcr.accuracyMaxNs, 500.0);
    } else {
      EXPECT_GT(r.count("PCR_accuracy_error"), 10u);
      EXPECT_GT(v->pcr.accuracyMaxNs, 500.0);
      EXPECT_GT(v->pcr.accuracyErrors, 10u);
    }
  }
}

TEST(Etr290, SyncLossAndSyncByteError) {
  SynthStream ss;
  ss.mutate = [](size_t i, char, Bytes& pkt) {
    if (i == 1000 || (i >= 2000 && i < 2003)) pkt[0] = 0x00;
  };
  Result r = run(ss.build(3.0));
  EXPECT_GE(r.count("Sync_byte_error"), 2u);
  EXPECT_EQ(r.count("TS_sync_loss"), 1u);
  EXPECT_EQ(r.snap.syncLosses, 1u);
  EXPECT_TRUE(r.snap.synced);  // re-acquired
  for (auto& e : r.events)
    if (e.code == "TS_sync_loss") {
      EXPECT_EQ(e.severity, Severity::Critical);
    }
}

TEST(Etr290, TransportError) {
  SynthStream ss;
  ss.mutate = [](size_t i, char, Bytes& pkt) {
    if (i == 1000) pkt[1] |= 0x80;
  };
  Result r = run(ss.build(1.0));
  EXPECT_EQ(r.count("Transport_error"), 1u);
  EXPECT_EQ(r.snap.teiPackets, 1u);
}

TEST(Etr290, PidErrorAndPtsError) {
  {
    SynthStream ss;
    ss.keep = [](char kind, double t) { return !((kind == 'V' || kind == 'C') && t >= 1.0); };
    Result r = run(ss.build(7.5));
    EXPECT_GE(r.count("PID_error"), 1u);
  }
  {
    SynthStream ss;
    ss.keep = [](char kind, double t) { return !(kind == 'V' && inWindow(t, 1.0, 2.0)); };
    Result r = run(ss.build(3.0));
    EXPECT_GE(r.count("PTS_error"), 1u);
    EXPECT_EQ(r.count("PID_error"), 0u);
  }
}

TEST(Etr290, UnreferencedPidAndCatError) {
  SynthStream ss;
  uint8_t cc = 0;
  ss.mutate = [&](size_t i, char kind, Bytes& pkt) {
    if (kind == 'N' && i % 50 == 0) {
      PacketSpec s;
      s.pid = 0x555;
      s.cc = cc++;
      s.data = Bytes(10, 0x22);
      pkt = makePacket(s);
    }
    if (kind == 'V') pkt[3] = uint8_t(pkt[3] | 0x80);  // scrambled, no CAT in the stream
  };
  Result r = run(ss.build(3.0));
  EXPECT_GE(r.count("Unreferenced_PID"), 1u);
  EXPECT_GE(r.count("CAT_error"), 1u);
  bool found = false;
  for (auto& e : r.events)
    if (e.code == "Unreferenced_PID" && e.pid == 0x555) found = true;
  EXPECT_TRUE(found);
  EXPECT_GT(r.snap.scrambledPackets, 0u);
}

TEST(Etr290, UserPrivatePidNotUnreferenced) {
  SynthStream ss;
  uint8_t cc = 0;
  ss.mutate = [&](size_t i, char kind, Bytes& pkt) {
    if (kind == 'N' && i % 50 == 0) {
      PacketSpec s;
      s.pid = 0x555;
      s.cc = cc++;
      s.data = Bytes(10, 0x22);
      pkt = makePacket(s);
    }
  };
  TsAnalyzer::Options o;
  o.userPrivatePids = {0x555};
  Result r = run(ss.build(3.0), o);
  EXPECT_EQ(r.count("Unreferenced_PID"), 0u);
}

TEST(Etr290, RequireDvbSiTables) {
  SynthStream ss;
  TsAnalyzer::Options o;
  o.etr290.requireDvbSiTables = true;
  Result r = run(ss.build(3.0), o);
  EXPECT_GE(r.count("SDT_actual_error"), 1u);
  EXPECT_GE(r.count("EIT_actual_error"), 1u);
  EXPECT_EQ(r.count("NIT_actual_error"), 0u);  // 10 s limit not reached
}

TEST(Etr290, DisabledChecks) {
  SynthStream ss;
  int vcount = 0;
  ss.mutate = [&](size_t, char kind, Bytes& pkt) {
    if (kind == 'V' && ++vcount == 20) pkt[3] = uint8_t((pkt[3] & 0xF0) | ((pkt[3] + 1) & 0x0F));
  };
  Bytes data = ss.build(2.0);
  TsAnalyzer::Options o;
  o.etr290.enabled[int(Etr290Check::Continuity_count_error)] = false;
  Result r = run(data, o);
  EXPECT_EQ(r.count("Continuity_count_error"), 0u);
  EXPECT_EQ(r.eventCount("Continuity_count_error"), 0u);
  EXPECT_EQ(r.snap.ccErrors, 1u);  // still counted in the model
  TsAnalyzer::Options off;
  off.enableEtr290 = false;
  Result r2 = run(data, off);
  for (auto& e : r2.snap.etr290) {
    EXPECT_FALSE(e.enabled);
    EXPECT_EQ(e.count, 0u);
  }
}

TEST(Etr290, ThresholdsJsonRoundTrip) {
  Etr290Thresholds t;
  t.patMaxIntervalMs = 250;
  t.pcrAccuracyNs = 800;
  t.enabled[int(Etr290Check::PTS_error)] = false;
  Etr290Thresholds u = Etr290Thresholds::fromJson(t.toJson());
  EXPECT_DOUBLE_EQ(u.patMaxIntervalMs, 250);
  EXPECT_DOUBLE_EQ(u.pcrAccuracyNs, 800);
  EXPECT_FALSE(u.enabled[int(Etr290Check::PTS_error)]);
  EXPECT_TRUE(u.enabled[int(Etr290Check::PAT_error)]);
}

TEST(Etr290, CheckMetadata) {
  EXPECT_STREQ(etr290CheckCode(Etr290Check::PAT_error_2), "PAT_error_2");
  EXPECT_EQ(etr290CheckPriority(Etr290Check::TS_sync_loss), 1);
  EXPECT_EQ(etr290CheckPriority(Etr290Check::PCR_accuracy_error), 2);
  EXPECT_EQ(etr290CheckPriority(Etr290Check::SDT_actual_error), 3);
  EXPECT_FALSE(etr290CheckImplemented(Etr290Check::Empty_buffer_error));
  EXPECT_STREQ(etr290CategoryForPriority(2), "ETR290.P2");
}

TEST(Etr290, StandaloneCheckerHooks) {
  Etr290Checker c;
  EventRecorder rec;
  c.setEventSink(&rec);
  c.setSource("unit");
  c.setStartTime(0);
  c.tick(0);
  c.tick(600 * 1000000LL);  // 600 ms without PAT
  EXPECT_EQ(c.count(Etr290Check::PAT_error), 1u);
  EXPECT_TRUE(c.status(Etr290Check::PAT_error).active);
  c.tick(900 * 1000000LL);  // still active: reported once
  EXPECT_EQ(c.count(Etr290Check::PAT_error), 1u);
  c.onCcError(1000000000LL, 0x100, 3, 5, 1880);
  EXPECT_EQ(c.count(Etr290Check::Continuity_count_error), 1u);
  auto ev = rec.events();
  ASSERT_FALSE(ev.empty());
  EXPECT_EQ(ev.back().source, "unit");
  EXPECT_EQ(ev.back().byteOffset, 1880);
}

TEST(Etr290, OccurrenceList) {
  SynthStream ss;
  int n = 0;
  ss.mutate = [&](size_t, char kind, Bytes& pkt) {
    if (kind == 'C') setPcr(pkt, getPcr(pkt) + ((n++ & 1) ? 30 : -30));
  };
  ss.keep = [](char kind, double t) { return !(kind == 'A' && inWindow(t, 1.0, 1.8)); };
  Bytes data = ss.build(3.0);
  TsAnalyzer a;
  a.feed(data.data(), data.size(), 0);
  auto occ = a.etr290Occurrences();
  ASSERT_EQ(occ.size(), a.etr290OccurrenceCount());
  size_t pcrAcc = 0, pat = 0;
  for (auto& o : occ) {
    EXPECT_GE(o.byteOffset, 0);
    EXPECT_EQ(o.byteOffset, o.packetIndex * 188);
    if (o.check == Etr290Check::PCR_accuracy_error) {
      ++pcrAcc;
      EXPECT_EQ(o.priority, 2);
      EXPECT_EQ(o.pid, 0x101);
      EXPECT_TRUE(o.hasValue);
      EXPECT_EQ(o.unit, "ns");
      EXPECT_GT(std::fabs(o.value), 500.0);
      EXPECT_NE(o.message.find("PCR accuracy error. Accuracy more than 500 ns (value = "), std::string::npos);
    }
    if (o.check == Etr290Check::PAT_error) {
      ++pat;
      EXPECT_TRUE(o.hasValue);
      EXPECT_GT(o.value, 500.0);
      EXPECT_EQ(std::string(o.code()), "PAT_error");
    }
  }
  EXPECT_GT(pcrAcc, 10u);
  EXPECT_EQ(pat, 1u);
  auto page = a.etr290Occurrences(2, 3);
  ASSERT_EQ(page.size(), 3u);
  EXPECT_EQ(page[0].byteOffset, occ[2].byteOffset);
  EXPECT_NE(occ[0].toJson().dump().find("byte_offset"), std::string::npos);
  TsSnapshot s = a.snapshot();
  Etr290PriorityTotals tot = etr290PriorityTotals(s.etr290);
  EXPECT_GE(tot.count[0], 2u);  // PAT_error + PAT_error_2
  EXPECT_EQ(tot.count[1], s.etr290[int(Etr290Check::PCR_accuracy_error)].count + s.etr290[int(Etr290Check::PCR_error)].count +
                              s.etr290[int(Etr290Check::PCR_repetition_error)].count);
  // runtime disable
  const size_t before = a.etr290OccurrenceCount();
  a.setEtr290CheckEnabled(Etr290Check::PCR_accuracy_error, false);
  a.feed(data.data(), data.size(), 0);
  for (size_t i = before; i < a.etr290OccurrenceCount(); ++i) {
    EXPECT_NE(a.etr290Occurrences(i, 1)[0].check, Etr290Check::PCR_accuracy_error);
  }
  EXPECT_FALSE(a.snapshot().etr290[int(Etr290Check::PCR_accuracy_error)].enabled);
}
