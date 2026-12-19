include_guard(GLOBAL)

if(NOT TARGET wyrm::graphics OR NOT TARGET wyrm::platform)
  message(FATAL_ERROR "WYRM_MODULES=imgui requires the graphics and platform modules")
endif()

if(TARGET imgui::imgui)
  set(_wyrm_imgui_target imgui::imgui)
  set(_wyrm_imgui_parent_target ON)
elseif(TARGET imgui)
  set(_wyrm_imgui_target imgui)
  set(_wyrm_imgui_parent_target ON)
elseif(TARGET PkgConfig::IMGUI)
  set(_wyrm_imgui_target PkgConfig::IMGUI)
  set(_wyrm_imgui_parent_target ON)
else()
  find_package(imgui 1.92 CONFIG QUIET)
  if(TARGET imgui::imgui)
    set(_wyrm_imgui_target imgui::imgui)
  else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(IMGUI QUIET IMPORTED_TARGET GLOBAL "imgui>=1.92.0")
    endif()
    if(TARGET PkgConfig::IMGUI)
      set(_wyrm_imgui_target PkgConfig::IMGUI)
    endif()
  endif()
endif()

set(_wyrm_imgui_system_compatible OFF)
if(_wyrm_imgui_parent_target)
  get_target_property(_wyrm_imgui_imported "${_wyrm_imgui_target}" IMPORTED)
  if(NOT _wyrm_imgui_imported)
    # Parent-built targets cannot be consumed by try_compile; trust the parent.
    set(_wyrm_imgui_system_compatible ON)
  endif()
endif()
if(NOT _wyrm_imgui_system_compatible AND _wyrm_imgui_target)
  get_target_property(_wyrm_imgui_imported "${_wyrm_imgui_target}" IMPORTED)
  if(_wyrm_imgui_imported)
    include(CheckCXXSourceCompiles)
    block(SCOPE_FOR VARIABLES)
      set(CMAKE_REQUIRED_LIBRARIES "${_wyrm_imgui_target}")
      if(TARGET Vulkan::Vulkan)
        get_target_property(_wyrm_vulkan_imported Vulkan::Vulkan IMPORTED)
        if(_wyrm_vulkan_imported)
          list(APPEND CMAKE_REQUIRED_LIBRARIES Vulkan::Vulkan)
        endif()
      endif()
      if(_wyrm_vulkan_headers_include)
        list(APPEND CMAKE_REQUIRED_INCLUDES "${_wyrm_vulkan_headers_include}")
      endif()
      unset(_WYRM_IMGUI_BACKEND_API_COMPATIBLE CACHE)
      check_cxx_source_compiles([=[
        #include <vulkan/vulkan.h>
        #include <imgui.h>
        #include <imgui_impl_vulkan.h>
        static_assert(IMGUI_VERSION_NUM >= 19200, "dynamic texture API required");
        int main() {
          ImGui_ImplVulkan_InitInfo info{};
          info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
          (void)ImGui_ImplVulkan_Init(nullptr);
          ImGui_ImplVulkan_UpdateTexture(nullptr);
          return 0;
        }
      ]=] _WYRM_IMGUI_BACKEND_API_COMPATIBLE)
    endblock()
    if(_WYRM_IMGUI_BACKEND_API_COMPATIBLE)
      set(_wyrm_imgui_system_compatible ON)
    endif()
  endif()
endif()

if(NOT _wyrm_imgui_system_compatible)
  include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
  wyrm_unpack_pinned(imgui "imgui-1.92.8.tar.gz"
    "https://github.com/ocornut/imgui/archive/refs/tags/v1.92.8.tar.gz"
    "fecb33d33930e12ff53a34064e9d3a06c8f7c3e04408f14cd36c80e3faac863b"
    "imgui-1.92.8" _WYRM_IMGUI_SOURCE_DIR)
  add_library(wyrm_imgui_dependency STATIC
    "${_WYRM_IMGUI_SOURCE_DIR}/imgui.cpp"
    "${_WYRM_IMGUI_SOURCE_DIR}/imgui_draw.cpp"
    "${_WYRM_IMGUI_SOURCE_DIR}/imgui_tables.cpp"
    "${_WYRM_IMGUI_SOURCE_DIR}/imgui_widgets.cpp"
    "${_WYRM_IMGUI_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp")
  target_compile_features(wyrm_imgui_dependency PUBLIC cxx_std_11)
  if(_wyrm_vulkan_headers_include)
    target_include_directories(wyrm_imgui_dependency SYSTEM BEFORE PRIVATE
      "${_wyrm_vulkan_headers_include}")
  endif()
  target_include_directories(wyrm_imgui_dependency SYSTEM PUBLIC
    "${_WYRM_IMGUI_SOURCE_DIR}"
    "${_WYRM_IMGUI_SOURCE_DIR}/backends")
  target_link_libraries(wyrm_imgui_dependency PRIVATE Vulkan::Vulkan)
  set(_wyrm_imgui_target wyrm_imgui_dependency)
endif()

add_library(wyrm_imgui STATIC "${_WYRM_SOURCE_DIR}/src/imgui/imgui.cpp")
add_library(wyrm::imgui ALIAS wyrm_imgui)
target_compile_features(wyrm_imgui PUBLIC cxx_std_20)
target_include_directories(wyrm_imgui PUBLIC
  "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
target_link_libraries(wyrm_imgui
  PUBLIC wyrm::graphics wyrm::platform
  PRIVATE ${_wyrm_imgui_target} Vulkan::Vulkan)
wyrm_add_lvk_access(wyrm_imgui)
wyrm_enable_warnings(wyrm_imgui)
