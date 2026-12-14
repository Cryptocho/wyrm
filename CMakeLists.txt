cmake_minimum_required(VERSION 3.27)
project(Wyrm VERSION 0.1.0 LANGUAGES C CXX)

include(CTest)

option(WYRM_BUILD_HEADLESS "Build the Vulkan/LVK offscreen graphics slice" OFF)
option(WYRM_ENABLE_VALIDATION "Run headless tests with VK_LAYER_KHRONOS_validation" OFF)
set(WYRM_SOURCE_CACHE_DIR "$ENV{WYRM_SOURCE_CACHE_DIR}" CACHE PATH
    "Optional directory containing the pinned source archives for offline builds")
set(WYRM_RADEON_ICD "" CACHE FILEPATH "Optional Radeon Vulkan ICD manifest used by CTest")
set(WYRM_LAVAPIPE_ICD "" CACHE FILEPATH "Optional Lavapipe Vulkan ICD manifest used by CTest")

function(wyrm_enable_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endfunction()

add_library(wyrm_core STATIC src/core/fixed_step_clock.cpp)
add_library(wyrm::core ALIAS wyrm_core)
target_compile_features(wyrm_core PUBLIC cxx_std_20)
target_include_directories(wyrm_core PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
wyrm_enable_warnings(wyrm_core)

if(WYRM_ENABLE_VALIDATION AND NOT WYRM_BUILD_HEADLESS)
  message(FATAL_ERROR "WYRM_ENABLE_VALIDATION requires WYRM_BUILD_HEADLESS=ON")
endif()

if(WYRM_BUILD_HEADLESS)
  find_package(Vulkan 1.4.363 REQUIRED)
  find_package(glslang CONFIG REQUIRED)
  find_program(WYRM_SLANGC_EXECUTABLE NAMES slangc REQUIRED)
  find_program(WYRM_SPIRV_VAL_EXECUTABLE NAMES spirv-val REQUIRED)
  include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/WyrmPinnedSources.cmake")

  add_library(wyrm_lvk_backend STATIC
    "${LVK_SOURCE_DIR}/lvk/LVK.cpp"
    "${LVK_SOURCE_DIR}/lvk/vulkan/VulkanClasses.cpp"
    "${LVK_SOURCE_DIR}/lvk/vulkan/VulkanUtils.cpp"
    "${SPIRV_REFLECT_SOURCE_DIR}/spirv_reflect.c")
  target_compile_features(wyrm_lvk_backend PUBLIC cxx_std_20)
  target_compile_definitions(wyrm_lvk_backend PRIVATE LVK_WITH_RAW_VULKAN=1)
  target_include_directories(wyrm_lvk_backend SYSTEM PRIVATE
    "${LVK_SOURCE_DIR}"
    "${LVK_SOURCE_DIR}/lvk"
    "${LDRUTILS_INCLUDE_ROOT}"
    "${VOLK_SOURCE_DIR}"
    "${VMA_SOURCE_DIR}/include"
    "${SPIRV_REFLECT_SOURCE_DIR}")
  target_link_libraries(wyrm_lvk_backend PUBLIC Vulkan::Vulkan
    PRIVATE glslang::glslang glslang::SPIRV glslang::glslang-default-resource-limits)

  add_library(wyrm_graphics STATIC
    src/graphics/offscreen_renderer.cpp
    src/graphics/png_writer.cpp)
  add_library(wyrm::graphics ALIAS wyrm_graphics)
  target_compile_features(wyrm_graphics PUBLIC cxx_std_20)
  target_compile_definitions(wyrm_graphics PRIVATE LVK_WITH_RAW_VULKAN=1)
  target_include_directories(wyrm_graphics PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
  target_include_directories(wyrm_graphics SYSTEM PRIVATE
    "${LVK_SOURCE_DIR}"
    "${LVK_SOURCE_DIR}/lvk"
    "${LDRUTILS_INCLUDE_ROOT}"
    "${VOLK_SOURCE_DIR}"
    "${VMA_SOURCE_DIR}/include"
    "${SPIRV_REFLECT_SOURCE_DIR}"
    "${STB_SOURCE_DIR}")
  target_link_libraries(wyrm_graphics PUBLIC wyrm::core PRIVATE wyrm_lvk_backend)
  wyrm_enable_warnings(wyrm_graphics)

  set(WYRM_SHADER_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
  file(MAKE_DIRECTORY "${WYRM_SHADER_OUTPUT_DIR}")
  set(WYRM_VERTEX_SPIRV "${WYRM_SHADER_OUTPUT_DIR}/triangle.vert.spv")
  set(WYRM_FRAGMENT_SPIRV "${WYRM_SHADER_OUTPUT_DIR}/triangle.frag.spv")
  add_custom_command(OUTPUT "${WYRM_VERTEX_SPIRV}"
    COMMAND "${WYRM_SLANGC_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/triangle.slang"
            -target spirv -profile spirv_1_5 -entry vertexMain -stage vertex -o "${WYRM_VERTEX_SPIRV}"
    COMMAND "${WYRM_SPIRV_VAL_EXECUTABLE}" --target-env vulkan1.3 "${WYRM_VERTEX_SPIRV}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/triangle.slang"
    VERBATIM)
  add_custom_command(OUTPUT "${WYRM_FRAGMENT_SPIRV}"
    COMMAND "${WYRM_SLANGC_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/triangle.slang"
            -target spirv -profile spirv_1_5 -entry fragmentMain -stage fragment -o "${WYRM_FRAGMENT_SPIRV}"
    COMMAND "${WYRM_SPIRV_VAL_EXECUTABLE}" --target-env vulkan1.3 "${WYRM_FRAGMENT_SPIRV}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/triangle.slang"
    VERBATIM)
  add_custom_target(wyrm_shaders DEPENDS "${WYRM_VERTEX_SPIRV}" "${WYRM_FRAGMENT_SPIRV}")

  add_executable(wyrm_headless examples/headless_triangle.cpp)
  add_executable(wyrm::headless ALIAS wyrm_headless)
  target_compile_features(wyrm_headless PRIVATE cxx_std_20)
  target_link_libraries(wyrm_headless PRIVATE wyrm::graphics)
  target_compile_definitions(wyrm_headless PRIVATE
    "WYRM_VERTEX_SPIRV_FILE=\"${WYRM_VERTEX_SPIRV}\""
    "WYRM_FRAGMENT_SPIRV_FILE=\"${WYRM_FRAGMENT_SPIRV}\"")
  if(WYRM_ENABLE_VALIDATION)
    target_compile_definitions(wyrm_headless PRIVATE WYRM_DEFAULT_VALIDATION=1)
  endif()
  add_dependencies(wyrm_headless wyrm_shaders)
  wyrm_enable_warnings(wyrm_headless)
endif()

function(wyrm_validate_icd_manifest path description)
  if(NOT path)
    return()
  endif()
  if(NOT EXISTS "${path}" OR IS_DIRECTORY "${path}")
    message(FATAL_ERROR "${description} is not a manifest file: ${path}")
  endif()
  file(READ "${path}" _manifest_json)
  string(JSON _library_path ERROR_VARIABLE _json_error GET "${_manifest_json}" ICD library_path)
  if(_json_error OR NOT _library_path)
    message(FATAL_ERROR "${description} is not a valid Vulkan ICD manifest: ${path} (${_json_error})")
  endif()
endfunction()

if(BUILD_TESTING)
  add_executable(wyrm_core_test tests/core_test.cpp)
  target_compile_features(wyrm_core_test PRIVATE cxx_std_20)
  target_link_libraries(wyrm_core_test PRIVATE wyrm::core)
  wyrm_enable_warnings(wyrm_core_test)
  add_test(NAME core COMMAND wyrm_core_test)

  if(WYRM_BUILD_HEADLESS)
    wyrm_validate_icd_manifest("${WYRM_RADEON_ICD}" "WYRM_RADEON_ICD")
    wyrm_validate_icd_manifest("${WYRM_LAVAPIPE_ICD}" "WYRM_LAVAPIPE_ICD")
    set(_radeon_icd "${WYRM_RADEON_ICD}")
    if(WYRM_LAVAPIPE_ICD)
      set(_lavapipe_icd "${WYRM_LAVAPIPE_ICD}")
    else()
      find_file(_lavapipe_icd NAMES lvp_icd.x86_64.json lvp_icd.aarch64.json lvp_icd.armv7l.json
        PATHS /usr/share/vulkan/icd.d /etc/vulkan/icd.d /usr/local/share/vulkan/icd.d NO_DEFAULT_PATH)
    endif()

    set(_validation_arg)
    if(WYRM_ENABLE_VALIDATION)
      set(_validation_arg --validation)
    endif()

    function(wyrm_add_offscreen_test name icd screenshot)
      set(_test_environment
        --unset=DISPLAY --unset=WAYLAND_DISPLAY --unset=WAYLAND_SOCKET
        --unset=VK_LAYER_PATH --unset=VK_ADD_LAYER_PATH
        --unset=VK_LOADER_LAYERS_DISABLE --unset=VK_LOADER_LAYERS_ENABLE --unset=VK_LOADER_LAYERS_ALLOW
        --unset=VK_INSTANCE_LAYERS
        --unset=VK_DRIVER_FILES --unset=VK_ADD_DRIVER_FILES
        --unset=VK_ICD_FILENAMES --unset=VK_ADD_ICD_FILENAMES
        "VK_LOADER_DEBUG=layer")
      if(icd)
        list(APPEND _test_environment "VK_ICD_FILENAMES=${icd}")
      endif()
      add_test(NAME "${name}"
        COMMAND "${CMAKE_COMMAND}" -E env
          ${_test_environment}
          "$<TARGET_FILE:wyrm_headless>" --headless --self-test --screenshot "${screenshot}" ${_validation_arg})
    endfunction()

    wyrm_add_offscreen_test(headless_default ""
      "${CMAKE_CURRENT_BINARY_DIR}/screenshots/default.png")
    if(_lavapipe_icd AND EXISTS "${_lavapipe_icd}")
      wyrm_add_offscreen_test(headless_lavapipe "${_lavapipe_icd}"
        "${CMAKE_CURRENT_BINARY_DIR}/screenshots/lavapipe.png")
    endif()
    if(_radeon_icd)
      wyrm_add_offscreen_test(headless_radeon "${_radeon_icd}"
        "${CMAKE_CURRENT_BINARY_DIR}/screenshots/radeon.png")
    endif()

    set(_screenshot_test_environment
      --unset=DISPLAY --unset=WAYLAND_DISPLAY --unset=WAYLAND_SOCKET
      --unset=VK_LAYER_PATH --unset=VK_ADD_LAYER_PATH
      --unset=VK_LOADER_LAYERS_DISABLE --unset=VK_LOADER_LAYERS_ENABLE --unset=VK_LOADER_LAYERS_ALLOW
      --unset=VK_INSTANCE_LAYERS
      --unset=VK_DRIVER_FILES --unset=VK_ADD_DRIVER_FILES
      --unset=VK_ICD_FILENAMES --unset=VK_ADD_ICD_FILENAMES)
    add_test(NAME screenshot_empty_path_rejected
      COMMAND "${CMAKE_COMMAND}" -E env
        ${_screenshot_test_environment}
        "${CMAKE_COMMAND}"
        "-DWYRM_PROGRAM=$<TARGET_FILE:wyrm_headless>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_empty_screenshot_path.cmake")
    if(EXISTS "/dev/full")
      add_test(NAME screenshot_write_failure_reported
        COMMAND "${CMAKE_COMMAND}" -E env
          ${_screenshot_test_environment}
          "${CMAKE_COMMAND}"
          "-DWYRM_PROGRAM=$<TARGET_FILE:wyrm_headless>"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_png_write_failure.cmake")
    endif()

    if(WYRM_ENABLE_VALIDATION)
      set(_validation_icd "${_lavapipe_icd}")
      if(NOT _validation_icd)
        set(_validation_icd "${_radeon_icd}")
      endif()
      set(_validation_negative_environment
        --unset=DISPLAY --unset=WAYLAND_DISPLAY --unset=WAYLAND_SOCKET
        --unset=VK_LAYER_PATH --unset=VK_ADD_LAYER_PATH
        --unset=VK_LOADER_LAYERS_DISABLE --unset=VK_LOADER_LAYERS_ENABLE --unset=VK_LOADER_LAYERS_ALLOW
        --unset=VK_INSTANCE_LAYERS
        --unset=VK_DRIVER_FILES --unset=VK_ADD_DRIVER_FILES
        --unset=VK_ICD_FILENAMES --unset=VK_ADD_ICD_FILENAMES
        "VK_LOADER_DEBUG=layer")
      if(_validation_icd)
        list(APPEND _validation_negative_environment "VK_ICD_FILENAMES=${_validation_icd}")
      endif()
      set(_empty_layer_path "${CMAKE_CURRENT_BINARY_DIR}/empty-vulkan-layer-path")
      file(MAKE_DIRECTORY "${_empty_layer_path}")
      add_test(NAME validation_layer_required
        COMMAND "${CMAKE_COMMAND}" -E env
          ${_validation_negative_environment}
          "VK_LAYER_PATH=${_empty_layer_path}"
          "${CMAKE_COMMAND}"
          "-DWYRM_PROGRAM=$<TARGET_FILE:wyrm_headless>"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_validation_missing.cmake")
      add_test(NAME validation_layer_disabled
        COMMAND "${CMAKE_COMMAND}" -E env
          ${_validation_negative_environment}
          "VK_LOADER_LAYERS_DISABLE=VK_LAYER_KHRONOS_validation"
          "${CMAKE_COMMAND}"
          "-DWYRM_PROGRAM=$<TARGET_FILE:wyrm_headless>"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_validation_missing.cmake")
    endif()
  endif()
endif()
