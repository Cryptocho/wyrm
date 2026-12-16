cmake_minimum_required(VERSION 3.27)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(WyrmHello LANGUAGES CXX)
  set(WYRM_MODULES platform render2d)
  add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../.." wyrm)
endif()

add_executable(wyrm_hello main.cpp)
target_compile_features(wyrm_hello PRIVATE cxx_std_20)
target_link_libraries(wyrm_hello PRIVATE wyrm::platform wyrm::render2d)
if(MSVC)
  target_compile_options(wyrm_hello PRIVATE /utf-8)
endif()
