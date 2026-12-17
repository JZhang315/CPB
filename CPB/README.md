# CPB Analyzer — H.264 / H.265 / H.266 Coded Picture Buffer analysis tool

Desktop tool (C++17, Qt 6 Widgets, FFmpeg) that verifies the **Hypothetical Reference Decoder (HRD)**
behaviour of AVC, HEVC and VVC bitstreams: it parses the HRD syntax, simulates the coded picture buffer (CPB)
following Annex C, and reports overflow/underflow and profile/tier/level conformance.

## Features

| Area | What is shown |
|---|---|
| **CPB size & fullness** | Sawtooth CPB fullness vs. removal time, CPB size line, per-AU fullness before/after removal, max/min/avg occupancy |
| **Initial CPB removal delay** | From buffering period SEI (`initial_cpb_removal_delay` / offset), or user override / estimate |
| **AU removal time** | Nominal `t_r,n` from buffering period + picture timing SEI (`cpb_removal_delay` × `t_c`), or container DTS |
| **Data arrival time** | `t_ai` / `t_af` per AU for CBR (continuous) and VBR (`t_ai,earliest`) delivery |
| **Overflow / underflow** | Detected per AU, markers on the chart, removal-margin chart, filtered table view |
| **HRD parameters** | H.264 VUI `hrd_parameters()`, H.265 VUI/VPS `hrd_parameters()` incl. sub-layers, H.266 SPS `general_timing_hrd_parameters()` + `ols_timing_hrd_parameters()` — full syntax tree |
| **Buffering period SEI / picture timing SEI** | Decoded per message (syntax tree), H.266 PT relative to the active BP |
| **CBR / VBR analysis** | Declared `cbr_flag` vs. measured behaviour (per-second CV, filler data ratio, peak/average) |
| **Frame-level bitrate** | Frame size bars coloured by I/P/B, 1 s moving average, per-second and sliding bitrate vs. HRD rate |
| **Profile / tier / level** | Level tables (H.264 Table A-1, H.265 A.8/A.9, H.266 A.1/A.2) with profile CPB factors; picture size, sample rate, BitRate, CpbSize, initial delay, SEI presence checks |

Inputs (via FFmpeg libavformat): MPEG-TS, MP4/MOV, Matroska/WebM, FLV, raw Annex-B (`.264/.265/.266`),
**UDP/RTP MPEG-TS**, **RTSP**, **SRT**, **SDP files** and a built-in **raw RTP receiver**
(generates the SDP for RFC 6184 / 7798 / 9328 payloads on a given port / payload type).
Live sources are analysed continuously; the views refresh while data arrives.

## MPEG-TS over RTP / UDP input (RFC 2250, payload type 33)

`rtp://[@]host:port` and `udp://[@]host:port` (unicast, or a multicast group such as `rtp://239.1.1.1:5004`,
optional `?localaddr=IP` for the joining interface) are received by the analyzer's **own socket receiver**,
which hands the transport stream to FFmpeg's MPEG-TS demuxer (library) through a custom `AVIOContext`.
RTP and raw UDP are detected per datagram. The receiver measures what FFmpeg's RTP layer hides:

* RTP: payload type (33 expected), SSRC (changes = sender restart), sequence loss, reordering, duplicates,
  RFC 3550 interarrival jitter
* MPEG-TS: sync-byte errors and continuity-counter errors per PID with the estimated number of lost TS packets
* RFC 4445 Media Delivery Index per second: Delay Factor (ms of receive buffer needed to absorb bursts / jitter)
  and Media Loss Rate
* exact arrival time of every PES (first and last datagram) -> per-AU reception times for the measured-arrival
  CPB model; AUs whose PES lost TS packets are flagged *damaged*

RTSP, SRT, HTTP and SDP sources still go through the FFmpeg protocol layer
(`cpb_receiver=ffmpeg` in the FFmpeg options forces that path for rtp:// / udp:// as well).

## Real-time analysis of RTP / UDP streams

Network sources (`rtp://`, `udp://`, `rtsp://`, `srt://`, SDP files, raw RTP receiver) are analysed **while they
are received**, without an end of stream:

* **Live Monitor page** - LIVE / NO DATA state, CPB fullness gauge, received bitrate and frame rate (wall clock,
  last second), RFC 3550-style inter-arrival jitter, cumulative underflow / overflow counters, data-flow state
  (corrupt packets, discontinuities, reconnects), and four rolling charts (CPB fullness, received bitrate,
  frame size, arrival delay variation) that follow the live edge (10 s ... 5 min, freeze, pause by zoom/pan).
* **Event log** - stream start, stalls ("no data for 2 s"), resumption, corrupt / lost packets reported by the
  demuxer (MPEG-TS continuity errors, RTP loss), timestamp discontinuities, parameter-set changes, reconnects,
  and CPB underflow / overflow (consecutive AUs merged into one entry).
* **Two CPB arrival models** -
  *HRD delivery schedule* (Annex C: CBR / VBR arrival at the signalled bit rate), or
  *measured network reception*: data enters the CPB when it was actually received, removal follows the HRD
  timing anchored at the minimum transit delay -> shows whether network jitter / bursts would make a real
  receiver underflow or overflow.
* **Rolling window** - only the newest N seconds of access units are kept (Source page, default 300 s), so
  memory and CPU stay constant for 24/7 monitoring; totals and events stay cumulative.
* **Robustness** - automatic reconnect after loss / timeout (default 5 s); a discontinuity restarts the CPB model
  at the next buffering period; a lost buffering-period SEI is detected from the picture timing delays and
  re-anchored; AUs after lost data are marked "not evaluated" instead of producing false overflows.
* Views refresh every 500 ms; only the visible page is redrawn.

Headless monitoring: `cpbcli --live [--measured] [--window 60] udp://@:1234` prints one status line per
second plus all events.

## Picture decoding (8 / 10 / 12-bit)

Every access unit is decoded with **libavcodec** (multi-threaded; H.264 incl. High 10, HEVC Main 10 / RExt,
VVC Main 10 with FFmpeg >= 7) while the stream is analysed - files and live RTP / UDP sources alike.

* decode verification per AU (OK / error / "no IRAP yet"), decode time, real-time factor
* output pixel format and bit depth (e.g. `yuv420p10le`) cross-checked against the SPS bit depth
* exact luma statistics in **native code values** (0..1023 for 10-bit) over every sample of every picture:
  min / max / average, share of samples outside the legal range (64..940 for 10-bit limited range),
  128-bin histogram of the latest picture
* preview of the latest picture and a filmstrip of **every decoded picture** in display order
  (160 px thumbnails, converted to 8-bit RGB with libswscale using the stream's colour matrix and range).
  Click a picture (or use Left / Right, PgUp / PgDn, Home / End) to show it; the exact full-resolution
  picture opens in the Picture viewer. Thumbnails are kept under a 256 MB budget: on long inputs every
  I picture and every N-th other picture keeps its thumbnail (shown in the strip header), the others can
  still be clicked to decode them. Live sources keep the latest 1800 pictures.
* **Decoder** page, AU Timing columns (Decode, Y min, Y max) and conformance checks
  (decode errors, bit depth vs SPS, legal range)

Decoding can be switched off on the Source page (`--no-decode` for cpbcli). On a 16-thread machine
1080p30 HEVC Main 10 is decoded and analysed at about 10x real time.

## Player

The **Player** page plays the analysed file (FFmpeg libraries: libavformat / libavcodec incl. 10-bit /
libswscale, own playback thread paced by the presentation timestamps) while the **CPB fullness** and **frame
size** graphs below follow a playhead on the removal-time axis.

* play / pause (Space or click the picture), stop, previous / next picture (Left / Right), seek slider,
  speed 0.25x - 4x, loop
* clicking a graph jumps to that access unit; seeks use the random-access points found by the analysis, so
  MPEG-TS and raw streams seek exactly to the picture (no corrupted pictures after a seek)
* panel with the displayed picture's AU number, type, size, PTS / DTS, removal time, CPB fill before / after
  removal, removal margin, decode status and luma range; overlay with AU / type / CPB fill on the picture
* live sources (RTP / UDP): the decoded pictures are shown as they arrive (up to 10 per second) with the
  playhead on the newest CPB state

## Media info and drag & drop

The **Media Info** page shows what libavformat reports about the input, next to what the analyser parsed itself:

* summary: container, duration, file size, overall bit rate, stream count (live sources: received bit rate and
  time on air)
* General: source, format, size, duration, start time, bit rate, programs, chapters, container metadata tags
* Programs (MPEG-TS services): program number, PMT / PCR PID, service name / provider, member streams
* one card per stream — video: codec, PID / ID, stream type / codec tag, profile, level, resolution, SAR / DAR,
  pixel format, bit depth, chroma subsampling, colour range / primaries / transfer (PQ / HLG) / matrix, chroma
  location, scan type, frame rate, reorder delay, rotation, HDR mastering display / content light level, Dolby
  Vision, container CPB properties; audio: codec, profile, sample rate, channels / layout, sample format,
  language; subtitle / data streams; per-stream tags. The analysed video stream is highlighted.
* Elementary stream (parsed): profile / level / tier, coded size, chroma format, bit depth, VUI timing, HRD
  schedules, BP / PT SEI counts, I / P / B counts, GOP length, ES bit rate, rate control, filler data, decoder output
* **Copy report** / **Save report...** export the whole page as text; `cpbcli --info` prints the same report.

**Drag & drop**: drop a media file (or an `rtp://`, `udp://`, `rtsp://`, `srt://`, `http(s)://` URL) anywhere on
the window — an overlay confirms the target and the analysis starts immediately (also while another input is
running). Where you land follows one rule for every way of opening an input (Source page, Ctrl+O, drag & drop,
command line): network streams open the Live Monitor; files open the Dashboard when you come from Source / Live
Monitor, otherwise the current page stays (e.g. drop a file while on the Player or CPB Buffer page). With no input loaded the Media Info page shows a drop zone and an **Open file...** button
(also Ctrl+O).

## Startup

A dark splash screen (logo, version, Qt / FFmpeg versions, progress) is shown immediately while the main
window is built. The window is laid out and rendered once while hidden and then faded in, so there is no
white frame and no visible relayout at start (a dark base palette is set before any window exists). A file
or URL given on the command line is opened once the window is on screen. Automated `--screenshot` runs
skip the splash.

## Large inputs (1 - 2 h and more)

Opening a local file shows a modal **Analysing** dialog: progress (file position, media time of total
duration), access units, elapsed and remaining time and the speed in multiples of real time. *Run in
background* closes the dialog and keeps the progress in the status bar; *Cancel* stops the analysis and keeps
the part analysed so far (the status bar says "stopped by user at N% - partial result"). The pages fill in
while the file is being analysed.

Designed for hours of media (tested with a 2 h, 216 000 AU, 2 GB transport stream):

* the per-AU and per-SEI tables are copy-on-write chunks (4096 entries): the twice-per-second snapshots for
  the GUI share them instead of copying (snapshot 52 ms -> 3 ms at 216 000 AUs; the reader thread is not
  blocked)
* CPB simulation, statistics, conformance and the event log run on a worker thread; when the worker is still
  busy the next refresh is skipped, so refreshes adapt to the input size and the GUI stays responsive
  (about 15 ms of GUI work per refresh at 216 000 AUs)
* only the visible page is redrawn; charts decimate to one column per pixel (frame-size bars keep the largest
  I, P and B picture of every column as layers), tables are virtual models
* decoded-picture thumbnails are bounded to 256 MB (every I picture and every N-th other picture beyond that)
* times of an hour or more are shown as h:mm:ss

Without picture decoding (`Decode pictures` off / `--no-decode`) a 2 h 720p stream is analysed in about
10 s; with decoding the speed is that of libavcodec (about 25-30x real time for 720p H.264 on 16 threads).

Live sources keep a rolling window (`Live window`, default 300 s): memory levels off once the window is
full (verified in multi-hour RTP soak runs, see `--soak`).

## Pages

The sidebar is grouped in workflow order:

| Group | Pages |
|---|---|
| Input | Source · Media Info |
| Overview | Dashboard · Player · Live Monitor |
| Buffer analysis | CPB Buffer · Bitrate · AU Timing (table, CSV export) |
| Bitstream | HRD / VUI · SEI Messages |
| Verification | Conformance · Decoder |

## Picture viewer (dockable)

Selecting a picture anywhere — clicking the CPB Buffer / Dashboard / Bitrate graphs, the GOP strip, the GOP
navigation or a row of the AU Timing table — opens the **Picture** dock with the decoded picture of exactly that
access unit (libavcodec, 8 / 10-bit, decoded from the preceding random access point), so the buffer level can be
compared with the picture content:

* CPB level bar (fullness before → after removal of this picture, relative to the CPB size) and the AU's size,
  PTS / DTS, removal time, removal margin, underflow / overflow status, decode status and luma range
* ◀ ▶ step through pictures in decode order; the CPB page's selection / GOP strip follows
* the dock can be docked left / right / bottom, tabbed, or dragged out as a floating window (title bar); its
  position is remembered. The **Picture** button in the top bar turns the viewer on / off (closing the dock turns it off)
* live sources: pictures are not stored, so the dock shows the received preview of that AU, or the nearest earlier
  one (random access pictures are kept as previews) and says so

## Layout: one screen per page

No page scrolls vertically: every page is laid out to fit the window (designed for 1366x768 and larger), with
graphs in tabs where a page has several (CPB Buffer, Live Monitor, Bitrate, Decoder, Media Info). Tables and
lists scroll inside themselves. Only if the window is made smaller than a page's minimum size does a scrollbar
appear as a fallback.

## GOP / picture selection (CPB Buffer page)

The CPB Buffer page fits one window: the **Buffer model** settings are collapsed into one header line (click to
expand), the key figures are one compact row, the GOP navigation is one row, and the graphs are tabs —
**CPB fullness** (with the GOP picture strip and the selected AU / GOP details), **Removal margin**, **GOP list**.

* **GOP** = an IRAP picture (IDR / CRA / BLA / GDR / H.264 recovery-point I) up to the next one, in decode order;
  pictures before the first IRAP form their own group.
* Select a GOP with **◀ GOP / GOP ▶**, the GOP drop-down, a row of the **GOP list**, or by clicking the CPB graph
  (selects the nearest picture and its GOP). The GOP is shaded on the CPB fullness and removal-margin graphs and,
  with **Zoom graph to GOP**, the graphs zoom to it (**Whole stream** zooms out, the GOP stays highlighted).
* The **picture strip** shows every picture of the GOP (bar height = coded size, colour = I / P / B, outline = IRAP,
  red / orange dot = underflow / overflow); click a picture or use ← → (picture), ↑ ↓ / Page Up / Page Down (GOP),
  Home / End. The selected picture is marked on both graphs and detailed in *Selected access unit*.
* GOP summary: start picture type (closed / open GOP), picture counts, structure, duration, size, GOP bit rate,
  I-picture share, CPB max / min, underflow / overflow count. The GOP list shows the same per GOP for the whole stream.

Charts: mouse wheel = zoom, drag = pan, double-click = reset, click = select AU (CPB page).
The **Schedule** selector in the top bar switches between NAL/VCL HRD and SchedSelIdx.
The **Buffer model** card on the CPB page lets you override bit rate / CPB size / CBR / initial delay or force
DTS-based timing (useful for streams without HRD — by default these are checked against the level limits).

## Build — Windows (Visual Studio 2022)

Requirements: VS 2022 (Desktop C++), Qt 6 `msvc2022_64` (tested with Qt 6.12.1), CMake ≥ 3.21,
FFmpeg shared dev package with avformat / avcodec / avutil / swscale (tested with BtbN `ffmpeg-n9.1-latest-win64-lgpl-shared-9.1.zip`).

```bat
:: 1. unzip FFmpeg so that third_party\ffmpeg\{include,lib,bin} exist
:: 2. build (set QT_DIR if Qt is not in C:\Qt\6.12.1\msvc2022_64)
build_windows.bat
```

This generates `build\CPBAnalyzer.sln` (open it in Visual Studio 2022) and
`build\Release\CPBAnalyzer.exe`. FFmpeg DLLs are copied and `windeployqt` is run post-build.
Visual Studio can also open the folder directly (CMake project).

## Build — Linux

```sh
sudo apt install qt6-base-dev libqt6svg6-dev libavformat-dev libavcodec-dev libavutil-dev libswscale-dev cmake ninja-build
cmake -S . -B build -G Ninja && ninja -C build
```

## Command line

`cpbcli` uses the same core (useful for batch checks / CI):

```
cpbcli [--vcl] [--sched N] [--dts] [--rate BPS --cpb BITS [--cbr] [--init SEC]]
       [--seconds N] [--csv out.csv] [--sdp ADDR:PORT:PT:h264|h265|h266]
       [--live] [--measured] [--window SEC] [--no-reconnect] [--no-decode] [--info] <file|url>
```

`CPBAnalyzer.exe [--play] [--no-decode] [--page N --screenshot out.png] [--soak DIR] <file|url>` opens an input
directly (pages: 0 Dashboard, 1 Source, 2 Media Info, 3 Live Monitor, 4 Player, 5 CPB Buffer, 6 Bitrate,
7 AU Timing, 8 HRD / VUI, 9 SEI, 10 Conformance, 11 Decoder).

`--soak DIR` is a diagnostic long-run mode (e.g. `CPBAnalyzer.exe --soak D:\soak rtp://@:8000`): the window
cycles through all pages (one every 15 s), saves the latest screenshot of every page (plus one per page and
hour in `DIR/hourly`), logs memory (working set / private bytes), AU counts, received bit rate, CPB level,
underflow / overflow totals, RTP loss, CC errors, decode errors and page redraw time to `DIR/soak.csv` every 10 s, and to
`DIR/pages.csv` how much of each page changed since its previous visit (live pages must keep changing).

FFmpeg is used **only as libraries** (libavformat / libavcodec / libavutil, linked through `avformat.lib`,
`avcodec.lib`, `avutil.lib` and the matching DLLs); no FFmpeg executable is launched or required.
For network tests, `cpbsend` (also library-based) replaces the ffmpeg command line as a stream source:

```
cpbsend <file> rtp://127.0.0.1:5004 [--loop N]                 # MPEG-TS over RTP (PT 33)
cpbsend <file> udp://127.0.0.1:1234?pkt_size=1316               # MPEG-TS over UDP
cpbsend <file> rtp://127.0.0.1:5004 --es --sdp out.sdp          # elementary RTP payload + SDP
```

## Source layout

```
src/core/   BitReader (RBSP + syntax recording), H264/H265/H266 parsers, AU splitter, TsReceiver (RTP/UDP MPEG-TS),
            PictureDecoder (libavcodec + libswscale, 8/10/12-bit),
            MediaInfo (libavformat container / stream report),
            Session (FFmpeg demux + Annex-B BSF), Analysis (CPB simulation, statistics, conformance)
src/app/    Qt GUI: theme, icons, chart / gauge widgets, pages, controller (worker thread)
src/cli/    cpbcli
src/tools/  cpbsend (libavformat RTP / UDP-TS test sender)
```

## Model notes / limitations

* AU sizes are measured in Annex-B byte-stream form (start codes included = NAL HRD / Type II).
  VCL HRD sizes exclude parameter sets, SEI and filler data.
* For MP4/MKV the parameter sets from the sample description are re-inserted at IRAPs by FFmpeg's
  `*_mp4toannexb` filter; they are counted in that AU.
* Simulation is AU-based (no decoding-unit / sub-picture HRD); HEVC/VVC concatenation uses
  `au_cpb_removal_delay_delta`. Alternative (`alt_cpb`) parameters are parsed but not simulated.
* H.266 picture type is derived from the picture header (intra vs. inter); P and B are reported as B.
* H.266 VPS (multi-layer OLS HRD) is not expanded — the SPS HRD is used.
