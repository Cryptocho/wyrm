add_library(wyrm_example_triangle STATIC triangle.cpp)
target_compile_features(wyrm_example_triangle PUBLIC cxx_std_20)
target_include_directories(wyrm_example_triangle PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>")
target_link_libraries(wyrm_example_triangle PUBLIC wyrm::graphics)
wyrm_add_lvk_access(wyrm_example_triangle)
wyrm_enable_warnings(wyrm_example_triangle)
wyrm_compile_slang_shader(wyrm_example_triangle "${_WYRM_SOURCE_DIR}/shaders/triangle.slang"
  vertexMain vertex WYRM_VERTEX_SPIRV)
wyrm_compile_slang_shader(wyrm_example_triangle "${_WYRM_SOURCE_DIR}/shaders/triangle.slang"
  fragmentMain fragment WYRM_FRAGMENT_SPIRV)

if("triangle" IN_LIST _WYRM_SELECTED_EXAMPLES)
  add_executable(wyrm_headless main.cpp)
  add_executable(wyrm::headless ALIAS wyrm_headless)
  target_link_libraries(wyrm_headless PRIVATE wyrm_example_triangle)
endif()
