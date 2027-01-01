set(_wyrm_test_environment
  --unset=DISPLAY --unset=WAYLAND_DISPLAY --unset=WAYLAND_SOCKET
  --unset=XDG_RUNTIME_DIR --unset=XDG_SESSION_TYPE --unset=XAUTHORITY)

function(wyrm_add_test name)
  add_test(NAME "${name}"
    COMMAND "${CMAKE_COMMAND}" -E env ${_wyrm_test_environment} ${ARGN})
  set_tests_properties("${name}" PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" TIMEOUT 180)
endfunction()

function(wyrm_add_render_test target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  wyrm_add_lvk_access(${target})
  wyrm_enable_warnings(${target})
endfunction()

function(wyrm_add_png_determinism_test name target output_dir)
  string(JOIN " " _argument_string ${ARGN})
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

set(_wyrm_font_arguments)
if(_WYRM_CJK_FONT)
  list(APPEND _wyrm_font_arguments --font "${_WYRM_CJK_FONT}")
endif()

add_executable(wyrm_core_test core_test.cpp)
target_compile_features(wyrm_core_test PRIVATE cxx_std_20)
target_link_libraries(wyrm_core_test PRIVATE wyrm::core)
wyrm_enable_warnings(wyrm_core_test)
wyrm_add_test(core "$<TARGET_FILE:wyrm_core_test>")

if(TARGET wyrm::audio)
  add_executable(wyrm_audio_test audio/audio_test.cpp)
  target_link_libraries(wyrm_audio_test PRIVATE wyrm::audio)
  target_compile_features(wyrm_audio_test PRIVATE cxx_std_20)
  wyrm_enable_warnings(wyrm_audio_test)
  wyrm_add_test(audio "$<TARGET_FILE:wyrm_audio_test>")
endif()

if(TARGET wyrm::physics2d)
  add_executable(wyrm_physics2d_test physics2d/physics2d_test.cpp)
  target_link_libraries(wyrm_physics2d_test PRIVATE wyrm::physics2d)
  target_compile_features(wyrm_physics2d_test PRIVATE cxx_std_20)
  wyrm_enable_warnings(wyrm_physics2d_test)
  wyrm_add_test(physics2d "$<TARGET_FILE:wyrm_physics2d_test>")
endif()

if(TARGET wyrm::physics3d)
  add_executable(wyrm_physics3d_test physics3d/physics3d_test.cpp)
  target_link_libraries(wyrm_physics3d_test PRIVATE wyrm::physics3d)
  target_compile_features(wyrm_physics3d_test PRIVATE cxx_std_20)
  wyrm_enable_warnings(wyrm_physics3d_test)
  wyrm_add_test(physics3d "$<TARGET_FILE:wyrm_physics3d_test>")
endif()

if(TARGET wyrm::platform)
  add_executable(wyrm_present_mode_selection_test
    desktop/present_mode_selection_test.cpp)
  target_include_directories(wyrm_present_mode_selection_test PRIVATE
    "${_WYRM_SOURCE_DIR}/src/platform")
  target_compile_features(wyrm_present_mode_selection_test PRIVATE cxx_std_20)
  wyrm_enable_warnings(wyrm_present_mode_selection_test)
  wyrm_add_test(platform_present_mode_selection
    "$<TARGET_FILE:wyrm_present_mode_selection_test>")
endif()

if(TARGET wyrm::graphics)
  add_executable(wyrm_graphics_test graphics/device_test.cpp)
  target_link_libraries(wyrm_graphics_test PRIVATE wyrm::graphics)
  wyrm_add_render_test(wyrm_graphics_test)
  wyrm_add_test(graphics_device "$<TARGET_FILE:wyrm_graphics_test>"
    ${_wyrm_validation_argument})
  if(NOT WIN32)
    # Elevated Windows runners may ignore process-local Vulkan driver overrides.
    set(_wyrm_missing_vulkan_driver "${CMAKE_CURRENT_BINARY_DIR}/wyrm-missing-vulkan-driver.json")
    set(_wyrm_no_vulkan_environment
      "VK_DRIVER_FILES=${_wyrm_missing_vulkan_driver}"
      "VK_ICD_FILENAMES=${_wyrm_missing_vulkan_driver}"
      "VK_LOADER_DRIVERS_DISABLE=*"
      "VK_LOADER_DRIVERS_SELECT=")
    wyrm_add_test(graphics_no_vulkan_device "$<TARGET_FILE:wyrm_graphics_test>" --no-vulkan-device)
    set_tests_properties(graphics_no_vulkan_device PROPERTIES
      ENVIRONMENT "${_wyrm_no_vulkan_environment}")
  endif()

  add_executable(wyrm_graphics_triangle_test graphics/triangle_test.cpp)
  target_link_libraries(wyrm_graphics_triangle_test PRIVATE wyrm::graphics)
  wyrm_add_render_test(wyrm_graphics_triangle_test)
  wyrm_add_test(graphics_triangle "$<TARGET_FILE:wyrm_graphics_triangle_test>"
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

if(TARGET wyrm::render2d)
  add_executable(wyrm_render2d_test render2d/render2d_test.cpp)
  target_link_libraries(wyrm_render2d_test PRIVATE wyrm::render2d)
  wyrm_add_render_test(wyrm_render2d_test)
  wyrm_add_test(render2d "$<TARGET_FILE:wyrm_render2d_test>"
    ${_wyrm_font_arguments} ${_wyrm_validation_argument})

  add_executable(wyrm_render2d_geometry_test
    render2d/geometry_test.cpp "${_WYRM_SOURCE_DIR}/src/render2d/geometry.cpp")
  target_include_directories(wyrm_render2d_geometry_test PRIVATE
    "${_WYRM_SOURCE_DIR}/src" "${_WYRM_SOURCE_DIR}/include")
  target_link_libraries(wyrm_render2d_geometry_test PRIVATE glm::glm)
  target_compile_features(wyrm_render2d_geometry_test PRIVATE cxx_std_20)
  wyrm_enable_warnings(wyrm_render2d_geometry_test)
  wyrm_add_test(render2d_geometry "$<TARGET_FILE:wyrm_render2d_geometry_test>")

  add_executable(wyrm_render2d_geometry_render_test render2d/geometry_render_test.cpp)
  target_link_libraries(wyrm_render2d_geometry_render_test PRIVATE wyrm::render2d)
  wyrm_add_render_test(wyrm_render2d_geometry_render_test)
  wyrm_add_test(render2d_geometry_render "$<TARGET_FILE:wyrm_render2d_geometry_render_test>"
    ${_wyrm_validation_argument})

  function(wyrm_add_render2d_cpu_test name source)
    add_executable("wyrm_render2d_${name}_test" "${source}")
    target_link_libraries("wyrm_render2d_${name}_test" PRIVATE wyrm::render2d)
    target_compile_features("wyrm_render2d_${name}_test" PRIVATE cxx_std_20)
    wyrm_enable_warnings("wyrm_render2d_${name}_test")
    wyrm_add_test("render2d_${name}" "$<TARGET_FILE:wyrm_render2d_${name}_test>")
  endfunction()

  wyrm_add_render2d_cpu_test(logical_viewport render2d/logical_viewport_test.cpp)
  wyrm_add_render2d_cpu_test(particles render2d/particles_test.cpp)
  wyrm_add_render2d_cpu_test(sprite_animation render2d/sprite_animation_test.cpp)

  add_executable(wyrm_render2d_font_layout_test render2d/font_layout_test.cpp)
  target_link_libraries(wyrm_render2d_font_layout_test PRIVATE wyrm::render2d)
  wyrm_add_render_test(wyrm_render2d_font_layout_test)
  wyrm_add_test(render2d_font_layout "$<TARGET_FILE:wyrm_render2d_font_layout_test>"
    ${_wyrm_font_arguments} ${_wyrm_validation_argument})

  add_executable(wyrm_render2d_particles_render_test render2d/particles_render_test.cpp)
  target_link_libraries(wyrm_render2d_particles_render_test PRIVATE wyrm::render2d)
  wyrm_add_render_test(wyrm_render2d_particles_render_test)
  wyrm_add_test(render2d_particles_render "$<TARGET_FILE:wyrm_render2d_particles_render_test>"
    ${_wyrm_validation_argument})

  add_executable(wyrm_render2d_compositing_test render2d/compositing_test.cpp)
  target_link_libraries(wyrm_render2d_compositing_test PRIVATE wyrm::render2d)
  wyrm_add_render_test(wyrm_render2d_compositing_test)
  get_target_property(_wyrm_render2d_binary_dir wyrm_render2d BINARY_DIR)
  target_compile_definitions(wyrm_render2d_compositing_test PRIVATE
    "WYRM_RENDER2D_DEFAULT_VERTEX_SPIRV_PATH=\"${_wyrm_render2d_binary_dir}/shaders/WYRM_RENDER2D_VERTEX_SPIRV.spv\""
    "WYRM_RENDER2D_DEFAULT_FRAGMENT_SPIRV_PATH=\"${_wyrm_render2d_binary_dir}/shaders/WYRM_RENDER2D_FRAGMENT_SPIRV.spv\""
    "WYRM_RENDER2D_LEGACY_TEST_SPIRV_PATH=\"${CMAKE_CURRENT_BINARY_DIR}/shaders/WYRM_RENDER2D_LEGACY_TEST_SPIRV.spv\"")
  wyrm_compile_slang_shader(wyrm_render2d_compositing_test
    "${CMAKE_CURRENT_SOURCE_DIR}/render2d/shaders/parameterized.slang"
    fragmentMain fragment WYRM_RENDER2D_TEST_EFFECT_SPIRV)
  wyrm_compile_slang_shader(wyrm_render2d_compositing_test
    "${CMAKE_CURRENT_SOURCE_DIR}/render2d/shaders/bad_binding.slang"
    fragmentMain fragment WYRM_RENDER2D_BAD_BINDING_SPIRV)
  wyrm_compile_slang_shader(wyrm_render2d_compositing_test
    "${CMAKE_CURRENT_SOURCE_DIR}/render2d/shaders/uv_only.slang"
    fragmentMain fragment WYRM_RENDER2D_UV_ONLY_SPIRV)
  wyrm_compile_slang_shader(wyrm_render2d_compositing_test
    "${CMAKE_CURRENT_SOURCE_DIR}/render2d/shaders/constant.slang"
    fragmentMain fragment WYRM_RENDER2D_CONSTANT_SPIRV)
  wyrm_compile_slang_shader(wyrm_render2d_compositing_test
    "${CMAKE_CURRENT_SOURCE_DIR}/render2d/shaders/malformed_push.slang"
    fragmentMain fragment WYRM_RENDER2D_MALFORMED_PUSH_SPIRV)
  wyrm_compile_slang_shader(wyrm_render2d_compositing_test
    "${CMAKE_CURRENT_SOURCE_DIR}/render2d/shaders/legacy_fragment.slang"
    fragmentMain fragment WYRM_RENDER2D_LEGACY_TEST_SPIRV)
  wyrm_add_test(render2d_compositing "$<TARGET_FILE:wyrm_render2d_compositing_test>"
    ${_wyrm_validation_argument})
endif()

if(TARGET wyrm::ui)
  add_executable(wyrm_ui_test ui/ui_test.cpp)
  target_link_libraries(wyrm_ui_test PRIVATE wyrm::ui)
  wyrm_add_render_test(wyrm_ui_test)
  wyrm_add_test(ui "$<TARGET_FILE:wyrm_ui_test>"
    ${_wyrm_font_arguments} ${_wyrm_validation_argument})
endif()

if(TARGET wyrm::imgui)
  add_executable(wyrm_imgui_test imgui/imgui_test.cpp)
  target_link_libraries(wyrm_imgui_test PRIVATE wyrm::imgui)
  wyrm_add_render_test(wyrm_imgui_test)
  wyrm_add_test(imgui "$<TARGET_FILE:wyrm_imgui_test>"
    ${_wyrm_font_arguments} ${_wyrm_validation_argument})
endif()

if(TARGET wyrm::render3d)
  add_executable(wyrm_camera_test render3d/camera_test.cpp)
  target_link_libraries(wyrm_camera_test PRIVATE wyrm::render3d)
  target_compile_features(wyrm_camera_test PRIVATE cxx_std_20)
  wyrm_enable_warnings(wyrm_camera_test)
  wyrm_add_test(render3d_camera "$<TARGET_FILE:wyrm_camera_test>")

  add_executable(wyrm_render3d_test render3d/render3d_test.cpp)
  target_link_libraries(wyrm_render3d_test PRIVATE wyrm::render3d)
  if(TARGET wyrm::render2d)
    target_link_libraries(wyrm_render3d_test PRIVATE wyrm::render2d)
    target_compile_definitions(wyrm_render3d_test PRIVATE WYRM_TEST_HAS_RENDER2D=1)
  endif()
  wyrm_add_render_test(wyrm_render3d_test)
  set(_render3d_arguments render3d.png ${_wyrm_validation_argument})
  wyrm_add_test(render3d "$<TARGET_FILE:wyrm_render3d_test>" ${_render3d_arguments})

  add_executable(wyrm_animation_test render3d/animation_test.cpp)
  target_link_libraries(wyrm_animation_test PRIVATE wyrm::render3d)
  target_compile_features(wyrm_animation_test PRIVATE cxx_std_20)
  wyrm_enable_warnings(wyrm_animation_test)
  wyrm_add_test(render3d_animation "$<TARGET_FILE:wyrm_animation_test>")

  add_executable(wyrm_primitives_test render3d/primitives_test.cpp)
  target_link_libraries(wyrm_primitives_test PRIVATE wyrm::render3d)
  target_compile_features(wyrm_primitives_test PRIVATE cxx_std_20)
  wyrm_enable_warnings(wyrm_primitives_test)
  wyrm_add_test(render3d_primitives "$<TARGET_FILE:wyrm_primitives_test>")
endif()

if(TARGET wyrm_game_2d)
  set(_game_2d_arguments --headless --scripted-frames 240 ${_wyrm_validation_argument})
  wyrm_add_png_determinism_test(game_2d_deterministic wyrm_game_2d game-2d
    ${_game_2d_arguments})
  wyrm_add_test(game_2d_zero_step "$<TARGET_FILE:wyrm_game_2d>"
    --headless --scripted-frames 0 ${_wyrm_validation_argument})
endif()

if(TARGET wyrm_game_3d)
  set(_game_3d_arguments --headless --scripted-frames 180 ${_wyrm_validation_argument})
  wyrm_add_png_determinism_test(game_3d_deterministic wyrm_game_3d game-3d
    ${_game_3d_arguments})
endif()

if(TARGET wyrm::assets)
  add_executable(wyrm_asset_cpu_test assets/asset_cpu_test.cpp)
  target_link_libraries(wyrm_asset_cpu_test PRIVATE wyrm::assets)
  target_compile_features(wyrm_asset_cpu_test PRIVATE cxx_std_20)
  wyrm_enable_warnings(wyrm_asset_cpu_test)
  wyrm_add_test(asset_cpu "$<TARGET_FILE:wyrm_asset_cpu_test>")

  if(TARGET wyrm::render3d)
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

    add_executable(wyrm_animation_glb_test assets/animation_glb_test.cpp)
    target_link_libraries(wyrm_animation_glb_test PRIVATE wyrm::assets wyrm::render3d)
    wyrm_add_render_test(wyrm_animation_glb_test)
    wyrm_add_test(asset_animation "$<TARGET_FILE:wyrm_animation_glb_test>"
      "${_WYRM_SOURCE_DIR}/examples/bellrunner/data/bell/runner.glb" ${_wyrm_validation_argument})
  endif()
endif()

option(WYRM_TEST_DESKTOP_WSI "Run the desktop WSI test in an isolated session" OFF)
if(WYRM_TEST_DESKTOP_WSI)
  if(NOT TARGET wyrm::platform OR NOT TARGET wyrm::graphics OR NOT TARGET wyrm::render3d)
    message(FATAL_ERROR "WYRM_TEST_DESKTOP_WSI requires the desktop and Render3D modules")
  endif()

  add_executable(desktop_test desktop/desktop_test.cpp)
  target_link_libraries(desktop_test PRIVATE wyrm::platform wyrm::graphics wyrm::render3d)
  target_compile_features(desktop_test PRIVATE cxx_std_20)
  wyrm_enable_warnings(desktop_test)
  add_test(NAME desktop_wsi COMMAND desktop_test ${_wyrm_validation_argument})
  set_tests_properties(desktop_wsi PROPERTIES TIMEOUT 60)
endif()

set(_png_arguments --headless --scripted-frames 1 ${_wyrm_validation_argument})
if(TARGET wyrm_game_2d)
  set(_png_target wyrm_game_2d)
elseif(TARGET wyrm_game_3d)
  set(_png_target wyrm_game_3d)
else()
  set(_png_target "")
endif()
if(_png_target)
  string(JOIN " " _png_argument_string ${_png_arguments})
  wyrm_add_test(png_write_failure_reported "${CMAKE_COMMAND}"
    "-DWYRM_PROGRAM=$<TARGET_FILE:${_png_target}>"
    "-DWYRM_ARGUMENTS=${_png_argument_string}"
    "-DWYRM_OUTPUT_PATH=png-failure-target"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_png_write_failure.cmake")
endif()
