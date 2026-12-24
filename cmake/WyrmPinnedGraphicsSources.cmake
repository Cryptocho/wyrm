include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")

# LVK directly includes these private implementation headers and APIs; keep
# their revisions paired instead of mixing incompatible system copies.
# Keep local changes as separate patches against the pinned upstream release.
# Upstream PR 84 (https://github.com/corporateshark/lightweightvk/pull/84)
# only guards null-device teardown on newer LVK; this patch includes the
# 1.4.14 startup fixes, while the second patch keeps whole-buffer index binds
# on core Vulkan without requiring maintenance6.
wyrm_unpack_pinned(lvk "lightweightvk-1.4.14.tar.gz"
  "https://github.com/corporateshark/lightweightvk/archive/refs/tags/1.4.14.tar.gz"
  "a54138acf941a3a3c2b36f911c94723b30beee1630433b2efe982050c1a56013"
  "lightweightvk-1.4.14" LVK_SOURCE_DIR
  "${CMAKE_CURRENT_LIST_DIR}/patches/lvk-1.4.14-pre-device-failures.patch"
  "${CMAKE_CURRENT_LIST_DIR}/patches/lvk-1.4.14-index-buffer-fallback.patch")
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

include("${CMAKE_CURRENT_LIST_DIR}/WyrmStbImage.cmake")

get_filename_component(_ldrutils_package_dir "${LDRUTILS_SOURCE_DIR}" DIRECTORY)
set(LDRUTILS_INCLUDE_ROOT "${_ldrutils_package_dir}/include")
file(MAKE_DIRECTORY "${LDRUTILS_INCLUDE_ROOT}/ldrutils")
file(COPY "${LDRUTILS_SOURCE_DIR}/lutils" DESTINATION "${LDRUTILS_INCLUDE_ROOT}/ldrutils")
