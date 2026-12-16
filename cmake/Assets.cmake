include_guard(GLOBAL)

if(NOT TARGET wyrm::render3d)
  message(FATAL_ERROR "WYRM_MODULES=assets requires the Wyrm Render3D target")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/WyrmFastgltf.cmake")

add_library(wyrm_assets STATIC "${_WYRM_SOURCE_DIR}/src/assets/glb.cpp")
add_library(wyrm::assets ALIAS wyrm_assets)
target_compile_features(wyrm_assets PUBLIC cxx_std_20)
target_include_directories(wyrm_assets PUBLIC
  "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
target_include_directories(wyrm_assets SYSTEM PRIVATE "${STB_SOURCE_DIR}")
target_link_libraries(wyrm_assets PUBLIC wyrm::render3d PRIVATE fastgltf::fastgltf)
wyrm_enable_warnings(wyrm_assets)
