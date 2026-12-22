include_guard(GLOBAL)


include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedGraphicsSources.cmake")

if(NOT TARGET Vulkan::Vulkan)
  find_package(Vulkan QUIET)
endif()
if(NOT TARGET Vulkan::Vulkan AND TARGET Vulkan::Loader)
  add_library(wyrm_vulkan_loader_interface INTERFACE)
  target_link_libraries(wyrm_vulkan_loader_interface INTERFACE Vulkan::Loader)
  add_library(Vulkan::Vulkan ALIAS wyrm_vulkan_loader_interface)
endif()

# LVK 1.4.14 uses VkAddressCommandFlagsKHR, present in Vulkan-Headers 1.4.363
# and newer. Keep a system/parent loader when available, but don't mix headers
# that predate the types LVK compiles against.
include(CheckCSourceCompiles)
include(CMakePushCheckState)
set(_wyrm_vulkan_check_includes)
foreach(_include IN LISTS Vulkan_INCLUDE_DIRS Vulkan_INCLUDE_DIR)
  if(_include AND NOT _include MATCHES "-NOTFOUND$")
    list(APPEND _wyrm_vulkan_check_includes "${_include}")
  endif()
endforeach()
foreach(_target IN ITEMS Vulkan::Headers Vulkan::Vulkan)
  if(TARGET "${_target}")
    get_target_property(_target_includes "${_target}" INTERFACE_INCLUDE_DIRECTORIES)
    if(_target_includes AND NOT _target_includes MATCHES "-NOTFOUND$")
      foreach(_include IN LISTS _target_includes)
        string(REGEX REPLACE "^\\$<BUILD_INTERFACE:([^>]*)>$" "\\1"
          _include "${_include}")
        if(NOT _include MATCHES "\\$<")
          list(APPEND _wyrm_vulkan_check_includes "${_include}")
        endif()
      endforeach()
    endif()
  endif()
endforeach()
list(REMOVE_DUPLICATES _wyrm_vulkan_check_includes)
cmake_push_check_state(RESET)
set(CMAKE_REQUIRED_INCLUDES "${_wyrm_vulkan_check_includes}")
unset(WYRM_VULKAN_HEADERS_COMPATIBLE CACHE)
check_c_source_compiles([=[
  #include <vulkan/vulkan.h>
  #if VK_HEADER_VERSION < 363
  #error Vulkan headers older than 1.4.363
  #endif
  int main(void) {
    VkAddressCommandFlagsKHR flags = VK_ADDRESS_COMMAND_FULLY_BOUND_BIT_KHR;
    return (int)flags;
  }
]=] WYRM_VULKAN_HEADERS_COMPATIBLE)
cmake_pop_check_state()

if(NOT WYRM_VULKAN_HEADERS_COMPATIBLE)
  wyrm_unpack_pinned(vulkan_headers "Vulkan-Headers-vulkan-sdk-1.4.370.0.tar.gz"
    "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/vulkan-sdk-1.4.370.0.tar.gz"
    "e5c30210ffe513138552c12f5e3cc98224c9982df6ed93a4b7c76e7a8524ac1e"
    "Vulkan-Headers-vulkan-sdk-1.4.370.0" WYRM_VULKAN_HEADERS_SOURCE_DIR)
  set(_wyrm_vulkan_headers_include "${WYRM_VULKAN_HEADERS_SOURCE_DIR}/include")
endif()

if(NOT TARGET Vulkan::Vulkan)
  wyrm_unpack_pinned(vulkan_loader "Vulkan-Loader-vulkan-sdk-1.4.370.0.tar.gz"
    "https://github.com/KhronosGroup/Vulkan-Loader/archive/refs/tags/vulkan-sdk-1.4.370.0.tar.gz"
    "9cee8f35624609197e5d9893867bd49b6be2c527099925bf782c916883abaff3"
    "Vulkan-Loader-vulkan-sdk-1.4.370.0" WYRM_VULKAN_LOADER_SOURCE_DIR)

  if(NOT WYRM_VULKAN_HEADERS_SOURCE_DIR)
    wyrm_unpack_pinned(vulkan_headers "Vulkan-Headers-vulkan-sdk-1.4.370.0.tar.gz"
      "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/vulkan-sdk-1.4.370.0.tar.gz"
      "e5c30210ffe513138552c12f5e3cc98224c9982df6ed93a4b7c76e7a8524ac1e"
      "Vulkan-Headers-vulkan-sdk-1.4.370.0" WYRM_VULKAN_HEADERS_SOURCE_DIR)
    set(_wyrm_vulkan_headers_include "${WYRM_VULKAN_HEADERS_SOURCE_DIR}/include")
  endif()
  set(VulkanHeaders_VERSION "1.4.370.0")
  if(NOT _wyrm_vulkan_headers_include)
    foreach(_include IN LISTS Vulkan_INCLUDE_DIRS Vulkan_INCLUDE_DIR)
      if(_include AND NOT _include MATCHES "-NOTFOUND$")
        list(APPEND _wyrm_vulkan_headers_include "${_include}")
      endif()
    endforeach()
  endif()
  if(NOT TARGET Vulkan::Headers)
    add_library(wyrm_vulkan_headers INTERFACE)
    if(_wyrm_vulkan_headers_include)
      target_include_directories(wyrm_vulkan_headers SYSTEM INTERFACE
        ${_wyrm_vulkan_headers_include})
    endif()
    add_library(Vulkan::Headers ALIAS wyrm_vulkan_headers)
  endif()

  block(SCOPE_FOR VARIABLES)
    set(BUILD_TESTS OFF)
    set(LOADER_CODEGEN OFF)
    set(BUILD_SHARED_LIBS ON)
    if(NOT "platform" IN_LIST _WYRM_MODULES)
      # Headless graphics does not need desktop WSI or its platform SDKs.
      set(BUILD_WSI_XCB_SUPPORT OFF)
      set(BUILD_WSI_XLIB_SUPPORT OFF)
      set(BUILD_WSI_XLIB_XRANDR_SUPPORT OFF)
      set(BUILD_WSI_WAYLAND_SUPPORT OFF)
    endif()
    add_subdirectory("${WYRM_VULKAN_LOADER_SOURCE_DIR}"
      "${_WYRM_BINARY_DIR}/_deps/vulkan-loader-build" EXCLUDE_FROM_ALL)
  endblock()

  if(_wyrm_vulkan_headers_include)
    target_include_directories(vulkan BEFORE PRIVATE "${_wyrm_vulkan_headers_include}")
  endif()
  add_library(Vulkan::Vulkan ALIAS vulkan)

  message(STATUS
    "Wyrm Vulkan loader fallback target: vulkan (build tree: ${_WYRM_BINARY_DIR}/_deps/vulkan-loader-build)")
endif()

if(NOT (TARGET glslang::glslang AND TARGET glslang::SPIRV AND
        TARGET glslang::glslang-default-resource-limits))
  find_package(glslang CONFIG QUIET)
endif()
if(NOT (TARGET glslang::glslang AND TARGET glslang::SPIRV AND
        TARGET glslang::glslang-default-resource-limits))
  if(TARGET glslang::glslang OR TARGET glslang::SPIRV OR
     TARGET glslang::glslang-default-resource-limits)
    message(FATAL_ERROR
      "The existing glslang package has an incomplete target set; Wyrm requires "
      "glslang::glslang, glslang::SPIRV, and glslang::glslang-default-resource-limits")
  endif()
  wyrm_unpack_pinned(glslang "glslang-16.7.0.tar.gz"
    "https://github.com/KhronosGroup/glslang/archive/refs/tags/16.7.0.tar.gz"
    "68b6beb0d4575fdac61b0530a46a427993543124f751fd08954048b4bf6ec04e"
    "glslang-16.7.0" WYRM_GLSLANG_SOURCE_DIR)
  block(SCOPE_FOR VARIABLES)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_EXTERNAL OFF)
    set(GLSLANG_TESTS OFF)
    set(GLSLANG_ENABLE_INSTALL OFF)
    set(ENABLE_GLSLANG_BINARIES OFF)
    set(ENABLE_SPVREMAPPER OFF)
    set(ENABLE_HLSL OFF)
    set(ENABLE_OPT OFF)
    add_subdirectory("${WYRM_GLSLANG_SOURCE_DIR}"
      "${_WYRM_BINARY_DIR}/_deps/glslang-16.7.0-build" EXCLUDE_FROM_ALL)
  endblock()
endif()

add_library(wyrm_lvk_backend STATIC
  "${LVK_SOURCE_DIR}/lvk/LVK.cpp"
  "${LVK_SOURCE_DIR}/lvk/vulkan/VulkanClasses.cpp"
  "${LVK_SOURCE_DIR}/lvk/vulkan/VulkanUtils.cpp"
  "${SPIRV_REFLECT_SOURCE_DIR}/spirv_reflect.c")
target_compile_features(wyrm_lvk_backend PUBLIC cxx_std_20)
target_compile_definitions(wyrm_lvk_backend PRIVATE LVK_WITH_RAW_VULKAN=1)
target_compile_definitions(wyrm_lvk_backend PUBLIC
  $<$<COMPILE_LANGUAGE:CXX>:VOLK_NAMESPACE>)
if(_wyrm_vulkan_headers_include)
  target_include_directories(wyrm_lvk_backend SYSTEM BEFORE PUBLIC
    "${_wyrm_vulkan_headers_include}")
endif()
target_include_directories(wyrm_lvk_backend SYSTEM PRIVATE
  "${LVK_SOURCE_DIR}"
  "${LVK_SOURCE_DIR}/lvk"
  "${LDRUTILS_INCLUDE_ROOT}"
  "${VOLK_SOURCE_DIR}"
  "${VMA_SOURCE_DIR}/include"
  "${SPIRV_REFLECT_SOURCE_DIR}")
target_link_libraries(wyrm_lvk_backend PUBLIC Vulkan::Vulkan
  PRIVATE glslang::glslang glslang::SPIRV glslang::glslang-default-resource-limits)

function(wyrm_add_lvk_access target)
  target_compile_definitions(${target} PRIVATE LVK_WITH_RAW_VULKAN=1)
  target_include_directories(${target} PRIVATE "${_WYRM_SOURCE_DIR}/src")
  target_include_directories(${target} SYSTEM PRIVATE
    "${LVK_SOURCE_DIR}"
    "${LVK_SOURCE_DIR}/lvk"
    "${LDRUTILS_INCLUDE_ROOT}"
    "${VOLK_SOURCE_DIR}"
    "${VMA_SOURCE_DIR}/include"
    "${SPIRV_REFLECT_SOURCE_DIR}"
    "${STB_SOURCE_DIR}")
  target_link_libraries(${target} PRIVATE wyrm_lvk_backend)
endfunction()

function(wyrm_add_render_module target)
  target_compile_features(${target} PUBLIC cxx_std_20)
  target_include_directories(${target} PUBLIC
    "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
  wyrm_add_lvk_access(${target})
  wyrm_enable_warnings(${target})
endfunction()

function(_wyrm_check_tool_version executable argument required_version result_variable)
  execute_process(COMMAND "${executable}" "${argument}"
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _stdout
    ERROR_VARIABLE _stderr
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_STRIP_TRAILING_WHITESPACE)
  set(_version_text "${_stdout}\n${_stderr}")
  if(_result EQUAL 0 AND
     _version_text MATCHES "([0-9]+\\.[0-9]+(\\.[0-9]+)?)")
    set(_version "${CMAKE_MATCH_1}")
    if(NOT _version VERSION_LESS "${required_version}")
      set(${result_variable} TRUE PARENT_SCOPE)
      return()
    endif()
  endif()
  set(${result_variable} FALSE PARENT_SCOPE)
endfunction()

function(_wyrm_resolve_shader_tools)
  set(_slang_release "2026.24.2")
  if(TARGET slangc)
    set(_slangc "$<TARGET_FILE:slangc>")
  else()
    set(_slangc "${WYRM_SLANGC_EXECUTABLE}")
    if(NOT _slangc)
      unset(_slangc)
      find_program(_slangc NAMES slangc
        HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin"
        NO_CACHE)
    endif()
    if(_slangc)
      _wyrm_check_tool_version("${_slangc}" "-version" "2026.11" _slangc_compatible)
      if(NOT _slangc_compatible)
        set(_slangc "")
      endif()
    endif()
    if(NOT _slangc)
      include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WyrmPinnedSources.cmake")
      if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND
         CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
        set(_slang_archive "slang-${_slang_release}-windows-x86_64.zip")
        set(_slang_url
          "https://github.com/shader-slang/slang/releases/download/v${_slang_release}/${_slang_archive}")
        set(_slang_sha256
          "fb138ece3d9d67ecd34006a19cd08e60e089e3bbe2fab6949f6ae7f09bada757")
      elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
             CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
        set(_slang_archive "slang-${_slang_release}-linux-x86_64-glibc-2.27.tar.gz")
        set(_slang_url
          "https://github.com/shader-slang/slang/releases/download/v${_slang_release}/${_slang_archive}")
        set(_slang_sha256
          "350ed550bc6f6628b76165aa68159deca4345a22ec68abfed328f7f3739fbe92")
      else()
        message(FATAL_ERROR
          "No compatible slangc was found and Wyrm has pinned fallback binaries only for Windows x64 and Linux x64")
      endif()
      wyrm_unpack_pinned(slangc "${_slang_archive}" "${_slang_url}" "${_slang_sha256}"
        "." WYRM_SLANG_SOURCE_DIR)
      if(WIN32)
        set(_slangc "${WYRM_SLANG_SOURCE_DIR}/bin/slangc.exe")
      else()
        set(_slangc "${WYRM_SLANG_SOURCE_DIR}/bin/slangc")
      endif()
    endif()
  endif()

  if(TARGET spirv-val)
    set(_spirv_val "$<TARGET_FILE:spirv-val>")
  else()
    set(_spirv_val "${WYRM_SPIRV_VAL_EXECUTABLE}")
    if(NOT _spirv_val)
      unset(_spirv_val)
      find_program(_spirv_val NAMES spirv-val
        HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin"
        NO_CACHE)
    endif()
    if(_spirv_val)
      _wyrm_check_tool_version("${_spirv_val}" "--version" "2025.4"
        _spirv_val_compatible)
      if(NOT _spirv_val_compatible)
        set(_spirv_val "")
      endif()
    endif()
    if(NOT _spirv_val)
      include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WyrmPinnedSources.cmake")
      wyrm_unpack_pinned(spirv_headers "SPIRV-Headers-vulkan-sdk-1.4.370.0.tar.gz"
        "https://github.com/KhronosGroup/SPIRV-Headers/archive/refs/tags/vulkan-sdk-1.4.370.0.tar.gz"
        "81774784df75dbb93a5eb0561e66e90f656bf412f5ddd232cce7360e13fe0263"
        "SPIRV-Headers-vulkan-sdk-1.4.370.0" WYRM_SPIRV_HEADERS_SOURCE_DIR)
      wyrm_unpack_pinned(spirv_tools "SPIRV-Tools-vulkan-sdk-1.4.370.0.tar.gz"
        "https://github.com/KhronosGroup/SPIRV-Tools/archive/refs/tags/vulkan-sdk-1.4.370.0.tar.gz"
        "0be17a836252c1337b9a9a77a77d3d9fcc7bf6f6c9b13b8c5106639b96a838a7"
        "SPIRV-Tools-vulkan-sdk-1.4.370.0" WYRM_SPIRV_TOOLS_SOURCE_DIR)
      block(SCOPE_FOR VARIABLES)
        set(SPIRV-Headers_SOURCE_DIR "${WYRM_SPIRV_HEADERS_SOURCE_DIR}")
        set(BUILD_SHARED_LIBS OFF)
        set(SPIRV_TOOLS_BUILD_STATIC ON)
        set(SPIRV_SKIP_EXECUTABLES OFF)
        set(SPIRV_SKIP_TESTS ON)
        set(SKIP_SPIRV_TOOLS_INSTALL ON)
        set(SPIRV_WERROR OFF)
        set(SPIRV_WARN_EVERYTHING OFF)
        add_subdirectory("${WYRM_SPIRV_TOOLS_SOURCE_DIR}"
          "${_WYRM_BINARY_DIR}/_deps/spirv-tools-build" EXCLUDE_FROM_ALL)
      endblock()
      set(_spirv_val "$<TARGET_FILE:spirv-val>")
    endif()
  endif()

  set(WYRM_SLANGC_EXECUTABLE "${_slangc}" PARENT_SCOPE)
  set(WYRM_SPIRV_VAL_EXECUTABLE "${_spirv_val}" PARENT_SCOPE)
  message(STATUS "Wyrm slangc: ${_slangc}")
  message(STATUS "Wyrm spirv-val: ${_spirv_val}")
endfunction()

function(wyrm_compile_slang_shader target source entry stage output_variable)
  if(NOT TARGET "${target}")
    message(FATAL_ERROR "wyrm_compile_slang_shader requires an existing target: ${target}")
  endif()
  if(NOT TARGET wyrm_graphics)
    message(FATAL_ERROR "wyrm_compile_slang_shader requires the Wyrm graphics module")
  endif()
  get_target_property(_WYRM_SOURCE_DIR wyrm_graphics SOURCE_DIR)
  get_target_property(_WYRM_BINARY_DIR wyrm_graphics BINARY_DIR)
  get_target_property(_target_binary_dir "${target}" BINARY_DIR)
  if(NOT _target_binary_dir)
    set(_target_binary_dir "${CMAKE_CURRENT_BINARY_DIR}")
  endif()
  if(NOT _WYRM_SHADER_TOOLS_RESOLVED)
    _wyrm_resolve_shader_tools()
    set(_WYRM_SHADER_TOOLS_RESOLVED TRUE PARENT_SCOPE)
  endif()
  set(WYRM_SLANGC_EXECUTABLE "${WYRM_SLANGC_EXECUTABLE}" PARENT_SCOPE)
  set(WYRM_SPIRV_VAL_EXECUTABLE "${WYRM_SPIRV_VAL_EXECUTABLE}" PARENT_SCOPE)
  if(TARGET spirv-val)
    get_target_property(_spirv_val_imported spirv-val IMPORTED)
    if(NOT _spirv_val_imported)
      add_dependencies("${target}" spirv-val)
    endif()
  endif()
  if(TARGET slangc)
    get_target_property(_slangc_imported slangc IMPORTED)
    if(NOT _slangc_imported)
      add_dependencies("${target}" slangc)
    endif()
  endif()
  get_filename_component(_source "${source}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  set(_output_dir "${_target_binary_dir}/shaders")
  set(_generated_dir "${_target_binary_dir}/generated")
  set(_output "${_output_dir}/${output_variable}.spv")
  set(_depfile "${_output}.d")
  set(_header "${_generated_dir}/${output_variable}.hpp")
  set(_embed_script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/EmbedSpirv.cmake")
  add_custom_command(OUTPUT "${_output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_output_dir}"
    COMMAND "${WYRM_SLANGC_EXECUTABLE}" -I "${_WYRM_SOURCE_DIR}/shaders" "${_source}"
            -target spirv -profile spirv_1_5
            -capability bufferreference -capability bufferreference_int64
            -capability SPV_KHR_non_semantic_info+SPV_GOOGLE_user_type+spvDerivativeControl+spvImageQuery+spvImageGatherExtended+spvSparseResidency+spvMinLod+spvFragmentFullyCoveredEXT
            -entry "${entry}" -stage "${stage}" -o "${_output}" -depfile "${_depfile}"
    COMMAND "${WYRM_SPIRV_VAL_EXECUTABLE}" --target-env vulkan1.3 "${_output}"
    DEPENDS "${_source}"
    DEPFILE "${_depfile}"
    VERBATIM)
  add_custom_command(OUTPUT "${_header}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_generated_dir}"
    COMMAND "${CMAKE_COMMAND}"
      "-DWYRM_SPIRV_INPUT=${_output}"
      "-DWYRM_SPIRV_OUTPUT=${_header}"
      "-DWYRM_SPIRV_SYMBOL=${output_variable}"
      -P "${_embed_script}"
    DEPENDS "${_output}" "${_embed_script}"
    VERBATIM)
  get_target_property(_has_shader_include "${target}" WYRM_HAS_GENERATED_SHADER_INCLUDE)
  if(NOT _has_shader_include)
    target_include_directories("${target}" PRIVATE "${_generated_dir}")
    set_property(TARGET "${target}" PROPERTY WYRM_HAS_GENERATED_SHADER_INCLUDE TRUE)
  endif()
  target_sources("${target}" PRIVATE "${_header}")
  target_compile_definitions("${target}" PRIVATE
    "${output_variable}_HEADER=\"${output_variable}.hpp\"")
endfunction()

add_library(wyrm_graphics STATIC
  "${_WYRM_SOURCE_DIR}/src/graphics/device.cpp"
  "${_WYRM_SOURCE_DIR}/src/graphics/image.cpp"
  "${_WYRM_SOURCE_DIR}/src/graphics/shader_loader.cpp"
  "${_WYRM_SOURCE_DIR}/src/graphics/png_writer.cpp")
add_library(wyrm::graphics ALIAS wyrm_graphics)
target_link_libraries(wyrm_graphics PUBLIC wyrm::core)
target_link_libraries(wyrm_graphics PRIVATE wyrm_stb_image)
wyrm_add_render_module(wyrm_graphics)
