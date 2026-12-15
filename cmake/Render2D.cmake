find_package(PkgConfig REQUIRED)
pkg_check_modules(FREETYPE2 REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)

add_library(wyrm_render2d STATIC
  "${_WYRM_SOURCE_DIR}/src/render2d/camera.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/font.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/sprite_batch.cpp"
  "${_WYRM_SOURCE_DIR}/src/render2d/texture.cpp")
add_library(wyrm::render2d ALIAS wyrm_render2d)
wyrm_add_render_module(wyrm_render2d)
target_link_libraries(wyrm_render2d
  PUBLIC wyrm::graphics
  PRIVATE PkgConfig::FREETYPE2 PkgConfig::HARFBUZZ)

wyrm_compile_slang_shader(wyrm_render2d "${_WYRM_SOURCE_DIR}/shaders/render2d/sprite.slang"
  vertexMain vertex WYRM_RENDER2D_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render2d "${_WYRM_SOURCE_DIR}/shaders/render2d/sprite.slang"
  fragmentMain fragment WYRM_RENDER2D_FRAGMENT_SPIRV)

if(WYRM_BUILD_2D AND WYRM_BUILD_EXAMPLES)
  add_executable(wyrm_skyline "${_WYRM_SOURCE_DIR}/examples/skyline.cpp")
  target_link_libraries(wyrm_skyline PRIVATE wyrm::render2d)
  wyrm_enable_warnings(wyrm_skyline)
  wyrm_set_default_validation(wyrm_skyline)
endif()

if(WYRM_BUILD_MIXED AND WYRM_BUILD_EXAMPLES)
  add_library(wyrm_example_instrument STATIC "${_WYRM_SOURCE_DIR}/examples/instrument.cpp")
  add_library(wyrm::example_instrument ALIAS wyrm_example_instrument)
  target_include_directories(wyrm_example_instrument PUBLIC "${_WYRM_SOURCE_DIR}/examples")
  target_link_libraries(wyrm_example_instrument PUBLIC wyrm::render2d)
  wyrm_enable_warnings(wyrm_example_instrument)
endif()
