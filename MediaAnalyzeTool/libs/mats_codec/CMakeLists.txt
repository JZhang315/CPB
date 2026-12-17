# mats_codec: elementary-stream syntax parsers (no FFmpeg, no Qt).
mats_add_library(mats_codec
  SOURCES
    src/CodecId.cpp
    src/CodecCommon.cpp
    src/PictureInfo.cpp
    src/Nal.cpp
    src/H264Parser.cpp
    src/HevcParser.cpp
    src/VvcParser.cpp
    src/Mpeg2VideoParser.cpp
    src/Av1Parser.cpp
    src/AudioEsParser.cpp
    src/VideoEsAnalyzer.cpp
    src/Vp9Parser.cpp
    src/Avs3Parser.cpp
    # stream viewer / DPB / HRD / stream statistics
    src/SyntaxTraceCore.cpp
    src/SyntaxTraceH264.cpp
    src/SyntaxTraceHevc.cpp
    src/SyntaxTraceMpeg2.cpp
    src/SyntaxTraceAv1.cpp
    src/SyntaxTraceVvc.cpp
    src/StreamStats.cpp
    src/DpbCommon.cpp
    src/DpbH264.cpp
    src/DpbHevc.cpp
    src/HrdBuffer.cpp
    src/VideoEsAnalyzerExt.cpp
    # HEVC block level parser (CABAC slice data: CTU/CU/PU/TU, MVs, QP, SAO)
    src/HevcCabac.cpp
    src/HevcSliceData.cpp
    src/HevcMvDerivation.cpp
    src/HevcBlockInfo.cpp
    src/HevcBlockParser.cpp
  PUBLIC_DEPS mats::mats_core
)

mats_add_test(mats_codec_tests
  SOURCES
    tests/nal_tests.cpp
    tests/h264_tests.cpp
    tests/hevc_tests.cpp
    tests/vvc_tests.cpp
    tests/mpeg2_tests.cpp
    tests/av1_tests.cpp
    tests/audio_tests.cpp
    tests/analyzer_tests.cpp
    tests/vp9_tests.cpp
    tests/avs3_tests.cpp
    tests/syntax_trace_tests.cpp
    tests/dpb_tests.cpp
    tests/hrd_stats_tests.cpp
  DEPS mats::mats_codec)
# small committed fixtures (VP9 IVF + ffmpeg trace_headers reference tables)
if(TARGET mats_codec_tests)
  target_compile_definitions(mats_codec_tests PRIVATE MATS_CODEC_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
endif()

# ---- H.264 macroblock level parser (H264Block*: CAVLC / CABAC slice data, MVs, QP, statistics, overlays)
if(TARGET mats_codec)
  target_sources(mats_codec PRIVATE
    src/H264CabacTables.cpp
    src/H264Cabac.cpp
    src/H264Cavlc.cpp
    src/H264SliceData.cpp
    src/H264MvPred.cpp
    src/H264RefPics.cpp
    src/H264BlockOutput.cpp
    src/H264BlockParser.cpp)
endif()
if(TARGET mats_codec_tests)
  target_sources(mats_codec_tests PRIVATE tests/h264_block_tests.cpp)
  target_compile_definitions(mats_codec_tests PRIVATE
    MATS_H264BLK_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/h264blk")
endif()
# Exact MV / QP cross-check against libavcodec (flags2 +export_mvs, venc_params) through mats_media. mats_codec itself
# never depends on FFmpeg. mats_media is configured after mats_codec, hence the deferred call at the top level.
set_property(GLOBAL PROPERTY MATS_H264BLK_CODEC_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
function(mats_codec_add_h264_ffmpeg_tests)
  get_property(_dir GLOBAL PROPERTY MATS_H264BLK_CODEC_DIR)
  if(MATS_BUILD_TESTS AND TARGET mats_media AND TARGET mats_codec AND TARGET GTest::gtest)
    add_executable(mats_codec_h264_ffmpeg_tests "${_dir}/tests/h264_block_ffmpeg_tests.cpp")
    target_link_libraries(mats_codec_h264_ffmpeg_tests PRIVATE mats::flags mats::mats_codec mats::mats_media
      GTest::gtest GTest::gtest_main)
    target_compile_definitions(mats_codec_h264_ffmpeg_tests PRIVATE
      MATS_TESTDATA_DIR="${CMAKE_SOURCE_DIR}/testdata"
      MATS_H264BLK_TEST_DATA_DIR="${_dir}/tests/data/h264blk")
    set_target_properties(mats_codec_h264_ffmpeg_tests PROPERTIES FOLDER "tests")
    add_test(NAME mats_codec_h264_ffmpeg_tests COMMAND mats_codec_h264_ffmpeg_tests)
  endif()
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL mats_codec_add_h264_ffmpeg_tests)

# ---- HEVC block level parser tests (fixtures: tests/data/hevcblk, x265 encodes of testsrc2; see generate.sh)
if(TARGET mats_codec_tests)
  target_sources(mats_codec_tests PRIVATE tests/hevc_block_tests.cpp)
  target_compile_definitions(mats_codec_tests PRIVATE
    MATS_HEVCBLK_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/hevcblk")
endif()
