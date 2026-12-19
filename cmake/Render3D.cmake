add_library(wyrm_render3d STATIC
  "${_WYRM_SOURCE_DIR}/src/render3d/ibl.cpp"
  "${_WYRM_SOURCE_DIR}/src/render3d/lines.cpp"
  "${_WYRM_SOURCE_DIR}/src/render3d/post.cpp"
  "${_WYRM_SOURCE_DIR}/src/render3d/primitives.cpp"
  "${_WYRM_SOURCE_DIR}/src/render3d/resources.cpp"
  "${_WYRM_SOURCE_DIR}/src/render3d/scene.cpp"
  "${_WYRM_SOURCE_DIR}/src/render3d/renderer.cpp")
if("assets" IN_LIST _WYRM_MODULES)
  target_sources(wyrm_render3d PRIVATE "${_WYRM_SOURCE_DIR}/src/assets/upload.cpp")
endif()
add_library(wyrm::render3d ALIAS wyrm_render3d)
wyrm_add_render_module(wyrm_render3d)
target_link_libraries(wyrm_render3d PUBLIC wyrm::graphics wyrm_render3d_animation)

wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  scene_vertex vertex WYRM_RENDER3D_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  scene_fragment fragment WYRM_RENDER3D_FRAGMENT_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  shadowVertexMain vertex WYRM_RENDER3D_SHADOW_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  shadow_fragment fragment WYRM_RENDER3D_SHADOW_FRAGMENT_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  prepass_vertex vertex WYRM_RENDER3D_PREPASS_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  prepass_fragment fragment WYRM_RENDER3D_PREPASS_FRAGMENT_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  debugLineVertex vertex WYRM_RENDER3D_DEBUG_LINE_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/scene.slang"
  debugLineFragment fragment WYRM_RENDER3D_DEBUG_LINE_FRAGMENT_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/sky.slang"
  sky_vertex vertex WYRM_RENDER3D_SKY_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/sky.slang"
  sky_fragment fragment WYRM_RENDER3D_SKY_FRAGMENT_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/ibl.slang"
  brdf_fragment fragment WYRM_RENDER3D_IBL_BRDF_SPIRV)
wyrm_compile_slang_shader(wyrm_render3d "${_WYRM_SOURCE_DIR}/shaders/render3d/ibl.slang"
  probe_fragment fragment WYRM_RENDER3D_IBL_PROBE_SPIRV)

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
