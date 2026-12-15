include_guard(GLOBAL)

if(NOT TARGET wyrm::render3d)
  message(FATAL_ERROR "WYRM_BUILD_ASSETS requires the Wyrm Render3D target")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/WyrmFastgltf.cmake")

file(GLOB _wyrm_assets_sources CONFIGURE_DEPENDS
  "${_WYRM_SOURCE_DIR}/src/assets/*.cpp")
list(SORT _wyrm_assets_sources)
if(NOT _wyrm_assets_sources)
  message(FATAL_ERROR "No asset importer implementation sources found in src/assets")
endif()

add_library(wyrm_assets STATIC ${_wyrm_assets_sources})
add_library(wyrm::assets ALIAS wyrm_assets)
target_compile_features(wyrm_assets PUBLIC cxx_std_20)
target_include_directories(wyrm_assets PUBLIC
  "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
target_include_directories(wyrm_assets SYSTEM PRIVATE "${STB_SOURCE_DIR}")
target_link_libraries(wyrm_assets PUBLIC wyrm::render3d PRIVATE fastgltf::fastgltf)
wyrm_enable_warnings(wyrm_assets)
