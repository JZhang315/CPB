# CPB Analyzer - final test report

Date: 2026-12-17 · Version 1.0.0 · Windows: VS 2022, Qt 6.12.1, FFmpeg 9.1 (lgpl-shared) · Linux: GCC, Qt 6.4.2, FFmpeg 6.1

## 1. Build

| Platform | Result |
|---|---|
| Windows (`build_windows.bat` -> `build\Release\CPBAnalyzer.exe`, `cpbcli.exe`, `cpbsend.exe`) | Build OK, no compiler warnings |
| Linux (CMake + Ninja) | Build OK, no warnings |

## 2. CPB / HRD regression (cpbcli, identical on Windows and Linux)

| Input | Codec | Overflow | Underflow | Note |
|---|---|---|---|---|
| h264_cbr.ts | H.264 CBR | 0 | 0 | conformant |
| h264_high10.ts | H.264 High 10 | 0 | 0 | 10-bit decode OK |
| h265_main10_cbr.ts | HEVC Main 10 | 0 | 0 | 10-bit decode OK |
| h265_vbr.mp4 | HEVC VBR | 0 | 0 | |
| h265_tight.mkv | HEVC, CPB too small | 0 | 598 | intentionally non-conformant |
| long2h_h264.ts (2 h, 216 000 AUs, 1.99 GB) | H.264 | 0 | 197 949 | real: encoder averages 2.0016 Mbps against a 2.000 Mbps CBR HRD (verified independently with ffprobe) |

## 3. Large media (1 - 2 h)

2 h, 216 000 AU, 1.99 GB transport stream (Linux, 32 threads):

| Measure | Before | After |
|---|---|---|
| Snapshot copy per GUI refresh (GUI and reader thread blocked) | 52 ms | 3 - 4 ms |
| Analysis per refresh (CPB simulation, statistics, conformance) | ~60 ms on the GUI thread | ~30 ms on a worker thread |
| GUI thread time per refresh | ~110 ms every 0.5 s | ~16 ms (only the visible page) |
| Peak memory, with picture decoding | 990 MB | 736 MB (256 MB of it thumbnails) |
| Analysis time with decoding / without (`--no-decode`) | 4:55 / 7 s | 4:21 / 7 s |
| Page redraw, all 12 pages at 216 000 AUs | | 0 - 57 ms (CPB Buffer slowest) |

Windows: 30 min file (54 002 AUs) analysed with decoding in 85 s (working set 464 MB); without decoding in 2 s.

* Analysing dialog: progress (file position, media time of total duration), access units, elapsed and remaining time,
  speed in x real time; Run in background; Cancel keeps the partial result ("stopped by user at N%").
  Verified on Linux and Windows.
* Times of an hour or more shown as h:mm:ss; zoomed-out frame-size charts keep I / P / B as layers.
* CSV export of large tables with progress and cancel.

## 4. Long live RTP (MPEG-TS over RTP, PT 33) soak tests

| Run | Build | Duration | AUs | Memory | Loss / errors |
|---|---|---|---|---|---|
| Linux, cpbsend 2 h stream, rtp://@:8000 | old (before fixes) | 20 min | - | 485 -> 567 MB, rising | 0 |
| Linux, same stream | new | 61 min | 110 011 | 470 (9 min) -> 492 (30 min) -> 503 MB (45 - 61 min, flat) | 0 lost, 0 underflow / overflow |
| Linux, same stream | final | 25 min | 45 885 | 478 (10 min) -> 487 -> 488 MB (flat) | 0 |
| Windows, cpbsend 30 min file looped, rtp://@:8002 | new | 75 min | 135 835 | private 441 - 447 MB from 10 min to the end (flat) | 0 RTP lost; 2 TS CC errors exactly at the two loop splices (1800 s, 3600 s), handled as discontinuities |
| Windows, user's VLC stream rtp://@:8000 (user's own instance) | previous build | 2 h 25 min (still running) | > 460 000 | 543 - 551 MB over the whole run, handles constant 1140 | 0 underflow / 0 overflow |

Live sources keep a rolling window (default 300 s = 9001 AUs at 30 fps); memory levels off once the window is
full. No leak was found.

### Dynamic behaviour (all pages, live)

`--soak` mode cycled through all 12 pages (one every 15 s) and measured how much of each page changed between
visits (average over 20 visits, Linux 1 h run):

| Page | Changed | Page | Changed |
|---|---|---|---|
| Bitrate | 4.1 % | Decoder | 2.1 % |
| AU Timing | 3.8 % | CPB Buffer | 0.9 % (dense, self-similar curve; axis now scrolls) |
| Live Monitor | 2.7 % | SEI Messages | 0.4 % (table rows follow the newest AUs) |
| Player | 2.7 % | Conformance | 0.1 % (counters) |
| Dashboard | 2.3 % | Media Info / HRD / Source | ~0 % (static by nature) |

Bugs found by the soak tests and fixed:

1. Snapshots kept by pages that were not visible held their own sets of live thumbnails (memory creep of the old
   build) -> thumbnail pixels moved to one bounded store per session.
2. Live CPB charts (CPB Buffer, Dashboard, Live, Player) restarted their time axis at 0 for every snapshot, so the
   graphs looked frozen -> axes show the session clock and scroll.
3. SEI page mixed window counts with totals since start ("Other = -6512") -> consistent window counts, totals as
   sub-text.
4. Dashboard showed "(live)" while a file was being analysed.

## 5. Startup

Splash screen shown immediately; the main window is laid out and rendered once while hidden and then faded in.
Frame capture every 0.15 s during start (Windows over RDP and Linux): splash -> complete window, no white frame
(screen mean colour stays dark in every frame), no visible relayout. Start to ready about 1.2 s.

## 6. Open item

Soak test of the final build against a VLC-generated stream (the VLC run above used the previous build):
start `CPBAnalyzer.exe rtp://@:8000 --soak <folder>` to log memory / statistics / page changes to CSV.
