add_executable(wyrm_skyline main.cpp)
target_include_directories(wyrm_skyline PRIVATE
  "${_WYRM_SOURCE_DIR}/examples/common")
target_link_libraries(wyrm_skyline PRIVATE wyrm::render2d)
