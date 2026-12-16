include_guard(GLOBAL)

if(NOT TARGET wyrm::graphics)
  message(FATAL_ERROR "WYRM_MODULES=platform requires the Wyrm graphics target")
endif()

set(_wyrm_desktop_root "${CMAKE_CURRENT_LIST_DIR}/..")

# Prefer GLFW's CMake package; pkg-config is a portable fallback on Linux distributions.
find_package(glfw3 3.4 CONFIG QUIET)
if(TARGET glfw3::glfw)
  set(_wyrm_glfw_target glfw3::glfw)
elseif(TARGET glfw)
  set(_wyrm_glfw_target glfw)
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(GLFW3 REQUIRED IMPORTED_TARGET glfw3>=3.4)
  set(_wyrm_glfw_target PkgConfig::GLFW3)
endif()

add_library(wyrm_platform STATIC
  "${_wyrm_desktop_root}/src/platform/desktop.cpp"
  "${_wyrm_desktop_root}/src/platform/window.cpp"
  "${_wyrm_desktop_root}/src/platform/vulkan_presenter.cpp")
add_library(wyrm::platform ALIAS wyrm_platform)
wyrm_add_render_module(wyrm_platform)
target_link_libraries(wyrm_platform PUBLIC wyrm::core wyrm::graphics
  PRIVATE "${_wyrm_glfw_target}")
