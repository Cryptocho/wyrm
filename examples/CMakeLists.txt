if("triangle" IN_LIST _WYRM_SELECTED_EXAMPLES OR
   (_WYRM_STANDALONE AND BUILD_TESTING AND "graphics" IN_LIST _WYRM_MODULES AND
     "triangle" IN_LIST _WYRM_REQUESTED_EXAMPLES))
  add_subdirectory(triangle)
endif()
if("hello_world" IN_LIST _WYRM_SELECTED_EXAMPLES)
  add_subdirectory(hello_world)
endif()
if("moonwake" IN_LIST _WYRM_SELECTED_EXAMPLES)
  add_subdirectory(moonwake)
endif()
if("bellrunner" IN_LIST _WYRM_SELECTED_EXAMPLES)
  add_subdirectory(bellrunner)
endif()
if("skyline" IN_LIST _WYRM_SELECTED_EXAMPLES)
  add_subdirectory(skyline)
endif()
if("sun_archive" IN_LIST _WYRM_SELECTED_EXAMPLES OR
   "mixed" IN_LIST _WYRM_SELECTED_EXAMPLES OR "desktop" IN_LIST _WYRM_SELECTED_EXAMPLES)
  add_subdirectory(sun_archive)
endif()

set(_WYRM_CJK_FONT "")
if("moonwake" IN_LIST _WYRM_SELECTED_EXAMPLES OR "bellrunner" IN_LIST _WYRM_SELECTED_EXAMPLES OR
   (_WYRM_STANDALONE AND BUILD_TESTING AND
     ("render2d" IN_LIST _WYRM_MODULES OR "ui" IN_LIST _WYRM_MODULES)))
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
set(_WYRM_CJK_FONT "${_WYRM_CJK_FONT}" PARENT_SCOPE)

function(wyrm_configure_game target)
  target_include_directories(${target} PRIVATE "${_WYRM_SOURCE_DIR}/examples/common")
  target_link_libraries(${target} PRIVATE ${ARGN})
  if(TARGET wyrm::platform)
    target_compile_definitions(${target} PRIVATE WYRM_GAME_DESKTOP=1)
    target_link_libraries(${target} PRIVATE wyrm::platform)
  endif()
  if(_WYRM_CJK_FONT)
    target_compile_definitions(${target} PRIVATE "WYRM_EXAMPLE_FONT=\"${_WYRM_CJK_FONT}\"")
  endif()
endfunction()

if(TARGET wyrm_game_2d)
  wyrm_configure_game(wyrm_game_2d
    wyrm::render2d wyrm::ui wyrm::physics2d wyrm::audio)
endif()
if(TARGET wyrm_game_3d)
  wyrm_configure_game(wyrm_game_3d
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
      "${_WYRM_SOURCE_DIR}/examples/common/data/sound" "${_wyrm_game_data_dir}/sound")
  if(TARGET wyrm_game_2d)
    list(APPEND _wyrm_game_data_commands
      COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${_WYRM_SOURCE_DIR}/examples/moonwake/data/moon" "${_wyrm_game_data_dir}/moon")
  endif()
  if(TARGET wyrm_game_3d)
    list(APPEND _wyrm_game_data_commands
      COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${_WYRM_SOURCE_DIR}/examples/bellrunner/data/bell" "${_wyrm_game_data_dir}/bell")
  endif()
  add_custom_target(wyrm_game_data ${_wyrm_game_data_commands} VERBATIM)
  if(TARGET wyrm_game_2d)
    add_dependencies(wyrm_game_2d wyrm_game_data)
  endif()
  if(TARGET wyrm_game_3d)
    add_dependencies(wyrm_game_3d wyrm_game_data)
  endif()
endif()

foreach(_target IN ITEMS
    wyrm_hello wyrm_headless wyrm_game_2d wyrm_game_3d wyrm_skyline
    wyrm_showcase_3d wyrm_showcase_mixed wyrm_desktop)
  if(TARGET ${_target})
    target_compile_features(${_target} PRIVATE cxx_std_20)
    wyrm_enable_warnings(${_target})
    wyrm_set_default_validation(${_target})
    set_target_properties(${_target} PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${_WYRM_BINARY_DIR}")
  endif()
endforeach()
