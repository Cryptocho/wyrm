include_guard(GLOBAL)

if(NOT TARGET wyrm::graphics)
  message(FATAL_ERROR "WYRM_MODULES=platform requires the Wyrm graphics target")
endif()

set(_wyrm_desktop_root "${CMAKE_CURRENT_LIST_DIR}/..")

include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
# Wyrm uses the platform IME entry points from GLFW #2130; a packaged GLFW
# cannot guarantee that API and its platform behavior.
set(_wyrm_glfw_revision "068858eece20cd6b6128f6f07a1d61f2dc2cbfaf")
wyrm_unpack_pinned(glfw "glfw-${_wyrm_glfw_revision}.tar.gz"
  "https://github.com/glfw/glfw/archive/${_wyrm_glfw_revision}.tar.gz"
  "e90335cc2f80a97ae0be9edcb9a600ed801a1340fa0435acb8022742f763d715"
  "glfw-${_wyrm_glfw_revision}" WYRM_GLFW_SOURCE_DIR)

block()
  # Keep the upstream project's options local to this subdirectory.
  set(GLFW_BUILD_EXAMPLES OFF)
  set(GLFW_BUILD_TESTS OFF)
  set(GLFW_BUILD_DOCS OFF)
  set(GLFW_INSTALL OFF)
  set(GLFW_LIBRARY_TYPE STATIC)

  add_subdirectory("${WYRM_GLFW_SOURCE_DIR}"
    "${_WYRM_BINARY_DIR}/_deps/glfw-${_wyrm_glfw_revision}-build"
    EXCLUDE_FROM_ALL)
endblock()

add_library(wyrm_platform STATIC
  "${_wyrm_desktop_root}/src/platform/desktop.cpp"
  "${_wyrm_desktop_root}/src/platform/window.cpp"
  "${_wyrm_desktop_root}/src/platform/vulkan_presenter.cpp")
add_library(wyrm::platform ALIAS wyrm_platform)
wyrm_add_render_module(wyrm_platform)
target_link_libraries(wyrm_platform PUBLIC wyrm::core wyrm::graphics
  PRIVATE glfw)
