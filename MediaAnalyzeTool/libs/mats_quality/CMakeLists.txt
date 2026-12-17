set(MATS_QUALITY_SOURCES
  src/Metrics.cpp
  src/MetricsNoRef.cpp
  src/FrameMetrics.cpp
  src/Process.cpp
  src/Vmaf.cpp
  src/QualityComparer.cpp
  src/ContentFeatures.cpp
)

set(MATS_QUALITY_PRIVATE_DEPS)
set(MATS_QUALITY_DEFINES)
if(MATS_WITH_VMAF AND TARGET PkgConfig::VMAF)
  list(APPEND MATS_QUALITY_PRIVATE_DEPS PkgConfig::VMAF)
  list(APPEND MATS_QUALITY_DEFINES MATS_WITH_VMAF=1)
endif()

mats_add_library(mats_quality
  SOURCES ${MATS_QUALITY_SOURCES}
  PUBLIC_DEPS mats::mats_core mats::mats_yuv Threads::Threads
  PRIVATE_DEPS ${MATS_QUALITY_PRIVATE_DEPS}
)
if(MATS_QUALITY_DEFINES)
  target_compile_definitions(mats_quality PRIVATE ${MATS_QUALITY_DEFINES})
endif()

mats_add_test(mats_quality_tests
  SOURCES tests/quality_tests.cpp
  DEPS mats::mats_quality)
