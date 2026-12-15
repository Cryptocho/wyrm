set(_wyrm_test_environment
  --unset=DISPLAY --unset=WAYLAND_DISPLAY --unset=WAYLAND_SOCKET
  --unset=XDG_RUNTIME_DIR --unset=XDG_SESSION_TYPE --unset=XAUTHORITY)

function(wyrm_add_test name)
  add_test(NAME "${name}"
    COMMAND "${CMAKE_COMMAND}" -E env ${_wyrm_test_environment} ${ARGN})
  set_tests_properties("${name}" PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" TIMEOUT 180)
endfunction()

function(wyrm_add_png_determinism_test name target output_dir)
  set(_arguments ${ARGN})
  string(JOIN " " _argument_string ${_arguments})
  wyrm_add_test("${name}" "${CMAKE_COMMAND}"
    "-DWYRM_PROGRAM=$<TARGET_FILE:${target}>"
    "-DWYRM_ARGUMENTS=${_argument_string}"
    "-DWYRM_OUTPUT_DIR=${output_dir}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_deterministic_png.cmake")
endfunction()

set(_wyrm_validation_argument)
if(WYRM_ENABLE_VALIDATION)
  list(APPEND _wyrm_validation_argument --validation)
endif()

add_executable(wyrm_core_test core_test.cpp)
target_compile_features(wyrm_core_test PRIVATE cxx_std_20)
target_link_libraries(wyrm_core_test PRIVATE wyrm::core)
wyrm_enable_warnings(wyrm_core_test)
wyrm_add_test(core "$<TARGET_FILE:wyrm_core_test>")

if(TARGET wyrm::graphics)
  add_executable(wyrm_graphics_test graphics/device_test.cpp)
  target_link_libraries(wyrm_graphics_test PRIVATE wyrm::graphics)
  wyrm_add_render_test(wyrm_graphics_test)
  wyrm_add_test(graphics_device "$<TARGET_FILE:wyrm_graphics_test>"
    ${_wyrm_validation_argument})

  if(WYRM_ENABLE_VALIDATION)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/empty-vulkan-layer-path")
    foreach(_validation_case IN ITEMS required disabled)
      if(_validation_case STREQUAL "required")
        set(_validation_name validation_layer_required)
        set(_validation_environment "VK_LAYER_PATH=empty-vulkan-layer-path")
      else()
        set(_validation_name validation_layer_disabled)
        set(_validation_environment "VK_LOADER_LAYERS_DISABLE=VK_LAYER_KHRONOS_validation")
      endif()
      wyrm_add_test("${_validation_name}" "${CMAKE_COMMAND}"
        "-DWYRM_PROGRAM=$<TARGET_FILE:wyrm_graphics_test>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_validation_missing.cmake")
      set_tests_properties("${_validation_name}" PROPERTIES
        ENVIRONMENT "${_validation_environment}")
    endforeach()
  endif()
endif()

if(TARGET wyrm_headless)
  add_executable(wyrm_headless_test
    headless_test.cpp
    ../examples/triangle.cpp)
  target_include_directories(wyrm_headless_test PRIVATE "${_WYRM_SOURCE_DIR}/examples")
  target_link_libraries(wyrm_headless_test PRIVATE wyrm::graphics wyrm_headless_shaders)
  wyrm_add_render_test(wyrm_headless_test)
  wyrm_add_test(headless_pixels "$<TARGET_FILE:wyrm_headless_test>"
    ${_wyrm_validation_argument})

  set(_headless_arguments --frames 1 ${_wyrm_validation_argument})
  wyrm_add_png_determinism_test(headless_png_deterministic wyrm_headless headless-png
    ${_headless_arguments})
endif()

if(TARGET wyrm_skyline)
  add_executable(wyrm_skyline_test skyline_test.cpp)
  target_link_libraries(wyrm_skyline_test PRIVATE wyrm::graphics wyrm::render2d)
  wyrm_add_render_test(wyrm_skyline_test)
  wyrm_add_test(skyline_pixels "$<TARGET_FILE:wyrm_skyline_test>"
    ${_wyrm_validation_argument})

  set(_skyline_arguments --scene skyline --frames 1 ${_wyrm_validation_argument})
  wyrm_add_png_determinism_test(skyline_png_deterministic wyrm_skyline skyline-png
    ${_skyline_arguments})
endif()

if(TARGET wyrm::render3d)
  add_executable(wyrm_render3d_test render3d/render3d_test.cpp)
  target_link_libraries(wyrm_render3d_test PRIVATE wyrm::render3d)
  wyrm_add_render_test(wyrm_render3d_test)
  set(_render3d_arguments render3d-texture.png ${_wyrm_validation_argument})
  wyrm_add_test(render3d "$<TARGET_FILE:wyrm_render3d_test>" ${_render3d_arguments})

  add_executable(wyrm_graph_test render3d/graph_test.cpp)
  target_link_libraries(wyrm_graph_test PRIVATE wyrm::render3d)
  wyrm_add_render_test(wyrm_graph_test)
  wyrm_add_test(render3d_graph "$<TARGET_FILE:wyrm_graph_test>")

  if(TARGET wyrm::render2d)
    add_executable(wyrm_hdr_hud_test hdr/hud_test.cpp)
    target_link_libraries(wyrm_hdr_hud_test PRIVATE wyrm::render2d wyrm::render3d)
    wyrm_add_render_test(wyrm_hdr_hud_test)
    wyrm_add_test(render3d_hud "$<TARGET_FILE:wyrm_hdr_hud_test>"
      ${_wyrm_validation_argument})
  endif()
endif()

if(TARGET wyrm_showcase_3d OR TARGET wyrm_showcase_mixed)
  add_executable(wyrm_showcase_pixels_test
    showcase_pixels_test.cpp
    ../examples/observatory.cpp)
  target_include_directories(wyrm_showcase_pixels_test PRIVATE "${_WYRM_SOURCE_DIR}/examples")
  target_link_libraries(wyrm_showcase_pixels_test PRIVATE wyrm::graphics wyrm::render3d)
  if(TARGET wyrm_showcase_mixed)
    target_compile_definitions(wyrm_showcase_pixels_test PRIVATE WYRM_SHOWCASE_TEST_MIXED=1)
    target_link_libraries(wyrm_showcase_pixels_test PRIVATE wyrm::render2d wyrm::example_instrument)
  endif()
  wyrm_add_render_test(wyrm_showcase_pixels_test)
  wyrm_add_test(showcase_pixels "$<TARGET_FILE:wyrm_showcase_pixels_test>"
    ${_wyrm_validation_argument})
endif()

if(TARGET wyrm_showcase_3d)
  set(_showcase_3d_arguments --headless --frames 2 --scene 3d ${_wyrm_validation_argument})
  wyrm_add_png_determinism_test(showcase_3d_deterministic wyrm_showcase_3d showcase-3d
    ${_showcase_3d_arguments})
endif()

if(TARGET wyrm_showcase_mixed)
  set(_showcase_mixed_arguments --headless --frames 2 --scene mixed ${_wyrm_validation_argument})
  wyrm_add_png_determinism_test(showcase_mixed_deterministic wyrm_showcase_mixed showcase-mixed
    ${_showcase_mixed_arguments})
endif()

if(TARGET wyrm::assets)
  set(WYRM_ASSET_TEST_NORMAL_GLB "" CACHE FILEPATH "Optional normal GLB fixture for external-asset tests")
  set(WYRM_ASSET_TEST_WIDE_GLB "" CACHE FILEPATH "Optional wide GLB fixture for external-asset tests")
  if((WYRM_ASSET_TEST_NORMAL_GLB AND NOT WYRM_ASSET_TEST_WIDE_GLB) OR
     (WYRM_ASSET_TEST_WIDE_GLB AND NOT WYRM_ASSET_TEST_NORMAL_GLB))
    message(FATAL_ERROR "Set both WYRM_ASSET_TEST_NORMAL_GLB and WYRM_ASSET_TEST_WIDE_GLB, or neither")
  endif()
  foreach(_fixture IN ITEMS WYRM_ASSET_TEST_NORMAL_GLB WYRM_ASSET_TEST_WIDE_GLB)
    if(NOT "${${_fixture}}" STREQUAL "")
      if(NOT IS_ABSOLUTE "${${_fixture}}")
        get_filename_component(${_fixture} "${${_fixture}}" ABSOLUTE BASE_DIR "${_WYRM_SOURCE_DIR}")
      endif()
      if(NOT EXISTS "${${_fixture}}" OR IS_DIRECTORY "${${_fixture}}")
        message(FATAL_ERROR "${_fixture} does not name a GLB fixture file: ${${_fixture}}")
      endif()
    endif()
  endforeach()

  add_executable(wyrm_asset_test assets/asset_test.cpp)
  target_compile_definitions(wyrm_asset_test PRIVATE
    "WYRM_ASSET_TEST_SCRATCH=\"assets\"")
  target_link_libraries(wyrm_asset_test PRIVATE wyrm::assets wyrm::render3d)
  wyrm_add_render_test(wyrm_asset_test)
  wyrm_set_default_validation(wyrm_asset_test)
  wyrm_add_test(assets "$<TARGET_FILE:wyrm_asset_test>")
  set_tests_properties(assets PROPERTIES TIMEOUT 300)

  add_executable(wyrm_asset_culling_test assets/culling_test.cpp)
  target_link_libraries(wyrm_asset_culling_test PRIVATE wyrm::assets wyrm::render3d)
  wyrm_add_render_test(wyrm_asset_culling_test)
  wyrm_set_default_validation(wyrm_asset_culling_test)
  wyrm_add_test(asset_culling "$<TARGET_FILE:wyrm_asset_culling_test>")

  add_executable(wyrm_asset_reload_test
    assets/reload_test.cpp
    ../examples/observatory.cpp)
  target_include_directories(wyrm_asset_reload_test PRIVATE "${_WYRM_SOURCE_DIR}/examples")
  target_link_libraries(wyrm_asset_reload_test PRIVATE wyrm::assets wyrm::render3d)
  wyrm_add_render_test(wyrm_asset_reload_test)
  wyrm_set_default_validation(wyrm_asset_reload_test)
  set(_reload_arguments --scratch-dir asset-reload)
  if(WYRM_ASSET_TEST_NORMAL_GLB)
    list(APPEND _reload_arguments
      --normal-glb "${WYRM_ASSET_TEST_NORMAL_GLB}"
      --wide-glb "${WYRM_ASSET_TEST_WIDE_GLB}")
  endif()
  wyrm_add_test(asset_reload "$<TARGET_FILE:wyrm_asset_reload_test>" ${_reload_arguments})
  set_tests_properties(asset_reload PROPERTIES TIMEOUT 300)

  set(_consumer_binary_dir consumer)
  set(_consumer_configure_args
    -S "${CMAKE_CURRENT_SOURCE_DIR}/consumer"
    -B "${_consumer_binary_dir}"
    -G "${CMAKE_GENERATOR}"
    "-DWYRM_SOURCE_DIR=${_WYRM_SOURCE_DIR}")
  if(WYRM_SOURCE_CACHE_DIR)
    list(APPEND _consumer_configure_args "-DWYRM_SOURCE_CACHE_DIR=${WYRM_SOURCE_CACHE_DIR}")
  endif()
  wyrm_add_test(consumer_configure "${CMAKE_COMMAND}" ${_consumer_configure_args})
  set_tests_properties(consumer_configure PROPERTIES FIXTURES_SETUP wyrm_consumer_configured
    TIMEOUT 300)
  wyrm_add_test(consumer_build "${CMAKE_COMMAND}" --build "${_consumer_binary_dir}"
    --target wyrm_external_consumer)
  set_tests_properties(consumer_build PROPERTIES FIXTURES_REQUIRED wyrm_consumer_configured
    FIXTURES_SETUP wyrm_consumer_built TIMEOUT 600)
  if(WYRM_ASSET_TEST_NORMAL_GLB)
    wyrm_add_test(consumer_render "${_consumer_binary_dir}/wyrm_external_consumer${CMAKE_EXECUTABLE_SUFFIX}"
      "${WYRM_ASSET_TEST_NORMAL_GLB}" consumer.png)
    set_tests_properties(consumer_render PROPERTIES FIXTURES_REQUIRED wyrm_consumer_built)
  else()
    message(STATUS "External consumer render needs optional WYRM_ASSET_TEST_NORMAL_GLB/WIDE_GLB fixtures; configure/build remain enabled")
  endif()
endif()

if(TARGET wyrm::platform AND TARGET wyrm::graphics AND TARGET wyrm::render3d)
  add_executable(desktop_test desktop/desktop_test.cpp)
  target_include_directories(desktop_test PRIVATE "${_WYRM_SOURCE_DIR}/src/platform")
  target_link_libraries(desktop_test PRIVATE wyrm::platform wyrm::graphics wyrm::render3d)
  wyrm_add_render_test(desktop_test)
  find_program(_xvfb_run NAMES xvfb-run)
  if(_xvfb_run)
    wyrm_add_test(desktop_wsi "WYRM_TEST_GLFW_X11=1" "${_xvfb_run}" -a
      "$<TARGET_FILE:desktop_test>" ${_wyrm_validation_argument})
    set_tests_properties(desktop_wsi PROPERTIES TIMEOUT 60)
  else()
    message(STATUS "xvfb-run was not found; desktop CTest is unavailable")
  endif()
endif()

set(_png_target "")
set(_png_arguments)
if(TARGET wyrm_headless)
  set(_png_target wyrm_headless)
  set(_png_arguments --frames 1 ${_wyrm_validation_argument})
elseif(TARGET wyrm_skyline)
  set(_png_target wyrm_skyline)
  set(_png_arguments --scene skyline --frames 1 ${_wyrm_validation_argument})
elseif(TARGET wyrm_showcase_3d)
  set(_png_target wyrm_showcase_3d)
  set(_png_arguments --headless --frames 1 --scene 3d ${_wyrm_validation_argument})
elseif(TARGET wyrm_showcase_mixed)
  set(_png_target wyrm_showcase_mixed)
  set(_png_arguments --headless --frames 1 --scene mixed ${_wyrm_validation_argument})
endif()
if(_png_target)
  string(JOIN " " _png_argument_string ${_png_arguments})
  wyrm_add_test(png_write_failure_reported "${CMAKE_COMMAND}"
    "-DWYRM_PROGRAM=$<TARGET_FILE:${_png_target}>"
    "-DWYRM_ARGUMENTS=${_png_argument_string}"
    "-DWYRM_OUTPUT_PATH=png-failure-target"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_png_write_failure.cmake")
endif()
