function(wyrm_add_sun_archive_program target)
  add_executable(${target} ${ARGN} observatory.cpp)
  target_include_directories(${target} PRIVATE
    "${_WYRM_SOURCE_DIR}/examples/common")
  target_link_libraries(${target} PRIVATE wyrm::graphics wyrm::render3d)
  if(TARGET wyrm::assets)
    target_link_libraries(${target} PRIVATE wyrm::assets)
    target_compile_definitions(${target} PRIVATE WYRM_WITH_ASSETS=1)
  endif()
endfunction()

if("sun_archive" IN_LIST _WYRM_SELECTED_EXAMPLES)
  wyrm_add_sun_archive_program(wyrm_showcase_3d main.cpp)
  target_compile_definitions(wyrm_showcase_3d PRIVATE "WYRM_SHOWCASE_SCENE=\"3d\"")
endif()

if("mixed" IN_LIST _WYRM_SELECTED_EXAMPLES)
  wyrm_add_sun_archive_program(wyrm_showcase_mixed main.cpp instrument.cpp)
  target_compile_definitions(wyrm_showcase_mixed PRIVATE
    "WYRM_SHOWCASE_SCENE=\"mixed\"" WYRM_SHOWCASE_WITH_2D=1)
  target_link_libraries(wyrm_showcase_mixed PRIVATE wyrm::render2d)
endif()

if("desktop" IN_LIST _WYRM_SELECTED_EXAMPLES)
  wyrm_add_sun_archive_program(wyrm_desktop desktop.cpp)
  add_executable(wyrm::desktop ALIAS wyrm_desktop)
  target_link_libraries(wyrm_desktop PRIVATE wyrm::platform)
endif()
