# CTest helper for the CLI smoke tests: runs TOOL with ARGS ("|" separated), then checks that the exit code is
# one of EXPECT (";"/"," separated, default 0) and that stdout+stderr match REGEX (optional).
#   cmake -DTOOL=<exe> -DARGS="a|b|c" -DEXPECT=0 -DREGEX=<regex> -P RunSmoke.cmake
if(NOT TOOL)
  message(FATAL_ERROR "RunSmoke: TOOL not set")
endif()
set(_args)
if(ARGS)
  string(REPLACE "|" ";" _args "${ARGS}")
endif()
if(NOT DEFINED EXPECT OR EXPECT STREQUAL "")
  set(EXPECT 0)
endif()
string(REPLACE "," ";" EXPECT "${EXPECT}")

execute_process(COMMAND "${TOOL}" ${_args}
                RESULT_VARIABLE _rc
                OUTPUT_VARIABLE _out
                ERROR_VARIABLE _err)
message("${_out}")
if(_err)
  message("stderr:\n${_err}")
endif()
list(FIND EXPECT "${_rc}" _idx)
if(_idx LESS 0)
  message(FATAL_ERROR "RunSmoke: exit code ${_rc}, expected one of: ${EXPECT}")
endif()
if(REGEX)
  if(NOT "${_out}${_err}" MATCHES "${REGEX}")
    message(FATAL_ERROR "RunSmoke: output does not match '${REGEX}'")
  endif()
endif()
