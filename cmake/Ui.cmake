include_guard(GLOBAL)

if(NOT TARGET wyrm::render2d)
  message(FATAL_ERROR "WYRM_BUILD_UI requires the Wyrm 2D rendering module")
endif()

find_path(WYRM_CLAY_INCLUDE_DIR NAMES clay.h REQUIRED)

add_library(wyrm_ui STATIC "${_WYRM_SOURCE_DIR}/src/ui/ui.cpp")
add_library(wyrm::ui ALIAS wyrm_ui)
target_compile_features(wyrm_ui PUBLIC cxx_std_20)
target_include_directories(wyrm_ui PUBLIC
  "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
target_include_directories(wyrm_ui SYSTEM PRIVATE "${WYRM_CLAY_INCLUDE_DIR}")
target_link_libraries(wyrm_ui PUBLIC wyrm::render2d wyrm::core)
wyrm_enable_warnings(wyrm_ui)
