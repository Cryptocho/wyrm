set(_WYRM_REQUESTED_MODULES ${WYRM_MODULES})
set(_WYRM_REQUESTED_EXAMPLES ${WYRM_EXAMPLES})
set(_WYRM_DISABLE_EXAMPLES OFF)

if(NOT DEFINED WYRM_MODULES AND NOT DEFINED WYRM_EXAMPLES)
  foreach(_example_option IN ITEMS
      "WYRM_BUILD_HEADLESS;triangle"
      "WYRM_BUILD_2D;skyline"
      "WYRM_BUILD_3D;sun_archive"
      "WYRM_BUILD_MIXED;mixed"
      "WYRM_BUILD_GAME_2D;moonwake"
      "WYRM_BUILD_GAME_3D;bellrunner")
    list(GET _example_option 0 _option)
    list(GET _example_option 1 _example)
    if(${_option})
      list(APPEND _WYRM_REQUESTED_EXAMPLES "${_example}")
    endif()
  endforeach()

  if(WYRM_BUILD_UI)
    list(APPEND _WYRM_REQUESTED_MODULES ui)
  elseif(NOT DEFINED WYRM_BUILD_UI AND (WYRM_BUILD_2D OR WYRM_BUILD_MIXED))
    list(APPEND _WYRM_REQUESTED_MODULES ui)
  endif()
  if(WYRM_BUILD_DESKTOP)
    list(APPEND _WYRM_REQUESTED_MODULES platform)
    if(WYRM_BUILD_3D)
      list(APPEND _WYRM_REQUESTED_EXAMPLES desktop)
    endif()
  endif()
  foreach(_suffix IN ITEMS AUDIO PHYSICS2D PHYSICS3D IMGUI)
    if(WYRM_BUILD_${_suffix})
      string(TOLOWER "${_suffix}" _module)
      list(APPEND _WYRM_REQUESTED_MODULES "${_module}")
    endif()
  endforeach()

  if(NOT _WYRM_STANDALONE AND NOT DEFINED WYRM_BUILD_EXAMPLES)
    set(_WYRM_DISABLE_EXAMPLES ON)
  endif()
endif()

# Keep the legacy asset opt-in and examples opt-out usable with modern presets.
if(WYRM_BUILD_ASSETS)
  list(APPEND _WYRM_REQUESTED_MODULES assets)
endif()
if(DEFINED WYRM_BUILD_EXAMPLES AND NOT WYRM_BUILD_EXAMPLES)
  set(_WYRM_DISABLE_EXAMPLES ON)
endif()

set(_WYRM_SELECTED_EXAMPLES ${_WYRM_REQUESTED_EXAMPLES})
