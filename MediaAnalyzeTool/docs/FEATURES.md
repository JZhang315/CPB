# MATS feature status

This file must stay honest. Each feature has one of these statuses:
- **done**: implemented and covered by automated tests on the Linux dev host.
- **partial**: works but has known gaps, which are listed.
- **stub**: the API exists and fails cleanly with "not supported".
- **roadmap**: not implemented.
- **in progress**: being implemented right now.

"Tested" means GCC 13, `-Wall -Wextra -Wpedantic`, zero warnings, and passing GoogleTest suites. MSVC 2022 has **not** been compiled or run yet. Windows-specific code paths have only been syntax-checked with MinGW and clang.

Integration state (2026-12-07): clean build of the whole tree with the `linux-release` preset (Qt 5.15.13, FFmpeg 6.1, libsrt 1.5) has 0 warnings; `ctest` passes 38/38 (12 GoogleTest binaries with 622 tests, plus 26 CLI smoke tests) and the GUI `--selftest` passes 10/10 modules. A variant with `MATS_WITH_FFMPEG=OFF MATS_WITH_SRT=OFF MATS_WITH_VMAF=OFF` also builds with 0 warnings and passes 30/30. **Not built yet: Qt 6, MSVC 2022, FFmpeg 7.x.**

Last update: 2026-12-07.

## Libraries

| Library | Status | Tests | Notes |
|---|---|---|---|
| mats_core | done | 9 | BitReader/Writer, CRC32, JSON/XML, events, frames, CSV, logging |
| mats_yuv | done | 11 | raw YUV I/O (I420, NV12, YUYV, 10-bit LE, ...), conversion, diff (absolute/signed/heatmap) |
| mats_quality | done | 10 | see "Video quality" |
| mats_codec | done/partial | 161 + 2 | VVC headers, VP9, DPB/HRD/syntax trees, H.264 MB-level and HEVC CTU/CU/PU/TU parsers done; AVS3 partial (see §2). Suite also clean under ASan/UBSan. +2 = `mats_codec_h264_ffmpeg_tests` (H.264 MVs/QP vs FFmpeg) |
| mats_media | done | 11 | FFmpeg 6.1 tested; FFmpeg 7 APIs guarded by version checks, not yet compiled against 7.x |
| mats_qc | done | 46 | see "Automated QC" |
| mats_monitor | done | 54 | alarms, SNMP, HTTP/Prometheus, web dashboard (JavaScript never run, see below) |
| mats_net | done/partial | 84 | see "Live inputs" |
| mats_container | done/partial | 82 | ISOBMFF, EBML (MKV/WebM), RIFF (AVI) structure + validity checks, fuzzed (~49k corrupted files, ASan/UBSan clean); MXF: header partition + top-level KLV only |
| mats_ts | done/partial | 116 | TS/PS analyzer, PSI/SI/PSIP, SCTE-35, T2-MI, ETR 290 with occurrence list, stream index, timing series (~15 Gbit/s on the dev host), Teletext, DVB subtitles, EPG |
| mats_st2110 | done/partial | 36 | ST 2110-20/-21/-22/-30/-40, ST 2022-6/-7, PTP, SDP, pcap/pcapng, flow classification, test-pattern generator; see §6 and `docs/ST2110.md` |

## 1. DVB / TS analysis
| Feature | Status | Notes |
|---|---|---|
| TS/PS parsing, PSI/SI/PSIP tables + descriptors, SCTE-35, T2-MI | done | SCTE-35 checked against the SCTE 35 spec samples; PS: no P-STD buffer checks |
| ETR 290 P1/P2/P3 | done/partial | PCR_AC by regression; PCR_OJ/FO/DR live only; `Buffer_error`/`Empty_buffer_error` not implemented (no T-STD model); `Data_delay_error` approximated |
| PCR/PTS/DTS timing series, PTS−PCR dynamics, bitrate series | done | bounded memory with min/max decimation for plotting |
| Packet/syntax index (TS/PSI/PES/ES layers), field trees, raw bytes | done | ES items are placed by the codec layer via the ES offset map |
| Teletext (EN 300 706 / EN 300 472) page decoding | done/partial | Level 1.5 pages (Latin G0/G2 national subsets, X/26 accents, mosaics, double height/width), subtitle pages, header clock. Synthetic streams only; text matches libzvbi on them. X/27, X/28, M/29, 8/30, M/31 counted only, so X/28/M/29 charset designation is ignored (set the charset group by hand for Polish/Turkish/Romanian); no Cyrillic/Greek/Arabic; no Level 2.5+ |
| DVB subtitles (EN 300 743) | done/partial | bitmap regions to RGBA with position/timeout; synthetic streams only, no reference decoder compared. Text-coded objects give text but aren't drawn; progressive-coded objects, disparity and alternative CLUT counted only |
| EPG (EIT p/f + schedule, SDT, TDT/TOT) with now/next | done/partial | full ISO 6937 accents (own `dvbStringToUtf8`); ended events are not pruned; synthetic sections only |
| DVB-T2 (T2-MI) | partial | T2-MI demux to the inner TS; no L1 signalling decode beyond T2-MI packets; the GUI T2-MI mode is not verified with a real T2-MI stream |

## 2. Codec analysis (StreamEye-class)
| Feature | Status | Notes |
|---|---|---|
| H.264 / HEVC / MPEG-2 / AV1 header parsing, GOP, encoder parameters | done | |
| VVC header parsing (OPI/DCI/VPS/SPS/PPS/APS/PH/slice header/SEI, POC, IRAP/GDR) | done/partial | **validated on synthetic streams only** (no VVC encoder on the dev host); those streams parse without errors in FFmpeg's H.266 `trace_headers`. Base layer only for multi-layer; ALF coefficients, scaling lists, nested SEI and picture-timing fields after `pt_dpb_output_delay` not parsed |
| VP9 header parsing (IVF, raw packets / superframes, 8 reference slots per frame) | done | full uncompressed header checked field by field against FFmpeg's CBS VP9 trace on libvpx profile 0/1/2 streams; compressed header skipped (size only); WebM only through the FFmpeg demux path (`mats-streameye`), raw mode needs one packet per feed |
| AVS3 header parsing | partial | sequence header (Main/Main10 complete; High: up to CU partition params, rest raw), picture headers up to picture_qp / deblocking / chroma QP; library pictures, picture-level WQ/ALF, patch headers and start-code emulation removal not parsed. **Not validated against real encoder output** (synthetic streams only, no encoder available) |
| Per-picture QP, bit allocation, instant bitrate, encode ratio, per-type stats | done | QP checked against FFmpeg for H.264 |
| DPB / RefPicList model (H.264, HEVC, AV1, MPEG-2) | done/partial | invariants checked on all test streams; H.264 field pictures: lists for the first field only (flagged partial); VVC: no DPB model yet |
| HRD / CPB (VBV) buffer simulation with overflow/underflow events | done/partial | no sub-picture/DU mode; AV1 uses an estimated configuration; validated on HRD-conformant x264/x265 output |
| Stream Viewer: syntax units + syntax-element trees with bit offsets | done/partial | element values match FFmpeg `trace_headers` for H.264, HEVC, MPEG-2, AV1; VVC parameter sets, picture/slice headers and SEI framing fully traced (synthetic streams); slice data shown as one element |
| HEVC CTU/CU/PU/TU, MVs, merge candidates, SAO, bits per syntax element | done/partial | `HevcBlockParser`: own CABAC slice-data parser (Main/Main10/RExt 4:2:2/4:4:4 incl. lossless, PCM, transform skip, tiles, WPP, dependent slices, scaling lists), own merge/AMVP/TMVP and RPS reference lists. Compared with a patched FFmpeg 8.1 decoder that dumps PU/CU data: 0 mismatches in MVs, CU QP, pred/part mode and luma intra mode over 227 streams (x265 + 188 JCT-VC conformance streams); slice sync 100 % on x265, 27,659 / 27,663 conformance slices (1 stream with invalid trailing bits; 3 slices of legacy EXT_A_ericsson_3, whose SPS `HevcParser` rejects). Per-element bits are CABAC -log2(p) estimates (within ~0.6 % of the slice size); per-block prediction/transform bit split is approximate. Unsupported (reported): SCC, extended precision, cabac_bypass_alignment, separate colour planes, layers > 0. Cross-component prediction, chroma QP offset lists and explicit RDPCM implemented but untested (no test streams). Coefficient values are not kept |
| H.264 MB types, partitions, MVs, QP, bits per syntax element | done/partial | `H264BlockParser`: own CAVLC/CABAC slice-data parser (Baseline/Main/Extended-SP/High/High10/High 4:2:2/High 4:4:4 incl. lossless and I_PCM; frame, field and MBAFF pictures; FMO/ASO), own POC/marking/RefPicList model, spatial + temporal direct. Slice sync 100 % on 43 x264 streams and 195 JVT conformance streams; MVs and QP identical to FFmpeg's export on every stream FFmpeg decodes (FFmpeg has no FMO). Intra 4x4/8x8 modes: consistency checks only (no reference export). CABAC per-element bits are -log2(p) estimates. Partial: separate colour planes (plane 0 only), SI slices untested; slice data partitioning and SVC/MVC extension NAL units not supported |
| H.264 / MPEG-2 MVs + QP through FFmpeg | done | `mats::media::VideoDecoder` export options |
| VVC / AV1 / VP9 / AVS3 block-level data | roadmap | |
| Predicted / Unfiltered / Residual picture views | roadmap | need decoder internals that FFmpeg does not expose |
| VVC decoding | partial | needs FFmpeg ≥ 7.1 (native decoder); the Linux dev host has 6.1 |
| AVS3 decoding | roadmap | needs FFmpeg built with libuavs3d |

## 3. Video quality
| Feature | Status | Notes |
|---|---|---|
| PSNR, APSNR, SSIM, MS-SSIM, MSE, MSAD, VQM, NQI per frame and per plane | done | APSNR verified against FFmpeg |
| ROI metrics, temporal auto-alignment | done | |
| VMAF | partial | only when built with libvmaf (`MATS_WITH_VMAF`); not available on the dev host |
| No-reference blocking / blurring / ringing (0–100 %) | done/partial | heuristic trend indicators, not calibrated MOS. Ringing is content-dependent: real fine detail next to edges (fractals, foliage, pixel art) reads 40–60 % even when uncompressed, so compare the trend for the same content; the GUI monitor's default ringing alarm threshold is 50 % |
| SI/TI (ITU-T P.910), luminance, movement | done | |
| ePSNR (PSNR estimate from QP) | done | rough heuristic for H.264/HEVC/VVC only, ± several dB |

## 4. Automated QC
| Feature | Status | Notes |
|---|---|---|
| Black / freeze / silence detection | done | broadcast black (Y=16) handled; freeze detection skips black frames |
| EBU R128 / BS.1770-4 loudness, true peak, LRA | done | matches EBU Tech 3341 case 1 and FFmpeg ebur128 |
| Audio errors (clipping, DC, phase), video errors (drops, duplicates, PTS jumps, format changes, illegal levels) | done | |
| Aspect / active-area detection (letterbox, pillarbox, windowbox, AFD mismatch) | done/partial | AFD checks need the caller to supply AFD; file QC does not extract AFD from the bitstream yet; stretched pictures cannot be detected from pixels |
| JSON delivery profiles + JSON/HTML/CSV reports | done | |

## 5. Monitoring
| Feature | Status | Notes |
|---|---|---|
| Alarm manager, rules, heartbeats, event history, CSV log | done | |
| SNMP v1/v2c traps, informs, small agent (own BER codec) | done | enterprise number 53535 is a **placeholder** and must be replaced with a real IANA PEN |
| HTTP status API + Prometheus `/metrics` | done | GET only; no alarm acknowledge over HTTP |
| Embedded web dashboard (port 1570) | partial | C++ side tested; the **JavaScript has never been executed** (no JS runtime on the dev host); polling only |

## 6. Live inputs and QoS
| Feature | Status | Notes |
|---|---|---|
| File, UDP (unicast/multicast, SSM), RTP (RFC 3550 loss/dup/reorder/jitter) | done | |
| MDI (RFC 4445) DF:MLR | done | |
| SRT (libsrt) | done | |
| HTTP, HLS | done/partial | no AES decryption (encryption is detected only) |
| DASH | partial | no UTCTiming, DRM, ABR switching, xlink or subtitles |
| RTMP / RTSP / RIST via libavformat | partial | re-muxed TS: PIDs, tables and PCR come from FFmpeg's muxer, not the original stream |
| SMPTE 2022-1 FEC | partial | detected and counted, no recovery |
| DVB tuner | partial / stub | Linux DVB API (untested on real hardware); Windows BDA is a stub |
| NDI, SDI | stub | need vendor SDKs |
| ST 2110-20/-21 (RTP, frame rebuild, TRO/VRX/CINST, N/NL/W), -30 audio levels, -40 ANC, 2022-7 merge, PTP passive | done/partial | 2110-21 timing is exact only for ns pcap captures; live receive uses software timestamps and is flagged `estimated`. Partial: ST 2022-6 header only (no SDI deframing); 2110-22 JPEG XS not decoded; 2110-31 AM824 labels not decoded; 4:2:0/ICtCp/KEY/16-bit not rebuilt; interlaced rebuild untested; no IPv6; PTP without BMCA/peer delay; Windows code paths not compiled |

## 7. Applications
| Feature | Status | Notes |
|---|---|---|
| CLI: mats-vqe, mats-qc | done | smoke tests via ctest |
| CLI: mats-streameye | done | smoke tests via ctest |
| CLI: mats-analyze | done | TS/PS files and live URLs; ETR 290 occurrences, PSI/SI tables, PCR, SCTE-35, timing series, syntax index, CSV/JSON; exit 2 on P1 errors; 8 smoke tests. `--details` needs a file input |
| CLI: mats-monitor | done/partial | JSON config, multi-input, alarms/SNMP/HTTP/dashboard, optional loudness + thumbnails; self-test smoke test. Looped file inputs that are not loop-clean raise CC/PCR alarms at each wrap; `--self-test` feeds `udp://` only |
| CLI: mats-st2110 | done | `analyze` (pcap or live multicast, SDP, JSON) and `generate` (test pattern pcap/UDP with impairments) |
| Qt GUI shell (main window, module sidebar, docks, themes, settings, `--selftest`) | done | builds with 0 warnings on Qt 5.15; **Qt 6 / MSVC not compiled yet** |
| GUI: Stream Analyzer (DVB workspace) | done/partial | files and live URLs through mats_net -> TsAnalyzer on a worker thread; PIDs, services with ES descriptors, PSI/SI trees with section hex, thumbnails (one key picture per service every ~2 s), codec badges from VideoEsAnalyzer, GOP viewer, audio levels + loudness per audio PID (max 16), Teletext pages, TS/payload/stuffing bitrate, PCR, ETR 290, recording of the raw input. ~110-155 MB/s on files with everything enabled. **EPG / EIT now/next, ATSC EIT and T2-MI inner TS are wired but not verified** (no test streams with EIT or T2-MI); no DVB subtitle panel |
| GUI engine (`apps/gui/src/engine`: ChannelProcessor + ChannelHub) | done/partial | one worker thread per input shared by Mosaic / DVB Monitor / Live Monitor: mats_net source -> TsAnalyzer (live mode for network inputs) -> per-service raw-ES decoders (mats_media) -> black / freeze / aspect / silence detectors, peak levels, loudness per PID, NR VQ (1 Hz) -> queued Qt signals. Decode modes: KeyFrames (`skip_frame=nonkey`), Reduced (`skip_frame=bidir`, no loop filter, MPEG-2 `lowres=1` unless VQ is measured), Full. Measured on the dev host (16-core x86, 1080p25 H.264 6 Mbit/s, GUI painting included): 4 tiles Reduced ~0.7 core, 16 tiles Reduced ~3.4 cores, 40 tiles KeyFrames ~0.75 core; 16 / 40 SD MPEG-2 tiles ~0.4 / ~0.35 core. File inputs are played in real time and looped (TS: FileSource PCR pacing; other containers: FfmpegSource remux + PCR pacing, the first ~1 s of each loop runs early); each loop restarts the TS analysis. Teletext page 100 / teletext subtitles only when mats_ts provides the decoder, **not verified with a real teletext stream**; DVB bitmap subtitles not rendered. Several modules using the same input share one detector set: detection thresholds are "last writer wins" per service |
| GUI: Mosaic | done/partial | real inputs (udp/rtp/srt/http(s) HLS/DASH/files), one channel per service, auto tile assignment, solo = Full decoding, > 16 decoded video services fall back to KeyFrames; alarms black/freeze/silence/aspect/no signal/service missing/PID loss/CC/scrambled with the panel thresholds; EIT now/next, SUB/TXT/AIT/HD badges, ETR 290 tile. **No audio playback** ("Listen" = meters only, the build has no QtMultimedia). Without inputs, Start runs the labelled simulation |
| GUI: DVB Monitor | done/partial | MonitorEngine (default rules + NR VQ threshold rule) and WebDashboard (port 1570) run in-process; SNMP targets / heartbeat / web on-off / port from the Settings page (live), test trap works without monitoring running; dashboard cards, alarm log (engine alarms, acknowledge both ways), thumbnails (I frames), NR VQ, loudness per audio PID, ETR 290 per input. NR VQ is computed on I frames only. Input state "error" whenever any error-level alarm is active (ETR 290 P2 PCR alarms are frequent on `ffmpeg -re` streams) |
| GUI: Live Monitor | done/partial | QoS from `InputSource::qosSnapshot()` (RTP RFC 3550 jitter/loss, otherwise IAT jitter + CC-based loss estimate, SRT counters, MDI DF:MLR), protocol tree (source description, InputStats, QoS JSON), thumbnail. QoE: state, startup time, stalls, rebuffering ratio measured; **MOS and HLS/DASH variant switches not implemented** |
| GUI: QC | done | QcEngine jobs on a QThreadPool (1-4 in parallel), progress + cancel, profile checks + detector segments, per-job QcReport export (JSON/HTML/CSV identical to `mats-qc --report-*`); results match `mats-qc` on testdata/qc_black_freeze.mp4 (black 2-4 s, freeze 4-6.04 s, silence 2.1-4 s) |
| GUI `--selftest-live <urls>` | done | end-to-end check (QC, Mosaic, DVB Monitor incl. `/api/status` + SNMP trap receive, Live Monitor) with screenshots (`--screenshot <dir>`) |
| GUI: StreamEye | done/partial | BarChart / Thumbnails (with reference graph) / AreaChart, Stream / Picture / Headers / Statistics panels, Stream Viewer (traced syntax trees), Block Presenter + Block Info, Pixels, HEX, DPB with RefList0/1, Message, HRD Buffer, Comments, layouts. Real data from VideoEsAnalyzer, HevcBlockParser, H264BlockParser and the FFmpeg MV/QP export (MPEG-2); MP4/MKV/TS converted to Annex B. **No block data for VVC / AV1 / VP9 / AVS3** (no block parsers); Predicted / Unfiltered / Residual views disabled (need decoder internals); decoded pictures limited by a 1.2 GB memory budget |
| GUI: Syntax workspace (Stream Analyzer) | done/partial | Explorer with TS/PSI/PES/ES layers per PID, virtual offset-ordered syntax list (go to, find, filter, errors only, follow), property tree, hex viewer, TR 101 290 check tree + occurrence list (double click jumps to the offset), PTS/PCR graphics, Time Dynamics (PTS, PTS-DTS, PTS-PCR), comments. Live inputs: property/hex panes show index fields only (no bytes to re-read). `StreamIndex::filter()` holds the index lock during a scan; the GUI serves cached rows meanwhile |
| GUI: Video Quality Estimator | done/partial | A / B vs RAW (or B vs A), raw YUV (format dialog) or any FFmpeg-decodable input, A/B scaled / converted to the reference geometry; views A / Diff / B / RAW as tabs or side by side with synchronised zoom / pan; diff none / absolute / amplified / temperature per component; ROI drawn with the mouse or typed as x;y;w;h (aligned to the chroma grid); PSNR / SSIM / MS-SSIM / MSE / MSAD / VQM / NQI on a worker thread with progress + cancel; graph (line per comparison over the A/B frame-size bars), per-frame table with colour scales, summary with APSNR, CSV / JSON export. APSNR(Y) 32.519 dB on testdata yuv_ref vs yuv_dist (= `mats-vqe`); x264 / x265 encodes of yuv_ref match FFmpeg's psnr filter to 3 decimals. Stream A/B panels from VideoEsAnalyzer; "distribution (bits)" from the HEVC / H.264 block parsers over the first 240 pictures (estimates). **VMAF only when libvmaf or ffmpeg+libvmaf is available (not in the dev build, untested in the GUI)**; ePSNR is a QP-based estimate |
| GUI: YUV Viewer | done | every mats_yuv format (8-16 bit planar, NV12/NV21/P010, YUYV/UYVY, gray, RGB), format dialog with file name guessing, lazy thumbnail strip, zoom panel with Y/U/V values (hex/dec, chroma once per subsampled block), A / B / Diff tabs (absolute / signed / heatmap), zoom x0.25-x16 (nearest neighbour when magnified), block grid 4-128, output Y/U/V/RGB, play with speed. 4K: frames converted in parallel stripes off the UI thread (~15 ms A only, ~60 ms A+B+diff per 3840x2160 frame on the 16-core dev host) |
| GUI: Stream Compare | done/partial | N streams (raw ES natively; MP4 / MKV / TS via FFmpeg demux with avcC/hvcC -> Annex B), stacked charts on a common time axis with synchronised zoom / pan / cursor; series bit allocation, instant bitrate (1 s window), luminance, movement, luminance & movement (shared 8-bit scale), sizes, QP; Stream panel incl. "ePSNR (estimate)" (H.264 / HEVC / VVC only), Frame panel at the cursor, Headers tree; JSON / CSV export. Luminance / movement need FFmpeg decoding (whole stream, background). **Pictures are aligned by display index, not by PTS** (streams with different start times / frame drops are not re-aligned) |
| GUI: IP Probe (ST 2110) | done/partial | pcap/pcapng (+ SDP), live multicast (SSM) and a labelled synthetic demo source; flow cards, ST 2110-20 page (preview, identity, frame analysis, SRD distribution, sequence analysis, frame integrity, picture checks with 24 h history, 2110-21 TRO / packet-deviation histograms, N/NL/W VRX/CINST table, PIT, last 100 packets), -30 audio meters, -40 ANC, PTP (passive estimate), 2022-7 legs, summary panel; every timing value is marked ESTIMATED with software timestamps. 2110-22 / 2022-6 only on a generic page and untested with real flows; PTP page checked only with synthetic PTP packets; 24 h timeline labels crowd |
