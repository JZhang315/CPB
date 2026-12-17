# MediaAnalyzeTool (MATS) — project conventions

Professional media analysis suite: DVB/MPEG-TS analysis (ETR 290, PSI/SI/PSIP, SCTE-35, T2-MI),
codec analysis (MPEG-2/AVC/HEVC/VVC/AV1), video quality metrics, YUV viewer, mosaic/monitoring,
live-stream QoS/QoE, automated QC. Qt Widgets GUI (primary target Win32/MSVC, also builds on Linux)
plus CLI tools.

## Layout
- `libs/mats_core`      shared utilities (BitReader, Crc32, Json, Xml, Log, Event/EventBus, Frame types, Stats, Time, Queue, StringUtil, Bytes, Status, Platform)
- `libs/mats_ts`        MPEG-TS/PS parsing, PSI/SI/PSIP/SCTE-35 tables+descriptors, PES, PCR/PTS/DTS timing, ETR 290 checker, bitrate, T2-MI
- `libs/mats_codec`     elementary-stream parsers (H.264, HEVC, VVC, AV1 OBU, MPEG-2 video, AAC/AC-3/MPEG audio), GOP analysis, encoder parameters
- `libs/mats_media`     FFmpeg wrapper: demux/decode to `mats::VideoFrame`/`mats::AudioFrame`, push-mode (custom AVIO) input, scaling
- `libs/mats_quality`   full-reference metrics: PSNR, SSIM, MS-SSIM, MSE, MSAD, VQM (DCT-based), NQI/UQI, VMAF (optional libvmaf)
- `libs/mats_yuv`       raw YUV file reader/writer, format descriptions, frame diff
- `libs/mats_qc`        black/freeze/silence detection, EBU R128 / BS.1770-4 loudness, A/V error detectors, JSON QC profiles + QC engine
- `libs/mats_monitor`   alarm manager, SNMP v2c trap sender (no net-snmp dependency), monitoring engine, status export
- `libs/mats_net`       inputs: file, UDP/RTP(multicast), SRT (libsrt), HTTP/HLS native, DASH/RTMP via libavformat, DVB (Linux DVB API; Windows stub), QoS (RFC 3550 jitter/loss, RFC 4445 MDI)
- `libs/mats_container` native ISOBMFF (MP4/MOV), EBML (MKV/WebM), RIFF (AVI) structure parsers + validity checks
- `libs/mats_st2110`   SMPTE ST 2110 (-10/-20/-21/-22/-30/-40), ST 2022-6/-7, PTPv2, SDP, pcap/pcapng input, flow discovery, test-pattern generator
- `apps/gui`            Qt Widgets application `MediaAnalyzeTool`
- `apps/cli`            `mats-analyze`, `mats-streameye`, `mats-vqe`, `mats-qc`, `mats-monitor`
- `tests`               GoogleTest unit tests (`ctest`)
- `tools`               scripts (test stream generation)
- `profiles`            QC delivery profiles (JSON)
- `docs`                architecture, user guide, ETR 290 mapping, MIB

## Rules
- C++17, no exceptions across library API boundaries: return `mats::Status` or bool + out-params. Exceptions may be used internally but must be caught.
- Libraries under `libs/` MUST NOT depend on Qt. Only `apps/gui` uses Qt.
- Namespace: `mats` for core, `mats::ts`, `mats::codec`, `mats::media`, `mats::quality`, `mats::yuv`, `mats::qc`, `mats::monitor`, `mats::net`, `mats::container`, `mats::st2110`.
- Public headers live in `libs/<lib>/include/mats/<area>/*.h`, sources in `libs/<lib>/src/`. Each lib is a STATIC library target named like the directory (`mats_core`, `mats_ts`...). Link with `target_link_libraries(x PUBLIC mats_core)`.
- Naming: `PascalCase` types, `camelCase` functions/methods, `camelCase` members without prefix, `kConstant`, enums `enum class`.
- Portability: code must compile with MSVC 2022 (`/W4`), GCC 13, Clang. Use `<filesystem>`, `<chrono>`, `<thread>`. Sockets go through `mats/core/Platform.h` (`MATS_PLATFORM_WINDOWS` / winsock2). No POSIX-only calls outside `#ifdef` blocks. Avoid VLAs, `__attribute__`, designated initializers with mixed order.
- Every event/alarm that the GUI/monitor shows goes through `mats::Event` → `mats::EventSink` (see `mats/core/Event.h`).
- Decoded pictures/audio are exchanged as `mats::VideoFrame` / `mats::AudioFrame` (see `mats/core/Frame.h`).
- Report/structured outputs use `mats::Json` (see `mats/core/Json.h`); tabular exports use `mats::CsvWriter`.
- Be honest in docs: anything not fully implemented is marked "partial" or "roadmap" in `docs/FEATURES.md`.

## Build (Linux dev)
```
cmake --preset linux-release && cmake --build --preset linux-release -j && ctest --preset linux-release
```
GUI smoke test under Xvfb: `xvfb-run -a build/linux-release/apps/gui/MediaAnalyzeTool --selftest`

## Build (Windows)
MSVC 2022 + vcpkg (manifest `vcpkg.json`): `cmake --preset windows-msvc-vcpkg && cmake --build --preset windows-msvc-vcpkg --config Release`.
`windeployqt` runs at install time.

## Test data
`tools/gen_testdata.sh` generates streams with ffmpeg into `testdata/` (gitignored). Tests skip gracefully when assets are missing.
