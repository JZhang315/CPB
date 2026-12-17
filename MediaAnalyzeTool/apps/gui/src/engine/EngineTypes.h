// Plain value types exchanged between the analysis engine (ChannelProcessor worker threads) and the GUI modules
// (Mosaic, DVB Monitor, Live Monitor). All of them are registered metatypes so they travel through queued signals.
#pragma once
#include <QImage>
#include <QMetaType>
#include <QString>
#include <QVector>

#include "mats/core/Json.h"

namespace mats::gui::engine {

// How much of a service's video is decoded. Ordered by cost: the effective mode of a service is the maximum over all
// modules ("owners") that use the input.
enum class DecodeMode {
  Off = 0,    // nothing decoded (PSI/SI, ETR 290 and QoS only)
  KeyFrames,  // key/intra pictures only (skip_frame=nonkey): thumbnails ~0.5-2 fps, black detection, GOP-level freeze
  Reduced,    // B pictures skipped (skip_frame=bidir) + no loop filter: ~8-12 fps for tiles and freeze detection
  Full        // every picture (soloed tile)
};
QString decodeModeName(DecodeMode m);

// Alarm codes emitted by ChannelProcessor::alarmChanged (serviceId -1 = whole input).
namespace alarm {
inline const char* const kBlack = "black";
inline const char* const kFreeze = "freeze";
inline const char* const kSilence = "silence";
inline const char* const kAspect = "aspect_error";
inline const char* const kNoSignal = "no_signal";
inline const char* const kServiceMissing = "service_missing";
inline const char* const kPidLoss = "pid_loss";
inline const char* const kCcErrors = "cc_errors";
inline const char* const kScrambled = "scrambled";
}  // namespace alarm

struct ComponentDesc {
  int pid = -1;
  QString kind;      // "video", "audio", "subtitle", "teletext", "AIT", "SCTE-35", "data", ...
  QString codec;     // mats_ts codec id ("h264", "mpeg2video", "aac", "mp2", "ac3", ...)
  QString language;
  QString description;
};

// One service (program) of an input, derived from PAT/PMT/SDT/EIT.
struct ServiceDesc {
  int serviceId = -1;
  QString name;
  QString provider;
  bool radio = false;
  int pmtPid = -1;
  int pcrPid = -1;
  int videoPid = -1;
  QString videoCodec;
  QVector<int> audioPids;
  QVector<ComponentDesc> components;
  bool subtitles = false, teletext = false, ait = false, scrambled = false, eitPresentFollowing = false;
  bool operator==(const ServiceDesc& o) const;
  bool operator!=(const ServiceDesc& o) const { return !(*this == o); }
};

// Per-service runtime status (1 Hz).
struct ServiceStatus {
  int serviceId = -1;
  bool present = false;      // in PAT/PMT right now
  int width = 0, height = 0; // decoded picture size (0 when not decoded yet)
  QString aspect;            // "16:9", "4:3"... (from the decoded frame and its SAR)
  QString codec;             // display name ("H.264")
  double fps = 0;            // decoded pictures per second (depends on the decode mode)
  double bitrateBps = 0;     // service bitrate (all components)
  double videoBitrateBps = 0;
  QString nowText, nextText; // "16:30-17:15 Title" (EIT present/following)
  DecodeMode mode = DecodeMode::Off;
  qint64 decodeErrors = 0;
};

struct EtrCheck {
  QString code;              // "PAT_error", "Continuity_count_error", ...
  int priority = 1;
  bool active = false;       // currently in error
  bool implemented = true;
  bool enabled = true;
  qint64 count = 0;
  QString lastMessage;
};

struct QosInfo {
  double timeSec = 0;        // seconds since the processor started
  QString state;             // "receiving", "no data", "connecting", "error: ...", "ended"
  double bitrateBps = 0;
  double jitterMs = 0;       // RTP RFC 3550 jitter, else UDP IAT jitter
  double lossPercent = 0;    // RTP loss over the interval, else TS CC-error based estimate
  qint64 packets = 0, lost = 0;  // over the interval
  double mdiDfMs = 0, mdiMlr = 0;
  double iatMeanMs = 0, iatMaxMs = 0;
  qint64 ccErrorsTotal = 0;
  bool hasQos = false;       // network input with QoS statistics
  mats::Json protocol;       // InputSource description + stats + QoS (RTP / MDI / IAT / SRT)
};

struct VqInfo {
  int serviceId = -1;
  double blocking = 0, blurring = 0, ringing = 0;  // %
  double bitrateBps = 0;
};

struct LoudnessInfo {
  int serviceId = -1;
  int pid = -1;
  QString label;             // "AAC eng"
  QString language;
  double momentary = -70, shortTerm = -70, integrated = -70, range = 0, truePeak = -70;
};

// Detection thresholds for one service (or the default for all services of a processor).
struct DetectionConfig {
  bool blackEnabled = true;
  double blackSec = 2.0;
  double blackLuma = 0.10;       // fraction of full scale
  bool freezeEnabled = true;
  double freezeSec = 2.0;
  double freezeDiff = 0.005;     // normalised mean absolute luma difference
  bool silenceEnabled = true;
  double silenceSec = 3.0;
  double silenceDbfs = -60.0;
  bool aspectEnabled = true;
  double aspectSec = 5.0;
  bool serviceLossEnabled = true;
  double serviceLossSec = 1.0;
  bool pidLossEnabled = true;
  double pidLossSec = 1.0;
  bool operator==(const DetectionConfig& o) const;
  bool operator!=(const DetectionConfig& o) const { return !(*this == o); }
};

void registerMetaTypes();

}  // namespace mats::gui::engine

Q_DECLARE_METATYPE(mats::gui::engine::ServiceDesc)
Q_DECLARE_METATYPE(mats::gui::engine::ServiceStatus)
Q_DECLARE_METATYPE(mats::gui::engine::EtrCheck)
Q_DECLARE_METATYPE(mats::gui::engine::QosInfo)
Q_DECLARE_METATYPE(mats::gui::engine::VqInfo)
Q_DECLARE_METATYPE(mats::gui::engine::LoudnessInfo)
