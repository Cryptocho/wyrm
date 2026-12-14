add_library(wyrm_render2d STATIC
  "${PROJECT_SOURCE_DIR}/src/render2d/sprite_batch.cpp"
  "${PROJECT_SOURCE_DIR}/src/render2d/texture.cpp")
add_library(wyrm::render2d ALIAS wyrm_render2d)
wyrm_add_render_module(wyrm_render2d)
target_link_libraries(wyrm_render2d PUBLIC wyrm::graphics)

wyrm_compile_slang_shader(wyrm_render2d "${PROJECT_SOURCE_DIR}/shaders/render2d/sprite.slang"
  vertexMain vertex WYRM_RENDER2D_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render2d "${PROJECT_SOURCE_DIR}/shaders/render2d/sprite.slang"
  fragmentMain fragment WYRM_RENDER2D_FRAGMENT_SPIRV)
target_compile_definitions(wyrm_render2d PRIVATE
  "WYRM_RENDER2D_VERTEX_SPIRV_FILE=\"${WYRM_RENDER2D_VERTEX_SPIRV}\""
  "WYRM_RENDER2D_FRAGMENT_SPIRV_FILE=\"${WYRM_RENDER2D_FRAGMENT_SPIRV}\"")

if(WYRM_BUILD_2D)
  add_executable(wyrm_skyline "${PROJECT_SOURCE_DIR}/examples/skyline.cpp")
  target_link_libraries(wyrm_skyline PRIVATE wyrm::render2d)
  wyrm_enable_warnings(wyrm_skyline)
  if(WYRM_ENABLE_VALIDATION)
    wyrm_set_default_validation(wyrm_skyline)
  endif()
endif()

if(WYRM_BUILD_MIXED)
  add_library(wyrm_example_instrument STATIC "${PROJECT_SOURCE_DIR}/examples/instrument.cpp")
  add_library(wyrm::example_instrument ALIAS wyrm_example_instrument)
  target_include_directories(wyrm_example_instrument PUBLIC "${PROJECT_SOURCE_DIR}/examples")
  target_link_libraries(wyrm_example_instrument PUBLIC wyrm::render2d)
  wyrm_enable_warnings(wyrm_example_instrument)
endif()
