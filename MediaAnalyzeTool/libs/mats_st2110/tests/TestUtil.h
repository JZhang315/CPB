// Shared helpers for the mats_st2110 tests.
#pragma once
#include <cstdio>
#include <filesystem>
#include <string>

#include "mats/st2110/Analyzer.h"
#include "mats/st2110/Generator.h"
#include "mats/st2110/PcapIo.h"

namespace st2110test {

inline std::string tempPath(const std::string& name) {
  std::filesystem::path p = std::filesystem::temp_directory_path() / ("mats_st2110_" + name);
  return p.string();
}

// Fixed TAI start (2024-01-01T00:00:37 TAI) so tests are deterministic.
constexpr int64_t kStartTai = 1704067237LL * 1000000000LL;

inline mats::st2110::StreamGenSpec smallSpec(int frames = 10) {
  mats::st2110::StreamGenSpec s;
  s.video.width = 320;
  s.video.height = 180;
  s.video.rateNum = 30;
  s.video.rateDen = 1;
  s.video.depth = 10;
  s.video.sampling = mats::st2110::Sampling::YCbCr422;
  s.video.senderType = mats::st2110::SenderType::NL;
  s.video.startTaiNs = kStartTai;
  s.frames = frames;
  return s;
}

// Generates a pcap, analyses it (optionally with the generated SDP) and returns the analyser.
inline void runPcap(const mats::st2110::StreamGenSpec& spec, mats::st2110::St2110Analyzer* a, bool useSdp,
                    const std::string& name, mats::st2110::GenerateResult* res = nullptr) {
  using namespace mats::st2110;
  std::string path = tempPath(name + ".pcap");
  GenerateResult r;
  mats::Status st = generatePcap(path, spec, &r);
  if (!st.ok()) {
    std::fprintf(stderr, "generatePcap failed: %s\n", st.message().c_str());
    return;
  }
  if (useSdp) a->addSdp(r.sdp);
  PcapReader reader;
  if (!reader.open(path).ok()) return;
  PacketView v;
  while (reader.next(&v)) a->onPacket(v);
  a->finish();
  reader.close();
  std::remove(path.c_str());
  if (res) *res = r;
}

inline int findFlow(const mats::st2110::St2110Analyzer& a, mats::st2110::FlowProtocol p, int nth = 0) {
  for (const auto& f : a.flows())
    if (f.protocol == p && nth-- == 0) return f.id;
  return -1;
}

}  // namespace st2110test
