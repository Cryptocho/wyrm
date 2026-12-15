cmake_minimum_required(VERSION 3.27)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(Wyrm VERSION 0.1.0 LANGUAGES CXX)
  include(CTest)
  set(_WYRM_STANDALONE ON)
else()
  set(_WYRM_STANDALONE OFF)
endif()

set(_WYRM_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(_WYRM_BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}")
if(NOT DEFINED WYRM_SOURCE_CACHE_DIR AND DEFINED ENV{WYRM_SOURCE_CACHE_DIR})
  set(WYRM_SOURCE_CACHE_DIR "$ENV{WYRM_SOURCE_CACHE_DIR}")
endif()

option(WYRM_BUILD_HEADLESS "Build the offscreen graphics module and example" OFF)
option(WYRM_BUILD_2D "Build the 2D rendering module and example" OFF)
option(WYRM_BUILD_3D "Build the 3D rendering module and example" OFF)
option(WYRM_BUILD_MIXED "Build the combined 2D/3D example" OFF)
if(WYRM_BUILD_2D OR WYRM_BUILD_MIXED)
  set(_WYRM_BUILD_UI_DEFAULT ON)
else()
  set(_WYRM_BUILD_UI_DEFAULT OFF)
endif()
option(WYRM_BUILD_UI "Build the optional Clay UI module" ${_WYRM_BUILD_UI_DEFAULT})
option(WYRM_BUILD_IMGUI "Build the optional Dear ImGui module" OFF)
option(WYRM_BUILD_DESKTOP "Build the desktop platform module and example" OFF)
option(WYRM_BUILD_ASSETS "Build the optional GLB asset importer" OFF)
option(WYRM_BUILD_AUDIO "Build the optional audio module" OFF)
option(WYRM_BUILD_PHYSICS2D "Build the optional 2D physics module" OFF)
option(WYRM_BUILD_PHYSICS3D "Build the optional 3D physics module" OFF)
option(WYRM_BUILD_GAME_2D "Build the optional 2D game example" OFF)
option(WYRM_BUILD_GAME_3D "Build the optional 3D game example" OFF)
option(WYRM_BUILD_EXAMPLES "Build selected Wyrm examples" ${_WYRM_STANDALONE})
option(WYRM_ENABLE_VALIDATION "Use Vulkan validation by default in examples" OFF)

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

find_package(glm CONFIG REQUIRED)

add_library(wyrm_core STATIC
  src/core/fixed_step_clock.cpp
  src/core/input_state.cpp
  src/core/geometry.cpp
  src/core/transform.cpp)
add_library(wyrm::core ALIAS wyrm_core)
target_compile_features(wyrm_core PUBLIC cxx_std_20)
target_include_directories(wyrm_core PUBLIC "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
target_link_libraries(wyrm_core PUBLIC glm::glm)
wyrm_enable_warnings(wyrm_core)

if(WYRM_BUILD_AUDIO)
  include("${_WYRM_SOURCE_DIR}/cmake/Audio.cmake")
endif()
if(WYRM_BUILD_PHYSICS2D)
  include("${_WYRM_SOURCE_DIR}/cmake/Physics2D.cmake")
endif()
if(WYRM_BUILD_PHYSICS3D)
  include("${_WYRM_SOURCE_DIR}/cmake/Physics3D.cmake")
endif()

set(_WYRM_NEEDS_GRAPHICS OFF)
if(WYRM_BUILD_HEADLESS OR WYRM_BUILD_2D OR WYRM_BUILD_3D OR WYRM_BUILD_MIXED OR
   WYRM_BUILD_UI OR WYRM_BUILD_IMGUI OR WYRM_BUILD_DESKTOP OR WYRM_BUILD_ASSETS)
  set(_WYRM_NEEDS_GRAPHICS ON)
endif()
set(_WYRM_NEEDS_RENDER3D OFF)
if(WYRM_BUILD_3D OR WYRM_BUILD_MIXED OR WYRM_BUILD_ASSETS)
  set(_WYRM_NEEDS_RENDER3D ON)
endif()
if(WYRM_ENABLE_VALIDATION AND NOT _WYRM_NEEDS_GRAPHICS)
  message(FATAL_ERROR "WYRM_ENABLE_VALIDATION requires a Vulkan module")
endif()

if(_WYRM_NEEDS_GRAPHICS)
  if(NOT CMAKE_C_COMPILER_LOADED)
    enable_language(C)
  endif()
  include("${_WYRM_SOURCE_DIR}/cmake/Graphics.cmake")
endif()

if(_WYRM_NEEDS_RENDER3D)
  include("${_WYRM_SOURCE_DIR}/cmake/Render3D.cmake")
endif()
if(WYRM_BUILD_2D OR WYRM_BUILD_MIXED OR WYRM_BUILD_UI)
  include("${_WYRM_SOURCE_DIR}/cmake/Render2D.cmake")
endif()
if(WYRM_BUILD_UI)
  include("${_WYRM_SOURCE_DIR}/cmake/Ui.cmake")
endif()
if(WYRM_BUILD_ASSETS)
  include("${_WYRM_SOURCE_DIR}/cmake/Assets.cmake")
endif()
if(WYRM_BUILD_DESKTOP OR WYRM_BUILD_IMGUI)
  include("${_WYRM_SOURCE_DIR}/cmake/Desktop.cmake")
endif()
if(WYRM_BUILD_IMGUI)
  include("${_WYRM_SOURCE_DIR}/cmake/ImGui.cmake")
endif()

set(_WYRM_CJK_FONT "")
if(((WYRM_BUILD_GAME_2D OR WYRM_BUILD_GAME_3D) AND WYRM_BUILD_EXAMPLES) OR
   (_WYRM_STANDALONE AND BUILD_TESTING AND
     (WYRM_BUILD_2D OR WYRM_BUILD_MIXED OR WYRM_BUILD_UI)))
  set(_WYRM_CJK_FONT "${WYRM_FONT}")
  if(NOT _WYRM_CJK_FONT)
    set(_WYRM_CJK_FONT "$ENV{WYRM_FONT}")
  endif()
  if(NOT _WYRM_CJK_FONT)
    find_program(_WYRM_FC_MATCH fc-match)
    if(_WYRM_FC_MATCH)
      execute_process(COMMAND "${_WYRM_FC_MATCH}" -f "%{file}" "sans:charset=4e2d:weight=80"
        OUTPUT_VARIABLE _WYRM_CJK_FONT ERROR_QUIET)
    endif()
  endif()
  if(_WYRM_CJK_FONT)
    message(STATUS "Wyrm example/test font: ${_WYRM_CJK_FONT}")
  else()
    message(STATUS "No CJK font found; CJK-dependent tests will be skipped and examples use fallback fonts")
  endif()
endif()

if(WYRM_BUILD_HEADLESS AND (WYRM_BUILD_EXAMPLES OR (_WYRM_STANDALONE AND BUILD_TESTING)))
  add_library(wyrm_example_triangle STATIC "${_WYRM_SOURCE_DIR}/examples/triangle.cpp")
  target_compile_features(wyrm_example_triangle PUBLIC cxx_std_20)
  target_include_directories(wyrm_example_triangle PUBLIC
    "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/examples>")
  target_link_libraries(wyrm_example_triangle PUBLIC wyrm::graphics)
  wyrm_add_lvk_access(wyrm_example_triangle)
  wyrm_enable_warnings(wyrm_example_triangle)
  wyrm_compile_slang_shader(wyrm_example_triangle "${_WYRM_SOURCE_DIR}/shaders/triangle.slang"
    vertexMain vertex WYRM_VERTEX_SPIRV)
  wyrm_compile_slang_shader(wyrm_example_triangle "${_WYRM_SOURCE_DIR}/shaders/triangle.slang"
    fragmentMain fragment WYRM_FRAGMENT_SPIRV)

  if(WYRM_BUILD_EXAMPLES)
    add_executable(wyrm_headless "${_WYRM_SOURCE_DIR}/examples/headless_triangle.cpp")
    add_executable(wyrm::headless ALIAS wyrm_headless)
    target_compile_features(wyrm_headless PRIVATE cxx_std_20)
    target_link_libraries(wyrm_headless PRIVATE wyrm_example_triangle)
    wyrm_set_default_validation(wyrm_headless)
    wyrm_enable_warnings(wyrm_headless)
  endif()
endif()

function(wyrm_add_showcase target scene)
  add_executable(${target}
    "${_WYRM_SOURCE_DIR}/examples/showcase.cpp"
    "${_WYRM_SOURCE_DIR}/examples/observatory.cpp")
  target_compile_features(${target} PRIVATE cxx_std_20)
  target_compile_definitions(${target} PRIVATE "WYRM_SHOWCASE_SCENE=\"${scene}\"")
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

if(WYRM_BUILD_EXAMPLES AND WYRM_BUILD_3D)
  wyrm_add_showcase(wyrm_showcase_3d "3d")
endif()
if(WYRM_BUILD_EXAMPLES AND WYRM_BUILD_MIXED)
  wyrm_add_showcase(wyrm_showcase_mixed "mixed")
endif()

function(wyrm_add_game target alias build_option)
  cmake_parse_arguments(PARSE_ARGV 3 GAME "" "" "SOURCES;MODULES")
  foreach(_required_target IN LISTS GAME_MODULES)
    if(NOT TARGET "${_required_target}")
      message(FATAL_ERROR
        "${build_option} requires ${_required_target}; enable the matching Wyrm module")
    endif()
  endforeach()

  add_executable("${target}" ${GAME_SOURCES})
  add_executable("${alias}" ALIAS "${target}")
  target_compile_features("${target}" PRIVATE cxx_std_20)
  target_include_directories("${target}" PRIVATE "${_WYRM_SOURCE_DIR}/examples")
  target_link_libraries("${target}" PRIVATE ${GAME_MODULES})
  if(WYRM_BUILD_DESKTOP)
    target_compile_definitions("${target}" PRIVATE WYRM_GAME_DESKTOP=1)
    target_link_libraries("${target}" PRIVATE wyrm::platform)
  endif()
  if(_WYRM_CJK_FONT)
    target_compile_definitions("${target}" PRIVATE
      "WYRM_EXAMPLE_FONT=\"${_WYRM_CJK_FONT}\"")
  endif()
  wyrm_set_default_validation("${target}")
  wyrm_enable_warnings("${target}")
endfunction()

if(WYRM_BUILD_GAME_2D AND WYRM_BUILD_EXAMPLES)
  wyrm_add_game(wyrm_game_2d wyrm::game_2d WYRM_BUILD_GAME_2D
    SOURCES "${_WYRM_SOURCE_DIR}/examples/game_2d.cpp"
    MODULES wyrm::render2d wyrm::ui wyrm::physics2d wyrm::audio)
endif()

if(WYRM_BUILD_GAME_3D AND WYRM_BUILD_EXAMPLES)
  wyrm_add_game(wyrm_game_3d wyrm::game_3d WYRM_BUILD_GAME_3D
    SOURCES
      "${_WYRM_SOURCE_DIR}/examples/game_3d.cpp"
      "${_WYRM_SOURCE_DIR}/examples/bell_view.cpp"
    MODULES
      wyrm::render2d wyrm::ui wyrm::render3d wyrm::assets wyrm::physics3d wyrm::audio)
endif()

if(TARGET wyrm_game_2d OR TARGET wyrm_game_3d)
  if(TARGET wyrm_game_2d)
    set(_wyrm_game_data_dir "$<TARGET_FILE_DIR:wyrm_game_2d>/data")
  else()
    set(_wyrm_game_data_dir "$<TARGET_FILE_DIR:wyrm_game_3d>/data")
  endif()
  set(_wyrm_game_data_commands
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_wyrm_game_data_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
      "${_WYRM_SOURCE_DIR}/examples/data/sound" "${_wyrm_game_data_dir}/sound")
  if(TARGET wyrm_game_2d)
    list(APPEND _wyrm_game_data_commands
      COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${_WYRM_SOURCE_DIR}/examples/data/moon" "${_wyrm_game_data_dir}/moon")
  endif()
  if(TARGET wyrm_game_3d)
    list(APPEND _wyrm_game_data_commands
      COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${_WYRM_SOURCE_DIR}/examples/data/bell" "${_wyrm_game_data_dir}/bell")
  endif()
  add_custom_target(wyrm_game_data ${_wyrm_game_data_commands} VERBATIM)
  if(TARGET wyrm_game_2d)
    add_dependencies(wyrm_game_2d wyrm_game_data)
  endif()
  if(TARGET wyrm_game_3d)
    add_dependencies(wyrm_game_3d wyrm_game_data)
  endif()
endif()

if(_WYRM_STANDALONE AND BUILD_TESTING)
  add_subdirectory(tests)
endif()
