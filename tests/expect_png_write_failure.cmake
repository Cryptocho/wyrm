if(NOT DEFINED WYRM_PROGRAM OR NOT EXISTS "${WYRM_PROGRAM}")
  message(FATAL_ERROR "WYRM_PROGRAM must point to a built screenshot-capable executable")
endif()
if(NOT DEFINED WYRM_OUTPUT_PATH OR WYRM_OUTPUT_PATH STREQUAL "")
  message(FATAL_ERROR "WYRM_OUTPUT_PATH must name the output directory used to provoke a PNG failure")
endif()
separate_arguments(_arguments NATIVE_COMMAND "${WYRM_ARGUMENTS}")

file(REMOVE_RECURSE "${WYRM_OUTPUT_PATH}")
file(MAKE_DIRECTORY "${WYRM_OUTPUT_PATH}")
execute_process(COMMAND "${WYRM_PROGRAM}" ${_arguments} --screenshot "${WYRM_OUTPUT_PATH}"
  RESULT_VARIABLE _result OUTPUT_VARIABLE _stdout ERROR_VARIABLE _stderr)
set(_output "${_stdout}\n${_stderr}")

if("${_result}" STREQUAL "0")
  message(FATAL_ERROR "PNG output to a directory unexpectedly succeeded")
endif()

string(FIND "${_output}" "failed to open PNG output" _message_index)
if(_message_index EQUAL -1)
  message(FATAL_ERROR "PNG output failed for an unexpected reason (${_result}):\n${_output}")
endif()

file(REMOVE_RECURSE "${WYRM_OUTPUT_PATH}")
message(STATUS "Confirmed PNG output errors are reported to the caller")
