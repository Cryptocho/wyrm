# Wyrm

Wyrm 是 C++20 的模块化 2D/3D 游戏库。先玩两款使用同一套模拟与输入循环的完整游戏：

- **夜渡（Moonwake，2D）**：用有限冲刺点亮五盏河灯，并借助池岸与荷叶反弹。Enter 开始，鼠标左键瞄准冲刺，WASD 或方向键转向，Space 使用一次减速；R 重开。
- **钟鸣谷（Bellrunner，3D）**：在 32 秒内敲响三口钟并抵达山门；避开红色回声，守住三颗心。Enter 开始，WASD 移动，Space 跳跃，鼠标左键冲刺；Tab 锁定/释放光标，G 显示或隐藏钟、山门和瞄准方向的调试辅助线，R 重开。

## 构建与游玩

需要 CMake 3.27+、C++20 编译器和 GLM。游戏预设编译可交互桌面版本；无显示器时可运行同一游戏逻辑的脚本模式：

```sh
cmake --preset game-2d
cmake --build --preset game-2d
build/game-2d/wyrm_game_2d                 # 桌面交互：Moonwake
build/game-2d/wyrm_game_2d --headless --scripted-frames 150 --screenshot build/moonwake.png

cmake --preset game-3d
cmake --build --preset game-3d
build/game-3d/wyrm_game_3d                 # 桌面交互：Bellrunner
build/game-3d/wyrm_game_3d --headless --scripted-frames 180 --screenshot build/bellrunner.png
```

游戏命令也支持 `--width W --height H`、`--validation` 和 `--data DIR`。默认从可执行文件旁的 `data/` 读取游戏素材；`--data DIR` 可指定其他素材目录。脚本帧数固定，游戏结束后会输出状态摘要；PNG 路径相对于当前目录。交互模式必须在可用的桌面显示会话运行。`--headless` 不需要显示器，但**仍需要可用的 Vulkan 驱动/设备**，不是纯 CPU 渲染。

## 字体与中文

游戏优先使用 `--font PATH`，其次读取环境变量 `WYRM_FONT`；配置 CMake 时也会尝试用可选的 fontconfig `fc-match` 查找 CJK 字体。建议将 `WYRM_FONT` 指向支持中文的 TTF/OTF 字体。若找不到 CJK 字形，游戏会改用英文 HUD；内置字体支持 ASCII。例：

```sh
export WYRM_FONT=path/to/NotoSansCJK-Regular.ttc
cmake --preset game-2d
build/game-2d/wyrm_game_2d --font "$WYRM_FONT"
```

环境变量在配置阶段用于嵌入示例默认字体路径；运行时 `--font` 可覆盖。fontconfig 仅用于自动发现字体，不是必需依赖。

## 可选模块与依赖

按需启用 CMake 选项，不需要的游戏/依赖无需构建：

| 模块 | 选项 / 目标 | 依赖 |
| --- | --- | --- |
| 核心 | `wyrm::core`（默认） | GLM；固定步长时钟、输入、几何与变换 |
| Vulkan 图形与渲染 | `WYRM_BUILD_HEADLESS`、`WYRM_BUILD_2D`、`WYRM_BUILD_3D`、`WYRM_BUILD_MIXED` | Vulkan 开发文件/驱动、glslang、`slangc`、`spirv-val`；2D 另需 FreeType 2 与 HarfBuzz |
| Clay UI | `WYRM_BUILD_UI` / `wyrm::ui` | Clay (`clay.h`)，依赖 render2d |
| 桌面窗口 | `WYRM_BUILD_DESKTOP` / `wyrm::platform` | GLFW 3.4+，依赖 Vulkan 图形模块 |
| 音频 | `WYRM_BUILD_AUDIO` / `wyrm::audio` | miniaudio 头文件（含 `extras/miniaudio_libvorbis.h`）、线程库及 `libvorbisfile`（OGG 解码） |
| 2D / 3D 物理 | `WYRM_BUILD_PHYSICS2D` / `wyrm::physics2d`；`WYRM_BUILD_PHYSICS3D` / `wyrm::physics3d` | Box2D 3.x；Jolt Physics |
| GLB 导入 | `WYRM_BUILD_ASSETS` / `wyrm::assets` | fastgltf 1.0.2、simdjson 5.0.3+、simdutf 9.3.3+ |
| 可选调试 UI | `WYRM_BUILD_IMGUI=ON` / `wyrm::imgui` | Dear ImGui 1.92（pkg-config `imgui`，含 Vulkan backend）及 GLFW 3.4+ |

Vulkan 构建使用 CMake 下载并校验固定版本的 LightweightVK 等源码依赖；离线时可通过 `WYRM_SOURCE_CACHE_DIR` 指定归档缓存。各模块保持独立；作为子项目时只打开所需选项并仅链接相应 `wyrm::` 目标。现成的独立配置预设包括 `core`、`headless`、`validation`、`2d`、`3d`、`mixed`、`desktop`、`game-2d` 和 `game-3d`。

例如，核心无需 Vulkan；单独配置 2D/3D 渲染可用 `cmake --preset 2d` 或 `cmake --preset 3d`。`WYRM_BUILD_UI` 默认随 `WYRM_BUILD_2D` 或 `WYRM_BUILD_MIXED` 启用，也可显式设为 `OFF`。2D 游戏由 `game-2d` 预设启用 UI、Box2D、音频和桌面支持；3D 游戏由 `game-3d` 预设启用对应的 3D 组件。启用 `WYRM_BUILD_IMGUI` 会自动包含平台模块，不必另设 `WYRM_BUILD_DESKTOP=ON`。独立开启音频时也需安装 miniaudio 的 Vorbis 扩展与 `libvorbisfile`。

## Sun Archive 资产

桌面 3D 示例（Sun Archive）可选加载 Blender 导出的五个组件 GLB。启用资产导入后构建，再导出到自选目录并传给 `--assets`：

```sh
cmake --preset desktop -DWYRM_BUILD_ASSETS=ON
cmake --build --preset desktop
python3 tools/build_assets.py --output build/assets
build/desktop/wyrm_desktop --assets build/assets
```

导出器需要 Blender（默认从 `PATH` 查找），也可用 `--blender PATH` 指定。`--output DIR` 是必需参数；示例程序只接受导出目录形式的 `--assets DIR`。生成的组件名为 `meridian.glb`、`orbits.glb`、`shrine.glb`、`arcade.glb` 和 `dressing.glb`。

## 测试与显示环境

纯 CPU 核心测试无需 Vulkan 或显示器：

```sh
cmake --preset core
cmake --build --preset core
ctest --preset core
```

图形/游戏测试需 Vulkan 驱动，可在无 `DISPLAY`/`WAYLAND_DISPLAY` 的环境运行，不会因此打开窗口：

```sh
ctest --preset game-2d --output-on-failure
ctest --preset game-3d --output-on-failure
```

桌面 WSI 测试默认关闭。只有在真实且隔离的桌面显示会话中，才配置、构建并运行：

```sh
cmake --preset desktop -DWYRM_TEST_DESKTOP_WSI=ON
cmake --build --preset desktop
ctest --preset desktop -R '^desktop_wsi$'
```

不要在无显示环境启动 WSI 测试。测试所需的 Vulkan 设备/驱动与窗口显示是两项独立条件。

## 公共 API 快速示例

外部项目通过 `include/wyrm/` 公共头文件和 `wyrm::` 目标使用库；例如将 Wyrm 作为子目录并只链接 3D 渲染模块：

```cmake
cmake_minimum_required(VERSION 3.27)
project(MyGame LANGUAGES CXX)
set(WYRM_BUILD_3D ON)
add_subdirectory(path/to/wyrm wyrm)
add_executable(my_game main.cpp)
target_link_libraries(my_game PRIVATE wyrm::render3d)
```

可直接构建并运行仓库中的完整 public consumer（含 GLB 导入与 UI）：

```sh
cmake -S tests/consumer -B build/consumer
cmake --build build/consumer
build/consumer/wyrm_external_consumer examples/data/bell/runner.glb build/consumer/preview.png
```

创建 GPU 资源后保存在 `Scene` 中，在固定步长循环中消费输入，最后绘制并保存图像：

```cpp
#include <chrono>
#include <wyrm/core/fixed_step_clock.hpp>
#include <wyrm/core/input.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

int main() {
  wyrm::graphics::Device device({.extent = {960, 540}});
  wyrm::render3d::Renderer renderer(device);
  auto mesh = renderer.createMesh(wyrm::render3d::primitives::box({1, 1, 1}));
  auto material = renderer.createMaterial({.baseColor = {0.8f, 0.5f, 0.2f, 1.0f}});

  wyrm::Scene scene;
  scene.camera.target = {0.0f, 0.0f, 0.0f};
  scene.objects.push_back({mesh, material, glm::mat4{1.0f}});
  wyrm::core::InputState input;
  wyrm::core::FixedStepClock clock;
  input.setKey(wyrm::core::Key::D, true);  // 桌面输入由 Window::pollEvents 填入同一状态
  for (int i = 0; i < 10; ++i) {
    input.beginStep();                    // 每个模拟步调用一次，再读取按键状态
    const float dt = std::chrono::duration<float>(clock.advance().delta).count();
    if (input.keyDown(wyrm::core::Key::D)) scene.objects[0].transform[3].x += dt;
  }
  renderer.renderFrame(scene);            // 绘制在更新循环外
  device.savePng("consumer-preview.png");
}  // Scene/资源与 Renderer 都先于 Device 销毁
```

库还提供 `SpriteBatch`、内置/FreeType 字体、`Camera2D`、Clay UI、`DebugDraw3D`、显式共享 GPU 资源句柄及独立物理/音频模块。物理世界的 `step(dt)` 只前进一步；固定步长累积由游戏循环负责。
