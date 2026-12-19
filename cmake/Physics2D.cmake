if(NOT TARGET box2d::box2d)
  find_package(box2d 3.2.0 CONFIG QUIET)
endif()
if(NOT TARGET box2d::box2d)
  include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
  wyrm_unpack_pinned(box2d "box2d-3.2.0.tar.gz"
    "https://github.com/erincatto/box2d/archive/refs/tags/v3.2.0.tar.gz"
    "ffec747b27a2267016f8d0240d658c82d187fb2271fa0f69fcbe53fbc067180d"
    "box2d-3.2.0" _WYRM_BOX2D_SOURCE_DIR)

  block(SCOPE_FOR VARIABLES)
    set(BOX2D_PROFILE OFF)
    set(BOX2D_SAMPLES OFF)
    set(BOX2D_BENCHMARKS OFF)
    set(BOX2D_DOCS OFF)
    set(BOX2D_UNIT_TESTS OFF)
    wyrm_add_dependency_subdirectory("${_WYRM_BOX2D_SOURCE_DIR}"
      "${_WYRM_BINARY_DIR}/_deps/box2d-build")
  endblock()
  if(NOT TARGET box2d::box2d)
    message(FATAL_ERROR "Pinned Box2D did not define box2d::box2d")
  endif()
endif()

add_library(wyrm_physics2d STATIC
  "${_WYRM_SOURCE_DIR}/src/physics2d/physics2d.cpp")
add_library(wyrm::physics2d ALIAS wyrm_physics2d)
target_compile_features(wyrm_physics2d PUBLIC cxx_std_20)
target_include_directories(wyrm_physics2d PUBLIC
  "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
target_link_libraries(wyrm_physics2d PUBLIC wyrm::core PRIVATE box2d::box2d)
wyrm_enable_warnings(wyrm_physics2d)
