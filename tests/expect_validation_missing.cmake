if(NOT DEFINED WYRM_PROGRAM OR NOT EXISTS "${WYRM_PROGRAM}")
  message(FATAL_ERROR "WYRM_PROGRAM must point to a built Vulkan example executable")
endif()

execute_process(
  COMMAND "${WYRM_PROGRAM}" --validation
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _stdout
  ERROR_VARIABLE _stderr)

if("${_result}" STREQUAL "0")
  message(FATAL_ERROR "Vulkan example unexpectedly succeeded without the required validation layer")
endif()

string(CONCAT _output "${_stdout}" "${_stderr}")
string(FIND "${_output}" "required Vulkan validation layer VK_LAYER_KHRONOS_validation is unavailable" _message_index)
if(_message_index EQUAL -1)
  message(FATAL_ERROR "Vulkan example failed for the wrong reason (${_result}):\n${_output}")
endif()

message(STATUS "Confirmed validation mode rejects a missing VK_LAYER_KHRONOS_validation layer")
