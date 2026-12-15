# Developer guide

- Start with public headers in `include/wyrm/` (for example `core/fixed_step_clock.hpp`, `render3d.hpp`, and `assets.hpp`) and relevant examples such as `headless_triangle.cpp`, `skyline.cpp`, `observatory.cpp`, and `desktop.cpp`; keep the C++20 API lightweight and target-based.
- Preserve existing game, rendering, and visual behavior. Prefer deleting obsolete code before adding a replacement; avoid parallel compatibility paths and redundant abstractions.
- Keep developer scripts, caches, generated assets, and diagnostics outside the product API and normal build path.
- Make the smallest scoped change and run only targeted checks relevant to it. Do not add process or documentation bureaucracy.
