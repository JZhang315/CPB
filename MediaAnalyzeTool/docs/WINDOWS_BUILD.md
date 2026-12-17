# Building MediaAnalyzeTool on Windows (Win32 / x64)

## Prerequisites

* Visual Studio 2022 (Desktop development with C++), Windows 10/11 SDK
* CMake ≥ 3.21 (bundled with VS is fine), Ninja optional
* vcpkg (https://github.com/microsoft/vcpkg), environment variable `VCPKG_ROOT` pointing to it
* Git

All third-party libraries (Qt 6 base/svg, FFmpeg with dav1d/x264/x265/aom/opus/srt, libsrt, OpenSSL, zlib, GoogleTest) are
pulled through the manifest `vcpkg.json` on first configure. The first build takes a long time (Qt + FFmpeg compile).

Optional VMAF: `vcpkg install libvmaf:x64-windows` and configure with `-DMATS_WITH_VMAF=ON` (or enable the `vmaf` feature of
the manifest with `-DVCPKG_MANIFEST_FEATURES=vmaf`). Without libvmaf, MATS falls back to an `ffmpeg.exe` that contains the
`libvmaf` filter if one is found next to the application or on `PATH` (set the path in Preferences → Paths).

## Configure and build

```
git clone <repo> MediaAnalyzeTool
cd MediaAnalyzeTool
cmake --preset windows-msvc-vcpkg
cmake --build --preset windows-msvc-vcpkg --config Release
ctest --preset windows-msvc-vcpkg
```

The preset uses the Visual Studio 17 2022 generator with the x64 architecture and the `x64-windows` triplet
(dynamic CRT, DLL dependencies). For a static Qt/FFmpeg build use `-DVCPKG_TARGET_TRIPLET=x64-windows-static` and
`-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>`.

## Installing / packaging

```
cmake --install build/windows-msvc --config Release --prefix dist
```

The install step runs `windeployqt` to copy the Qt runtime next to `MediaAnalyzeTool.exe`, and copies the FFmpeg/SRT DLLs
from the vcpkg tree. The result in `dist/bin` is a portable folder. For an installer, wrap it with WiX/Inno Setup/NSIS.

## MinGW (MSYS2 UCRT64) alternative

```
pacman -S mingw-w64-ucrt-x86_64-{toolchain,cmake,ninja,qt6-base,qt6-svg,ffmpeg,srt,gtest}
cmake --preset windows-mingw && cmake --build --preset windows-mingw
```

## Platform notes

* Sockets: Winsock2 is initialised once through `mats::platformNetworkInit()`; multicast joins use `IP_ADD_MEMBERSHIP` /
  `IP_ADD_SOURCE_MEMBERSHIP`; receive buffers default to 4 MiB (`SO_RCVBUF`).
* DVB tuner input: the Linux DVB API implementation does not exist on Windows. A BDA (DirectShow) implementation is a
  roadmap item; the `dvb://` scheme returns a clear "not implemented on this platform" error on Windows.
* NDI and SDI (DeckLink) require vendor SDKs that are not redistributable; enable `MATS_WITH_NDI` and point
  `NDI_SDK_DIR` at the SDK to build the NDI input (stub otherwise).
* High-DPI: Qt 6 scales automatically; for Qt 5 the application enables `Qt::AA_EnableHighDpiScaling`.
* Long paths / UTF-8: file paths are handled through `std::filesystem::u8path`; the console tools set the code page to UTF-8.
