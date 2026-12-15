find_package(glm CONFIG REQUIRED)

file(GLOB _wyrm_render3d_sources CONFIGURE_DEPENDS
  "${_WYRM_SOURCE_DIR}/src/render3d/*.cpp")
list(SORT _wyrm_render3d_sources)
if(NOT _wyrm_render3d_sources)
  message(FATAL_ERROR "No Render3D implementation sources found")
endif()
add_library(wyrm_render3d STATIC ${_wyrm_render3d_sources})
add_library(wyrm::render3d ALIAS wyrm_render3d)
wyrm_add_render_module(wyrm_render3d)
target_link_libraries(wyrm_render3d PUBLIC wyrm::graphics glm::glm)

wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  scene_vertex vertex WYRM_RENDER3D_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  scene_fragment fragment WYRM_RENDER3D_FRAGMENT_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  shadowVertexMain vertex WYRM_RENDER3D_SHADOW_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  prepass_vertex vertex WYRM_RENDER3D_PREPASS_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  prepass_fragment fragment WYRM_RENDER3D_PREPASS_FRAGMENT_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/sky.slang"
  sky_vertex vertex WYRM_RENDER3D_SKY_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/sky.slang"
  sky_fragment fragment WYRM_RENDER3D_SKY_FRAGMENT_SPIRV)

wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/air.slang"
  air_vertex vertex WYRM_RENDER3D_AIR_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/air.slang"
  ao_fragment fragment WYRM_RENDER3D_AO_FRAGMENT_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/air.slang"
  ao_denoise_fragment fragment WYRM_RENDER3D_AO_DENOISE_FRAGMENT_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/air.slang"
  scatter_fragment fragment WYRM_RENDER3D_SCATTER_FRAGMENT_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/air.slang"
  scatterComposite_fragment fragment WYRM_RENDER3D_SCATTER_COMPOSITE_FRAGMENT_SPIRV)

wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/post.slang"
  post_vertex vertex WYRM_RENDER3D_POST_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/post.slang"
  bloomDownMain fragment WYRM_RENDER3D_BLOOM_DOWN_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/post.slang"
  bloomUpMain fragment WYRM_RENDER3D_BLOOM_UP_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/post.slang"
  toneMapMain fragment WYRM_RENDER3D_TONE_MAP_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/post.slang"
  fxaaMain fragment WYRM_RENDER3D_FXAA_SPIRV)

target_compile_definitions(wyrm_render3d PRIVATE
  "WYRM_RENDER3D_VERTEX_SPIRV_FILE=\"${WYRM_RENDER3D_VERTEX_SPIRV}\""
  "WYRM_RENDER3D_FRAGMENT_SPIRV_FILE=\"${WYRM_RENDER3D_FRAGMENT_SPIRV}\""
  "WYRM_RENDER3D_SHADOW_VERTEX_SPIRV_FILE=\"${WYRM_RENDER3D_SHADOW_VERTEX_SPIRV}\""
  "WYRM_RENDER3D_PREPASS_VERTEX_SPIRV_FILE=\"${WYRM_RENDER3D_PREPASS_VERTEX_SPIRV}\""
  "WYRM_RENDER3D_PREPASS_FRAGMENT_SPIRV_FILE=\"${WYRM_RENDER3D_PREPASS_FRAGMENT_SPIRV}\""
  "WYRM_RENDER3D_SKY_VERTEX_SPIRV_FILE=\"${WYRM_RENDER3D_SKY_VERTEX_SPIRV}\""
  "WYRM_RENDER3D_SKY_FRAGMENT_SPIRV_FILE=\"${WYRM_RENDER3D_SKY_FRAGMENT_SPIRV}\""
  "WYRM_RENDER3D_AIR_VERTEX_SPIRV_FILE=\"${WYRM_RENDER3D_AIR_VERTEX_SPIRV}\""
  "WYRM_RENDER3D_AO_FRAGMENT_SPIRV_FILE=\"${WYRM_RENDER3D_AO_FRAGMENT_SPIRV}\""
  "WYRM_RENDER3D_AO_DENOISE_FRAGMENT_SPIRV_FILE=\"${WYRM_RENDER3D_AO_DENOISE_FRAGMENT_SPIRV}\""
  "WYRM_RENDER3D_SCATTER_FRAGMENT_SPIRV_FILE=\"${WYRM_RENDER3D_SCATTER_FRAGMENT_SPIRV}\""
  "WYRM_RENDER3D_SCATTER_COMPOSITE_FRAGMENT_SPIRV_FILE=\"${WYRM_RENDER3D_SCATTER_COMPOSITE_FRAGMENT_SPIRV}\""
  "WYRM_RENDER3D_POST_VERTEX_SPIRV_FILE=\"${WYRM_RENDER3D_POST_VERTEX_SPIRV}\""
  "WYRM_RENDER3D_BLOOM_DOWN_SPIRV_FILE=\"${WYRM_RENDER3D_BLOOM_DOWN_SPIRV}\""
  "WYRM_RENDER3D_BLOOM_UP_SPIRV_FILE=\"${WYRM_RENDER3D_BLOOM_UP_SPIRV}\""
  "WYRM_RENDER3D_TONE_MAP_SPIRV_FILE=\"${WYRM_RENDER3D_TONE_MAP_SPIRV}\""
  "WYRM_RENDER3D_FXAA_SPIRV_FILE=\"${WYRM_RENDER3D_FXAA_SPIRV}\"")
