include_guard(GLOBAL)

if(NOT TARGET wyrm::graphics)
  message(FATAL_ERROR "WYRM_BUILD_DESKTOP requires the Wyrm graphics target")
endif()
if(NOT TARGET wyrm::render3d)
  message(FATAL_ERROR "WYRM_BUILD_DESKTOP requires the Wyrm Render3D target")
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
  "${_wyrm_desktop_root}/src/platform/window.cpp"
  "${_wyrm_desktop_root}/src/platform/vulkan_presenter.cpp")
add_library(wyrm::platform ALIAS wyrm_platform)
wyrm_add_render_module(wyrm_platform)
target_link_libraries(wyrm_platform PUBLIC wyrm::core PRIVATE "${_wyrm_glfw_target}" wyrm::graphics)

add_executable(wyrm_desktop
  "${_wyrm_desktop_root}/examples/desktop.cpp"
  "${_wyrm_desktop_root}/examples/observatory.cpp")
add_executable(wyrm::desktop ALIAS wyrm_desktop)
# Desktop validation is opt-in (--validation). Some Wayland-only validation layers
# do not intercept X11 surface creation, even if GLFW itself supports both platforms.
target_compile_features(wyrm_desktop PRIVATE cxx_std_20)
target_include_directories(wyrm_desktop PRIVATE "${_WYRM_SOURCE_DIR}/examples" "${_WYRM_SOURCE_DIR}/tests")
target_link_libraries(wyrm_desktop PRIVATE wyrm::platform wyrm::graphics wyrm::render3d)
if(WYRM_BUILD_ASSETS)
  target_link_libraries(wyrm_desktop PRIVATE wyrm::assets)
  target_compile_definitions(wyrm_desktop PRIVATE WYRM_WITH_ASSETS=1)
endif()
wyrm_enable_warnings(wyrm_desktop)
