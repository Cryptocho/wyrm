# Wyrm

## What is Wyrm

Wyrm 是一个 C++20 游戏库，你可以按需组合窗口、2D/3D 渲染、音频和物理模块，自己掌控游戏循环。

<table>
<tr>
<td align="center"><a href="docs/images/sun-archive.jpg"><img src="docs/images/sun-archive.jpg" width="460" alt="Sun Archive 3D 场景"></a><br>Sun Archive · 3D 渲染</td>
<td align="center"><a href="docs/images/skyline.jpg"><img src="docs/images/skyline.jpg" width="460" alt="Skyline 2D 夜景"></a><br>Skyline · 2D 渲染</td>
</tr>
</table>

## Quick Start

开始前请准备 Linux 桌面开发环境：

- **工具：** Git、CMake 3.27+、C/C++20 编译器和 Ninja、Make 等构建工具。
- **系统依赖：** Vulkan SDK 与可用驱动、GLM、glslang、GLFW 3.4+、pkg-config、FreeType 2、HarfBuzz、`spirv-val`；渲染着色器需要 [`slangc`](https://github.com/shader-slang/slang/releases)。
- **自动获取：** CMake 会下载并校验固定版本的 LightweightVK、ldrutils、Volk、Vulkan Memory Allocator、SPIRV-Reflect 和 stb。

然后克隆并运行 Hello World：

```sh
git clone https://github.com/Cryptocho/wyrm.git
cd wyrm
cmake --preset hello
cmake --build --preset hello
./build/hello/wyrm_hello
```

运行后会看到深色背景上的青色方块；用 **W/A/S/D** 移动，按 **Esc** 退出。

## Hello World

`desktop.nextFrame(input)` 会轮询窗口事件并更新输入；`keyDown` 检查按键是否按住，`keyPressed` 检查本帧是否刚按下。用 `desktop.deltaSeconds()` 缩放移动量；改 `240.0f` 调整速度，改 `40.0f` 调整方块边长。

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

也可以从自己的空项目接入 Wyrm。先在项目目录中克隆仓库到 `wyrm/`，并复制 [Hello World 源码](examples/hello_world/main.cpp)：

```sh
mkdir my-game && cd my-game
git clone https://github.com/Cryptocho/wyrm.git wyrm
cp wyrm/examples/hello_world/main.cpp .
```

将下列内容保存为 `CMakeLists.txt`。`core` 会自动启用；这里只需选择 `platform` 与 `render2d` 并链接对应目标。

```cmake
cmake_minimum_required(VERSION 3.27)
project(MyGame LANGUAGES CXX)

set(WYRM_MODULES platform render2d)
add_subdirectory(wyrm)

add_executable(my_game main.cpp)
target_link_libraries(my_game PRIVATE wyrm::platform wyrm::render2d)
```

配置、构建并运行：

```sh
cmake -S . -B build
cmake --build build
./build/my_game
```

## Modules

在调用 `add_subdirectory(wyrm)` 前用 `WYRM_MODULES` 列表选择功能模块；`core` 总会启用，模块之间的 Wyrm 依赖会自动加入。模块通过 `wyrm::<模块名>` 目标链接；依赖列列出模块与需预先提供的外部库。`render2d` 是绘图 API，不是 UI；同时使用 2D 与 3D 时显式选择两者。`platform` 仅在需要桌面窗口、输入事件和呈现时启用。

| 模块 | 用途 | 依赖 |
| --- | --- | --- |
| `core` | 固定步长时钟、输入状态、几何与变换 | GLM |
| `graphics` | Vulkan 设备与资源 | Vulkan SDK、glslang |
| `render2d` | 纹理、精灵批次、2D 相机、形状与文字绘制 | `graphics`、FreeType 2、HarfBuzz、`slangc`、`spirv-val` |
| `render3d` | 3D 场景、网格、材质、动画与渲染 | `graphics`、`slangc`、`spirv-val` |
| `platform` | 桌面窗口、输入事件及 Vulkan 呈现 | `graphics`、GLFW 3.4+ |
| `ui` | Clay 即时布局 UI | `render2d`、Clay 头文件 |
| `physics2d` | 2D 物理模拟 | `core`、Box2D 3.x |
| `physics3d` | 3D 物理模拟 | `core`、Jolt Physics |
| `audio` | 音频播放 | `core`、miniaudio（含 `extras/miniaudio_libvorbis.h`）、libvorbisfile、Threads |
| `assets` | GLB 模型导入 | `render3d`、fastgltf 1.0.2（缺失时可自动下载）、simdjson 5.0.3+、simdutf 9.3.3+ |
| `imgui` | 可选 Dear ImGui 调试界面 | `platform`、Dear ImGui 1.92（含 Vulkan backend） |

## Examples

<table>
<tr>
<td align="center"><a href="examples/moonwake/README.md"><img src="docs/images/moonwake.jpg" width="460" alt="夜渡 Moonwake 游戏画面"></a><br><a href="examples/moonwake/README.md"><strong>夜渡 Moonwake</strong></a><br>用四次冲刺点亮五盏河灯，借荷叶与池岸反弹并避开红刺。</td>
<td align="center"><a href="examples/bellrunner/README.md"><img src="docs/images/bellrunner.jpg" width="460" alt="钟鸣谷 Bellrunner 游戏画面"></a><br><a href="examples/bellrunner/README.md"><strong>钟鸣谷 Bellrunner</strong></a><br>在时限内敲响三口钟、躲避红色回声并抵达山门。</td>
</tr>
</table>

- [Hello World](examples/hello_world/README.md)：在窗口中移动方块，了解最小游戏循环。
- [Skyline](examples/skyline/README.md)：用 2D 绘制构成繁星下的像素风城市夜景。
- [Sun Archive](examples/sun_archive/README.md)：展示黄铜天文仪与建筑构成的 3D 场景。
- [Triangle](examples/triangle/README.md)：从最小图形示例入门。

## Documentation

公共 C++ API 位于 [`include/wyrm/`](include/wyrm/)；从模块入口浏览实际头文件：

- [Core](include/wyrm/core/)：[`input.hpp`](include/wyrm/core/input.hpp)、[`fixed_step_clock.hpp`](include/wyrm/core/fixed_step_clock.hpp)、[`geometry.hpp`](include/wyrm/core/geometry.hpp)、[`transform.hpp`](include/wyrm/core/transform.hpp)。
- [Graphics](include/wyrm/graphics/device.hpp)。
- [Platform](include/wyrm/platform/desktop.hpp)、[`window.hpp`](include/wyrm/platform/window.hpp)、[`vulkan_presenter.hpp`](include/wyrm/platform/vulkan_presenter.hpp)。
- [Render2D](include/wyrm/render2d.hpp) 与 [字体 API](include/wyrm/render2d/font.hpp)；[Render3D](include/wyrm/render3d.hpp) 与 [基础网格](include/wyrm/render3d/primitives.hpp)。
- [UI](include/wyrm/ui.hpp)、[2D Physics](include/wyrm/physics2d.hpp)、[3D Physics](include/wyrm/physics3d.hpp)、[Audio](include/wyrm/audio.hpp)、[GLB Assets](include/wyrm/assets.hpp)、[ImGui](include/wyrm/imgui.hpp)。

更多内容：[仓库工具说明](tools/README.md)、[贡献指南](CONTRIBUTING.md)。
