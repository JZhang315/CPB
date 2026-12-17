cmake_minimum_required(VERSION 3.21)
project(CPBAnalyzer VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

option(CPB_BUILD_GUI "Build the Qt GUI" ON)

# ----------------------------------------------------------------------------- FFmpeg
# Windows: point FFMPEG_DIR at an FFmpeg "shared" dev package (include/, lib/*.lib, bin/*.dll),
#          e.g. third_party/ffmpeg (unzipped ffmpeg-n9.1-latest-win64-lgpl-shared-9.1.zip).
# Linux:   uses pkg-config.
set(FFMPEG_DIR "${CMAKE_SOURCE_DIR}/third_party/ffmpeg" CACHE PATH "FFmpeg dev package root")
if(WIN32 OR EXISTS "${FFMPEG_DIR}/include/libavformat/avformat.h")
    find_path(FFMPEG_INCLUDE_DIR libavformat/avformat.h HINTS "${FFMPEG_DIR}/include" REQUIRED)
    foreach(lib avformat avcodec avutil swscale)
        find_library(FFMPEG_${lib}_LIB NAMES ${lib} HINTS "${FFMPEG_DIR}/lib" REQUIRED)
        list(APPEND FFMPEG_LIBS ${FFMPEG_${lib}_LIB})
    endforeach()
    add_library(ffmpeg INTERFACE)
    target_include_directories(ffmpeg INTERFACE ${FFMPEG_INCLUDE_DIR})
    target_link_libraries(ffmpeg INTERFACE ${FFMPEG_LIBS})
    set(FFMPEG_BIN_DIR "${FFMPEG_DIR}/bin")
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswscale)
    add_library(ffmpeg INTERFACE)
    target_link_libraries(ffmpeg INTERFACE PkgConfig::FFMPEG)
endif()

# ----------------------------------------------------------------------------- core
add_library(cpbcore STATIC
    src/core/BitReader.h
    src/core/StreamModel.h
    src/core/CodecParser.h      src/core/CodecParser.cpp
    src/core/H264Parser.h       src/core/H264Parser.cpp
    src/core/H265Parser.h       src/core/H265Parser.cpp
    src/core/H266Parser.h       src/core/H266Parser.cpp
    src/core/Analysis.h         src/core/Analysis.cpp
    src/core/MediaInfo.h        src/core/MediaInfo.cpp
    src/core/Session.h          src/core/Session.cpp
    src/core/TsReceiver.h       src/core/TsReceiver.cpp
    src/core/PictureDecoder.h   src/core/PictureDecoder.cpp
)
target_include_directories(cpbcore PUBLIC src/core)
target_link_libraries(cpbcore PUBLIC ffmpeg)
if(WIN32)
    target_link_libraries(cpbcore PUBLIC ws2_32)
endif()
if(MSVC)
    target_compile_options(cpbcore PUBLIC /W3 /utf-8 /permissive- /Zc:__cplusplus)
    target_compile_definitions(cpbcore PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
    target_compile_options(cpbcore PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

add_executable(cpbcli src/cli/main.cpp)
target_link_libraries(cpbcli PRIVATE cpbcore)

# test sender (RTP / UDP-TS) built on libavformat - replaces the ffmpeg executable in tests
add_executable(cpbsend src/tools/cpbsend.cpp)
target_link_libraries(cpbsend PRIVATE ffmpeg)

# ----------------------------------------------------------------------------- GUI
if(CPB_BUILD_GUI)
    find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Svg)
    qt_standard_project_setup()
    add_executable(CPBAnalyzer WIN32
        src/app/main.cpp
        src/app/Theme.h             src/app/Theme.cpp
        src/app/Icons.h             src/app/Icons.cpp
        src/app/Widgets.h           src/app/Widgets.cpp
        src/app/ChartWidget.h       src/app/ChartWidget.cpp
        src/app/AnalyzerController.h src/app/AnalyzerController.cpp
        src/app/Pages.h             src/app/Pages.cpp
        src/app/MediaInfoPage.h     src/app/MediaInfoPage.cpp
        src/app/GopStrip.h          src/app/GopStrip.cpp
        src/app/FilmStrip.h         src/app/FilmStrip.cpp
        src/app/AnalysisDialog.h    src/app/AnalysisDialog.cpp
        src/app/Splash.h            src/app/Splash.cpp
        src/app/PictureDock.h       src/app/PictureDock.cpp
        src/app/MediaPlayer.h       src/app/MediaPlayer.cpp
        src/app/PlayerPage.h        src/app/PlayerPage.cpp
        src/app/MainWindow.h        src/app/MainWindow.cpp
        src/app/app.rc
    )
    target_link_libraries(CPBAnalyzer PRIVATE cpbcore Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg)
    if(WIN32)
        # copy FFmpeg DLLs next to the executable
        file(GLOB FFMPEG_DLLS "${FFMPEG_BIN_DIR}/*.dll")
        foreach(dll ${FFMPEG_DLLS})
            add_custom_command(TARGET CPBAnalyzer POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${dll}" "$<TARGET_FILE_DIR:CPBAnalyzer>")
        endforeach()
        # run windeployqt for Qt runtime
        find_program(WINDEPLOYQT windeployqt HINTS "${Qt6_DIR}/../../../bin" "${QT_DIR}/bin")
        if(WINDEPLOYQT)
            add_custom_command(TARGET CPBAnalyzer POST_BUILD
                COMMAND "${WINDEPLOYQT}" --no-translations --no-system-d3d-compiler --no-opengl-sw
                        "$<TARGET_FILE:CPBAnalyzer>")
        endif()
    endif()
endif()

if(WIN32)
    file(GLOB FFMPEG_DLLS_CLI "${FFMPEG_BIN_DIR}/*.dll")
    foreach(dll ${FFMPEG_DLLS_CLI})
        add_custom_command(TARGET cpbcli POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${dll}" "$<TARGET_FILE_DIR:cpbcli>")
        add_custom_command(TARGET cpbsend POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${dll}" "$<TARGET_FILE_DIR:cpbsend>")
    endforeach()
endif()
