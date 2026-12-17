@echo off
rem ---------------------------------------------------------------------------
rem  CPB Analyzer - Windows build (Visual Studio 2022, Qt 6 msvc2022_64, FFmpeg shared)
rem  Produces build\CPBAnalyzer.sln and build\Release\CPBAnalyzer.exe
rem ---------------------------------------------------------------------------
setlocal
cd /d "%~dp0"
if "%QT_DIR%"=="" set QT_DIR=C:\Qt\6.12.1\msvc2022_64
set CMAKE_EXE=cmake
where cmake >nul 2>nul || set CMAKE_EXE=C:\Qt\Tools\CMake_64\bin\cmake.exe

if not exist third_party\ffmpeg\include\libavformat\avformat.h (
    echo [!] FFmpeg development package not found.
    echo     Unzip ffmpeg-nX.Y-latest-win64-lgpl-shared-X.Y.zip ^(BtbN builds^) so that
    echo     third_party\ffmpeg\include, third_party\ffmpeg\lib and third_party\ffmpeg\bin exist.
    exit /b 1
)

"%CMAKE_EXE%" -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH="%QT_DIR%" || exit /b 1
"%CMAKE_EXE%" --build build --config Release --parallel || exit /b 1
echo.
echo Build OK:  build\Release\CPBAnalyzer.exe   (solution: build\CPBAnalyzer.sln)
