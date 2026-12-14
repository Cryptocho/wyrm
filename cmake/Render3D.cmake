find_package(glm CONFIG REQUIRED)

add_library(wyrm_render3d STATIC
  "${PROJECT_SOURCE_DIR}/src/render3d/renderer.cpp")
add_library(wyrm::render3d ALIAS wyrm_render3d)
wyrm_add_render_module(wyrm_render3d)
target_link_libraries(wyrm_render3d PUBLIC wyrm::graphics glm::glm)

wyrm_compile_slang_shader(wyrm_render3d "${PROJECT_SOURCE_DIR}/shaders/render3d/scene.slang"
  vertexMain vertex WYRM_RENDER3D_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${PROJECT_SOURCE_DIR}/shaders/render3d/scene.slang"
  fragmentMain fragment WYRM_RENDER3D_FRAGMENT_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${PROJECT_SOURCE_DIR}/shaders/render3d/scene.slang"
  shadowVertexMain vertex WYRM_RENDER3D_SHADOW_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${PROJECT_SOURCE_DIR}/shaders/render3d/sky.slang"
  skyVertexMain vertex WYRM_RENDER3D_SKY_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${PROJECT_SOURCE_DIR}/shaders/render3d/sky.slang"
  skyFragmentMain fragment WYRM_RENDER3D_SKY_FRAGMENT_SPIRV)
target_compile_definitions(wyrm_render3d PRIVATE
  "WYRM_RENDER3D_VERTEX_SPIRV_FILE=\"${WYRM_RENDER3D_VERTEX_SPIRV}\""
  "WYRM_RENDER3D_FRAGMENT_SPIRV_FILE=\"${WYRM_RENDER3D_FRAGMENT_SPIRV}\""
  "WYRM_RENDER3D_SHADOW_VERTEX_SPIRV_FILE=\"${WYRM_RENDER3D_SHADOW_VERTEX_SPIRV}\""
  "WYRM_RENDER3D_SKY_VERTEX_SPIRV_FILE=\"${WYRM_RENDER3D_SKY_VERTEX_SPIRV}\""
  "WYRM_RENDER3D_SKY_FRAGMENT_SPIRV_FILE=\"${WYRM_RENDER3D_SKY_FRAGMENT_SPIRV}\"")
