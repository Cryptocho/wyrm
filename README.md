# Wyrm

## What is Wyrm

Wyrm is a modular C++20 game library for Linux and Windows x64 with Vulkan 2D and 3D rendering, input, audio, and physics.

| [Moonwake · 2D](examples/moonwake/README.md) | [Bellrunner · 3D](examples/bellrunner/README.md) |
| --- | --- |
| ![Moonwake](docs/images/moonwake.jpg) | ![Bellrunner](docs/images/bellrunner.jpg) |

## Quick Start

For the Linux desktop example, install CMake 3.27+, Ninja or Make, C and C++20 compilers, GLM, Vulkan SDK and driver, glslang, [`slangc`](https://github.com/shader-slang/slang/releases), `spirv-val`, pkg-config, FreeType, HarfBuzz, and [X11/Wayland development packages](CONTRIBUTING.md#linux). CMake fetches [pinned sources](cmake/WyrmPinnedSources.cmake), including [GLFW with IME support](https://github.com/glfw/glfw/pull/2130).

```sh
git clone https://github.com/Cryptocho/wyrm.git
cd wyrm
cmake --preset hello
cmake --build --preset hello
./build/hello/wyrm_hello  # Requires a desktop session. WASD moves, Esc quits.
```

For Windows x64 setup and vcpkg package commands, see the [Windows build guide](CONTRIBUTING.md#windows-x64); the [Windows workflow](.github/workflows/windows.yml) lists its pinned dependencies. Successful runs publish playable ZIPs on [GitHub Actions](https://github.com/Cryptocho/wyrm/actions).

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

Set `WYRM_MODULES` before `add_subdirectory`. Link `wyrm::<name>` for each module you use. CMake adds `core` and transitive dependencies. For offscreen rendering, omit `platform`; Vulkan is still required.

| Module / public API | Use | Dependencies |
| --- | --- | --- |
| [`core`](include/wyrm/core/) | Input, fixed steps, math | GLM |
| [`graphics`](include/wyrm/graphics/device.hpp) | Device, readback | Vulkan, glslang |
| [`platform`](include/wyrm/platform/desktop.hpp) | Window, events, presentation | `graphics`, pinned GLFW (fetched and built by CMake) |
| [`render2d`](include/wyrm/render2d.hpp) | Sprites, shapes, text | `graphics`, FreeType, HarfBuzz, `slangc`, `spirv-val` |
| [`render3d`](include/wyrm/render3d.hpp) | Scenes, materials, animation | `graphics`, `slangc`, `spirv-val` |
| [`ui`](include/wyrm/ui.hpp) | Game UI | `render2d`, Clay |
| [`imgui`](include/wyrm/imgui.hpp) | Debug overlay | `platform`, Dear ImGui 1.93.1 with Vulkan backend |
| [`assets`](include/wyrm/assets.hpp) | GLB import | `render3d`, fastgltf 1.0.2, simdjson 5.0.3+, simdutf 9.3.3+ |
| [`audio`](include/wyrm/audio.hpp) | Sound and music | miniaudio with `extras/miniaudio_libvorbis.h`, libvorbisfile, threads |
| [`physics2d`](include/wyrm/physics2d.hpp) | 2D bodies and queries | Box2D 3.2 |
| [`physics3d`](include/wyrm/physics3d.hpp) | 3D bodies and queries | Jolt Physics |

## Examples

Use `cmake --preset <name>` then `cmake --build --preset <name>`. Example presets: `hello`, `moonwake`, `bellrunner`.

- `moonwake` · [Moonwake](examples/moonwake/README.md) · 2D · [source](examples/moonwake/main.cpp)
- `bellrunner` · [Bellrunner](examples/bellrunner/README.md) · 3D · [source](examples/bellrunner/main.cpp)

## Documentation

- [Public headers](include/wyrm/) · [Standalone project](examples/hello_world/CMakeLists.txt) · [Fixed-step game loop](examples/common/game_loop.hpp)
- [Agent instructions](AGENTS.md) · [Build and test guide](CONTRIBUTING.md)
