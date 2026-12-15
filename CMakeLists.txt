cmake_minimum_required(VERSION 3.27)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(Wyrm VERSION 0.1.0 LANGUAGES C CXX)
  include(CTest)
endif()

set(_WYRM_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(_WYRM_BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}")
set(_WYRM_SHADER_ARTIFACTS "")

option(WYRM_BUILD_HEADLESS "Build the Vulkan/LVK offscreen graphics slice" OFF)
option(WYRM_BUILD_2D "Build the standalone pure-2D skyline example" OFF)
option(WYRM_BUILD_3D "Build the pure-3D First Light showcase" OFF)
option(WYRM_BUILD_MIXED "Build the combined 2D/3D First Light showcase" OFF)
option(WYRM_BUILD_DESKTOP "Build the GLFW desktop example and isolated test" OFF)
option(WYRM_ENABLE_VALIDATION "Enable VK_LAYER_KHRONOS_validation for GPU examples and tests" OFF)
option(WYRM_BUILD_ASSETS "Build the optional fastgltf-based GLB asset importer" OFF)
set(WYRM_ASSET_TEST_NORMAL_GLB "${_WYRM_SOURCE_DIR}/build/C1/standard/meridian.glb"
    CACHE FILEPATH "Standard meridian GLB used by asset reload and consumer tests")
set(WYRM_ASSET_TEST_WIDE_GLB "${_WYRM_SOURCE_DIR}/build/C1/wide/meridian.glb"
    CACHE FILEPATH "Wide meridian GLB used by asset reload tests")
set(WYRM_SOURCE_CACHE_DIR "$ENV{WYRM_SOURCE_CACHE_DIR}" CACHE PATH
    "Optional directory containing the pinned source archives for offline builds")
set(WYRM_RADEON_ICD "" CACHE FILEPATH "Optional Radeon Vulkan ICD manifest used by CTest")
set(WYRM_LAVAPIPE_ICD "" CACHE FILEPATH "Optional Lavapipe Vulkan ICD manifest used by CTest")
set(WYRM_EXPECT_BUILD_STAGE "" CACHE STRING "Assert the archive stage selected by examples/archive/build-stage.txt")
set_property(CACHE WYRM_EXPECT_BUILD_STAGE PROPERTY STRINGS A current)
set(_wyrm_stage_file "${_WYRM_SOURCE_DIR}/examples/archive/build-stage.txt")
file(READ "${_wyrm_stage_file}" _wyrm_build_stage)
string(STRIP "${_wyrm_build_stage}" _wyrm_build_stage)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${_wyrm_stage_file}" "${_WYRM_SOURCE_DIR}/examples/archive/shots.json")
set(_wyrm_geometry_source "${_WYRM_SOURCE_DIR}/examples/observatory.cpp")
file(GLOB_RECURSE _wyrm_render3d_shader_sources CONFIGURE_DEPENDS LIST_DIRECTORIES false
  "${_WYRM_SOURCE_DIR}/shaders/render3d/*.slang")
list(SORT _wyrm_render3d_shader_sources)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${_wyrm_geometry_source}" ${_wyrm_render3d_shader_sources})
execute_process(COMMAND git -C "${_WYRM_SOURCE_DIR}" rev-parse HEAD
  OUTPUT_VARIABLE _wyrm_source_commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT _wyrm_source_commit)
  set(_wyrm_source_commit "unknown")
endif()
file(SHA256 "${_wyrm_geometry_source}" _wyrm_geometry_sha256)
set(_wyrm_shader_hashes_json "{")
set(_wyrm_shader_scene_sha256 "")
set(_wyrm_shader_sky_sha256 "")
set(_wyrm_first_shader TRUE)
foreach(_shader_source IN LISTS _wyrm_render3d_shader_sources)
  file(SHA256 "${_shader_source}" _shader_sha256)
  file(RELATIVE_PATH _shader_relative "${_WYRM_SOURCE_DIR}" "${_shader_source}")
  if(NOT _wyrm_first_shader)
    string(APPEND _wyrm_shader_hashes_json ",")
  endif()
  string(APPEND _wyrm_shader_hashes_json "\"${_shader_relative}\":\"${_shader_sha256}\"")
  set(_wyrm_first_shader FALSE)
  if(_shader_relative STREQUAL "shaders/render3d/scene.slang")
    set(_wyrm_shader_scene_sha256 "${_shader_sha256}")
  elseif(_shader_relative STREQUAL "shaders/render3d/sky.slang")
    set(_wyrm_shader_sky_sha256 "${_shader_sha256}")
  endif()
endforeach()
string(APPEND _wyrm_shader_hashes_json "}")
if(_wyrm_build_stage STREQUAL "A")
  set(_wyrm_shader_hashes_json
    "{\"shaders/render3d/scene.slang\":\"${_wyrm_shader_scene_sha256}\",\"shaders/render3d/sky.slang\":\"${_wyrm_shader_sky_sha256}\"}")
endif()
string(REPLACE "\"" "\\\"" _wyrm_shader_hashes_macro "${_wyrm_shader_hashes_json}")

function(wyrm_set_archive_identity target)
  target_compile_definitions(${target} PRIVATE
    "WYRM_BUILD_STAGE=\"${_wyrm_build_stage}\""
    "WYRM_SOURCE_COMMIT=\"${_wyrm_source_commit}\""
    "WYRM_GEOMETRY_SHA256=\"${_wyrm_geometry_sha256}\""
    "WYRM_SHADER_SCENE_SHA256=\"${_wyrm_shader_scene_sha256}\""
    "WYRM_SHADER_SKY_SHA256=\"${_wyrm_shader_sky_sha256}\""
    "WYRM_SHADER_HASHES_JSON=\"${_wyrm_shader_hashes_macro}\""
    "WYRM_SHOTS_FILE=\"${_WYRM_SOURCE_DIR}/examples/archive/shots.json\"")
endfunction()

if(NOT _wyrm_build_stage STREQUAL "A" AND NOT _wyrm_build_stage STREQUAL "current")
  message(FATAL_ERROR "examples/archive/build-stage.txt must contain A or current")
endif()
if(WYRM_EXPECT_BUILD_STAGE AND NOT WYRM_EXPECT_BUILD_STAGE STREQUAL _wyrm_build_stage)
  message(FATAL_ERROR "Requested archive stage '${WYRM_EXPECT_BUILD_STAGE}' does not match source stage '${_wyrm_build_stage}'")
endif()
# To rebuild A: `git worktree add <path> 32c5d9bbb8d2fc47de5e1b3ad0d147852c138a9b && cd <path> && cmake --preset archive-A`.


function(wyrm_enable_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endfunction()

function(wyrm_set_default_validation target)
  if(WYRM_ENABLE_VALIDATION)
    target_compile_definitions(${target} PRIVATE WYRM_DEFAULT_VALIDATION=1)
  endif()
endfunction()

add_library(wyrm_core STATIC src/core/fixed_step_clock.cpp)
add_library(wyrm::core ALIAS wyrm_core)
target_compile_features(wyrm_core PUBLIC cxx_std_20)
target_include_directories(wyrm_core PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
wyrm_enable_warnings(wyrm_core)

set(_wyrm_needs_vulkan OFF)
if(WYRM_BUILD_HEADLESS OR WYRM_BUILD_2D OR WYRM_BUILD_3D OR WYRM_BUILD_MIXED OR WYRM_BUILD_DESKTOP OR WYRM_BUILD_ASSETS)
  set(_wyrm_needs_vulkan ON)
endif()
if(WYRM_ENABLE_VALIDATION AND NOT _wyrm_needs_vulkan)
  message(FATAL_ERROR "WYRM_ENABLE_VALIDATION requires a Vulkan target (WYRM_BUILD_HEADLESS, WYRM_BUILD_2D, WYRM_BUILD_3D, WYRM_BUILD_MIXED, WYRM_BUILD_DESKTOP, or WYRM_BUILD_ASSETS)")
endif()

if(_wyrm_needs_vulkan)
  if(NOT CMAKE_C_COMPILER_LOADED)
    enable_language(C)
  endif()
  include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/FirstLight.cmake")
endif()
if(TARGET wyrm_graphics AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/metrics/recorder.cpp")
  target_sources(wyrm_graphics PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/metrics/recorder.cpp")
endif()

if(WYRM_BUILD_HEADLESS)
  add_executable(wyrm_headless examples/headless_triangle.cpp)
  add_executable(wyrm::headless ALIAS wyrm_headless)
  target_compile_features(wyrm_headless PRIVATE cxx_std_20)
  target_link_libraries(wyrm_headless PRIVATE wyrm::graphics)
  wyrm_compile_slang_shader(wyrm_headless "shaders/triangle.slang" vertexMain vertex WYRM_VERTEX_SPIRV)
  wyrm_compile_slang_shader(wyrm_headless "shaders/triangle.slang" fragmentMain fragment WYRM_FRAGMENT_SPIRV)
  add_custom_target(wyrm_shaders DEPENDS "${WYRM_VERTEX_SPIRV}" "${WYRM_FRAGMENT_SPIRV}")
  target_compile_definitions(wyrm_headless PRIVATE
    "WYRM_VERTEX_SPIRV_FILE=\"${WYRM_VERTEX_SPIRV}\""
    "WYRM_FRAGMENT_SPIRV_FILE=\"${WYRM_FRAGMENT_SPIRV}\"")
  wyrm_set_default_validation(wyrm_headless)
  wyrm_enable_warnings(wyrm_headless)
endif()

if(WYRM_BUILD_2D OR WYRM_BUILD_MIXED)
  include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Render2D.cmake")
endif()
if(WYRM_BUILD_3D OR WYRM_BUILD_MIXED OR WYRM_BUILD_DESKTOP OR WYRM_BUILD_ASSETS)
  include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Render3D.cmake")
endif()
if(WYRM_BUILD_ASSETS)
  include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Assets.cmake")
endif()
list(REMOVE_DUPLICATES _WYRM_SHADER_ARTIFACTS)
list(SORT _WYRM_SHADER_ARTIFACTS)
set(_wyrm_compiled_shader_paths_json "[")
set(_wyrm_first_compiled_shader TRUE)
foreach(_shader_artifact IN LISTS _WYRM_SHADER_ARTIFACTS)
  file(RELATIVE_PATH _shader_artifact_relative "${_WYRM_BINARY_DIR}" "${_shader_artifact}")
  file(TO_CMAKE_PATH "${_shader_artifact_relative}" _shader_artifact_relative)
  if(NOT _wyrm_first_compiled_shader)
    string(APPEND _wyrm_compiled_shader_paths_json ",")
  endif()
  string(APPEND _wyrm_compiled_shader_paths_json "\"${_shader_artifact_relative}\"")
  set(_wyrm_first_compiled_shader FALSE)
endforeach()
string(APPEND _wyrm_compiled_shader_paths_json "]\n")
file(MAKE_DIRECTORY "${_WYRM_BINARY_DIR}/shaders")
file(WRITE "${_WYRM_BINARY_DIR}/shaders/compiled-shaders.json" "${_wyrm_compiled_shader_paths_json}")

function(wyrm_add_showcase target scene)
  add_executable(${target} examples/showcase.cpp examples/observatory.cpp)
  target_compile_features(${target} PRIVATE cxx_std_20)
  target_compile_definitions(${target} PRIVATE "WYRM_SHOWCASE_SCENE=\"${scene}\"")
  wyrm_set_archive_identity(${target})
  target_link_libraries(${target} PRIVATE wyrm::graphics wyrm::render3d)
  if(WYRM_BUILD_ASSETS)
    target_link_libraries(${target} PRIVATE wyrm::assets)
    target_compile_definitions(${target} PRIVATE WYRM_WITH_ASSETS=1)
  endif()
  if(scene STREQUAL "mixed")
    target_link_libraries(${target} PRIVATE wyrm::example_instrument)
    target_compile_definitions(${target} PRIVATE WYRM_SHOWCASE_WITH_2D=1)
  endif()
  wyrm_set_default_validation(${target})
  wyrm_enable_warnings(${target})
endfunction()

if(WYRM_BUILD_3D OR WYRM_BUILD_DESKTOP)
  wyrm_add_showcase(wyrm_showcase_3d "3d")
endif()
if(WYRM_BUILD_MIXED)
  wyrm_add_showcase(wyrm_showcase_mixed "mixed")
endif()
if(WYRM_BUILD_DESKTOP)
  include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Desktop.cmake")
  wyrm_set_archive_identity(wyrm_desktop)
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

if(_wyrm_needs_vulkan)
  wyrm_validate_icd_manifest("${WYRM_RADEON_ICD}" "WYRM_RADEON_ICD")
  wyrm_validate_icd_manifest("${WYRM_LAVAPIPE_ICD}" "WYRM_LAVAPIPE_ICD")
  set(_radeon_icd "${WYRM_RADEON_ICD}")
  if(WYRM_LAVAPIPE_ICD)
    set(_lavapipe_icd "${WYRM_LAVAPIPE_ICD}")
  else()
    find_file(_lavapipe_icd NAMES lvp_icd.x86_64.json lvp_icd.aarch64.json lvp_icd.armv7l.json
      PATHS /usr/share/vulkan/icd.d /etc/vulkan/icd.d /usr/local/share/vulkan/icd.d NO_DEFAULT_PATH)
  endif()
endif()

if(BUILD_TESTING)
  add_executable(wyrm_core_test tests/core_test.cpp)
  target_compile_features(wyrm_core_test PRIVATE cxx_std_20)
  target_link_libraries(wyrm_core_test PRIVATE wyrm::core)
  wyrm_enable_warnings(wyrm_core_test)
  add_test(NAME core COMMAND wyrm_core_test)

  set(_isolated_environment
    --unset=DISPLAY --unset=WAYLAND_DISPLAY --unset=WAYLAND_SOCKET
    --unset=VK_LAYER_PATH --unset=VK_ADD_LAYER_PATH
    --unset=VK_LOADER_LAYERS_DISABLE --unset=VK_LOADER_LAYERS_ENABLE --unset=VK_LOADER_LAYERS_ALLOW
    --unset=VK_INSTANCE_LAYERS
    --unset=VK_DRIVER_FILES --unset=VK_ADD_DRIVER_FILES
    --unset=VK_ICD_FILENAMES --unset=VK_ADD_ICD_FILENAMES)
  set(_vulkan_environment ${_isolated_environment} "VK_LOADER_DEBUG=layer")

  set(_validation_program "")
  if(WYRM_BUILD_HEADLESS)
    set(_validation_program wyrm_headless)
  elseif(WYRM_BUILD_2D)
    set(_validation_program wyrm_skyline)
  elseif(WYRM_BUILD_MIXED)
    set(_validation_program wyrm_showcase_mixed)
  elseif(WYRM_BUILD_3D OR WYRM_BUILD_DESKTOP)
    set(_validation_program wyrm_showcase_3d)
  endif()

  set(_drivers default)
  if(_lavapipe_icd AND EXISTS "${_lavapipe_icd}")
    list(APPEND _drivers lavapipe)
  endif()
  if(_radeon_icd)
    list(APPEND _drivers radeon)
  endif()

  # Keep separate output paths and isolated loader state for each ICD.
  function(wyrm_add_vulkan_test name driver target)
    set(_test_environment ${_vulkan_environment})
    if(driver STREQUAL "lavapipe")
      list(APPEND _test_environment "VK_DRIVER_FILES=${_lavapipe_icd}")
    elseif(driver STREQUAL "radeon")
      list(APPEND _test_environment "VK_DRIVER_FILES=${_radeon_icd}")
    endif()
    set(_arguments ${ARGN})
    if(WYRM_ENABLE_VALIDATION)
      list(APPEND _arguments --validation)
    endif()
    add_test(NAME "${name}_${driver}"
      COMMAND "${CMAKE_COMMAND}" -E env ${_test_environment}
        "${CMAKE_COMMAND}"
        "-DWYRM_PROGRAM=$<TARGET_FILE:${target}>"
        "-DWYRM_ARGUMENTS=${_arguments}"
        "-DWYRM_EXPECT_VALIDATION=${WYRM_ENABLE_VALIDATION}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_vulkan_example.cmake")
  endfunction()

  if(WYRM_BUILD_HEADLESS)
    foreach(driver IN LISTS _drivers)
      wyrm_add_vulkan_test(headless ${driver} wyrm_headless --headless --self-test
        --screenshot "${CMAKE_CURRENT_BINARY_DIR}/screenshots/${driver}.png")
    endforeach()
  endif()

  if(_validation_program)
    add_test(NAME screenshot_empty_path_rejected
      COMMAND "${CMAKE_COMMAND}" -E env
        ${_isolated_environment}
        "${CMAKE_COMMAND}"
        "-DWYRM_PROGRAM=$<TARGET_FILE:${_validation_program}>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_empty_screenshot_path.cmake")
    if(EXISTS "/dev/full")
      add_test(NAME screenshot_write_failure_reported
        COMMAND "${CMAKE_COMMAND}" -E env
          ${_isolated_environment}
          "${CMAKE_COMMAND}"
          "-DWYRM_PROGRAM=$<TARGET_FILE:${_validation_program}>"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_png_write_failure.cmake")
    endif()
  endif()

  function(wyrm_add_deterministic_scene_test name icd target scene)
    set(_test_environment ${_vulkan_environment})
    if(icd)
      list(APPEND _test_environment "VK_DRIVER_FILES=${icd}")
    endif()
    add_test(NAME "${name}"
      COMMAND "${CMAKE_COMMAND}" -E env ${_test_environment}
        "${CMAKE_COMMAND}"
        "-DWYRM_PROGRAM=$<TARGET_FILE:${target}>"
        "-DWYRM_SCENE=${scene}"
        "-DWYRM_OUTPUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/screenshots/${name}"
        "-DWYRM_EXPECT_VALIDATION=${WYRM_ENABLE_VALIDATION}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_deterministic_png.cmake")
  endfunction()

  function(wyrm_register_scene name target scene)
    foreach(driver IN LISTS _drivers)
      set(_icd "")
      if(driver STREQUAL "lavapipe")
        set(_icd "${_lavapipe_icd}")
      elseif(driver STREQUAL "radeon")
        set(_icd "${_radeon_icd}")
      endif()
      wyrm_add_deterministic_scene_test(scene_${name}_${driver} "${_icd}" ${target} ${scene})
    endforeach()
  endfunction()

  if(TARGET wyrm_assets)
    function(wyrm_add_asset_vulkan_test name program expect_validation required_assets)
      set(_asset_test_environment ${_vulkan_environment})
      if(_lavapipe_icd AND EXISTS "${_lavapipe_icd}")
        list(APPEND _asset_test_environment "VK_DRIVER_FILES=${_lavapipe_icd}")
      elseif(_radeon_icd AND EXISTS "${_radeon_icd}")
        list(APPEND _asset_test_environment "VK_DRIVER_FILES=${_radeon_icd}")
      endif()
      set(_asset_test_required_assets "${required_assets}")
      set(_asset_test_arguments ${ARGN})
      add_test(NAME "${name}"
        COMMAND "${CMAKE_COMMAND}" -E env ${_asset_test_environment}
          "${CMAKE_COMMAND}"
          "-DWYRM_SOURCE_DIR=${_WYRM_SOURCE_DIR}"
          "-DWYRM_PROGRAM=${program}"
          "-DWYRM_ARGUMENTS=${_asset_test_arguments}"
          "-DWYRM_EXPECT_VALIDATION=${expect_validation}"
          "-DWYRM_REQUIRED_ASSETS=${_asset_test_required_assets}"
          -P "${_WYRM_SOURCE_DIR}/cmake/WyrmRunAssetTest.cmake")
      set_tests_properties("${name}" PROPERTIES
        TIMEOUT 120
        WORKING_DIRECTORY "${_WYRM_SOURCE_DIR}"
        SKIP_REGULAR_EXPRESSION "WYRM_ASSET_FIXTURES_MISSING")
    endfunction()

    file(GLOB _wyrm_asset_test_sources CONFIGURE_DEPENDS
      "${_WYRM_SOURCE_DIR}/tests/assets/*.cpp")
    if(EXISTS "${_WYRM_SOURCE_DIR}/tests/assets/asset_test.cpp")
      add_executable(wyrm_asset_test "${_WYRM_SOURCE_DIR}/tests/assets/asset_test.cpp")
      target_link_libraries(wyrm_asset_test PRIVATE wyrm::assets wyrm::render3d)
      target_compile_definitions(wyrm_asset_test PRIVATE
        "WYRM_ASSET_TEST_SCRATCH=\"${_WYRM_SOURCE_DIR}/build/AssetTest\"")
      wyrm_set_default_validation(wyrm_asset_test)
      wyrm_add_render_test(wyrm_asset_test)
      wyrm_add_asset_vulkan_test(assets "$<TARGET_FILE:wyrm_asset_test>" "${WYRM_ENABLE_VALIDATION}" "")
    endif()
    list(FIND _wyrm_asset_test_sources
      "${_WYRM_SOURCE_DIR}/tests/assets/culling_test.cpp"
      _wyrm_asset_culling_test_source_index)
    if(_wyrm_asset_culling_test_source_index GREATER -1)
      add_executable(wyrm_asset_culling_test
        "${_WYRM_SOURCE_DIR}/tests/assets/culling_test.cpp")
      target_link_libraries(wyrm_asset_culling_test PRIVATE wyrm::assets wyrm::render3d)
      wyrm_set_default_validation(wyrm_asset_culling_test)
      wyrm_add_render_test(wyrm_asset_culling_test)
      wyrm_add_asset_vulkan_test(asset_culling
        "$<TARGET_FILE:wyrm_asset_culling_test>" "${WYRM_ENABLE_VALIDATION}" "")
    endif()


    if(EXISTS "${_WYRM_SOURCE_DIR}/tests/assets/reload_test.cpp")
      add_executable(wyrm_asset_reload_test "${_WYRM_SOURCE_DIR}/tests/assets/reload_test.cpp")
      target_link_libraries(wyrm_asset_reload_test PRIVATE wyrm::assets wyrm::render3d)
      wyrm_set_default_validation(wyrm_asset_reload_test)
      wyrm_add_render_test(wyrm_asset_reload_test)
      wyrm_add_asset_vulkan_test(asset_reload "$<TARGET_FILE:wyrm_asset_reload_test>"
        "${WYRM_ENABLE_VALIDATION}"
        "${WYRM_ASSET_TEST_NORMAL_GLB};${WYRM_ASSET_TEST_WIDE_GLB}"
        --normal-glb "${WYRM_ASSET_TEST_NORMAL_GLB}"
        --wide-glb "${WYRM_ASSET_TEST_WIDE_GLB}"
        --scratch-dir "${_WYRM_SOURCE_DIR}/build/Reload")
    endif()

    if(EXISTS "${_WYRM_SOURCE_DIR}/tests/consumer/CMakeLists.txt")
      set(_consumer_binary_dir "${_WYRM_BINARY_DIR}/consumer")
      set(_consumer_configure_args
        -S "${_WYRM_SOURCE_DIR}/tests/consumer"
        -B "${_consumer_binary_dir}"
        -G "${CMAKE_GENERATOR}"
        "-DWYRM_SOURCE_DIR=${_WYRM_SOURCE_DIR}"
        "-DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}"
        "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=${_consumer_binary_dir}"
        -DWYRM_BUILD_HEADLESS=OFF
        -DWYRM_BUILD_2D=OFF
        -DWYRM_BUILD_3D=OFF
        -DWYRM_BUILD_MIXED=OFF
        -DWYRM_BUILD_DESKTOP=OFF
        -DWYRM_BUILD_ASSETS=ON
        -DWYRM_ENABLE_VALIDATION=OFF
        -DBUILD_TESTING=OFF)
      if(WYRM_SOURCE_CACHE_DIR)
        list(APPEND _consumer_configure_args
          "-DWYRM_SOURCE_CACHE_DIR=${WYRM_SOURCE_CACHE_DIR}")
      endif()
      add_test(NAME consumer_configure
        COMMAND "${CMAKE_COMMAND}" ${_consumer_configure_args})
      set_tests_properties(consumer_configure PROPERTIES
        FIXTURES_SETUP wyrm_external_consumer_configured
        WORKING_DIRECTORY "${_WYRM_SOURCE_DIR}")

      add_test(NAME consumer_build
        COMMAND "${CMAKE_COMMAND}" --build "${_consumer_binary_dir}"
          --target wyrm_external_consumer)
      set_tests_properties(consumer_build PROPERTIES
        FIXTURES_REQUIRED wyrm_external_consumer_configured
        FIXTURES_SETUP wyrm_external_consumer_built
        WORKING_DIRECTORY "${_WYRM_SOURCE_DIR}")

      set(_consumer_program
        "${_consumer_binary_dir}/wyrm_external_consumer${CMAKE_EXECUTABLE_SUFFIX}")
      wyrm_add_asset_vulkan_test(consumer "${_consumer_program}" OFF
        "${WYRM_ASSET_TEST_NORMAL_GLB}"
        "${WYRM_ASSET_TEST_NORMAL_GLB}" "${_WYRM_BINARY_DIR}/consumer.png")
      set_tests_properties(consumer PROPERTIES
        FIXTURES_REQUIRED wyrm_external_consumer_built)
    endif()
  endif()

  if(TARGET wyrm_render3d)
    add_executable(wyrm_render3d_test tests/render3d/render3d_test.cpp)
    target_compile_features(wyrm_render3d_test PRIVATE cxx_std_20)
    target_link_libraries(wyrm_render3d_test PRIVATE wyrm::render3d)
    wyrm_enable_warnings(wyrm_render3d_test)
    foreach(driver IN LISTS _drivers)
      set(_png "${CMAKE_CURRENT_BINARY_DIR}/render3d-${driver}.png")
      wyrm_add_vulkan_test(render3d ${driver} wyrm_render3d_test "${_png}")
    endforeach()
    if(EXISTS "${_WYRM_SOURCE_DIR}/tests/render3d/legacy_sync_test.cpp")
      add_executable(wyrm_legacy_sync_test
        "${_WYRM_SOURCE_DIR}/tests/render3d/legacy_sync_test.cpp")
      target_link_libraries(wyrm_legacy_sync_test PRIVATE wyrm::render3d)
      wyrm_add_render_test(wyrm_legacy_sync_test)
      if(_lavapipe_icd AND EXISTS "${_lavapipe_icd}")
        add_test(NAME render3d_legacy_sync_lavapipe
          COMMAND "${CMAKE_COMMAND}" -E env
            ${_vulkan_environment}
            "VK_DRIVER_FILES=${_lavapipe_icd}"
            "${CMAKE_COMMAND}"
            "-DWYRM_PROGRAM=$<TARGET_FILE:wyrm_legacy_sync_test>"
            "-DWYRM_ARGUMENTS="
            "-DWYRM_EXPECT_VALIDATION=OFF"
            -P "${_WYRM_SOURCE_DIR}/tests/run_vulkan_example.cmake")
        set_tests_properties(render3d_legacy_sync_lavapipe PROPERTIES TIMEOUT 60)
      endif()
    endif()

    file(GLOB _wyrm_render3d_test_sources CONFIGURE_DEPENDS
      "${_WYRM_SOURCE_DIR}/tests/render3d/*.cpp")
    if(EXISTS "${_WYRM_SOURCE_DIR}/tests/render3d/graph_test.cpp")
      add_executable(wyrm_graph_test "${_WYRM_SOURCE_DIR}/tests/render3d/graph_test.cpp")
      target_link_libraries(wyrm_graph_test PRIVATE wyrm::render3d)
      wyrm_add_render_test(wyrm_graph_test)
      add_test(NAME render3d_graph COMMAND "$<TARGET_FILE:wyrm_graph_test>")
    endif()

    file(GLOB _wyrm_hdr_test_sources CONFIGURE_DEPENDS
      "${_WYRM_SOURCE_DIR}/tests/hdr/*.cpp")
    if(TARGET wyrm::render2d AND EXISTS "${_WYRM_SOURCE_DIR}/tests/hdr/hud_test.cpp")
      add_executable(wyrm_hdr_hud_test "${_WYRM_SOURCE_DIR}/tests/hdr/hud_test.cpp")
      target_link_libraries(wyrm_hdr_hud_test PRIVATE wyrm::render2d wyrm::render3d)
      wyrm_add_render_test(wyrm_hdr_hud_test)
      foreach(driver IN LISTS _drivers)
        wyrm_add_vulkan_test(hdr_hud ${driver} wyrm_hdr_hud_test)
      endforeach()
    endif()
  endif()

  if(TARGET wyrm::graphics)
    add_executable(wyrm_graphics_test tests/graphics/device_test.cpp)
    target_link_libraries(wyrm_graphics_test PRIVATE wyrm::graphics)
    wyrm_add_render_test(wyrm_graphics_test)
    foreach(driver IN LISTS _drivers)
      wyrm_add_vulkan_test(graphics ${driver} wyrm_graphics_test)
    endforeach()
  endif()
  if(WYRM_BUILD_2D)
    wyrm_register_scene(2d wyrm_skyline skyline)
  endif()
  if(WYRM_BUILD_3D OR WYRM_BUILD_DESKTOP)
    wyrm_register_scene(3d wyrm_showcase_3d 3d)
  endif()
  if(WYRM_BUILD_MIXED)
    wyrm_register_scene(mixed wyrm_showcase_mixed mixed)
  endif()

  if(WYRM_ENABLE_VALIDATION AND _validation_program)
    set(_validation_negative_environment ${_vulkan_environment})
    set(_validation_icd "${_lavapipe_icd}")
    if(NOT _validation_icd)
      set(_validation_icd "${_radeon_icd}")
    endif()
    if(_validation_icd)
      list(APPEND _validation_negative_environment "VK_DRIVER_FILES=${_validation_icd}")
    endif()
    set(_empty_layer_path "${CMAKE_CURRENT_BINARY_DIR}/empty-vulkan-layer-path")
    file(MAKE_DIRECTORY "${_empty_layer_path}")
    add_test(NAME validation_layer_required
      COMMAND "${CMAKE_COMMAND}" -E env
        ${_validation_negative_environment}
        "VK_LAYER_PATH=${_empty_layer_path}"
        "${CMAKE_COMMAND}"
        "-DWYRM_PROGRAM=$<TARGET_FILE:${_validation_program}>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_validation_missing.cmake")
    add_test(NAME validation_layer_disabled
      COMMAND "${CMAKE_COMMAND}" -E env
        ${_validation_negative_environment}
        "VK_LOADER_LAYERS_DISABLE=VK_LAYER_KHRONOS_validation"
        "${CMAKE_COMMAND}"
        "-DWYRM_PROGRAM=$<TARGET_FILE:${_validation_program}>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_validation_missing.cmake")
  endif()

  if(WYRM_BUILD_DESKTOP)
    option(WYRM_DESKTOP_TEST_VALIDATION "Validate the Xvfb presentation test (requires X11-capable VVL)" OFF)
    set(_desktop_validation OFF)
    set(_desktop_arguments --self-test --no-validation)
    if(WYRM_DESKTOP_TEST_VALIDATION)
      set(_desktop_validation ON)
      set(_desktop_arguments --self-test --validation)
    endif()
    find_program(WYRM_XVFB_RUN_EXECUTABLE NAMES xvfb-run REQUIRED)
    set(_desktop_test_environment ${_vulkan_environment}
      --unset=XDG_RUNTIME_DIR --unset=XDG_SESSION_TYPE
      "WYRM_TEST_GLFW_X11=1")
    if(_lavapipe_icd AND EXISTS "${_lavapipe_icd}")
      list(APPEND _desktop_test_environment "VK_DRIVER_FILES=${_lavapipe_icd}")
    endif()
    add_test(NAME desktop
      COMMAND "${CMAKE_COMMAND}" -E env
        ${_desktop_test_environment}
        "${WYRM_XVFB_RUN_EXECUTABLE}" -a "${CMAKE_COMMAND}"
        "-DWYRM_PROGRAM=$<TARGET_FILE:wyrm_desktop>"
        "-DWYRM_ARGUMENTS=${_desktop_arguments}"
        "-DWYRM_EXPECT_VALIDATION=${_desktop_validation}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_vulkan_example.cmake")
    set_tests_properties(desktop PROPERTIES TIMEOUT 60)
  endif()
endif()
