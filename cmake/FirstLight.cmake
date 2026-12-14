include_guard(GLOBAL)


find_package(Vulkan 1.4.363 REQUIRED)
find_package(glslang CONFIG REQUIRED)
find_program(WYRM_SLANGC_EXECUTABLE NAMES slangc REQUIRED)
find_program(WYRM_SPIRV_VAL_EXECUTABLE NAMES spirv-val REQUIRED)
include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")

add_library(wyrm_lvk_backend STATIC
  "${LVK_SOURCE_DIR}/lvk/LVK.cpp"
  "${LVK_SOURCE_DIR}/lvk/vulkan/VulkanClasses.cpp"
  "${LVK_SOURCE_DIR}/lvk/vulkan/VulkanUtils.cpp"
  "${SPIRV_REFLECT_SOURCE_DIR}/spirv_reflect.c")
target_compile_features(wyrm_lvk_backend PUBLIC cxx_std_20)
target_compile_definitions(wyrm_lvk_backend PRIVATE LVK_WITH_RAW_VULKAN=1)
target_include_directories(wyrm_lvk_backend SYSTEM PRIVATE
  "${LVK_SOURCE_DIR}"
  "${LVK_SOURCE_DIR}/lvk"
  "${LDRUTILS_INCLUDE_ROOT}"
  "${VOLK_SOURCE_DIR}"
  "${VMA_SOURCE_DIR}/include"
  "${SPIRV_REFLECT_SOURCE_DIR}")
target_link_libraries(wyrm_lvk_backend PUBLIC Vulkan::Vulkan
  PRIVATE glslang::glslang glslang::SPIRV glslang::glslang-default-resource-limits)

function(wyrm_add_render_module target)
  target_compile_features(${target} PUBLIC cxx_std_20)
  target_compile_definitions(${target} PRIVATE LVK_WITH_RAW_VULKAN=1)
  target_include_directories(${target} PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>")
  target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src")
  target_include_directories(${target} SYSTEM PRIVATE
    "${LVK_SOURCE_DIR}"
    "${LVK_SOURCE_DIR}/lvk"
    "${LDRUTILS_INCLUDE_ROOT}"
    "${VOLK_SOURCE_DIR}"
    "${VMA_SOURCE_DIR}/include"
    "${SPIRV_REFLECT_SOURCE_DIR}"
    "${STB_SOURCE_DIR}")
  target_link_libraries(${target} PRIVATE wyrm_lvk_backend)
  wyrm_enable_warnings(${target})
endfunction()

function(wyrm_add_render_test target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  target_compile_definitions(${target} PRIVATE LVK_WITH_RAW_VULKAN=1)
  target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src")
  target_include_directories(${target} SYSTEM PRIVATE
    "${LVK_SOURCE_DIR}"
    "${LVK_SOURCE_DIR}/lvk"
    "${LDRUTILS_INCLUDE_ROOT}"
    "${VOLK_SOURCE_DIR}"
    "${VMA_SOURCE_DIR}/include"
    "${SPIRV_REFLECT_SOURCE_DIR}"
    "${STB_SOURCE_DIR}")
  target_link_libraries(${target} PRIVATE wyrm_lvk_backend)
  wyrm_enable_warnings(${target})
endfunction()

function(wyrm_compile_slang_shader target source entry stage output_variable)
  if(NOT TARGET "${target}")
    message(FATAL_ERROR "wyrm_compile_slang_shader requires an existing target: ${target}")
  endif()
  get_filename_component(_source "${source}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
  set(_output_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders/${target}")
  set(_output "${_output_dir}/${entry}.spv")
  add_custom_command(OUTPUT "${_output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_output_dir}"
    COMMAND "${WYRM_SLANGC_EXECUTABLE}" "${_source}"
            -target spirv -profile spirv_1_5 -capability bufferreference -capability bufferreference_int64
            -entry "${entry}" -stage "${stage}" -o "${_output}"
    COMMAND "${WYRM_SPIRV_VAL_EXECUTABLE}" --target-env vulkan1.3 "${_output}"
    DEPENDS "${_source}"
    VERBATIM)
  set(_shader_target "${target}_${entry}_shader")
  if(NOT TARGET "${_shader_target}")
    add_custom_target("${_shader_target}" DEPENDS "${_output}")
  endif()
  add_dependencies("${target}" "${_shader_target}")
  set(${output_variable} "${_output}" PARENT_SCOPE)
endfunction()

add_library(wyrm_graphics STATIC
  "${PROJECT_SOURCE_DIR}/src/graphics/offscreen_renderer.cpp"
  "${PROJECT_SOURCE_DIR}/src/graphics/device.cpp"
  "${PROJECT_SOURCE_DIR}/src/graphics/shader_loader.cpp"
  "${PROJECT_SOURCE_DIR}/src/graphics/png_writer.cpp")
add_library(wyrm::graphics ALIAS wyrm_graphics)
target_link_libraries(wyrm_graphics PUBLIC wyrm::core)
wyrm_add_render_module(wyrm_graphics)
