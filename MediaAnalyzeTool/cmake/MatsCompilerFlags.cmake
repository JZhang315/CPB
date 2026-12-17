# Common compiler settings applied through an interface target `mats_flags`.
add_library(mats_flags INTERFACE)
add_library(mats::flags ALIAS mats_flags)

if(MSVC)
  target_compile_options(mats_flags INTERFACE /W4 /permissive- /Zc:__cplusplus /utf-8 /MP /EHsc /bigobj)
  target_compile_definitions(mats_flags INTERFACE
    _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601 UNICODE _UNICODE)
  if(MATS_WARNINGS_AS_ERRORS)
    target_compile_options(mats_flags INTERFACE /WX)
  endif()
else()
  target_compile_options(mats_flags INTERFACE -Wall -Wextra -Wpedantic -Wno-unused-parameter -Wno-missing-field-initializers)
  if(MATS_WARNINGS_AS_ERRORS)
    target_compile_options(mats_flags INTERFACE -Werror)
  endif()
endif()

if(WIN32)
  target_link_libraries(mats_flags INTERFACE ws2_32 iphlpapi)
endif()


# helper: mats_add_library(<name> SOURCES ... PUBLIC_DEPS ... PRIVATE_DEPS ...)
function(mats_add_library name)
  cmake_parse_arguments(ARG "" "" "SOURCES;PUBLIC_DEPS;PRIVATE_DEPS;DEFINES" ${ARGN})
  add_library(${name} STATIC ${ARG_SOURCES})
  add_library(mats::${name} ALIAS ${name})
  target_include_directories(${name} PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
  target_link_libraries(${name} PUBLIC mats::flags ${ARG_PUBLIC_DEPS} PRIVATE ${ARG_PRIVATE_DEPS})
  if(ARG_DEFINES)
    target_compile_definitions(${name} PUBLIC ${ARG_DEFINES})
  endif()
  set_target_properties(${name} PROPERTIES FOLDER "libs")
endfunction()

# helper: mats_add_test(<name> SOURCES ... DEPS ...)  -> gtest executable registered with ctest.
# Tests receive MATS_TESTDATA_DIR (absolute path of <repo>/testdata) as a compile definition.
function(mats_add_test name)
  if(NOT MATS_BUILD_TESTS)
    return()
  endif()
  cmake_parse_arguments(ARG "" "" "SOURCES;DEPS" ${ARGN})
  add_executable(${name} ${ARG_SOURCES})
  target_link_libraries(${name} PRIVATE mats::flags ${ARG_DEPS} GTest::gtest GTest::gtest_main)
  target_compile_definitions(${name} PRIVATE MATS_TESTDATA_DIR="${CMAKE_SOURCE_DIR}/testdata")
  set_target_properties(${name} PROPERTIES FOLDER "tests")
  add_test(NAME ${name} COMMAND ${name})
endfunction()
