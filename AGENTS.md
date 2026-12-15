# Developer guide

- Public C++20 headers live in `include/wyrm/`; CMake modules are selected with `WYRM_BUILD_HEADLESS`, `WYRM_BUILD_2D`, `WYRM_BUILD_3D`, `WYRM_BUILD_MIXED`, `WYRM_BUILD_DESKTOP`, and `WYRM_BUILD_ASSETS`. Keep the API lightweight and link consumers to `wyrm::` module targets.
- Read relevant examples and tests before changing behavior. Preserve working rendering and visuals; prefer removing obsolete paths over adding compatibility layers or redundant abstractions.
- Use CMake presets for the available configurations. Core tests run with `ctest --preset core`; graphics tests require their module to be enabled and a usable Vulkan environment.
- Keep tools, caches, generated assets, and diagnostics outside the public API. Make scoped changes and run only relevant checks; avoid unnecessary process or documentation overhead.
