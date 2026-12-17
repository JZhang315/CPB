# mats_qc: black/freeze/silence detection, BS.1770-4 / EBU R128 loudness, A/V error detectors,
# JSON QC profiles and the QC engine. Depends on mats_core only (no FFmpeg, no Qt).
mats_add_library(mats_qc
  SOURCES
    src/LumaUtil.cpp
    src/WavFile.cpp
    src/BlackFrameDetector.cpp
    src/FreezeFrameDetector.cpp
    src/SilenceDetector.cpp
    src/LoudnessMeter.cpp
    src/AudioErrorDetector.cpp
    src/VideoErrorDetector.cpp
    src/AspectDetector.cpp
    src/QcProfile.cpp
    src/QcReport.cpp
    src/QcEngine.cpp
  PUBLIC_DEPS mats::mats_core
)

mats_add_test(mats_qc_tests
  SOURCES
    tests/test_util.h
    tests/wav_detector_tests.cpp
    tests/loudness_tests.cpp
    tests/profile_engine_tests.cpp
    tests/aspect_tests.cpp
  DEPS mats::mats_qc)
