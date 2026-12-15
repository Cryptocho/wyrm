find_package(Jolt CONFIG REQUIRED)

add_library(wyrm_physics3d STATIC
  "${_WYRM_SOURCE_DIR}/src/physics3d/physics3d.cpp")
add_library(wyrm::physics3d ALIAS wyrm_physics3d)
target_compile_features(wyrm_physics3d PUBLIC cxx_std_20)
target_include_directories(wyrm_physics3d PUBLIC
  "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
target_link_libraries(wyrm_physics3d PUBLIC wyrm::core PRIVATE Jolt::Jolt)
wyrm_enable_warnings(wyrm_physics3d)
