include_guard(GLOBAL)

function(wyrm_unpack_pinned name filename url sha256 archive_root output_variable)
  set(_downloads "${CMAKE_BINARY_DIR}/_downloads/${name}-${sha256}")
  set(_extract_root "${CMAKE_BINARY_DIR}/_deps/${name}-${sha256}")
  set(_archive "${_downloads}/${filename}")
  file(MAKE_DIRECTORY "${_downloads}")

  if(WYRM_SOURCE_CACHE_DIR)
    set(_cached_archive "${WYRM_SOURCE_CACHE_DIR}/${filename}")
    if(NOT EXISTS "${_cached_archive}")
      message(FATAL_ERROR "Offline source cache is missing ${_cached_archive}")
    endif()
    file(SHA256 "${_cached_archive}" _cached_sha256)
    if(NOT "${_cached_sha256}" STREQUAL "${sha256}")
      message(FATAL_ERROR "SHA-256 mismatch for cached archive ${_cached_archive}: ${_cached_sha256}")
    endif()
    if(NOT EXISTS "${_archive}" OR NOT "${_archive}" STREQUAL "${_cached_archive}")
      file(COPY_FILE "${_cached_archive}" "${_archive}" ONLY_IF_DIFFERENT)
    endif()
  elseif(NOT EXISTS "${_archive}")
    file(DOWNLOAD "${url}" "${_archive}"
         EXPECTED_HASH "SHA256=${sha256}"
         TLS_VERIFY ON
         STATUS _download_status)
    list(GET _download_status 0 _download_code)
    list(GET _download_status 1 _download_message)
    if(NOT "${_download_code}" EQUAL 0)
      file(REMOVE "${_archive}")
      message(FATAL_ERROR "Failed to download ${url}: ${_download_message}")
    endif()
  else()
    file(SHA256 "${_archive}" _existing_sha256)
    if(NOT "${_existing_sha256}" STREQUAL "${sha256}")
      message(FATAL_ERROR "SHA-256 mismatch for build archive ${_archive}: ${_existing_sha256}")
    endif()
  endif()

  set(_source_dir "${_extract_root}/${archive_root}")
  set(_stamp "${CMAKE_BINARY_DIR}/_deps/${name}-${sha256}.stamp")
  if(NOT EXISTS "${_stamp}" OR NOT EXISTS "${_source_dir}")
    file(REMOVE_RECURSE "${_extract_root}")
    file(MAKE_DIRECTORY "${_extract_root}")
    file(ARCHIVE_EXTRACT INPUT "${_archive}" DESTINATION "${_extract_root}")
    if(NOT EXISTS "${_source_dir}")
      message(FATAL_ERROR "Archive ${filename} did not contain expected root ${archive_root}")
    endif()
    file(WRITE "${_stamp}" "${sha256}\n")
  endif()

  set(${output_variable} "${_source_dir}" PARENT_SCOPE)
endfunction()

wyrm_unpack_pinned(lvk "lightweightvk-1.4.14.tar.gz"
  "https://github.com/corporateshark/lightweightvk/archive/refs/tags/1.4.14.tar.gz"
  "a54138acf941a3a3c2b36f911c94723b30beee1630433b2efe982050c1a56013"
  "lightweightvk-1.4.14" LVK_SOURCE_DIR)
wyrm_unpack_pinned(ldrutils "ldrutils-e30c3e56be2c676f6f81b1973924270ce82797cb.tar.gz"
  "https://github.com/corporateshark/ldrutils/archive/e30c3e56be2c676f6f81b1973924270ce82797cb.tar.gz"
  "ae2ddd5f9a582a512b4b9ca945d6f26e90820d39ad1e6e8545a69b4608d6ed88"
  "ldrutils-e30c3e56be2c676f6f81b1973924270ce82797cb" LDRUTILS_SOURCE_DIR)
wyrm_unpack_pinned(volk "volk-7f46f79751d7e3b3a6df20e38d3e3986585bcdf4.tar.gz"
  "https://github.com/zeux/volk/archive/7f46f79751d7e3b3a6df20e38d3e3986585bcdf4.tar.gz"
  "ace5d5cc96ea77f40517eb12034373b04cdca42b50f72c9abd42d51be1bc9ca3"
  "volk-7f46f79751d7e3b3a6df20e38d3e3986585bcdf4" VOLK_SOURCE_DIR)
wyrm_unpack_pinned(vma "vma-3.4.0.tar.gz"
  "https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/archive/refs/tags/v3.4.0.tar.gz"
  "822aa850c6ce77346ae96a8a1d351d52e77e85929f35363849a0a4e638e0a2a1"
  "VulkanMemoryAllocator-3.4.0" VMA_SOURCE_DIR)
wyrm_unpack_pinned(spirv_reflect "spirv-reflect-563dc9a16d0e86145e12a66bb61f0695ca4a14b9.tar.gz"
  "https://github.com/KhronosGroup/SPIRV-Reflect/archive/563dc9a16d0e86145e12a66bb61f0695ca4a14b9.tar.gz"
  "0348557f033178e28b46bd68bb5a67eda750631111f6e09706aec4271962c1f6"
  "SPIRV-Reflect-563dc9a16d0e86145e12a66bb61f0695ca4a14b9" SPIRV_REFLECT_SOURCE_DIR)
wyrm_unpack_pinned(stb "stb-f1c79c02822848a9bed4315b12c8c8f3761e1296.tar.gz"
  "https://github.com/nothings/stb/archive/f1c79c02822848a9bed4315b12c8c8f3761e1296.tar.gz"
  "a39b0f2d96d9b64171ac1fd73295b7c5866f904e653b379da886d050a6900db9"
  "stb-f1c79c02822848a9bed4315b12c8c8f3761e1296" STB_SOURCE_DIR)

get_filename_component(_ldrutils_package_dir "${LDRUTILS_SOURCE_DIR}" DIRECTORY)
set(LDRUTILS_INCLUDE_ROOT "${_ldrutils_package_dir}/include")
file(MAKE_DIRECTORY "${LDRUTILS_INCLUDE_ROOT}/ldrutils")
file(COPY "${LDRUTILS_SOURCE_DIR}/lutils" DESTINATION "${LDRUTILS_INCLUDE_ROOT}/ldrutils")
