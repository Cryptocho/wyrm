if(WIN32)
  find_package(freetype CONFIG REQUIRED)
  find_package(harfbuzz CONFIG REQUIRED)
  set(_wyrm_freetype_target freetype)
  set(_wyrm_harfbuzz_target harfbuzz::harfbuzz)
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(FREETYPE2 REQUIRED IMPORTED_TARGET freetype2)
  pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
  set(_wyrm_freetype_target PkgConfig::FREETYPE2)
  set(_wyrm_harfbuzz_target PkgConfig::HARFBUZZ)
endif()

add_library(wyrm_render2d STATIC
  "${_WYRM_SOURCE_DIR}/src/render2d/camera.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/font.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/sprite_batch.cpp"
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
