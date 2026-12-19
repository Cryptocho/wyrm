include_guard(GLOBAL)

if(NOT TARGET wyrm::render2d)
  message(FATAL_ERROR "WYRM_MODULES=ui requires the render2d module")
endif()

if(WYRM_CLAY_INCLUDE_DIR AND EXISTS "${WYRM_CLAY_INCLUDE_DIR}/clay.h")
  set(_wyrm_clay_include_dir "${WYRM_CLAY_INCLUDE_DIR}")
else()
  find_path(_wyrm_clay_include_dir NAMES clay.h)
endif()
if(_wyrm_clay_include_dir)
  file(STRINGS "${_wyrm_clay_include_dir}/clay.h" _wyrm_clay_version_line
    LIMIT_COUNT 1 REGEX "^// VERSION:")
  if(_wyrm_clay_version_line MATCHES "^// VERSION: ([0-9]+\\.[0-9]+)")
    set(_wyrm_clay_version "${CMAKE_MATCH_1}")
    if(NOT _wyrm_clay_version VERSION_EQUAL "0.14")
      set(_wyrm_clay_include_dir "")
    endif()
  else()
    set(_wyrm_clay_include_dir "")
  endif()
endif()
if(NOT _wyrm_clay_include_dir)
  include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
  wyrm_unpack_pinned(clay "clay-0.14.tar.gz"
    "https://github.com/nicbarker/clay/archive/refs/tags/v0.14.tar.gz"
    "ee8f6477020dd72afe8cf6f8d3ab6855980028289a2b677a1423d17aab983585"
    "clay-0.14" _WYRM_CLAY_SOURCE_DIR)
  set(_wyrm_clay_include_dir "${_WYRM_CLAY_SOURCE_DIR}")
endif()

add_library(wyrm_ui STATIC "${_WYRM_SOURCE_DIR}/src/ui/ui.cpp")
add_library(wyrm::ui ALIAS wyrm_ui)
target_compile_features(wyrm_ui PUBLIC cxx_std_20)
target_include_directories(wyrm_ui PUBLIC
  "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
target_include_directories(wyrm_ui SYSTEM PRIVATE "${_wyrm_clay_include_dir}")
target_link_libraries(wyrm_ui PUBLIC wyrm::render2d wyrm::core)
wyrm_enable_warnings(wyrm_ui)
