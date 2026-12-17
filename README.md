# CPB

Video analysis tools for Windows (64-bit).

| Folder | Content |
|---|---|
| `Binary/CPBAnalyzer` | Ready-to-run CPB Analyzer: start `CPBAnalyzer.exe` (command line: `cpbcli.exe`, test stream sender: `cpbsend.exe`) |
| `Binary/MediaAnalyzeTool` | Ready-to-run MediaAnalyzeTool: start `MediaAnalyzeTool.exe` (command line: `mats-*.exe`) |
| `CPB` | CPB Analyzer source: H.264 / H.265 / H.266 CPB / HRD buffer analysis of files and live RTP / UDP streams. See `CPB/README.md` |
| `MediaAnalyzeTool` | MediaAnalyzeTool source: transport stream, codec, quality, QC and monitoring suite. See `MediaAnalyzeTool/README.md` |

The programs need the Microsoft Visual C++ 2015-2022 x64 runtime
(`vc_redist.x64.exe` from Microsoft) if it is not already installed.

## Building

* CPB Analyzer: unzip an FFmpeg `lgpl-shared` development package to `CPB\third_party\ffmpeg`, then run `CPB\build_windows.bat`.
* MediaAnalyzeTool: see `MediaAnalyzeTool/docs/WINDOWS_BUILD.md`.

Dependencies, build output and test media are not stored in the repository.

## Third-party libraries

`Binary` contains unmodified shared libraries of Qt 6 (LGPL v3, https://www.qt.io) and FFmpeg
(LGPL builds, https://ffmpeg.org; license text in `FFmpeg-LICENSE.txt` in each program folder).
