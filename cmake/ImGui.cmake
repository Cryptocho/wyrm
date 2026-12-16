include_guard(GLOBAL)

if(NOT TARGET wyrm::graphics OR NOT TARGET wyrm::platform)
  message(FATAL_ERROR "WYRM_MODULES=imgui requires the graphics and platform modules")
endif()

if(WIN32)
  find_package(imgui CONFIG REQUIRED)
  set(_wyrm_imgui_target imgui::imgui)
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(IMGUI REQUIRED IMPORTED_TARGET imgui)
  set(_wyrm_imgui_target PkgConfig::IMGUI)
endif()

add_library(wyrm_imgui STATIC "${_WYRM_SOURCE_DIR}/src/imgui/imgui.cpp")
add_library(wyrm::imgui ALIAS wyrm_imgui)
target_compile_features(wyrm_imgui PUBLIC cxx_std_20)
target_include_directories(wyrm_imgui PUBLIC
  "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
target_link_libraries(wyrm_imgui
  PUBLIC wyrm::graphics wyrm::platform
  PRIVATE ${_wyrm_imgui_target})
wyrm_add_lvk_access(wyrm_imgui)
wyrm_enable_warnings(wyrm_imgui)
