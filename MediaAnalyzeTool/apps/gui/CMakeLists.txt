# MediaAnalyzeTool - Qt Widgets GUI application.
# Qt 5.15 and Qt 6 compatible. Links mats_core plus every analysis library that is configured; optional ones
# (mats_media needs FFmpeg) are announced to the code as MATS_GUI_HAVE_<LIB>=1 so modules can #if around them.
cmake_minimum_required(VERSION 3.21)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets Network Concurrent)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets Network Concurrent OPTIONAL_COMPONENTS Svg)
message(STATUS "MATS GUI: using Qt ${Qt${QT_VERSION_MAJOR}_VERSION}")
if(TARGET Qt${QT_VERSION_MAJOR}::Svg)
  set(MATS_GUI_HAVE_QTSVG 1)
  message(STATUS "MATS GUI: QtSvg found - icons rendered with QSvgRenderer")
else()
  set(MATS_GUI_HAVE_QTSVG 0)
  message(STATUS "MATS GUI: QtSvg not found - icons rendered through the SVG image format plugin if present")
endif()

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC OFF)

string(TIMESTAMP MATS_BUILD_DATE "%Y-%m-%d %H:%M UTC" UTC)

set(MATS_GUI_APP_SOURCES
  src/main.cpp
  src/app/Application.h
  src/app/Application.cpp
  src/app/MainWindow.h
  src/app/MainWindow.cpp
  src/app/ModuleWidget.h
  src/app/ModuleWidget.cpp
  src/app/ModuleRegistry.h
  src/app/ModuleRegistry.cpp
  src/app/QtEventBridge.h
  src/app/QtEventBridge.cpp
  src/app/LogBridge.h
  src/app/LogBridge.cpp
  src/app/ThemeManager.h
  src/app/ThemeManager.cpp
  src/app/Icons.h
  src/app/Icons.cpp
  src/app/JsonConvert.h
  src/app/JsonConvert.cpp
  src/app/QtCompat.h
  src/app/SettingsKeys.h
  src/app/DummyData.h
  src/app/DummyData.cpp
  src/app/OpenUrlDialog.h
  src/app/OpenUrlDialog.cpp
  src/app/PreferencesDialog.h
  src/app/PreferencesDialog.cpp
  src/app/AboutDialog.h
  src/app/AboutDialog.cpp
)

# Widgets and modules are collected per directory so that modules can grow (new files under
# src/modules/<name>/...) and new modules can be added without touching this file. A new module only
# needs its directory under src/modules/ and one line in src/app/ModuleRegistry.cpp.
file(GLOB_RECURSE MATS_GUI_WIDGET_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/*.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/*.cpp")

file(GLOB_RECURSE MATS_GUI_MODULE_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/modules/*.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/modules/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/*.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/*.cpp")

set(MATS_GUI_RESOURCES resources/resources.qrc)

# Windows resources (icon + version info). The .ico is generated from resources/icons/app.svg by
# tools/make_icon.sh (ImageMagick) or tools/make_icon.py; the .rc is only added when the icon exists.
set(MATS_GUI_WIN_RESOURCES)
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/win/app.ico")
  list(APPEND MATS_GUI_WIN_RESOURCES resources/win/app.rc)
endif()

add_executable(MediaAnalyzeTool WIN32
  ${MATS_GUI_APP_SOURCES}
  ${MATS_GUI_WIDGET_SOURCES}
  ${MATS_GUI_MODULE_SOURCES}
  ${MATS_GUI_RESOURCES}
  ${MATS_GUI_WIN_RESOURCES}
)

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES
  ${MATS_GUI_APP_SOURCES} ${MATS_GUI_WIDGET_SOURCES} ${MATS_GUI_MODULE_SOURCES} ${MATS_GUI_RESOURCES})

target_include_directories(MediaAnalyzeTool PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_link_libraries(MediaAnalyzeTool PRIVATE
  mats::flags
  mats::mats_core
  Qt${QT_VERSION_MAJOR}::Widgets
  Qt${QT_VERSION_MAJOR}::Network
  Qt${QT_VERSION_MAJOR}::Concurrent
  $<$<BOOL:${MATS_GUI_HAVE_QTSVG}>:Qt${QT_VERSION_MAJOR}::Svg>
)

# Analysis libraries. Optional ones (FFmpeg-backed mats_media, ST 2110) are linked when their targets exist and
# announced to the code with MATS_GUI_HAVE_<LIB>=1 so modules can #if around them.
foreach(_lib mats_ts mats_codec mats_quality mats_yuv mats_qc mats_monitor mats_net mats_container mats_media mats_st2110)
  if(TARGET ${_lib})
    target_link_libraries(MediaAnalyzeTool PRIVATE mats::${_lib})
    string(TOUPPER ${_lib} _LIBU)
    string(REPLACE "MATS_" "" _LIBU ${_LIBU})
    target_compile_definitions(MediaAnalyzeTool PRIVATE MATS_GUI_HAVE_${_LIBU}=1)
  endif()
endforeach()

target_compile_definitions(MediaAnalyzeTool PRIVATE
  MATS_VERSION_STRING="${PROJECT_VERSION}"
  MATS_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
  MATS_VERSION_MINOR=${PROJECT_VERSION_MINOR}
  MATS_VERSION_PATCH=${PROJECT_VERSION_PATCH}
  MATS_BUILD_DATE="${MATS_BUILD_DATE}"
  MATS_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
  MATS_BUILD_TYPE="$<CONFIG>"
  MATS_WITH_FFMPEG=$<BOOL:${MATS_WITH_FFMPEG}>
  MATS_WITH_SRT=$<BOOL:${MATS_WITH_SRT}>
  MATS_WITH_VMAF=$<BOOL:${MATS_WITH_VMAF}>
  MATS_WITH_NDI=$<BOOL:${MATS_WITH_NDI}>
  MATS_GUI_HAVE_QTSVG=${MATS_GUI_HAVE_QTSVG}
  QT_NO_EMIT                       # mats::EventBus::emit() clashes with Qt's emit macro: use Q_EMIT
  QT_DEPRECATED_WARNINGS
  QT_DISABLE_DEPRECATED_BEFORE=0x050F00
)

set_target_properties(MediaAnalyzeTool PROPERTIES
  FOLDER "apps"
  OUTPUT_NAME "MediaAnalyzeTool"
  MACOSX_BUNDLE OFF
)

# ---------------------------------------------------------------- install
include(GNUInstallDirs)
install(TARGETS MediaAnalyzeTool
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  BUNDLE  DESTINATION .)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/profiles" DESTINATION ${CMAKE_INSTALL_DATADIR}/mats OPTIONAL)

if(WIN32)
  # Locate windeployqt next to the Qt tools and run it against the installed executable.
  get_target_property(_mats_qmake Qt${QT_VERSION_MAJOR}::qmake IMPORTED_LOCATION)
  if(_mats_qmake)
    get_filename_component(_mats_qt_bin_dir "${_mats_qmake}" DIRECTORY)
  endif()
  find_program(MATS_WINDEPLOYQT_EXECUTABLE
    NAMES windeployqt windeployqt6 windeployqt.exe windeployqt6.exe
    HINTS "${_mats_qt_bin_dir}" "${QT_DIR}/../../../bin" "${Qt${QT_VERSION_MAJOR}_DIR}/../../../bin"
          "${Qt${QT_VERSION_MAJOR}_DIR}/../../../tools/Qt${QT_VERSION_MAJOR}/bin")
  if(MATS_WINDEPLOYQT_EXECUTABLE)
    message(STATUS "MATS GUI: windeployqt found at ${MATS_WINDEPLOYQT_EXECUTABLE} (runs at install time)")
    install(CODE "
      message(STATUS \"Running windeployqt on \${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/MediaAnalyzeTool.exe\")
      execute_process(COMMAND \"${MATS_WINDEPLOYQT_EXECUTABLE}\"
                              --no-translations --no-system-d3d-compiler --no-opengl-sw
                              --$<IF:$<CONFIG:Debug>,debug,release>
                              \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/MediaAnalyzeTool.exe\"
                      RESULT_VARIABLE _wdq_result)
      if(NOT _wdq_result EQUAL 0)
        message(WARNING \"windeployqt failed with code \${_wdq_result}\")
      endif()
    ")
  else()
    message(STATUS "MATS GUI: windeployqt not found - Qt runtime must be deployed manually")
  endif()
endif()
