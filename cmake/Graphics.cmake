include_guard(GLOBAL)


if(WIN32)
  set(_WYRM_VULKAN_SDK_INCLUDE_DIR "$ENV{VULKAN_SDK}/Include")
  set(_WYRM_VULKAN_SDK_LIBRARY "$ENV{VULKAN_SDK}/Lib/vulkan-1.lib")
  if(NOT EXISTS "${_WYRM_VULKAN_SDK_INCLUDE_DIR}/vulkan/vulkan_core.h" OR
     NOT EXISTS "${_WYRM_VULKAN_SDK_LIBRARY}")
    message(FATAL_ERROR
      "The Vulkan SDK must provide Include/vulkan/vulkan_core.h and "
      "Lib/vulkan-1.lib; set VULKAN_SDK to the SDK root.")
  endif()

  # vcpkg's Vulkan port may have already populated these FindVulkan cache
  # entries with its older headers. Pin both to the selected SDK instead.
  set(Vulkan_INCLUDE_DIR "${_WYRM_VULKAN_SDK_INCLUDE_DIR}" CACHE PATH
    "Vulkan SDK include directory" FORCE)
  set(Vulkan_LIBRARY "${_WYRM_VULKAN_SDK_LIBRARY}" CACHE FILEPATH
    "Vulkan SDK loader library" FORCE)
  find_package(Vulkan 1.4.363 REQUIRED)
else()
  find_package(Vulkan REQUIRED)
endif()
find_package(glslang CONFIG REQUIRED)
include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedGraphicsSources.cmake")

add_library(wyrm_lvk_backend STATIC
  "${LVK_SOURCE_DIR}/lvk/LVK.cpp"
  "${LVK_SOURCE_DIR}/lvk/vulkan/VulkanClasses.cpp"
  "${LVK_SOURCE_DIR}/lvk/vulkan/VulkanUtils.cpp"
  "${SPIRV_REFLECT_SOURCE_DIR}/spirv_reflect.c")
target_compile_features(wyrm_lvk_backend PUBLIC cxx_std_20)
target_compile_definitions(wyrm_lvk_backend PRIVATE LVK_WITH_RAW_VULKAN=1)
if(WIN32)
  # Keep the SDK headers ahead of CMake's system include dirs from vcpkg for
  # every target consuming LVK, not just the Vulkan::Vulkan link interface.
  target_include_directories(wyrm_lvk_backend BEFORE PUBLIC "${Vulkan_INCLUDE_DIR}")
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

function(wyrm_compile_slang_shader target source entry stage output_variable)
  if(NOT TARGET "${target}")
    message(FATAL_ERROR "wyrm_compile_slang_shader requires an existing target: ${target}")
  endif()
  if(NOT WYRM_SLANGC_EXECUTABLE)
    find_program(WYRM_SLANGC_EXECUTABLE NAMES slangc
      HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin"
      REQUIRED NO_CACHE)
    set(WYRM_SLANGC_EXECUTABLE "${WYRM_SLANGC_EXECUTABLE}" PARENT_SCOPE)
  endif()
  if(NOT WYRM_SPIRV_VAL_EXECUTABLE)
    find_program(WYRM_SPIRV_VAL_EXECUTABLE NAMES spirv-val
      HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin"
      REQUIRED NO_CACHE)
    set(WYRM_SPIRV_VAL_EXECUTABLE "${WYRM_SPIRV_VAL_EXECUTABLE}" PARENT_SCOPE)
  endif()
  get_filename_component(_source "${source}" ABSOLUTE BASE_DIR "${_WYRM_SOURCE_DIR}")
  set(_output_dir "${_WYRM_BINARY_DIR}/shaders")
  set(_generated_dir "${_WYRM_BINARY_DIR}/generated")
  set(_output "${_output_dir}/${output_variable}.spv")
  set(_depfile "${_output}.d")
  set(_header "${_generated_dir}/${output_variable}.hpp")
  set(_embed_script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/EmbedSpirv.cmake")
  add_custom_command(OUTPUT "${_output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_output_dir}"
    COMMAND "${WYRM_SLANGC_EXECUTABLE}" "${_source}"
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
wyrm_add_render_module(wyrm_graphics)
