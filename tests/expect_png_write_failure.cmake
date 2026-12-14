if(NOT DEFINED WYRM_PROGRAM OR NOT EXISTS "${WYRM_PROGRAM}")
  message(FATAL_ERROR "WYRM_PROGRAM must point to the built headless executable")
endif()

execute_process(
  COMMAND "${WYRM_PROGRAM}" --no-validation --screenshot /dev/full
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _stdout
  ERROR_VARIABLE _stderr)

if("${_result}" STREQUAL "0")
  message(FATAL_ERROR "PNG output to /dev/full unexpectedly succeeded")
endif()

string(CONCAT _output "${_stdout}" "${_stderr}")
string(FIND "${_output}" "failed to write PNG: /dev/full" _message_index)
if(_message_index EQUAL -1)
  message(FATAL_ERROR "PNG write failed for an unexpected reason (${_result}):\n${_output}")
endif()

message(STATUS "Confirmed PNG output errors are reported to the caller")
