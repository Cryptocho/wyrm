if(NOT DEFINED WYRM_PROGRAM OR NOT EXISTS "${WYRM_PROGRAM}")
  message(FATAL_ERROR "WYRM_PROGRAM must point to the built headless executable")
endif()

execute_process(
  COMMAND "${WYRM_PROGRAM}" --screenshot ""
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _stdout
  ERROR_VARIABLE _stderr)

if("${_result}" STREQUAL "0")
  message(FATAL_ERROR "headless executable unexpectedly accepted an empty screenshot path")
endif()

string(CONCAT _output "${_stdout}" "${_stderr}")
string(FIND "${_output}" "--screenshot path must not be empty" _message_index)
if(_message_index EQUAL -1)
  message(FATAL_ERROR "empty screenshot path failed for an unexpected reason (${_result}):\n${_output}")
endif()

message(STATUS "Confirmed an explicitly empty screenshot path is rejected")
