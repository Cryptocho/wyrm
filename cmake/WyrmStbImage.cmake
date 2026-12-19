include_guard(GLOBAL)

find_path(_wyrm_system_stb_include NAMES stb_image.h PATH_SUFFIXES stb NO_CACHE)
if(_wyrm_system_stb_include AND
   EXISTS "${_wyrm_system_stb_include}/stb_image_write.h")
  set(STB_SOURCE_DIR "${_wyrm_system_stb_include}")
else()
  include("${CMAKE_CURRENT_LIST_DIR}/WyrmPinnedSources.cmake")
  wyrm_unpack_pinned(stb "stb-f1c79c02822848a9bed4315b12c8c8f3761e1296.tar.gz"
    "https://github.com/nothings/stb/archive/f1c79c02822848a9bed4315b12c8c8f3761e1296.tar.gz"
    "a39b0f2d96d9b64171ac1fd73295b7c5866f904e653b379da886d050a6900db9"
    "stb-f1c79c02822848a9bed4315b12c8c8f3761e1296" STB_SOURCE_DIR)
endif()

add_library(wyrm_stb_image STATIC "${_WYRM_SOURCE_DIR}/src/graphics/stb_image.cpp")
target_include_directories(wyrm_stb_image SYSTEM PRIVATE "${STB_SOURCE_DIR}")
target_compile_features(wyrm_stb_image PRIVATE cxx_std_17)
