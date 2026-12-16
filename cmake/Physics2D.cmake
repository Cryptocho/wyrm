find_package(box2d 3.2.0 CONFIG REQUIRED)

add_library(wyrm_physics2d STATIC
  "${_WYRM_SOURCE_DIR}/src/physics2d/physics2d.cpp")
add_library(wyrm::physics2d ALIAS wyrm_physics2d)
target_compile_features(wyrm_physics2d PUBLIC cxx_std_20)
target_include_directories(wyrm_physics2d PUBLIC
  "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
target_link_libraries(wyrm_physics2d PUBLIC wyrm::core PRIVATE box2d::box2d)
wyrm_enable_warnings(wyrm_physics2d)
