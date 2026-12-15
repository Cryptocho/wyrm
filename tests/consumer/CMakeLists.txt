cmake_minimum_required(VERSION 3.27)
project(WyrmExternalConsumer LANGUAGES CXX)

# This project is intentionally configured as an independent top-level consumer.
# It builds Wyrm's existing public targets via add_subdirectory; it does not
# include Wyrm's examples, test support, or private source directories.
set(WYRM_BUILD_ASSETS ON)
set(WYRM_BUILD_2D ON)
set(WYRM_BUILD_UI ON)
set(WYRM_BUILD_EXAMPLES OFF)

add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../.." "${CMAKE_CURRENT_BINARY_DIR}/wyrm")

add_executable(wyrm_external_consumer main.cpp)
target_compile_features(wyrm_external_consumer PRIVATE cxx_std_20)
target_link_libraries(wyrm_external_consumer PRIVATE
  wyrm::assets wyrm::render3d wyrm::render2d wyrm::ui)
