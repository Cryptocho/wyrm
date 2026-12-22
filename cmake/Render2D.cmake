function(_wyrm_find_freetype_target output_variable)
  foreach(_candidate IN ITEMS
      freetype
      Freetype::Freetype
      unofficial::freetype::freetype)
    if(TARGET "${_candidate}")
      set(${output_variable} "${_candidate}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  set(${output_variable} "" PARENT_SCOPE)
endfunction()

function(_wyrm_find_harfbuzz_target output_variable)
  foreach(_candidate IN ITEMS
      harfbuzz::harfbuzz
      HarfBuzz::HarfBuzz
      harfbuzz)
    if(TARGET "${_candidate}")
      set(${output_variable} "${_candidate}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  set(${output_variable} "" PARENT_SCOPE)
endfunction()

function(_wyrm_add_pinned_freetype source_dir)
  block(SCOPE_FOR VARIABLES)
    set(FT_DISABLE_ZLIB ON)
    set(FT_DISABLE_BZIP2 ON)
    set(FT_DISABLE_PNG ON)
    set(FT_DISABLE_HARFBUZZ ON)
    set(FT_DISABLE_BROTLI ON)
    set(FT_DISABLE_HVF ON)
    set(FT_REQUIRE_ZLIB OFF)
    set(FT_REQUIRE_BZIP2 OFF)
    set(FT_REQUIRE_PNG OFF)
    set(FT_REQUIRE_HARFBUZZ OFF)
    set(FT_REQUIRE_BROTLI OFF)
    set(SKIP_INSTALL_ALL ON)
    set(SKIP_INSTALL_HEADERS ON)
    set(SKIP_INSTALL_LIBRARIES ON)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    wyrm_add_dependency_subdirectory("${source_dir}"
      "${_WYRM_BINARY_DIR}/_deps/freetype-build")
  endblock()
endfunction()

function(_wyrm_add_pinned_harfbuzz source_dir)
  block(SCOPE_FOR VARIABLES)
    set(HB_BUILD_SUBSET OFF)
    set(HB_BUILD_UTILS OFF)
    set(HB_HAVE_CAIRO OFF)
    set(HB_HAVE_FREETYPE ON)
    set(HB_HAVE_GRAPHITE2 OFF)
    set(HB_HAVE_GLIB OFF)
    set(HB_HAVE_GOBJECT OFF)
    set(HB_HAVE_ICU OFF)
    set(HB_CMAKE_SHOW_NOTICE OFF)
    wyrm_add_dependency_subdirectory("${source_dir}"
      "${_WYRM_BINARY_DIR}/_deps/harfbuzz-build")
  endblock()
endfunction()

function(_wyrm_system_harfbuzz_has_ft_glue harfbuzz_target freetype_target output_variable)
  include(CheckCXXSourceCompiles)
  set(CMAKE_REQUIRED_LIBRARIES "${harfbuzz_target};${freetype_target}")
  unset(_WYRM_RENDER2D_SYSTEM_HARFBUZZ_HAS_FREETYPE_GLUE CACHE)
  check_cxx_source_compiles("
    #include <hb-ft.h>
    int main() {
      return hb_ft_font_create_referenced(nullptr) != nullptr;
    }"
    _WYRM_RENDER2D_SYSTEM_HARFBUZZ_HAS_FREETYPE_GLUE)
  set(${output_variable}
    "${_WYRM_RENDER2D_SYSTEM_HARFBUZZ_HAS_FREETYPE_GLUE}" PARENT_SCOPE)
endfunction()

_wyrm_find_freetype_target(_wyrm_freetype_target)
if(NOT _wyrm_freetype_target)
  find_package(Freetype CONFIG QUIET)
  _wyrm_find_freetype_target(_wyrm_freetype_target)
endif()
if(NOT _wyrm_freetype_target)
  find_package(freetype CONFIG QUIET)
  _wyrm_find_freetype_target(_wyrm_freetype_target)
endif()
if(NOT _wyrm_freetype_target)
  find_package(Freetype QUIET)
  _wyrm_find_freetype_target(_wyrm_freetype_target)
  if(NOT _wyrm_freetype_target AND FREETYPE_FOUND)
    add_library(wyrm_system_freetype INTERFACE)
    target_include_directories(wyrm_system_freetype SYSTEM INTERFACE
      ${FREETYPE_INCLUDE_DIRS})
    target_link_libraries(wyrm_system_freetype INTERFACE ${FREETYPE_LIBRARIES})
    set(_wyrm_freetype_target wyrm_system_freetype)
  endif()
endif()
if(NOT _wyrm_freetype_target)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(WYRM_FREETYPE2 QUIET IMPORTED_TARGET freetype2)
    if(TARGET PkgConfig::WYRM_FREETYPE2)
      set(_wyrm_freetype_target PkgConfig::WYRM_FREETYPE2)
    endif()
  endif()
endif()

if(NOT _wyrm_freetype_target)
  include("${_WYRM_SOURCE_DIR}/cmake/WyrmPinnedSources.cmake")
  wyrm_unpack_pinned(freetype "freetype-VER-2-13-3.tar.gz"
    "https://github.com/freetype/freetype/archive/refs/tags/VER-2-13-3.tar.gz"
    "bc5c898e4756d373e0d991bab053036c5eb2aa7c0d5c67e8662ddc6da40c4103"
    "freetype-VER-2-13-3" FREETYPE_SOURCE_DIR)
  _wyrm_add_pinned_freetype("${FREETYPE_SOURCE_DIR}")
  set(_wyrm_freetype_target freetype)
  set(_wyrm_freetype_is_pinned ON)
else()
  set(_wyrm_freetype_is_pinned OFF)
endif()

_wyrm_find_harfbuzz_target(_wyrm_harfbuzz_target)
if(NOT _wyrm_harfbuzz_target)
  find_package(harfbuzz CONFIG QUIET)
  _wyrm_find_harfbuzz_target(_wyrm_harfbuzz_target)
endif()
if(NOT _wyrm_harfbuzz_target)
  find_package(HarfBuzz CONFIG QUIET)
  _wyrm_find_harfbuzz_target(_wyrm_harfbuzz_target)
endif()
if(NOT _wyrm_harfbuzz_target)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(WYRM_HARFBUZZ QUIET IMPORTED_TARGET harfbuzz)
    if(TARGET PkgConfig::WYRM_HARFBUZZ)
      set(_wyrm_harfbuzz_target PkgConfig::WYRM_HARFBUZZ)
    endif()
  endif()
endif()

if(_wyrm_harfbuzz_target AND NOT _wyrm_freetype_is_pinned)
  _wyrm_system_harfbuzz_has_ft_glue(
    "${_wyrm_harfbuzz_target}" "${_wyrm_freetype_target}"
    _wyrm_system_harfbuzz_has_ft_glue)
else()
  set(_wyrm_system_harfbuzz_has_ft_glue OFF)
endif()

if(NOT _wyrm_system_harfbuzz_has_ft_glue)
  if(TARGET harfbuzz)
    message(FATAL_ERROR
      "The existing harfbuzz target does not provide hb-ft FreeType glue, "
      "and its target name prevents building the pinned fallback")
  endif()
  # HarfBuzz's CMake build recognizes only the literal target name `freetype`.
  # Create a local adapter only when a source build needs it.
  if(NOT TARGET freetype)
    add_library(freetype INTERFACE)
    target_link_libraries(freetype INTERFACE ${_wyrm_freetype_target})
  endif()
  include("${_WYRM_SOURCE_DIR}/cmake/WyrmPinnedSources.cmake")
  wyrm_unpack_pinned(harfbuzz "harfbuzz-10.4.0.tar.gz"
    "https://github.com/harfbuzz/harfbuzz/archive/refs/tags/10.4.0.tar.gz"
    "0d25a3f74af4e8744700ac19050af5a80ae330378a5802a5cd71e523bb6fda1f"
    "harfbuzz-10.4.0" HARFBUZZ_SOURCE_DIR)
  _wyrm_add_pinned_harfbuzz("${HARFBUZZ_SOURCE_DIR}")
  set(_wyrm_harfbuzz_target harfbuzz)
endif()

add_library(wyrm_render2d STATIC
  "${_WYRM_SOURCE_DIR}/src/render2d/camera.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/canvas.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/effect.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/font.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/geometry.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/logical_viewport.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/particles.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/sprite_batch.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/sprite_animation.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/texture.cpp")
add_library(wyrm::render2d ALIAS wyrm_render2d)
wyrm_add_render_module(wyrm_render2d)
target_link_libraries(wyrm_render2d
  PUBLIC wyrm::graphics
  PRIVATE ${_wyrm_freetype_target} ${_wyrm_harfbuzz_target})

wyrm_compile_slang_shader(wyrm_render2d "${_WYRM_SOURCE_DIR}/shaders/render2d/sprite.slang"
  vertexMain vertex WYRM_RENDER2D_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render2d "${_WYRM_SOURCE_DIR}/shaders/render2d/sprite.slang"
  fragmentMain fragment WYRM_RENDER2D_FRAGMENT_SPIRV)
