cmake_minimum_required(VERSION 3.27)
project(WyrmExternalConsumer LANGUAGES CXX)

# This project is intentionally configured as an independent top-level consumer.
# It builds Wyrm's existing public targets via add_subdirectory; it does not
# include Wyrm's examples, test support, or private source directories.
set(WYRM_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." CACHE PATH
    "Path to the Wyrm source tree consumed by this project")
set(WYRM_BUILD_3D OFF CACHE BOOL "Do not build Wyrm's showcase executable" FORCE)
set(WYRM_BUILD_ASSETS ON CACHE BOOL "Build Wyrm's public GLB loader" FORCE)
set(WYRM_BUILD_HEADLESS OFF CACHE BOOL "" FORCE)
set(WYRM_BUILD_2D OFF CACHE BOOL "" FORCE)
set(WYRM_BUILD_MIXED OFF CACHE BOOL "" FORCE)
set(WYRM_BUILD_DESKTOP OFF CACHE BOOL "" FORCE)
set(WYRM_ENABLE_VALIDATION OFF CACHE BOOL "" FORCE)
set(WYRM_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "Do not build Wyrm's own tests" FORCE)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

add_subdirectory("${WYRM_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/wyrm")

add_executable(wyrm_external_consumer main.cpp)
target_compile_features(wyrm_external_consumer PRIVATE cxx_std_20)
target_link_libraries(wyrm_external_consumer PRIVATE wyrm::assets wyrm::render3d)
set(_configurations DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
if(CMAKE_CONFIGURATION_TYPES)
  list(APPEND _configurations ${CMAKE_CONFIGURATION_TYPES})
endif()
list(REMOVE_DUPLICATES _configurations)
foreach(_configuration IN LISTS _configurations)
  string(TOUPPER "${_configuration}" _configuration_upper)
  set_property(TARGET wyrm_external_consumer PROPERTY
    "RUNTIME_OUTPUT_DIRECTORY_${_configuration_upper}" "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()
