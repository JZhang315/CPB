# mats_media - FFmpeg wrapper (demux/decode/scale/probe). FFmpeg is a PRIVATE dependency: no FFmpeg header is
# included from the public headers.
if(NOT MATS_WITH_FFMPEG OR NOT TARGET FFmpeg::avcodec)
  message(STATUS "mats_media: FFmpeg not available - library not built")
  return()
endif()

mats_add_library(mats_media
  SOURCES
    src/FfmpegCommon.cpp
    src/FfmpegLog.cpp
    src/MediaProbe.cpp
    src/Demuxer.cpp
    src/VideoDecoder.cpp
    src/AudioDecoder.cpp
    src/MediaReader.cpp
    src/Scaler.cpp
    src/ImageWriter.cpp
    src/QualityRunner.cpp
  PUBLIC_DEPS mats::mats_core mats::mats_yuv mats::mats_quality Threads::Threads
  PRIVATE_DEPS FFmpeg::avformat FFmpeg::avcodec FFmpeg::avutil FFmpeg::swscale FFmpeg::swresample
)
if(TARGET FFmpeg::avfilter)
  target_link_libraries(mats_media PRIVATE FFmpeg::avfilter)
  target_compile_definitions(mats_media PRIVATE MATS_HAVE_AVFILTER=1)
endif()

mats_add_test(mats_media_tests
  SOURCES tests/media_tests.cpp
  DEPS mats::mats_media)
