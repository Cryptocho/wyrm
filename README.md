# Wyrm

Wyrm 是一套基于 LightweightVK 的轻量 C++20 图形库与示例，提供 2D、3D、离屏渲染、桌面窗口和可选 GLB 导入模块。公开 API 位于 `include/wyrm/`。

## 依赖

需要 CMake 3.27+ 和 C++20 编译器。核心模块不需要 Vulkan；图形模块还需要 Vulkan 开发文件、`glslang`、`slangc` 和 `spirv-val`。Render3D 需要 GLM，桌面窗口模块需要 GLFW 3.4+。图形示例运行时需要可用的 Vulkan 环境。

图形模块首次配置会下载带校验且版本固定的 LightweightVK 等源码依赖；离线时可通过 `WYRM_SOURCE_CACHE_DIR` 指定归档缓存。可选 GLB 导入器使用 fastgltf 1.0.2：优先使用系统精确版本及其 simdjson/simdutf CMake targets，否则下载固定版本的 fastgltf；下载该源码时仍需安装至少 simdjson 5.0.3 和 simdutf 9.3.3。Blender 只用于生成示例资产，不是构建库或运行时依赖；生成工具默认使用 PATH 中的 `blender`，也可用 `--blender PATH` 指定。

## 构建与运行

构建并运行桌面示例：

```sh
cmake --preset desktop
cmake --build --preset desktop
build/desktop/wyrm_desktop
```

窗口中用 WASD 移动、Q/E 升降、方向键转向、Shift 加速，Esc 退出。

构建 3D 示例并导出离屏截图：

```sh
cmake --preset 3d
cmake --build --preset 3d
build/3d/wyrm_showcase_3d --headless --camera hero --screenshot build/hero.png
```

Showcase 默认使用 `hero` 相机，支持 `detail`、`ground`、`reverse` 和 `path` 视角；路径相机可用 `--frame N` 选择帧（0–479）。默认输出尺寸为 1280×720，可用 `--width`、`--height` 调整。`--stats` 输出本次运行的平均 wall time 和最后渲染帧的 GPU pass 耗时；这是示例诊断信息，不是基准测试。

验证层默认关闭，可在配置时启用 `-DWYRM_ENABLE_VALIDATION=ON`，或运行时传入 `--validation`；3D 示例可用 `--debug normal` 切换调试视图。

## 作为子项目使用

在 `add_subdirectory()` 前开启需要的模块；示例程序由顶层构建默认开启，作为子项目时默认关闭：

```cmake
set(WYRM_BUILD_3D ON)
set(WYRM_BUILD_ASSETS ON)
add_subdirectory(external/wyrm)
target_link_libraries(my_app PRIVATE wyrm::assets)
```

模块选项为 `WYRM_BUILD_HEADLESS`、`WYRM_BUILD_2D`、`WYRM_BUILD_3D`、`WYRM_BUILD_MIXED`、`WYRM_BUILD_DESKTOP` 和 `WYRM_BUILD_ASSETS`。对应目标包括 `wyrm::core`、`wyrm::graphics`、`wyrm::render2d`、`wyrm::render3d`、`wyrm::platform` 和可选的 `wyrm::assets`。按需链接模块目标；例如 `include/wyrm/core/fixed_step_clock.hpp` 提供固定步长时钟，`include/wyrm/render3d.hpp` 提供 `wyrm::Scene` 和 3D 渲染 API，`include/wyrm/assets.hpp` 提供 `wyrm::assets::loadGlb()`。

下面示例从 GLB 加载模型、渲染一帧并保存 PNG：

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

`loadGlb()` 返回包含场景对象的 `Asset`；加载失败会抛出 `AssetLoadError`。GLB 导入只需链接 `wyrm::assets`，并在构建时启用 `WYRM_BUILD_ASSETS`。

## 示例资产

启用资产模块后，可生成五个示例 GLB 并在桌面示例中加载：

```sh
cmake --preset desktop -DWYRM_BUILD_ASSETS=ON
cmake --build --preset desktop
python3 tools/build_assets.py --output build/assets
build/desktop/wyrm_desktop --assets build/assets
```

生成工具需要 Blender，可用 `--blender PATH` 指定；`--output` 是必需选项。只重建一个组件可加 `--component meridian`（也支持 `orbits`、`shrine`、`arcade`、`dressing`）；meridian 刻线宽度可用 `--tick-width` 调整（0.010–0.045 米，默认 0.023）。桌面示例可用运行时 `--component NAME` 只替换对应的程序生成组件，按 `R` 重载当前活动组件。也可通过 `--reload /path/NAME.glb` 指定启动时替换文件；替换失败会保留当前组件。

## 测试

核心测试不需要 Vulkan：

```sh
cmake --preset core
cmake --build --preset core
ctest --preset core
```

图形测试需构建相应模块并在可用的 Vulkan 环境中运行，例如：

```sh
cmake --preset 3d -DWYRM_BUILD_ASSETS=ON
cmake --build --preset 3d
ctest --preset 3d --output-on-failure
```

桌面 WSI 测试默认关闭且不会打开窗口；启用时配置 `-DWYRM_TEST_DESKTOP_WSI=ON`，然后运行 `ctest --preset desktop -R '^desktop_wsi$'`。测试使用调用者提供的显示环境，建议在隔离且驱动兼容的会话中运行。
