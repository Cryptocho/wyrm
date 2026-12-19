include_guard(GLOBAL)

# An existing fastgltf target or exact package owns its SIMD dependency
# versions. Only resolve SIMD separately when compiling the pinned source.
if(NOT TARGET fastgltf::fastgltf)
  find_package(fastgltf 1.0.2 EXACT CONFIG QUIET)
endif()

if(TARGET fastgltf::fastgltf)
  if(fastgltf_VERSION)
    message(STATUS "Using fastgltf ${fastgltf_VERSION}")
  endif()
else()
  if(NOT TARGET simdjson::simdjson)
    find_package(simdjson 5.0.3 CONFIG QUIET)
  endif()
  if(NOT TARGET simdjson::simdjson)
    include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
    wyrm_unpack_pinned(simdjson "simdjson-5.0.3.tar.gz"
      "https://github.com/simdjson/simdjson/archive/refs/tags/v5.0.3.tar.gz"
      "295e96d96d6d55face58e99b47ddc1f6c7c1a302f2ce5edf2c1ba7518972f0ed"
      "simdjson-5.0.3" _WYRM_SIMDJSON_SOURCE_DIR)
    find_package(Threads REQUIRED)
    add_library(wyrm_simdjson_fallback STATIC
      "${_WYRM_SIMDJSON_SOURCE_DIR}/src/simdjson.cpp")
    add_library(simdjson::simdjson ALIAS wyrm_simdjson_fallback)
    target_compile_features(wyrm_simdjson_fallback PUBLIC cxx_std_17)
    target_include_directories(wyrm_simdjson_fallback SYSTEM
      PUBLIC "${_WYRM_SIMDJSON_SOURCE_DIR}/include"
      PRIVATE "${_WYRM_SIMDJSON_SOURCE_DIR}/src")
    target_compile_definitions(wyrm_simdjson_fallback
      PUBLIC SIMDJSON_THREADS_ENABLED=1)
    target_link_libraries(wyrm_simdjson_fallback PUBLIC Threads::Threads)
  endif()

  if(NOT TARGET simdutf::simdutf)
    find_package(simdutf 9.3.3 CONFIG QUIET)
  endif()
  if(NOT TARGET simdutf::simdutf)
    include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
    wyrm_unpack_pinned(simdutf "simdutf-9.3.3.tar.gz"
      "https://github.com/simdutf/simdutf/archive/refs/tags/v9.3.3.tar.gz"
      "441e374e8629bd8469f6d5cde9f0fa17ef3ad158aeb077791606d8aa73b565ef"
      "simdutf-9.3.3" _WYRM_SIMDUTF_SOURCE_DIR)
    add_library(wyrm_simdutf_fallback STATIC
      "${_WYRM_SIMDUTF_SOURCE_DIR}/src/simdutf.cpp")
    add_library(simdutf::simdutf ALIAS wyrm_simdutf_fallback)
    target_compile_features(wyrm_simdutf_fallback PUBLIC cxx_std_17)
    target_include_directories(wyrm_simdutf_fallback SYSTEM
      PUBLIC "${_WYRM_SIMDUTF_SOURCE_DIR}/include"
      PRIVATE "${_WYRM_SIMDUTF_SOURCE_DIR}/src")
  endif()

  include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
  wyrm_unpack_pinned(fastgltf "fastgltf-1.0.2.tar.gz"
    "https://github.com/spnda/fastgltf/archive/refs/tags/v1.0.2.tar.gz"
    "a0c5eb24f39e1fc5f54f104ca30648856f8618a6d8eaf3fcc15f1c0ac65de073"
    "fastgltf-1.0.2" _WYRM_FASTGLTF_SOURCE_DIR)

  block(SCOPE_FOR VARIABLES)
    set(FASTGLTF_DOWNLOAD_SIMDJSON OFF)
    set(FASTGLTF_DOWNLOAD_SIMDUTF OFF)
    set(FASTGLTF_ENABLE_INSTALL OFF)
    set(FASTGLTF_ENABLE_TESTS OFF)
    set(FASTGLTF_ENABLE_EXAMPLES OFF)
    set(FASTGLTF_ENABLE_DOCS OFF)
    set(FASTGLTF_ENABLE_FUZZING OFF)
    set(FASTGLTF_ENABLE_CPP_MODULES OFF)
    wyrm_add_dependency_subdirectory("${_WYRM_FASTGLTF_SOURCE_DIR}"
      "${_WYRM_BINARY_DIR}/_deps/fastgltf-build")
  endblock()
endif()

if(NOT TARGET fastgltf::fastgltf)
  message(FATAL_ERROR "Could not provide fastgltf 1.0.2 target fastgltf::fastgltf")
endif()
