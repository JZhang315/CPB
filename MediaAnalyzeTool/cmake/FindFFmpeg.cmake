# FindFFmpeg.cmake - locates FFmpeg components and creates imported targets FFmpeg::<component>
# plus an umbrella target FFmpeg::FFmpeg. Works with pkg-config (Linux/MSYS) and with vcpkg or
# a manual FFMPEG_ROOT layout (include/, lib/).
include(FindPackageHandleStandardArgs)

if(NOT FFmpeg_FIND_COMPONENTS)
  set(FFmpeg_FIND_COMPONENTS avcodec avformat avutil swscale swresample)
endif()

find_package(PkgConfig QUIET)

set(_ffmpeg_all_found TRUE)
set(FFMPEG_LIBRARIES)
set(FFMPEG_INCLUDE_DIRS)

foreach(_comp ${FFmpeg_FIND_COMPONENTS})
  set(_found FALSE)
  if(PkgConfig_FOUND)
    pkg_check_modules(PC_${_comp} QUIET lib${_comp})
  endif()
  find_path(FFmpeg_${_comp}_INCLUDE_DIR lib${_comp}/${_comp}.h
            HINTS ${PC_${_comp}_INCLUDEDIR} ${PC_${_comp}_INCLUDE_DIRS} ${FFMPEG_ROOT}/include $ENV{FFMPEG_ROOT}/include)
  find_library(FFmpeg_${_comp}_LIBRARY NAMES ${_comp} lib${_comp}
            HINTS ${PC_${_comp}_LIBDIR} ${PC_${_comp}_LIBRARY_DIRS} ${FFMPEG_ROOT}/lib $ENV{FFMPEG_ROOT}/lib)
  if(FFmpeg_${_comp}_INCLUDE_DIR AND FFmpeg_${_comp}_LIBRARY)
    set(_found TRUE)
    set(FFmpeg_${_comp}_FOUND TRUE)
    if(NOT TARGET FFmpeg::${_comp})
      add_library(FFmpeg::${_comp} UNKNOWN IMPORTED)
      set_target_properties(FFmpeg::${_comp} PROPERTIES
        IMPORTED_LOCATION "${FFmpeg_${_comp}_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${FFmpeg_${_comp}_INCLUDE_DIR}")
      if(PC_${_comp}_LIBRARIES)
        # pass transitive dependencies (e.g. -lx264 for static builds)
        set(_extra ${PC_${_comp}_LIBRARIES})
        list(REMOVE_ITEM _extra ${_comp})
        if(_extra)
          set_property(TARGET FFmpeg::${_comp} APPEND PROPERTY INTERFACE_LINK_LIBRARIES "${_extra}")
        endif()
        if(PC_${_comp}_LIBRARY_DIRS)
          set_property(TARGET FFmpeg::${_comp} APPEND PROPERTY INTERFACE_LINK_DIRECTORIES "${PC_${_comp}_LIBRARY_DIRS}")
        endif()
      endif()
    endif()
    list(APPEND FFMPEG_LIBRARIES FFmpeg::${_comp})
    list(APPEND FFMPEG_INCLUDE_DIRS ${FFmpeg_${_comp}_INCLUDE_DIR})
  else()
    set(FFmpeg_${_comp}_FOUND FALSE)
    if(NOT ${_comp} IN_LIST FFmpeg_FIND_OPTIONAL_COMPONENTS)
      set(_ffmpeg_all_found FALSE)
    endif()
  endif()
  mark_as_advanced(FFmpeg_${_comp}_INCLUDE_DIR FFmpeg_${_comp}_LIBRARY)
endforeach()

# optional components requested via OPTIONAL_COMPONENTS are not required
set(_required_components)
foreach(_comp ${FFmpeg_FIND_COMPONENTS})
  if(FFmpeg_FIND_REQUIRED_${_comp})
    list(APPEND _required_components FFmpeg_${_comp}_LIBRARY)
  endif()
endforeach()

if(FFMPEG_INCLUDE_DIRS)
  list(REMOVE_DUPLICATES FFMPEG_INCLUDE_DIRS)
endif()

find_package_handle_standard_args(FFmpeg REQUIRED_VARS FFMPEG_LIBRARIES HANDLE_COMPONENTS)

if(FFmpeg_FOUND AND NOT TARGET FFmpeg::FFmpeg)
  add_library(FFmpeg::FFmpeg INTERFACE IMPORTED)
  set_property(TARGET FFmpeg::FFmpeg PROPERTY INTERFACE_LINK_LIBRARIES ${FFMPEG_LIBRARIES})
  if(WIN32)
    set_property(TARGET FFmpeg::FFmpeg APPEND PROPERTY INTERFACE_LINK_LIBRARIES ws2_32 secur32 bcrypt)
  else()
    set_property(TARGET FFmpeg::FFmpeg APPEND PROPERTY INTERFACE_LINK_LIBRARIES m)
  endif()
endif()
