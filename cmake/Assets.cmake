include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/WyrmStbImage.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/WyrmFastgltf.cmake")

add_library(wyrm_assets STATIC
  "${_WYRM_SOURCE_DIR}/src/assets/glb.cpp")
add_library(wyrm::assets ALIAS wyrm_assets)
target_include_directories(wyrm_assets SYSTEM PRIVATE "${STB_SOURCE_DIR}")
target_link_libraries(wyrm_assets PUBLIC wyrm::core wyrm_render3d_animation
  PRIVATE fastgltf::fastgltf wyrm_stb_image)
wyrm_enable_warnings(wyrm_assets)
