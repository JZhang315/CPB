# MediaAnalyzeTool (MATS)

Professional media analysis and monitoring suite for broadcast and streaming engineers.
Qt GUI (Windows primary target, Linux supported) plus command-line tools.

| Module | What it does |
|---|---|
| **Stream Analyzer** | MPEG-TS / MPEG-PS / elementary stream analysis, PSI/SI/PSIP tables (PAT, PMT, SDT, NIT, EIT, …), PID & bitrate analysis, PCR/PTS/DTS timing, ETSI TR 101 290 compliance, SCTE-35, DVB-T2 (T2-MI), MP4/MOV/MKV/WebM/AVI container inspection |
| **StreamEye** | H.264, HEVC, AV1, VVC, MPEG-2 bitstream analysis: frame/GOP structure, headers (SPS/PPS/VPS/OBU/sequence headers), encoder parameters, QP / motion-vector / block overlays, quality metrics, CSV export |
| **Video Quality Estimator** | Full-reference comparison of original vs. compressed: PSNR, SSIM, MS-SSIM, VMAF, MSE, MSAD, VQM, NQI, frame-by-frame plots and CSV |
| **YUV Viewer** | Raw YUV/Y4M playback, component inspection, pixel values, A/B comparison with difference view |
| **DVB Mosaic** | Multi-channel monitoring wall with video thumbnails, audio meters, subtitle presence, black/freeze/silence, service & PID loss alarms (DVB, IPTV, OTT, SRT; SDI via SDK stub) |
| **DVB Monitor** | 24/7 ETR 290 monitoring, SI/PSI change tracking, SCTE-35 log, loudness (EBU R128), alarms, SNMP traps, HTTP status |
| **Live Monitor** | UDP/RTP, HLS/DASH, SRT, RTMP, T2-MI over IP and DVB inputs with QoS (RTP loss/jitter, RFC 4445 MDI) and QoE monitoring |
| **Automated QC** | File validation against delivery profiles: codecs/resolution/frame rate, loudness & true peak, black/freeze/silence, A/V sync, decode errors; HTML/JSON/CSV reports |

See `docs/FEATURES.md` for the honest implementation status of every feature, `docs/ARCHITECTURE.md` for the design and
`docs/WINDOWS_BUILD.md` for building the Win32 application.

## Building (Linux)

```
cmake --preset linux-release
cmake --build --preset linux-release -j
ctest --preset linux-release
```

Dependencies: CMake ≥ 3.21, a C++17 compiler, Qt 5.15 or Qt 6 (Widgets, Network, Concurrent), FFmpeg ≥ 6.0
(avcodec, avformat, avutil, swscale, swresample), optional libsrt, libvmaf, GoogleTest.

## Building (Windows)

```
cmake --preset windows-msvc-vcpkg
cmake --build --preset windows-msvc-vcpkg --config Release
```

Requires Visual Studio 2022 and vcpkg (`VCPKG_ROOT` set). Dependencies come from `vcpkg.json`. Details in `docs/WINDOWS_BUILD.md`.

## Test data

`tools/gen_testdata.sh` generates sample streams (TS, PS, ES, MP4, MKV, WebM, AVI, YUV, WAV) with ffmpeg into `testdata/`.

## Command line tools

| Tool | Purpose |
|---|---|
| `mats-analyze` | Stream Analyzer CLI: TS/PS/ES/container analysis, ETR 290, JSON/CSV reports |
| `mats-streameye` | Codec analysis CLI: frame list, GOP statistics, headers, encoder parameters, CSV |
| `mats-vqe` | Video quality metrics between two files |
| `mats-qc` | Automated QC against a profile, HTML/JSON/CSV report |
| `mats-monitor` | Headless 24/7 monitoring with SNMP traps and HTTP status |

## License

Proprietary / internal (set your license here).
