if(NOT CMAKE_C_COMPILER_LOADED)
  enable_language(C)
endif()

if(WIN32)
  include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
  wyrm_unpack_pinned(miniaudio "miniaudio-0.11.26.tar.gz"
    "https://github.com/mackron/miniaudio/archive/refs/tags/0.11.26.tar.gz"
    "838ba55a21c9142adf7b76bdc4351e5cd8b7ae128f46b25ec25f94ae9969c600"
    "miniaudio-0.11.26" WYRM_MINIAUDIO_SOURCE_DIR)
  set(WYRM_MINIAUDIO_INCLUDE_DIR "${WYRM_MINIAUDIO_SOURCE_DIR}")
else()
  find_path(WYRM_MINIAUDIO_INCLUDE_DIR
    NAMES miniaudio.h
    PATH_SUFFIXES miniaudio
    REQUIRED)
endif()
find_package(Threads REQUIRED)
if(WIN32)
  find_package(Vorbis CONFIG REQUIRED)
  set(_wyrm_vorbisfile_target Vorbis::vorbisfile)
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(VORBISFILE REQUIRED IMPORTED_TARGET vorbisfile)
  set(_wyrm_vorbisfile_target PkgConfig::VORBISFILE)
endif()

add_library(wyrm_audio STATIC
  "${_WYRM_SOURCE_DIR}/src/audio/audio.cpp"
  "${_WYRM_SOURCE_DIR}/src/audio/miniaudio_backend.c")
add_library(wyrm::audio ALIAS wyrm_audio)
target_compile_features(wyrm_audio PUBLIC cxx_std_20)
# Prevent miniaudio's null backend from masquerading as a real device.
target_compile_definitions(wyrm_audio PRIVATE MA_NO_NULL)
target_include_directories(wyrm_audio PUBLIC
  "$<BUILD_INTERFACE:${_WYRM_SOURCE_DIR}/include>")
target_include_directories(wyrm_audio SYSTEM PRIVATE "${WYRM_MINIAUDIO_INCLUDE_DIR}")
target_link_libraries(wyrm_audio PUBLIC glm::glm
  PRIVATE ${_wyrm_vorbisfile_target} Threads::Threads)
if(CMAKE_DL_LIBS)
  target_link_libraries(wyrm_audio PRIVATE ${CMAKE_DL_LIBS})
endif()
wyrm_enable_warnings(wyrm_audio)
