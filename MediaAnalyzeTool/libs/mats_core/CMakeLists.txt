mats_add_library(mats_core
  SOURCES
    src/Platform.cpp
    src/Bytes.cpp
    src/StringUtil.cpp
    src/Time.cpp
    src/BitReader.cpp
    src/Crc32.cpp
    src/Json.cpp
    src/Xml.cpp
    src/Log.cpp
    src/Event.cpp
    src/Frame.cpp
    src/Csv.cpp
    src/FileUtil.cpp
    src/FrameSource.cpp
  PUBLIC_DEPS Threads::Threads
)

mats_add_test(mats_core_tests
  SOURCES tests/core_tests.cpp
  DEPS mats::mats_core)
