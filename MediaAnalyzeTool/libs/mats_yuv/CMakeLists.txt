mats_add_library(mats_yuv
  SOURCES
    src/YuvFormat.cpp
    src/YuvReader.cpp
    src/YuvWriter.cpp
    src/YuvFrameSource.cpp
    src/YuvConvert.cpp
    src/YuvDiff.cpp
  PUBLIC_DEPS mats::mats_core
)

mats_add_test(mats_yuv_tests
  SOURCES tests/yuv_tests.cpp
  DEPS mats::mats_yuv)
