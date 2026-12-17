// ST 2110 test-pattern generator: ST 2110-20 video (colour bars, moving diagonal, burnt-in counter/timecode, noise),
// ST 2110-30 audio (sine tone), ST 2110-40 ANC (ST 12-2 timecode + AFD), matching SDP, pcap output with ideal
// timestamps and optional impairments, and a real-time streamer (callback and/or UDP) used as a live demo source.
#pragma once
#include <atomic>
#include <mutex>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Status.h"
#include "mats/st2110/Packet.h"
#include "mats/st2110/Rfc4175.h"
#include "mats/st2110/Sdp.h"
#include "mats/st2110/Types.h"

namespace mats {
namespace st2110 {

struct GeneratedPacket {
  int64_t timestampNs = 0;      // TAI
  Endpoint src;
  Endpoint dst;
  std::vector<uint8_t> data;    // UDP payload (RTP packet)
  int stream = 0;               // 0 video, 1 audio, 2 ANC, 3 video leg B
  int64_t frameIndex = -1;
  int indexInFrame = -1;
  bool marker = false;
};

struct VideoGenConfig {
  int width = 1920;
  int height = 1080;
  int rateNum = 30;
  int rateDen = 1;
  Sampling sampling = Sampling::YCbCr422;   // YCbCr-4:2:2 / 4:4:4 (8/10/12 bit) or RGB 8-bit
  int depth = 10;
  Packing packing = Packing::GPM;
  SenderType senderType = SenderType::NL;   // N = gapped, NL/W = linear pacing
  int maxPayloadBytes = 1200;               // sample data bytes per packet (rounded down to whole pgroups)
  bool allowMultiSrd = false;               // GPM: let packets continue on the next line (2-3 SRDs per packet)
  Endpoint src{0xAC140A64u, 16400};         // 172.20.10.100:16400
  Endpoint dst{0xEFFF4821u, 16400};         // 239.255.72.33:16400
  uint32_t ssrc = 0x4D415453u;              // "MATS"
  uint8_t payloadType = 96;
  uint32_t initialExtSeq = 0;               // 32-bit extended sequence number of the first packet
  int64_t startTaiNs = 0;                   // 0 = now (TAI); rounded up to the next frame boundary
  double troNs = -1;                        // first packet offset; < 0 = TRO_DEFAULT of ST 2110-21
  int noiseAmplitude = 4;                   // +- code values (10-bit scale) in the noise strip
  std::string label = "MATS test pattern";
};

class VideoGenerator {
 public:
  explicit VideoGenerator(const VideoGenConfig& cfg);
  const VideoGenConfig& config() const { return cfg_; }
  VideoFormat format() const;
  int packetsPerFrame() const { return int(layout_.size()); }
  // TAI epoch of frame `index` (0 = first generated frame) and its RTP timestamp.
  int64_t frameEpochNs(int64_t index) const;
  uint32_t rtpTimestamp(int64_t index) const;
  // Renders the test pattern for content index n (frame counter / timecode = n).
  VideoFrame renderFrame(int64_t n) const;
  // Packetises a frame (from renderFrame) as frame `index` with ideal ST 2110-21 timestamps; consumes sequence
  // numbers.
  std::vector<GeneratedPacket> packetize(const VideoFrame& frame, int64_t index);
  // SDP media section (m=video ... a=fmtp sampling=... TP=...).
  SdpMedia sdpMedia() const;
  double troNs() const;
  double trsNs() const;

 private:
  struct Chunk {
    int count = 0;
    SrdHeader srd[3];
  };
  void buildLayout();
  VideoGenConfig cfg_;
  PgroupInfo pg_;
  std::vector<Chunk> layout_;
  int64_t baseIndex_ = 0;
  uint32_t nextExtSeq_ = 0;
};

struct AudioGenConfig {
  int sampleRate = 48000;
  int channels = 2;
  int bitDepth = 24;              // 16 (L16) or 24 (L24)
  int ptimeUs = 1000;             // 1000 (1 ms) or 125
  double toneHz = 1000.0;
  double levelDbfs = -20.0;       // sine peak level
  Endpoint src{0xAC140A64u, 16402};
  Endpoint dst{0xEFFF4822u, 16402};
  uint32_t ssrc = 0x4D415441u;
  uint8_t payloadType = 97;
  uint16_t initialSeq = 0;
  int64_t startTaiNs = 0;         // 0 = now (TAI)
  std::string label = "MATS 1 kHz tone";
};

class AudioGenerator {
 public:
  explicit AudioGenerator(const AudioGenConfig& cfg);
  const AudioGenConfig& config() const { return cfg_; }
  int samplesPerPacket() const { return spp_; }
  AudioFormat format() const;
  // Next packet in sequence (ideal timestamps: start + n * ptime).
  GeneratedPacket next();
  int64_t nextTimestampNs() const;
  SdpMedia sdpMedia() const;

 private:
  AudioGenConfig cfg_;
  int spp_ = 48;
  int64_t sampleIndex_ = 0;
  int64_t startTicks_ = 0;
  int64_t startNs_ = 0;
  uint16_t seq_ = 0;
};

struct AncGenConfig {
  int rateNum = 30;
  int rateDen = 1;
  Endpoint src{0xAC140A64u, 16404};
  Endpoint dst{0xEFFF4823u, 16404};
  uint32_t ssrc = 0x4D41544Eu;
  uint8_t payloadType = 100;
  int64_t startTaiNs = 0;         // 0 = now (TAI)
  bool includeAfd = true;
  int afdCode = 8;                // AFD 1000 = full frame
  double offsetNs = 500000;       // ANC packet sent this long after the frame epoch
  std::string label = "MATS ANC timecode";
};

class AncGenerator {
 public:
  explicit AncGenerator(const AncGenConfig& cfg);
  const AncGenConfig& config() const { return cfg_; }
  // One RTP packet per frame (marker set) carrying ST 12-2 ATC (and AFD).
  GeneratedPacket packetForFrame(int64_t index);
  int64_t frameEpochNs(int64_t index) const;
  SdpMedia sdpMedia() const;

 private:
  AncGenConfig cfg_;
  int64_t baseIndex_ = 0;
  uint32_t extSeq_ = 0;
};

struct Impairments {
  std::vector<int64_t> dropPackets;        // global video packet indices (0-based, before impairments)
  std::vector<int64_t> duplicatePackets;   // sent twice (copy 100 ns after the original)
  std::vector<int64_t> reorderPackets;     // packet i is sent after packet i + 1
  std::vector<int64_t> burstFrames;        // whole frame sent back-to-back (1 us spacing) -> violates VRX/CINST
  double jitterNs = 0;                     // uniform +- jitter on every video packet (order preserved)
  std::vector<std::pair<int64_t, int>> freezes;  // (first frame, count): content repeats the previous frame
  std::vector<int64_t> dropPacketsLegB;    // ST 2022-7 leg B drops
  uint32_t seed = 1;
};

struct StreamGenSpec {
  VideoGenConfig video;
  int frames = 10;                // < 0 = endless (streamer only)
  bool includeVideo = true;
  bool includeAudio = false;
  AudioGenConfig audio;
  bool includeAnc = false;
  AncGenConfig anc;
  bool seamlessLegB = false;      // also emit an ST 2022-7 copy of the video on legB
  Endpoint legBDst{0xEFFF4921u, 16400};
  Endpoint legBSrc{0xAC150A64u, 16400};
  int64_t legBDelayNs = 0;        // path differential delay of leg B
  Impairments impairments;
};

struct GenerateResult {
  uint64_t videoPackets = 0;
  uint64_t audioPackets = 0;
  uint64_t ancPackets = 0;
  uint64_t legBPackets = 0;
  uint64_t totalPackets = 0;
  int packetsPerFrame = 0;
  std::string sdp;
};

// SDP describing the generated streams (DUP group when seamlessLegB is set).
SdpSession generateSdp(const StreamGenSpec& spec);
// Generates all packets in timestamp order. Video, audio and ANC share one TAI time base.
Status generatePackets(const StreamGenSpec& spec, const std::function<void(const GeneratedPacket&)>& sink,
                       GenerateResult* result = nullptr);
// Writes a nanosecond pcap (and optionally the SDP next to it).
Status generatePcap(const std::string& pcapPath, const StreamGenSpec& spec, GenerateResult* result = nullptr,
                    const std::string& sdpPath = "");

// Real-time streamer: paces generated packets against the wall clock and hands them to a callback (as PacketView with
// synthetic TAI timestamps) and/or sends them via UDP.
struct StreamerConfig {
  StreamGenSpec spec;             // spec.frames < 0 = run until stop()
  bool sendUdp = false;
  std::string interfaceIp;
  int ttl = 1;
  bool realtime = true;           // false: as fast as possible
  std::function<void(const PacketView&)> callback;
};

class GeneratorStreamer {
 public:
  GeneratorStreamer() = default;
  ~GeneratorStreamer();
  GeneratorStreamer(const GeneratorStreamer&) = delete;
  GeneratorStreamer& operator=(const GeneratorStreamer&) = delete;
  Status start(const StreamerConfig& cfg);
  void stop();
  bool running() const { return running_; }
  uint64_t packetsSent() const { return sent_; }
  Status status() const;
  std::string sdp() const { return sdp_; }

 private:
  void run();
  StreamerConfig cfg_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  std::atomic<bool> running_{false};
  std::atomic<uint64_t> sent_{0};
  void setStatus(const Status& s);
  mutable std::mutex statusMutex_;
  Status status_;
  std::string sdp_;
};

}  // namespace st2110
}  // namespace mats
