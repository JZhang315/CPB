#pragma once
// Hypothetical reference decoder buffer (CPB / VBV) simulation for a "Buffer" panel: leaky bucket fullness
// before and after the removal of every access unit, overflow / underflow events.
//
// Timing sources, in order of preference:
//   1. H.264 / HEVC HRD: hrd_parameters() bit rate / CPB size / cbr_flag, buffering_period SEI
//      (initial_cpb_removal_delay) and pic_timing SEI (cpb_removal_delay / au_cpb_removal_delay_minus1):
//      arrival / removal times per ITU-T H.264 C.1 / H.265 C.2 (no sub-picture / DU mode).
//   2. MPEG-1/2 VBV: vbv_buffer_size, bit_rate, vbv_delay of the first picture, constant picture rate removal;
//      vbv_delay = 0xFFFF (VBR) uses the "fill until full" arrival model of ISO/IEC 13818-2 Annex C.
//   3. Otherwise (or when forced): user supplied / estimated bit rate and buffer size, constant frame rate
//      removal, constant rate arrival.
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Frame.h"
#include "mats/core/Json.h"

namespace mats {
namespace codec {

enum class CpbTimingSource { Hrd = 0, Vbv, Estimated };
const char* cpbTimingSourceName(CpbTimingSource s);  // "HRD", "VBV", "estimated"

enum class CpbArrival {
  Cbr = 0,        // bits arrive continuously at bitRate (H.264/HEVC cbr_flag = 1, MPEG-2 constant vbv_delay)
  HrdVbr,         // H.264/HEVC VBR: arrival of an AU starts no earlier than t_r - initial_cpb_removal_delay
  FillUntilFull,  // MPEG-2 VBR (vbv_delay = 0xFFFF): bits enter at bitRate while the buffer is not full
};

// Per access unit input (decode order). Built by VideoEsAnalyzer, or by hand for synthetic tests.
struct CpbPictureInput {
  int64_t decodeIndex = 0;
  int64_t bits = 0;
  mats::PictureType type = mats::PictureType::Unknown;
  bool shown = true;                       // advances the constant frame rate removal clock
  // HRD SEI (H.264/HEVC)
  bool hasBufferingPeriod = false;
  uint32_t initialCpbRemovalDelay = 0;     // 90 kHz units
  uint32_t initialCpbRemovalDelayOffset = 0;
  bool hasCpbRemovalDelay = false;
  uint32_t cpbRemovalDelay = 0;            // clock ticks relative to the previous buffering period AU (HEVC: minus1 + 1)
  // MPEG-2
  int vbvDelay = -1;                       // 90 kHz units, -1 absent, 0xFFFF = VBR
};

struct CpbConfig {
  CpbTimingSource source = CpbTimingSource::Estimated;
  CpbArrival arrival = CpbArrival::Cbr;
  double bitRateBps = 0.0;                 // 0 = estimate (average bitrate of the stream)
  double bufferSizeBits = 0.0;             // 0 = estimate
  double initialDelaySec = -1.0;           // removal time of the first AU; <0 = from SEI / vbv_delay / 90% of buffer
  double frameRate = 0.0;                  // removal rate when no pic_timing is available (0 = 25)
  double clockTickSec = 0.0;               // HRD tc = num_units_in_tick / time_scale
  bool useSeiTiming = true;                // use buffering_period / pic_timing SEI when present
  std::string description;                 // e.g. "NAL HRD, CBR, 1000 kbit/s, CPB 1500 kbit"
  Json toJson() const;
};

struct CpbSample {
  int64_t decodeIndex = 0;
  mats::PictureType type = mats::PictureType::Unknown;
  int64_t bits = 0;
  double arrivalStartSec = 0.0;            // initial arrival time (first bit)
  double arrivalEndSec = 0.0;              // final arrival time (last bit)
  double removalSec = 0.0;                 // nominal CPB removal time
  double fullnessBeforeBits = 0.0;         // just before the removal of the AU
  double fullnessAfterBits = 0.0;          // just after the removal (may be negative after an underflow)
  bool underflow = false;                  // the AU had not completely arrived at its removal time
  bool overflow = false;                   // the buffer exceeded its size before this removal
};

struct CpbSimulation {
  CpbConfig config;                        // effective configuration (estimated values filled in)
  std::vector<CpbSample> samples;
  int64_t underflowCount = 0;
  int64_t overflowCount = 0;
  double minFullnessBits = 0.0;
  double maxFullnessBits = 0.0;
  std::vector<mats::Event> events;         // cpb_underflow / cpb_overflow
  Json toJson(bool includeSamples = true) const;
};

// Runs the leaky bucket model. Events are also forwarded to `sink` when not null.
CpbSimulation simulateCpb(const std::vector<CpbPictureInput>& pictures, const CpbConfig& config,
                          mats::EventSink* sink = nullptr, const std::string& source = std::string());

}  // namespace codec
}  // namespace mats
