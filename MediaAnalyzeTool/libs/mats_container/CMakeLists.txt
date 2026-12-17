mats_add_library(mats_container
  SOURCES
    src/FileReader.cpp
    src/ContainerModel.cpp
    src/ContainerInspector.cpp
    src/IsobmffCodecConfig.cpp
    src/Isobmff.cpp
    src/IsobmffAnalyze.cpp
    src/Ebml.cpp
    src/Riff.cpp
    src/Mxf.cpp
  PUBLIC_DEPS mats::mats_core
)

mats_add_test(mats_container_tests
  SOURCES
    tests/model_tests.cpp
    tests/isobmff_tests.cpp
    tests/ebml_tests.cpp
    tests/riff_tests.cpp
    tests/corrupt_tests.cpp
  DEPS mats::mats_container)
