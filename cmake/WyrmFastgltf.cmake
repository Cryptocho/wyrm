include_guard(GLOBAL)

# Prefer the exact ABI-compatible package. If it is absent, build the pinned
# upstream 1.0.2 archive; never accept a newer compatible fastgltf release.
find_package(fastgltf 1.0.2 EXACT CONFIG QUIET)
if(TARGET fastgltf::fastgltf)
  if(NOT TARGET simdjson::simdjson OR NOT TARGET simdutf::simdutf)
    message(FATAL_ERROR
      "fastgltf 1.0.2 was found without its simdjson/simdutf package targets")
  endif()
  message(STATUS "Using exact fastgltf ${fastgltf_VERSION} package")
else()
  include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
  wyrm_unpack_pinned(fastgltf "fastgltf-1.0.2.tar.gz"
    "https://github.com/spnda/fastgltf/archive/refs/tags/v1.0.2.tar.gz"
    "a0c5eb24f39e1fc5f54f104ca30648856f8618a6d8eaf3fcc15f1c0ac65de073"
    "fastgltf-1.0.2" FASTGLTF_SOURCE_DIR)

  if(WIN32)
    # The pinned vcpkg baseline may carry older SIMD packages than fastgltf
    # 1.0.2 supports. Build these fixed upstream versions instead of downloading
    # files from inside fastgltf's configure step.
    wyrm_unpack_pinned(simdjson "simdjson-5.3.0.tar.gz"
      "https://github.com/simdjson/simdjson/archive/refs/tags/v5.3.0.tar.gz"
      "5e59df8bd3fa760937e6a2ca68193399c85b52b5042716700b149a734737dced"
      "simdjson-5.3.0" WYRM_SIMDJSON_SOURCE_DIR)
    wyrm_unpack_pinned(simdutf "simdutf-9.3.3.tar.gz"
      "https://github.com/simdutf/simdutf/archive/refs/tags/v9.3.3.tar.gz"
      "441e374e8629bd8469f6d5cde9f0fa17ef3ad158aeb077791606d8aa73b565ef"
      "simdutf-9.3.3" WYRM_SIMDUTF_SOURCE_DIR)

    block()
      set(BUILD_SHARED_LIBS OFF)
      set(SIMDJSON_INSTALL OFF)
      set(SIMDJSON_DEVELOPER_MODE OFF)
      set(SIMDJSON_STATIC_REFLECTION_MODE OFF)
      add_subdirectory("${WYRM_SIMDJSON_SOURCE_DIR}"
        "${_WYRM_BINARY_DIR}/_deps/simdjson-build" EXCLUDE_FROM_ALL)

      set(SIMDUTF_TESTS OFF)
      set(SIMDUTF_TOOLS OFF)
      set(SIMDUTF_BENCHMARKS OFF)
      set(SIMDUTF_FUZZERS OFF)
      set(SIMDUTF_ICONV OFF)
      add_subdirectory("${WYRM_SIMDUTF_SOURCE_DIR}"
        "${_WYRM_BINARY_DIR}/_deps/simdutf-build" EXCLUDE_FROM_ALL)
    endblock()
  else()
    find_package(simdjson 5.0.3 CONFIG REQUIRED)
    find_package(simdutf 9.3.3 CONFIG REQUIRED)
  endif()

  block()
    if(WIN32)
      set(BUILD_SHARED_LIBS OFF)
    endif()
    set(FASTGLTF_DOWNLOAD_SIMDJSON OFF)
    set(FASTGLTF_DOWNLOAD_SIMDUTF OFF)
    set(FASTGLTF_ENABLE_INSTALL OFF)
    set(FASTGLTF_ENABLE_TESTS OFF)
    set(FASTGLTF_ENABLE_EXAMPLES OFF)
    set(FASTGLTF_ENABLE_DOCS OFF)
    set(FASTGLTF_ENABLE_FUZZING OFF)
    set(FASTGLTF_ENABLE_CPP_MODULES OFF)
    add_subdirectory("${FASTGLTF_SOURCE_DIR}"
      "${_WYRM_BINARY_DIR}/_deps/fastgltf-build" EXCLUDE_FROM_ALL)
  endblock()
endif()

if(NOT TARGET fastgltf::fastgltf)
  message(FATAL_ERROR "Could not provide fastgltf 1.0.2 target fastgltf::fastgltf")
endif()
