# mats_net - input sources (file, UDP/RTP multicast, SRT, HTTP/HLS/DASH, FFmpeg fallback, DVB) and QoS.
# Optional private dependencies: libsrt (MATS_WITH_SRT), OpenSSL (MATS_WITH_OPENSSL, auto-detected),
# FFmpeg (MATS_WITH_FFMPEG). None of them leak into the public headers.

set(MATS_NET_CORE_SOURCES
  src/Url.cpp
  src/NetUtil.cpp
  src/Interfaces.cpp
  src/InputSource.cpp
  src/SourceFactory.cpp
  src/FileSource.cpp
  src/TsUtil.cpp
  src/Rtp.cpp
  src/MdiMeter.cpp
  src/UdpSource.cpp
  src/RtpSource.cpp
  src/SrtSource.cpp
  src/NdiSource.cpp
  src/SdiSource.cpp
  src/NetworkMonitor.cpp
)
set(MATS_NET_HTTP_SOURCES
  src/HttpClient.cpp
  src/HttpSource.cpp
  src/HlsPlaylist.cpp
  src/HlsSource.cpp
)
set(MATS_NET_DASH_SOURCES
  src/DashMpd.cpp
  src/DashSource.cpp
  src/FfmpegSource.cpp
  src/DvbSource.cpp
)

mats_add_library(mats_net
  SOURCES ${MATS_NET_CORE_SOURCES} ${MATS_NET_HTTP_SOURCES} ${MATS_NET_DASH_SOURCES}
  PUBLIC_DEPS mats::mats_core
)

# ---- optional: OpenSSL for HTTPS (auto-detected; MATS_WITH_OPENSSL=OFF disables)
if(NOT DEFINED MATS_WITH_OPENSSL)
  find_package(OpenSSL QUIET)
  if(OpenSSL_FOUND)
    set(MATS_WITH_OPENSSL ON CACHE BOOL "Enable HTTPS via OpenSSL in mats_net")
  else()
    set(MATS_WITH_OPENSSL OFF CACHE BOOL "Enable HTTPS via OpenSSL in mats_net")
  endif()
elseif(MATS_WITH_OPENSSL)
  find_package(OpenSSL QUIET)
  if(NOT OpenSSL_FOUND)
    message(WARNING "OpenSSL not found - HTTPS disabled (MATS_WITH_OPENSSL=OFF)")
    set(MATS_WITH_OPENSSL OFF CACHE BOOL "Enable HTTPS via OpenSSL in mats_net" FORCE)
  endif()
endif()
if(MATS_WITH_OPENSSL AND OpenSSL_FOUND)
  target_link_libraries(mats_net PRIVATE OpenSSL::SSL OpenSSL::Crypto)
  target_compile_definitions(mats_net PRIVATE MATS_NET_HAVE_OPENSSL=1)
  if(WIN32)
    target_link_libraries(mats_net PRIVATE crypt32)
  endif()
endif()

# ---- optional: libsrt
# Two different libsrt builds in one process crash at exit once srt_startup() was called (duplicate
# static state). Some Linux distributions ship FFmpeg linked against "libsrt-gnutls.so.1.5" while the
# development package provides the OpenSSL flavour "libsrt.so.1.5". When libavformat (which ends up in
# the same process through mats_net / mats_media) already depends on a libsrt flavour, link that same
# library so only one copy is loaded. Headers are shared between the flavours (same API/ABI version).
set(MATS_NET_SRT_TARGET "")
if(MATS_WITH_SRT AND TARGET PkgConfig::SRT)
  set(MATS_NET_SRT_TARGET PkgConfig::SRT)
  if(UNIX AND NOT APPLE AND MATS_WITH_FFMPEG AND FFmpeg_avformat_LIBRARY AND CMAKE_OBJDUMP)
    get_filename_component(_mats_avf_real "${FFmpeg_avformat_LIBRARY}" REALPATH)
    execute_process(COMMAND "${CMAKE_OBJDUMP}" -p "${_mats_avf_real}"
                    OUTPUT_VARIABLE _mats_avf_dump ERROR_QUIET RESULT_VARIABLE _mats_avf_rc)
    set(_mats_avf_srt "")
    if(_mats_avf_rc EQUAL 0 AND _mats_avf_dump MATCHES "NEEDED[ \t]+(libsrt[^ \t\r\n]*\\.so[^ \t\r\n]*)")
      set(_mats_avf_srt "${CMAKE_MATCH_1}")
    endif()
    # SONAME of the libsrt found by the top level (pkg-config or find_library)
    set(_mats_srt_lib "")
    if(SRT_LINK_LIBRARIES)
      list(GET SRT_LINK_LIBRARIES 0 _mats_srt_lib)
    elseif(SRT_LIBRARY)
      set(_mats_srt_lib "${SRT_LIBRARY}")
    endif()
    set(_mats_srt_soname "")
    if(_mats_srt_lib AND EXISTS "${_mats_srt_lib}")
      get_filename_component(_mats_srt_real "${_mats_srt_lib}" REALPATH)
      execute_process(COMMAND "${CMAKE_OBJDUMP}" -p "${_mats_srt_real}"
                      OUTPUT_VARIABLE _mats_srt_dump ERROR_QUIET)
      if(_mats_srt_dump MATCHES "SONAME[ \t]+([^ \t\r\n]+)")
        set(_mats_srt_soname "${CMAKE_MATCH_1}")
      endif()
    endif()
    if(_mats_avf_srt AND _mats_srt_soname AND NOT _mats_avf_srt STREQUAL _mats_srt_soname)
      get_filename_component(_mats_avf_dir "${_mats_avf_real}" DIRECTORY)
      find_file(MATS_NET_SRT_FFMPEG_FLAVOUR "${_mats_avf_srt}"
                HINTS "${_mats_avf_dir}" PATHS /usr/lib /usr/local/lib NO_DEFAULT_PATH)
      if(MATS_NET_SRT_FFMPEG_FLAVOUR)
        add_library(mats_net_srt_ffmpeg_flavour UNKNOWN IMPORTED)
        get_target_property(_mats_srt_inc PkgConfig::SRT INTERFACE_INCLUDE_DIRECTORIES)
        set_target_properties(mats_net_srt_ffmpeg_flavour PROPERTIES
                              IMPORTED_LOCATION "${MATS_NET_SRT_FFMPEG_FLAVOUR}")
        if(_mats_srt_inc)
          set_target_properties(mats_net_srt_ffmpeg_flavour PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${_mats_srt_inc}")
        endif()
        set(MATS_NET_SRT_TARGET mats_net_srt_ffmpeg_flavour)
        message(STATUS "mats_net: libavformat uses ${_mats_avf_srt} (found ${_mats_srt_soname}) - "
                       "linking ${MATS_NET_SRT_FFMPEG_FLAVOUR} to avoid two libsrt copies in one process")
      else()
        message(WARNING "mats_net: libavformat links ${_mats_avf_srt} but SRT resolved to ${_mats_srt_soname}; "
                        "two libsrt copies in one process may crash at exit")
      endif()
    endif()
  endif()
  target_link_libraries(mats_net PRIVATE ${MATS_NET_SRT_TARGET})
  target_compile_definitions(mats_net PRIVATE MATS_NET_HAVE_SRT=1)
endif()

# ---- optional: FFmpeg (libavformat remux fallback for rtmp/rtsp/rist/...)
if(MATS_WITH_FFMPEG AND TARGET FFmpeg::FFmpeg)
  target_link_libraries(mats_net PRIVATE FFmpeg::FFmpeg)
  target_compile_definitions(mats_net PRIVATE MATS_NET_HAVE_FFMPEG=1)
endif()

# ---- optional: NDI (no SDK integrated yet - stub only)
if(MATS_WITH_NDI)
  target_compile_definitions(mats_net PRIVATE MATS_NET_HAVE_NDI=1)
endif()

# ---- Linux DVB API
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  include(CheckIncludeFile)
  check_include_file("linux/dvb/frontend.h" MATS_NET_HAVE_LINUX_DVB_H)
  if(MATS_NET_HAVE_LINUX_DVB_H)
    target_compile_definitions(mats_net PRIVATE MATS_NET_HAVE_LINUX_DVB=1)
  endif()
endif()

message(STATUS "mats_net: OpenSSL=${MATS_WITH_OPENSSL} SRT=${MATS_WITH_SRT} FFmpeg=${MATS_WITH_FFMPEG} NDI=${MATS_WITH_NDI}")

# ---- tests
set(MATS_NET_TEST_SOURCES
  tests/url_tests.cpp
  tests/file_source_tests.cpp
  tests/udp_rtp_tests.cpp
  tests/mdi_tests.cpp
  tests/srt_tests.cpp
  tests/monitor_tests.cpp
  tests/http_hls_tests.cpp
  tests/dash_tests.cpp
  tests/ffmpeg_tests.cpp
)
mats_add_test(mats_net_tests
  SOURCES ${MATS_NET_TEST_SOURCES}
  DEPS mats::mats_net)
if(TARGET mats_net_tests)
  if(MATS_NET_SRT_TARGET)
    target_link_libraries(mats_net_tests PRIVATE ${MATS_NET_SRT_TARGET})
    target_compile_definitions(mats_net_tests PRIVATE MATS_NET_HAVE_SRT=1)
  endif()
  if(MATS_WITH_OPENSSL AND OpenSSL_FOUND)
    target_compile_definitions(mats_net_tests PRIVATE MATS_NET_HAVE_OPENSSL=1)
  endif()
endif()
