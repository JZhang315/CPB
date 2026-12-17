# Architecture

MATS is organised as Qt-free analysis libraries plus thin presentation layers (Qt GUI, CLI).

```
 apps/gui (Qt Widgets)        apps/cli (console tools)
        │                             │
        └──────────────┬──────────────┘
                       │  libs/mats_pipeline (glue: source → TS analyzer → decoders → QC/monitor)
   ┌───────────┬───────┴────────┬────────────┬──────────────┬─────────────┬──────────────┐
 mats_net   mats_ts        mats_codec    mats_media     mats_quality   mats_qc       mats_monitor
 inputs/QoS TS/PSI/SI/     ES syntax     FFmpeg demux/  PSNR/SSIM/     detectors,    alarms, SNMP,
            ETR290/SCTE35/ (AVC/HEVC/    decode, scale  VMAF/VQM/NQI   R128 loudness HTTP status
            T2-MI/PS       VVC/AV1/MPEG2)                               QC profiles
   └───────────┴────────────────┴────────────┴──────────────┴─────────────┴──────────────┘
                                   mats_container (MP4/MKV/AVI/WAV structure)   mats_yuv (raw video I/O, colour conversion)
                                                      mats_core
                      BitReader · CRC32 · Json · Xml · Log · Event/EventBus · VideoFrame/AudioFrame · FrameSource · Stats · Time · Queue
```

## Key abstractions (mats_core)

* **`mats::Event`** — every detection (ETR 290 error, PSI change, SCTE-35 cue, QoS problem, black frame, loudness violation,
  alarm) is an Event with `category`, `code`, `severity`, optional `pid`/`serviceId`, stream time and a JSON `details` object.
  Producers write to an `EventSink`; the GUI/monitor subscribe through `EventBus`. This single stream feeds the Events dock,
  the alarm rules, the SNMP sender and the reports.
* **`mats::VideoFrame` / `mats::AudioFrame`** — decoded pictures (planar/semi-planar, 8–16 bit) and interleaved float PCM.
  Frames carry timing, picture type, size, colour description and optional per-block analysis (QP, motion vectors).
* **`mats::FrameSource`** — pull interface for decoded media implemented by `mats_media::MediaReader` (FFmpeg) and
  `mats_yuv::YuvFrameSource`; consumed by QC, quality comparison and the viewers.
* **`mats::Json`** — ordered JSON used for decoded table/descriptor/header trees, reports, profiles and configuration.

## Data flow for live monitoring

```
InputSource (udp/rtp/srt/hls/dash/dvb) ─► DataChunk bytes ─┬─► ts::TsAnalyzer ─► PSI/SI model, ETR 290, timing, SCTE-35 → Events
                                                            ├─► media::PushSource → Demuxer/Decoders → frames → qc detectors / mosaic tiles
                                                            └─► net QoS (RTP stats, MDI) → Events
Events ─► monitor::MonitorEngine (rules → AlarmManager → SNMP traps, status JSON, HTTP dashboard, CSV log)
```

## Threading

* Each input runs its own reader thread (`net::NetworkMonitor`). Analysis runs on the reader thread (TS analyzer is designed
  for > 400 Mbit/s single core); decoding runs on decoder threads; results are published as snapshots or Events.
* The GUI never touches analyser objects directly from the UI thread except through thread-safe `snapshot()` calls
  and the `QtEventBridge` queued event delivery.

## Portability

* Libraries use only the C++17 standard library plus explicitly optional third-party libraries (FFmpeg, libsrt, libvmaf, OpenSSL).
* Sockets go through `mats/core/Platform.h` (Winsock2 on Windows, BSD sockets elsewhere).
* The GUI is written against Qt 5.15 and Qt 6 (no deprecated APIs).

## Directory layout

See `CLAUDE.md` for the full list of libraries and coding conventions.
