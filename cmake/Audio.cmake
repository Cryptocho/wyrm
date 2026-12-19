if(NOT CMAKE_C_COMPILER_LOADED)
  enable_language(C)
endif()

if(WYRM_MINIAUDIO_INCLUDE_DIR AND
   EXISTS "${WYRM_MINIAUDIO_INCLUDE_DIR}/miniaudio.h")
  set(_wyrm_miniaudio_header_root "${WYRM_MINIAUDIO_INCLUDE_DIR}")
else()
  find_path(_wyrm_miniaudio_header_root NAMES miniaudio.h
    PATH_SUFFIXES miniaudio)
endif()
if(_wyrm_miniaudio_header_root)
  find_path(_wyrm_miniaudio_extras_dir NAMES miniaudio_libvorbis.h
    HINTS "${_wyrm_miniaudio_header_root}"
    PATH_SUFFIXES extras miniaudio/extras)
endif()
if(_wyrm_miniaudio_header_root AND _wyrm_miniaudio_extras_dir)
  file(STRINGS "${_wyrm_miniaudio_header_root}/miniaudio.h"
    _wyrm_miniaudio_version_lines
    REGEX "^#define MA_VERSION_(MAJOR|MINOR|REVISION)[ \t]+[0-9]+")
  foreach(_wyrm_miniaudio_version_line IN LISTS _wyrm_miniaudio_version_lines)
    if(_wyrm_miniaudio_version_line MATCHES
       "^#define MA_VERSION_MAJOR[ \t]+([0-9]+)")
      set(_wyrm_miniaudio_major "${CMAKE_MATCH_1}")
    elseif(_wyrm_miniaudio_version_line MATCHES
           "^#define MA_VERSION_MINOR[ \t]+([0-9]+)")
      set(_wyrm_miniaudio_minor "${CMAKE_MATCH_1}")
    elseif(_wyrm_miniaudio_version_line MATCHES
           "^#define MA_VERSION_REVISION[ \t]+([0-9]+)")
      set(_wyrm_miniaudio_revision "${CMAKE_MATCH_1}")
    endif()
  endforeach()
  if(DEFINED _wyrm_miniaudio_major AND
     DEFINED _wyrm_miniaudio_minor AND
     DEFINED _wyrm_miniaudio_revision)
    set(_wyrm_miniaudio_version
      "${_wyrm_miniaudio_major}.${_wyrm_miniaudio_minor}.${_wyrm_miniaudio_revision}")
  endif()
  # miniaudio #1129: loading failures could access a freed data-buffer node.
  if(NOT _wyrm_miniaudio_version OR
     _wyrm_miniaudio_version VERSION_LESS "0.11.26")
    set(_wyrm_miniaudio_header_root "")
    set(_wyrm_miniaudio_extras_dir "")
  endif()
endif()

if(_wyrm_miniaudio_header_root AND _wyrm_miniaudio_extras_dir)
  get_filename_component(_wyrm_miniaudio_extras_root
    "${_wyrm_miniaudio_extras_dir}" DIRECTORY)
  set(_wyrm_miniaudio_include_dirs
    "${_wyrm_miniaudio_header_root}" "${_wyrm_miniaudio_extras_root}")
else()
  include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
  wyrm_unpack_pinned(miniaudio "miniaudio-0.11.26.tar.gz"
    "https://github.com/mackron/miniaudio/archive/refs/tags/0.11.26.tar.gz"
    "838ba55a21c9142adf7b76bdc4351e5cd8b7ae128f46b25ec25f94ae9969c600"
    "miniaudio-0.11.26" WYRM_MINIAUDIO_SOURCE_DIR)
  set(_wyrm_miniaudio_include_dirs "${WYRM_MINIAUDIO_SOURCE_DIR}")
endif()

find_package(Threads REQUIRED)

if(NOT TARGET Vorbis::vorbisfile AND NOT TARGET vorbisfile)
  find_package(Vorbis CONFIG QUIET)
endif()
if(TARGET Vorbis::vorbisfile)
  set(_wyrm_vorbisfile_target Vorbis::vorbisfile)
elseif(TARGET vorbisfile)
  set(_wyrm_vorbisfile_target vorbisfile)
else()
  if(NOT TARGET PkgConfig::VORBISFILE)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(VORBISFILE QUIET IMPORTED_TARGET
        "vorbisfile>=1.3.7")
    endif()
  endif()
  if(TARGET PkgConfig::VORBISFILE)
    set(_wyrm_vorbisfile_target PkgConfig::VORBISFILE)
  else()
    if(NOT TARGET Ogg::ogg)
      find_package(Ogg CONFIG QUIET)
    endif()
    if(NOT TARGET Ogg::ogg AND NOT TARGET PkgConfig::WYRM_OGG AND PkgConfig_FOUND)
      pkg_check_modules(WYRM_OGG QUIET IMPORTED_TARGET GLOBAL "ogg>=1.3.6")
      if(TARGET PkgConfig::WYRM_OGG)
        add_library(Ogg::ogg ALIAS PkgConfig::WYRM_OGG)
      endif()
    endif()
    if(NOT TARGET Ogg::ogg)
      include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
      wyrm_unpack_pinned(ogg "ogg-1.3.6.tar.gz"
        "https://github.com/xiph/ogg/archive/refs/tags/v1.3.6.tar.gz"
        "95b643da661155d79db9de2fca55daed3a8d491039829def246aacb3d9201c81"
        "ogg-1.3.6" _WYRM_OGG_SOURCE_DIR)
      block(SCOPE_FOR VARIABLES)
        set(INSTALL_DOCS OFF)
        set(INSTALL_PKG_CONFIG_MODULE OFF)
        set(INSTALL_CMAKE_PACKAGE_MODULE OFF)
        wyrm_add_dependency_subdirectory("${_WYRM_OGG_SOURCE_DIR}"
          "${_WYRM_BINARY_DIR}/_deps/ogg-build")
      endblock()
    endif()

    include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
    wyrm_unpack_pinned(vorbis "vorbis-1.3.7.tar.gz"
      "https://github.com/xiph/vorbis/archive/refs/tags/v1.3.7.tar.gz"
      "270c76933d0934e42c5ee0a54a36280e2d87af1de3cc3e584806357e237afd13"
      "vorbis-1.3.7" _WYRM_VORBIS_SOURCE_DIR)
    block(SCOPE_FOR VARIABLES)
      if(NOT CMAKE_POLICY_VERSION_MINIMUM OR
         CMAKE_POLICY_VERSION_MINIMUM VERSION_LESS "3.10")
        set(CMAKE_POLICY_VERSION_MINIMUM "3.10")
      endif()
      set(INSTALL_CMAKE_PACKAGE_MODULE OFF)
      # Vorbis 1.3.7's FindOgg module searches the filesystem even when its
      # Ogg::ogg target exists. Seed that lookup from the selected Ogg target.
      if(TARGET Ogg::ogg)
        set(OGG_LIBRARY Ogg::ogg)
        if(_WYRM_OGG_SOURCE_DIR)
          set(OGG_INCLUDE_DIR "${_WYRM_OGG_SOURCE_DIR}/include")
        else()
          get_target_property(_wyrm_ogg_include_dirs Ogg::ogg
            INTERFACE_INCLUDE_DIRECTORIES)
          foreach(_wyrm_ogg_include_dir IN LISTS _wyrm_ogg_include_dirs)
            if(IS_ABSOLUTE "${_wyrm_ogg_include_dir}" AND
               EXISTS "${_wyrm_ogg_include_dir}/ogg/ogg.h")
              set(OGG_INCLUDE_DIR "${_wyrm_ogg_include_dir}")
              break()
            endif()
          endforeach()
        endif()
      endif()
      wyrm_add_dependency_subdirectory("${_WYRM_VORBIS_SOURCE_DIR}"
        "${_WYRM_BINARY_DIR}/_deps/vorbis-build")
    endblock()
    if(NOT TARGET vorbisfile)
      message(FATAL_ERROR "Pinned Vorbis did not define the vorbisfile target")
    endif()
    set(_wyrm_vorbisfile_target vorbisfile)
  endif()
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
target_include_directories(wyrm_audio SYSTEM PRIVATE "${_wyrm_miniaudio_include_dirs}")
target_link_libraries(wyrm_audio PUBLIC glm::glm
  PRIVATE ${_wyrm_vorbisfile_target} Threads::Threads)
if(CMAKE_DL_LIBS)
  target_link_libraries(wyrm_audio PRIVATE ${CMAKE_DL_LIBS})
endif()
wyrm_enable_warnings(wyrm_audio)
