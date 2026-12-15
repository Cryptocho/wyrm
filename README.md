# Wyrm

Wyrm 是一套基于 LightweightVK 的轻量 C++20 图形库与示例，提供 2D、3D、离屏渲染、桌面窗口和可选 GLB 导入模块。公开 API 位于 `include/wyrm/`；示例展示如何组装场景、渲染和导入资源。

## Linux 依赖

需要 CMake 3.27+、Ninja、C++20 编译器。图形目标还需要 Vulkan SDK/loader、可用 Vulkan 驱动、`glslang`、`slangc` 和 `spirv-val`。首次配置会下载带校验的 LightweightVK 等依赖；离线构建可通过 `WYRM_SOURCE_CACHE_DIR` 指定源码归档缓存。

按需安装可选模块的依赖：

- Render3D 使用 GLM。
- 桌面窗口使用 GLFW 3.4+；纯离屏示例不需要 GLFW 或显示服务器。
- GLB 导入使用 fastgltf 1.0.2 和 simdjson、simdutf；仅启用资产模块时需要。
- Blender 仅用于制作/导出示例 GLB，不是构建库或加载 GLB 的运行时依赖。脚本默认查找 `blender`；若可执行文件不在 PATH 或名称不同，可传入 `--blender PATH`。

发行版的包名各异，请安装对应开发包和 Vulkan 驱动。

## 构建与运行

构建桌面示例并启动交互窗口：

```sh
cmake --preset desktop
cmake --build --preset desktop
build/desktop/wyrm_desktop
```

窗口中用 WASD 平移、Q/E 升降、方向键转向；按住 Shift 加速。

构建 3D 示例并导出离屏截图（无需桌面窗口）：

```sh
cmake --preset 3d
cmake --build --preset 3d
build/3d/wyrm_showcase_3d --headless --camera hero --screenshot build/hero.png
```

## 作为子项目使用

在 `add_subdirectory()` 前开启需要的模块；示例程序由顶层构建默认开启，作为子项目时自动关闭：

```cmake
set(WYRM_BUILD_3D ON)
set(WYRM_BUILD_ASSETS ON)
add_subdirectory(external/wyrm)
target_link_libraries(my_app PRIVATE wyrm::render3d wyrm::assets)
```

模块选项为 `WYRM_BUILD_HEADLESS`、`WYRM_BUILD_2D`、`WYRM_BUILD_3D`、`WYRM_BUILD_MIXED`、`WYRM_BUILD_DESKTOP` 和 `WYRM_BUILD_ASSETS`。对应目标包括 `wyrm::core`、`wyrm::graphics`、`wyrm::render2d`、`wyrm::render3d`、`wyrm::platform` 和可选的 `wyrm::assets`。按需链接模块目标；例如 `include/wyrm/core/fixed_step_clock.hpp` 提供固定步长时钟，`include/wyrm/render3d.hpp` 提供 `wyrm::Scene` 和 3D 渲染 API，`include/wyrm/assets.hpp` 提供 `wyrm::assets::loadGlb()`。

下面示例从 GLB 加载模型、设置相机、渲染一帧并保存 PNG：

```cpp
#include <wyrm/assets.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <glm/gtc/constants.hpp>

int main() {
  auto asset = wyrm::assets::loadGlb("model.glb");
  wyrm::Scene scene;
  scene.camera.position = {3.0f, 4.55f, 11.0f};
  scene.camera.target = {0.0f, 2.64f, 0.0f};
  scene.camera.verticalFovRadians = glm::radians(34.0f);
  scene.objects = asset.objects;

  wyrm::graphics::Device device({.extent = {960, 540}});
  wyrm::render3d::Renderer renderer(device);
  renderer.renderFrame(scene);
  device.savePng("frame.png");
}
```

需要 GLB 导入时，在构建配置启用资产模块：

```sh
cmake --preset desktop -DWYRM_BUILD_ASSETS=ON
cmake --build --preset desktop
```

生成示例资产并启动桌面示例：

```sh
python3 tools/build_assets.py --output build/assets
build/desktop/wyrm_desktop --assets build/assets
```

重新导出编辑过的组件到同一目录后，在运行窗口按 `R` 热重载；只生成单个组件可加 `--component meridian` 等选项。应用也可直接调用 `wyrm::assets::loadGlb(path)`。

验证层默认关闭；需要时配置 `-DWYRM_ENABLE_VALIDATION=ON`，或在支持的示例运行时传入 `--validation`。3D 示例可用 `--debug normal` 等选项切换调试视图。

## 测试

核心测试不需要 Vulkan 设备：

```sh
cmake --preset core
cmake --build --preset core
ctest --preset core
```

图形模块的 CTest 测试需先构建对应 preset，并需要可用的 Vulkan 驱动；例如 `ctest --preset 3d --output-on-failure`。
