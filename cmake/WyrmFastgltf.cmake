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
  find_package(simdjson 5.0.3 CONFIG REQUIRED)
  find_package(simdutf 9.3.3 CONFIG REQUIRED)

  include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
  wyrm_unpack_pinned(fastgltf "fastgltf-1.0.2.tar.gz"
    "https://github.com/spnda/fastgltf/archive/refs/tags/v1.0.2.tar.gz"
    "a0c5eb24f39e1fc5f54f104ca30648856f8618a6d8eaf3fcc15f1c0ac65de073"
    "fastgltf-1.0.2" FASTGLTF_SOURCE_DIR)

  # The pinned fastgltf CMake project can fetch these itself, but do not permit
  # an implicit, untracked dependency download. Require the installed packages.
  set(FASTGLTF_DOWNLOAD_SIMDJSON OFF CACHE BOOL "" FORCE)
  set(FASTGLTF_DOWNLOAD_SIMDUTF OFF CACHE BOOL "" FORCE)
  set(FASTGLTF_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  set(FASTGLTF_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
  set(FASTGLTF_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(FASTGLTF_ENABLE_DOCS OFF CACHE BOOL "" FORCE)
  set(FASTGLTF_ENABLE_FUZZING OFF CACHE BOOL "" FORCE)
  set(FASTGLTF_ENABLE_CPP_MODULES OFF CACHE BOOL "" FORCE)
  add_subdirectory("${FASTGLTF_SOURCE_DIR}"
    "${_WYRM_BINARY_DIR}/_deps/fastgltf-build" EXCLUDE_FROM_ALL)
endif()

if(NOT TARGET fastgltf::fastgltf)
  message(FATAL_ERROR "Could not provide fastgltf 1.0.2 target fastgltf::fastgltf")
endif()
