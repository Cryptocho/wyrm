cmake_minimum_required(VERSION 3.27)

set(_missing_asset_files)
foreach(_asset_path IN LISTS WYRM_REQUIRED_ASSETS)
  if(NOT EXISTS "${_asset_path}" OR IS_DIRECTORY "${_asset_path}")
    list(APPEND _missing_asset_files "${_asset_path}")
  endif()
endforeach()
if(_missing_asset_files)
  string(JOIN "\n  " _missing_asset_list ${_missing_asset_files})
  message("WYRM_ASSET_FIXTURES_MISSING: required GLB fixture(s) are missing:\n  ${_missing_asset_list}\nGenerate the default C1 meridian fixtures from the repository root with:\n  build/venv/bin/python tools/build_assets.py --blender blender --component meridian --tick-width 0.023 --output build/C1/standard\n  build/venv/bin/python tools/build_assets.py --blender blender --component meridian --tick-width 0.036 --output build/C1/wide\nThen rerun this CTest. For custom output locations, set WYRM_ASSET_TEST_NORMAL_GLB and WYRM_ASSET_TEST_WIDE_GLB when configuring.")
  return()
endif()

if(NOT DEFINED WYRM_SOURCE_DIR OR NOT EXISTS "${WYRM_SOURCE_DIR}/tests/run_vulkan_example.cmake")
  message(FATAL_ERROR "Wyrm asset test wrapper is unavailable; WYRM_SOURCE_DIR='${WYRM_SOURCE_DIR}'")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}"
    "-DWYRM_PROGRAM=${WYRM_PROGRAM}"
    "-DWYRM_ARGUMENTS=${WYRM_ARGUMENTS}"
    "-DWYRM_EXPECT_VALIDATION=${WYRM_EXPECT_VALIDATION}"
    -P "${WYRM_SOURCE_DIR}/tests/run_vulkan_example.cmake"
  RESULT_VARIABLE _test_result
  OUTPUT_VARIABLE _test_stdout
  ERROR_VARIABLE _test_stderr)
if(_test_stdout)
  message("${_test_stdout}")
endif()
if(_test_stderr)
  message("${_test_stderr}")
endif()
if(NOT "${_test_result}" STREQUAL "0")
  message(FATAL_ERROR "Wyrm asset test wrapper failed (${_test_result})")
endif()
