# Wyrm

## What is Wyrm

Wyrm is a modular C++20 game library for Linux and Windows x64, with Vulkan 2D and 3D rendering, input, audio, and physics.

| [Moonwake · 2D](examples/moonwake/README.md) | [Bellrunner · 3D](examples/bellrunner/README.md) |
| --- | --- |
| ![Moonwake](docs/images/moonwake.jpg) | ![Bellrunner](docs/images/bellrunner.jpg) |

## Quick Start

Requires CMake 3.27+ and a C++20 compiler. CMake checks for compatible system packages first, then downloads pinned GitHub sources or tool releases when needed. Configure with network access, or see [offline builds](CONTRIBUTING.md#离线构建).

```sh
git clone https://github.com/Cryptocho/wyrm.git
cd wyrm
cmake --preset hello
cmake --build --preset hello
./build/hello/wyrm_hello
```

On Windows, use x64 Developer PowerShell: run `cmake --preset hello -G Ninja`, then `cmake --build --preset hello`; launch `.\build\hello\wyrm_hello.exe`.

Desktop mode requires a modern Vulkan-capable graphics driver and a display session. The Hello World sample uses WASD to move and Esc to quit. Headless rendering still needs a Vulkan device; a software Vulkan driver such as Lavapipe is sufficient.

Linux needs the system Vulkan runtime, X11 or Wayland runtime libraries, and any dynamically linked system libraries selected by CMake (for example, FreeType or HarfBuzz when using shared system packages). Windows game folders bundle the Vulkan loader and other required DLLs with fonts and game data; keep the folder intact. Example game ZIPs are available on [GitHub Actions](https://github.com/Cryptocho/wyrm/actions).

## Hello World

[`main.cpp`](examples/hello_world/main.cpp) uses `nextFrame(input)` to poll events and advance input once per frame. Don't call `beginStep()` again.

```cpp
#include <wyrm/core/input.hpp>
#include <wyrm/platform/desktop.hpp>
#include <wyrm/render2d.hpp>

int main() {
  using wyrm::core::Key;
  wyrm::platform::Desktop desktop({.window = {.extent = {800, 480}, .title = "Wyrm — Hello World"}});
  wyrm::core::InputState input;
  wyrm::render2d::SpriteBatch sprites(desktop.device());
  float x = 380.0f;
  float y = 220.0f;

  while (desktop.nextFrame(input)) {
    if (input.keyPressed(Key::Escape)) break;
    const float step = 240.0f * desktop.deltaSeconds();
    if (input.keyDown(Key::W)) y -= step;
    if (input.keyDown(Key::S)) y += step;
    if (input.keyDown(Key::A)) x -= step;
    if (input.keyDown(Key::D)) x += step;

    desktop.device().clear({18, 24, 40, 255});
    sprites.begin();
    sprites.drawRect({x, y, 40.0f, 40.0f}, {0.25f, 0.78f, 1.0f, 1.0f});
    sprites.flush();
    desktop.present();
  }
}
```

For a new project, put `main.cpp` and the `wyrm/` checkout beside this `CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.27)
project(MyGame LANGUAGES CXX)
set(WYRM_MODULES platform render2d)
add_subdirectory(wyrm)
add_executable(my_game main.cpp)
target_link_libraries(my_game PRIVATE wyrm::platform wyrm::render2d)
```

## Modules

Set `WYRM_MODULES` before `add_subdirectory`, then link `wyrm::<name>` for each module. CMake adds `core` and required module dependencies. For offscreen rendering, omit `platform`; Vulkan is still required (including a software Vulkan driver if no GPU is available).

| Module / public API | Use |
| --- | --- |
| [`core`](include/wyrm/core/) | Input, fixed steps, math |
| [`graphics`](include/wyrm/graphics/device.hpp) | Device, readback |
| [`platform`](include/wyrm/platform/desktop.hpp) | Window, events, presentation |
| [`render2d`](include/wyrm/render2d.hpp) | Sprites, shapes, text, animation, particles, logical viewports, canvases and effects |
| [`render3d`](include/wyrm/render3d.hpp) | Scenes, cameras and projection queries, materials, animation, render targets, per-frame settings |
| [`ui`](include/wyrm/ui.hpp) | Game UI, including multiline text editing |
| [`imgui`](include/wyrm/imgui.hpp) | Debug overlay |
| [`assets`](include/wyrm/assets.hpp) | CPU-only GLB import. To upload models, select `assets` and `render3d` and link `wyrm::assets` and `wyrm::render3d`. |
| [`audio`](include/wyrm/audio.hpp) | Sound and music |
| [`physics2d`](include/wyrm/physics2d.hpp) | 2D bodies and queries |
| [`physics3d`](include/wyrm/physics3d.hpp) | 3D bodies and queries |

### Render2D effects

`wyrm_compile_slang_shader` embeds a custom fragment shader in your game target. Include Wyrm's Slang effect interface for sprite sampling and named parameters:

```cmake
set(WYRM_MODULES render2d)
add_subdirectory(wyrm)
add_executable(my_game main.cpp)
target_link_libraries(my_game PRIVATE wyrm::render2d)
wyrm_compile_slang_shader(my_game "${CMAKE_CURRENT_SOURCE_DIR}/effect.slang"
  fragmentMain fragment MY_EFFECT)
```

```slang
#include "render2d/effect.slang"

float4 fragmentMain(WyrmRender2dEffectInput input) : SV_Target0 {
  float pulse = 0.75 + 0.25 * sin(wyrmRender2dParameter(0));
  return wyrmRender2dSampleSprite(input) * pulse;
}
```

```cpp
#include <wyrm/render2d.hpp>
#include MY_EFFECT_HEADER

wyrm::render2d::Effect pulse(device, wyrm::embedded::MY_EFFECT, {"phase"});
pulse.setParameter("phase", timeSeconds);
sprites.begin();
sprites.setEffect(pulse);
sprites.draw(texture, {0, 0, 64, 64});
sprites.clearEffect();
sprites.flush();
```

## Examples

Use `cmake --preset <name>` then `cmake --build --preset <name>`. Example presets: `hello`, `moonwake`, `bellrunner`.

- `moonwake` · [Moonwake](examples/moonwake/README.md) · 2D · [source](examples/moonwake/main.cpp)
- `bellrunner` · [Bellrunner](examples/bellrunner/README.md) · 3D · [source](examples/bellrunner/main.cpp)

## Documentation

- [Public headers](include/wyrm/) · [Standalone project](examples/hello_world/CMakeLists.txt) · [Fixed-step game loop](examples/common/game_loop.hpp)
- [Agent instructions](AGENTS.md) · [Build and test guide](CONTRIBUTING.md)

For a game, subagents can own ship logic, drawing, and SFX on separate worktrees after agreeing on the pose/event contract; one shell owner keeps input, ticking, and presentation. See the [runnable split and integration steps](CONTRIBUTING.md#并行工作树与集成).
