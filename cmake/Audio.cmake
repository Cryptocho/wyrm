if(NOT CMAKE_C_COMPILER_LOADED)
  enable_language(C)
endif()

find_path(WYRM_MINIAUDIO_INCLUDE_DIR
  NAMES miniaudio.h
  PATH_SUFFIXES miniaudio
  REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(VORBISFILE REQUIRED IMPORTED_TARGET vorbisfile)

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
  PRIVATE PkgConfig::VORBISFILE Threads::Threads)
if(CMAKE_DL_LIBS)
  target_link_libraries(wyrm_audio PRIVATE ${CMAKE_DL_LIBS})
endif()
wyrm_enable_warnings(wyrm_audio)
